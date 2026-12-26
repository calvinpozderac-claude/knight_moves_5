// vbeam (2026-12-24): beam search with a learned value function for the "roll + dance" family of the 9,902 tour.
//
// Value of a state: V(s) = analytic(s) + net(s).
//   analytic  the parity-aware ideal two-group dance estimate of src/xbeam.cpp (T so far, height still to come off, dance
//             visits limited by a b-matching, other sides' visits for the 1-unit roll, wrong-group squares, hops)
//   net       a small network (sum of per-square / opposite-pair embeddings -> 1 hidden layer), trained by tools/vtrain.py
// Layers are moves (= visits used); each layer keeps its best states per bucket (points stranded above the main groups).
// After a beam, values are backed up through the beam's own tree: M(s) = max(finish(s), max over kept children of
// lambda*M(c) + (1-lambda)*V(c)); a state whose children were all pruned gets its best child's V. A random sample of the
// states with these targets goes to --samples DIR; the weights file is reloaded whenever it changes.
// A tour counts only if every sink passes the exact gt check (src/rule.h).
// usage: vbeam --pool FILE... --run DIR [--net FILE] [--W 3000] [--threads N] [--k0 A B] [--beams N] [--time SEC] [--noise X]
#include "rule.h"
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <sys/stat.h>
#include <unistd.h>
using rule::Mv;
static double WO = 22, LFIX = 120, NOISE = 0, LAMBDA = 0.9; static int BLATE = 4, FREEK = 3, DMAX = 6, THREADS = 1, NB = 148, USTR = 1; /* USTR: in the merge phase (at most 3 dead points) buckets are split by the number of useful merge sits left */ static size_t W = 3000, WTOT = 0;
static uint64_t SMB_ = 0;
static uint64_t ADJM[64], FINZ = 0; static double PABOVE = 40, PSTUCK = 600; static int HZK = 40, DEADCAP = 5, HZ = 0, MAXDEPTH = 192; static double HZP = 0.85;  // --hz: beams that start before move 40 stop at move HZ with probability HZP
 static double DANCEW = 1;  // share of the total width kept after move 105
 static double HOP = 110, FINP = 400; static int OPENL = 5;
static bool SFIX = false;  // climb generator: dance squares fixed to SMASK (except the pair b1/g8)
static bool SMASK[64]; static int NADJ[64], ADJ[64][4];
static void init_masks() {
  for (int i = 0; i < 64; i++) { SMASK[i] = false; NADJ[i] = 0; int x = i % 8, y = i / 8; const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
    for (int k = 0; k < 4; k++) { int X = x + dx[k], Y = y + dy[k]; if (X >= 0 && X < 8 && Y >= 0 && Y < 8) ADJ[i][NADJ[i]++] = X + 8 * Y; } }
  for (const char* q : {"a2","a3","a4","a5","a6","a7","a8","b2","b3","b4","b5","b6","b7","b8","c3","c4","c5","c6","c7","c8","d3","d4","d5","d6","d7","d8","e7","e8","f7","f8","g8"})
    SMASK[(q[0] - 'a') + 8 * (q[1] - '1')] = true;
  for (int i = 0; i < 64; i++) if (SMASK[i]) SMB_ |= 1ULL << i;
  for (int i = 0; i < 64; i++) { ADJM[i] = 0; for (int k = 0; k < NADJ[i]; k++) ADJM[i] |= 1ULL << ADJ[i][k]; }
  for (const char* q : {"f8", "g8", "h7", "h6"}) FINZ |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1'));
}
// ---- state + shift sets of the unpinned free sinks (see src/xbeam.cpp)
static const int NP = 3;
struct XS { S s; uint64_t pd[NP]; };
static inline bool xapply(XS& c, int d, int q) {
  int p = c.s.pos; bool lvl = c.s.alt[q] == c.s.alt[p] && q != 63 - p; uint64_t g = 0;
  if (d > 0 && lvl) { int a = c.s.alt[p]; for (int i = 0; i < 64; i++) if (c.s.alt[i] == a && i != 63 - p) g |= 1ULL << i; }
  apply_move(c.s, d, q);
  int k = 0; uint64_t bit = 1ULL << q, o[NP + 1];
  for (int i = 0; i < NP; i++) if (c.pd[i] & bit) o[k++] = c.pd[i];
  if (g && (g & bit)) { if (k >= NP) return false; bool dup = false; for (int i = 0; i < k; i++) if (o[i] == g) dup = true; if (!dup) o[k++] = g; }
  for (int i = 0; i < NP; i++) c.pd[i] = i < k ? o[i] : 0;
  return true;
}
// ---- analytic value and scalar features
static const int NS = 24;
struct Ev { float v; int dead, ref, bk; float sc[NS]; float uz = 0, wc = 0, ge = 0; };  // dead: bucket (0..33 points stranded above the main groups; opening: 34..63 knight altitude, 64..83 h8 altitude once lowered)
static inline uint64_t nbrs(uint64_t m) { const uint64_t FA = 0x0101010101010101ULL, FH = 0x8080808080808080ULL; return ((m & ~FH) << 1) | ((m & ~FA) >> 1) | (m << 8) | (m >> 8); }
static inline int bflow(uint64_t set, const int* c) {
  const uint64_t DARK = 0xAA55AA55AA55AA55ULL; uint64_t L = set & DARK, R = set & ~DARK; int capR[64], capL[64]; int fl[64][4]; int f = 0;
  for (uint64_t m = L; m; m &= m - 1) { int x = __builtin_ctzll(m); capL[x] = c[x]; for (int k = 0; k < 4; k++) fl[x][k] = 0; }
  for (uint64_t m = R; m; m &= m - 1) { int x = __builtin_ctzll(m); capR[x] = c[x]; }
  for (int dg = 1; dg <= 4; dg++) for (uint64_t m = L; m; m &= m - 1) { int x = __builtin_ctzll(m); if (__builtin_popcountll(ADJM[x] & R) != dg) continue;
    for (int k = 0; k < NADJ[x] && capL[x] > 0; k++) { int y = ADJ[x][k]; if (!(R >> y & 1) || capR[y] <= 0) continue; int t = min(capL[x], capR[y]); fl[x][k] += t; capL[x] -= t; capR[y] -= t; f += t; } }
  for (uint64_t m = L; m; m &= m - 1) { int x0 = __builtin_ctzll(m);
    while (capL[x0] > 0) { int8_t pr[64], pl[64]; uint64_t seenL = 1ULL << x0, seenR = 0; int qu[64], qh = 0, qt = 0; qu[qt++] = x0; int end = -1;
      while (qh < qt && end < 0) { int x = qu[qh++];
        for (int k = 0; k < NADJ[x]; k++) { int y = ADJ[x][k]; if (!(R >> y & 1) || (seenR >> y & 1)) continue; seenR |= 1ULL << y; pr[y] = (int8_t)x; if (capR[y] > 0) { end = y; break; }
          for (int j = 0; j < NADJ[y]; j++) { int z = ADJ[y][j]; if (!(L >> z & 1) || (seenL >> z & 1)) continue; int kk = 0; while (ADJ[z][kk] != y) kk++; if (fl[z][kk] > 0) { seenL |= 1ULL << z; pl[z] = (int8_t)y; qu[qt++] = z; } } } }
      if (end < 0) break;
      int y = end; capR[y]--; for (;;) { int x = pr[y]; int kk = 0; while (ADJ[x][kk] != y) kk++; fl[x][kk]++; if (x == x0) break; int y2 = pl[x]; kk = 0; while (ADJ[x][kk] != y2) kk++; fl[x][kk]--; y = y2; }
      capL[x0]--; f++; } }
  return f;
}
// relaxed climb: BFS from the knight where a jump may be prepared by sinking first (adjacent: target at most 2 above, two away: at
// most 1 above, knight move: not above). M: highest altitude reachable (visits < 3), D: jumps to the first square level with or above h8.
static double DISTC = 45;
static inline void climb(const S& s, int& M, int& Dist) {
  int hq = s.alt[H8]; uint64_t seen = 1ULL << s.pos | 1ULL << H8; int8_t qu[64], ds[64]; int h = 0, t = 0; qu[t] = (int8_t)s.pos; ds[t++] = 0; M = s.alt[s.pos]; Dist = M >= hq ? 0 : 99;
  while (h < t) { int p = qu[h], dd = ds[h++]; int a = s.alt[p];
    for (int k = 0; k < NBN[p]; k++) { int q = NBQ[p][k]; if (seen >> q & 1 || s.vis[q] >= 3) continue; int ty = NBT[p][k], up = ty == 1 ? 2 : ty == 2 ? 1 : 0; if (s.alt[q] - a > up) continue;
      seen |= 1ULL << q; qu[t] = (int8_t)q; ds[t++] = (int8_t)(dd + 1); if (s.alt[q] > M) M = s.alt[q]; if (s.alt[q] >= hq && Dist == 99) Dist = dd + 1; } }
}
static inline uint64_t rev64(uint64_t x) { x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1); x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2); x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4); return __builtin_bswap64(x); }  // square i -> 63 - i
static const uint64_t FA1 = 0x0101010101010101ULL, FH1 = 0x8080808080808080ULL, FAB = 0x0303030303030303ULL, FGH = 0xC0C0C0C0C0C0C0C0ULL;
static inline int eadj(uint64_t a, uint64_t b) { return __builtin_popcountll(((a & ~FH1) << 1) & b) + __builtin_popcountll(((a & ~FA1) >> 1) & b) + __builtin_popcountll((a << 8) & b) + __builtin_popcountll((a >> 8) & b); }
static inline int etwo(uint64_t a, uint64_t b) { return __builtin_popcountll(((a & ~FGH) << 2) & b) + __builtin_popcountll(((a & ~FAB) >> 2) & b) + __builtin_popcountll((a << 16) & b) + __builtin_popcountll((a >> 16) & b); }
static bool evalA_ref(const S& s, Ev& e) {  // plain version, kept as the reference for CHK=1
  int lo = 1 << 20, hi = -(1 << 20); for (int i = 0; i < 64; i++) { int a = s.alt[i]; if (a < lo) lo = a; if (a > hi) hi = a; }
  static thread_local int cnt[1024]; int span = hi - lo + 1; if (span > 1000) return false;
  memset(cnt, 0, sizeof(int) * (span + 8)); for (int i = 0; i < 64; i++) cnt[s.alt[i] - lo + 3]++;
  int m = 3; for (int k = 3; k < span + 3; k++) if (cnt[k] > cnt[m]) m = k;
  int m2 = -1; for (int k = max(0, m - 3); k <= m + 3 && k < span + 6; k++) if (k != m && cnt[k] > 0 && (m2 < 0 || cnt[k] > cnt[m2])) m2 = k;
  int A = m + lo - 3, B = m2 < 0 ? A : m2 + lo - 3; int u = max(A, B), l = min(A, B);
  int used = 0; for (int i = 0; i < 64; i++) used += s.vis[i];
  bool open_ = used < 62 && (cnt[m] + (m2 < 0 ? 0 : cnt[m2]) < 36 || s.alt[H8] > u);  // opening: no two big levels yet, or h8 still above them
  int alive = 0; long long hsum = 0; bool al[64];
  int reflev = l; if (open_) { u = 1 << 19; l = OPENL; }
  for (int i = 0; i < 64; i++) { al[i] = s.alt[i] <= u; if (al[i]) { alive++; hsum += s.alt[i] - l; } }
  int c[64]; for (int i = 0; i < 64; i++) c[i] = 3 - s.vis[i]; c[s.pos]++; c[A1] = c[H8] = 0;
  struct PR { int8_t x, cx, cy, sg; bool open; } P[32]; int np = 0; double og[2] = {0, 0}; int ov = 0, nw[2] = {0, 0};
  int deadc = 64 - alive; bool late = deadc >= BLATE; double wo = late ? 0 : deadc >= BLATE - 1 ? WO * 0.5 : WO;
  for (int i = 1; i < 32; i++) { int o = 63 - i; int x, y; if (!al[i] && !al[o]) continue; bool open = !(al[i] && al[o]);
    if (open) { x = al[i] ? i : o; y = 63 - x; } else if (c[i] != c[o] && !(SFIX && i != 1)) { x = c[i] > c[o] ? i : o; y = 63 - x; } else { x = SMASK[i] ? i : o; y = 63 - x; }
    int cx = c[x]; if (cx <= 0) continue;
    int g = open_ ? -1 : s.alt[x] == u ? 1 : s.alt[x] == l ? 0 : -1; int chi = ((x % 8) + (x / 8)) & 1; int sg = g < 0 ? -1 : (g ^ chi); int cy = open ? 0 : c[y]; ov += cy;
    P[np++] = {(int8_t)x, (int8_t)cx, (int8_t)cy, (int8_t)sg, open}; if (sg >= 0) nw[sg ^ 1]++;
    if (open) { if (sg < 0) { og[0] -= LFIX * cx / 3.0; og[1] -= LFIX * cx / 3.0; } else og[sg ^ 1] -= LFIX * cx / 3.0; }
    else if (sg < 0) { og[0] += wo * cy; og[1] += wo * cy; }
    else { og[sg] += wo * (cy & ~1); og[sg ^ 1] += (cy == 0 || late) ? -LFIX * cx / 3.0 : wo * (cy == 2 ? 1 : cy); } }
  int so = og[1] > og[0] ? 1 : 0;
  uint64_t set = 0; int nopen = 0, mm[4] = {0, 0, 0, 0};
  for (int k = 0; k < np; k++) { auto& q = P[k]; if (q.open) nopen += q.cx; else mm[min<int>(q.cx, 3)]++;
    bool wrong = q.sg >= 0 && q.sg != so && (q.open || q.cy == 0 || late); if (!wrong) set |= 1ULL << q.x; }
  double D = (double)nopen * alive; int i0 = 0;
  for (int cc = 3; cc >= 1; cc--) { int mk = mm[cc]; D += cc * ((double)mk * alive - ((double)(i0 + 1 + i0 + mk) * mk) / 2); i0 += mk; }
  double v = s.T + hsum + 2 * D + og[so], tail = 2.0 * max(8, alive - i0);
  int usable = 0; for (uint64_t m = set; m; m &= m - 1) usable += c[__builtin_ctzll(m)];
  int f = bflow(set, c), sits = min(usable, 2 * f + 1); v -= tail * (usable - sits);
  uint64_t rest = set, start = (1ULL << s.pos) | nbrs(1ULL << s.pos), comp = start & set; bool first = comp != 0; int bestc = 0; double hop = 0; int ncomp = 0;
  while (rest) { if (!first) comp = rest & -rest; for (;;) { uint64_t n2 = (comp | nbrs(comp)) & set; if (n2 == comp) break; comp = n2; }
    int cs = 0; for (uint64_t m = comp & rest; m; m &= m - 1) cs += c[__builtin_ctzll(m)]; ncomp++;
    if (first) { first = false; bestc = cs; } else { if (bestc == 0) bestc = cs; else hop += min(HOP, tail * min(cs, bestc)); bestc = max(bestc, cs); }
    rest &= ~comp; }
  v -= hop; if (!al[H8]) v -= 3000; bool nofin = !(set & FINZ) && !((1ULL << s.pos) & (FINZ | nbrs(FINZ))); if (nofin) v -= FINP;
  if (!open_ && s.alt[s.pos] < u - 2) v -= PSTUCK;  // the knight is 3 or more below the upper group: no jump leads back up
  e.v = (float)v; int z = s.alt[s.pos], nU = 0, nL = 0;
  if (open_) { int h = s.alt[H8]; if (h >= 17) { int M, Ds; climb(s, M, Ds); e.dead = Ds < 99 ? 63 : 34 + max(0, min(28, M + 6)); e.v -= (float)(DISTC * min(Ds, 12)); } else { e.dead = 64 + max(0, min(19, h + 3)); int up = 0; for (int i = 0; i < 64; i++) if (s.alt[i] > z + 2) up++; e.v -= (float)(PABOVE * up); }  /* descent: points left more than one jump above the knight are hard to get back to */
    u = l = z; } else e.dead = min(deadc, 33); for (int i = 0; i < 64; i++) { if (s.alt[i] == u) nU++; else if (s.alt[i] == l) nL++; }
  float* q = e.sc; q[0] = open_ ? -1.f : deadc / 32.f; q[1] = (u - l) / 2.f; q[2] = nU / 32.f; q[3] = nL / 32.f; q[4] = usable / 93.f; q[5] = (usable - sits) / 10.f; q[6] = (float)hop / 100.f;
  q[7] = ov / 60.f; q[8] = z == u ? 1.f : 0.f; q[9] = z == l ? 1.f : 0.f; q[10] = nw[so] / 16.f; q[11] = (64 - nU - nL - deadc) / 16.f; q[12] = ncomp / 4.f; q[13] = nofin ? 1.f : 0.f;
  // structure counts: other-side squares that can take a 1-unit roll sit now (I: in the lower group, II: in the upper group, opposite in the
  // lower one) and after the two groups swap (I2, II2), the jumps between them, and good / bad neighbour pairs of dance squares
  { uint64_t Um = 0, Lm = 0, Sm = 0, Om = 0; if (!open_) for (int i = 0; i < 64; i++) { if (s.alt[i] == l) Lm |= 1ULL << i; else if (s.alt[i] == u) Um |= 1ULL << i; }
    for (int k = 0; k < np; k++) { Sm |= 1ULL << P[k].x; if (P[k].cy > 0) Om |= 1ULL << (63 - P[k].x); } uint64_t oL = rev64(Lm), oU = rev64(Um), I1 = Om & Lm & oL, II1 = Om & Um & oL, I2 = Om & Um & oU, II2 = Om & Lm & oU;
    q[14] = __builtin_popcountll(I1) / 16.f; q[15] = __builtin_popcountll(II1) / 16.f; q[16] = __builtin_popcountll(I2) / 16.f; q[17] = __builtin_popcountll(II2) / 16.f; q[18] = eadj(I1, II1) / 16.f; q[19] = etwo(II1, I1) / 16.f;
    q[20] = eadj(I2, II2) / 16.f; q[21] = etwo(II2, I2) / 16.f; q[22] = eadj(Sm & Um, Sm & Lm) / 32.f; q[23] = (eadj(Sm & Um, Sm & Um) + eadj(Sm & Lm, Sm & Lm)) / 64.f; }
  e.ref = open_ ? OPENL : reflev;
  return true;
}
#include <immintrin.h>
static const uint64_t DARK_ = 0xAA55AA55AA55AA55ULL;  // (x + y) even
#define SMB SMB_  // SMASK as a bitboard
static inline uint64_t ceq(const AT* a, int v) { __m512i x = _mm512_set1_epi16((short)v); return (uint64_t)_mm512_cmpeq_epi16_mask(_mm512_loadu_si512(a), x) | ((uint64_t)_mm512_cmpeq_epi16_mask(_mm512_loadu_si512(a + 32), x) << 32); }
static inline uint64_t cle(const AT* a, int v) { __m512i x = _mm512_set1_epi16((short)v); return (uint64_t)_mm512_cmple_epi16_mask(_mm512_loadu_si512(a), x) | ((uint64_t)_mm512_cmple_epi16_mask(_mm512_loadu_si512(a + 32), x) << 32); }
#define PC __builtin_popcountll
static bool evalA(const S& s, Ev& e) {
  // main levels: the most populous level and the most populous one within 3 of it
  __m512i a0 = _mm512_loadu_si512(s.alt), a1 = _mm512_loadu_si512(s.alt + 32); __m512i mn = _mm512_min_epi16(a0, a1), mx = _mm512_max_epi16(a0, a1);
  auto hmin = [](__m512i v) { __m256i x = _mm256_min_epi16(_mm512_castsi512_si256(v), _mm512_extracti64x4_epi64(v, 1)); __m128i y = _mm_min_epi16(_mm256_castsi256_si128(x), _mm256_extracti128_si256(x, 1)); y = _mm_min_epi16(y, _mm_shuffle_epi32(y, 0x4e)); y = _mm_min_epi16(y, _mm_shuffle_epi32(y, 0xb1)); y = _mm_min_epi16(y, _mm_shufflelo_epi16(y, 0xb1)); return (int)(short)_mm_extract_epi16(y, 0); };
  int lo = hmin(mn), hi = -hmin(_mm512_sub_epi16(_mm512_setzero_si512(), mx)); int span = hi - lo + 1; if (span > 1000) return false;
  static thread_local uint8_t cnt[1040]; memset(cnt, 0, span + 8); for (int i = 0; i < 64; i++) cnt[s.alt[i] - lo + 3]++;
  int m = 3; for (int k = 3; k < span + 3; k++) if (cnt[k] > cnt[m]) m = k;
  int m2 = -1; for (int k = max(0, m - 3); k <= m + 3 && k < span + 6; k++) if (k != m && cnt[k] > 0 && (m2 < 0 || cnt[k] > cnt[m2])) m2 = k;
  int A = m + lo - 3, B = m2 < 0 ? A : m2 + lo - 3; int u = max(A, B), l = min(A, B);
  uint64_t vv0 = 0; int used = 0; __m512i vis = _mm512_loadu_si512(s.vis); used = (int)_mm512_reduce_add_epi64(_mm512_sad_epu8(vis, _mm512_setzero_si512())); (void)vv0;
  bool open_ = used < 62 && (cnt[m] + (m2 < 0 ? 0 : cnt[m2]) < 36 || s.alt[H8] > u);
  int reflev = l; uint64_t AL = ~0ULL, Um = 0, Lm = 0; if (open_) { l = OPENL; } else { AL = cle(s.alt, u); Um = ceq(s.alt, u); Lm = u == l ? 0 : ceq(s.alt, l); }
  int alive = PC(AL); long long hsum;
  { __m512i z = _mm512_setzero_si512(); __m512i b0 = _mm512_mask_mov_epi16(z, (__mmask32)AL, a0), b1 = _mm512_mask_mov_epi16(z, (__mmask32)(AL >> 32), a1); __m512i one = _mm512_set1_epi16(1); hsum = _mm512_reduce_add_epi32(_mm512_add_epi32(_mm512_madd_epi16(b0, one), _mm512_madd_epi16(b1, one))) - (long long)alive * l; }
  // visits left as bit planes (c >= 1, 2, 3); the knight's own square counts its coming sit
  uint64_t C1 = (uint64_t)_mm512_cmple_epu8_mask(vis, _mm512_set1_epi8(2)), C2 = (uint64_t)_mm512_cmple_epu8_mask(vis, _mm512_set1_epi8(1)), C3 = (uint64_t)_mm512_cmple_epu8_mask(vis, _mm512_setzero_si512()), kb = 1ULL << s.pos;
  { uint64_t n1 = C1 | kb, n2 = C2 | (C1 & kb), n3 = C3 | (C2 & kb); C1 = n1; C2 = n2; C3 = n3; } const uint64_t edge = ~(1ULL | (1ULL << 63)); C1 &= edge; C2 &= edge; C3 &= edge;
  uint64_t r1 = rev64(C1), r2 = rev64(C2), r3 = rev64(C3), rAL = rev64(AL); uint64_t gt = (C1 & ~r1) | (C2 & ~r2) | (C3 & ~r3), eq = ~gt & ~rev64(gt);
  uint64_t closed = AL & rAL & edge, So = AL & ~rAL & C1 & edge, Sc = closed & ((SFIX ? 0 : gt) | ((SFIX ? ~0ULL : eq) & SMB)) & C1;
  if (SFIX) { uint64_t g8 = (1ULL << 62) | 2ULL; Sc = (Sc & ~g8) | (closed & (gt | (eq & SMB)) & C1 & g8); }
  int deadc = 64 - alive; bool late = deadc >= BLATE; double wo = late ? 0 : deadc >= BLATE - 1 ? WO * 0.5 : WO;
  uint64_t SG[2]; SG[1] = (Um & DARK_) | (Lm & ~DARK_); SG[0] = (Um & ~DARK_) | (Lm & DARK_); uint64_t nog = ~(Um | Lm);
  auto sumc = [&](uint64_t M) { return PC(M & C1) + PC(M & C2) + PC(M & C3); }; auto sumy = [&](uint64_t M) { return PC(M & r1) + PC(M & r2) + PC(M & r3); };
  double og[2] = {0, 0}; { double t = -LFIX / 3.0 * sumc(So & nog) + wo * sumy(Sc & nog); og[0] = og[1] = t; }
  for (int g = 0; g < 2; g++) { uint64_t O_ = So & SG[g], Q = Sc & SG[g]; og[g ^ 1] -= LFIX / 3.0 * sumc(O_); og[g] += wo * 2 * PC(Q & r2); if (late) og[g ^ 1] -= LFIX / 3.0 * sumc(Q); else og[g ^ 1] += -LFIX / 3.0 * sumc(Q & ~r1) + wo * (PC(Q & r1) + 2 * PC(Q & r3)); }
  int so = og[1] > og[0] ? 1 : 0; uint64_t wrong = SG[so ^ 1] & (So | (late ? Sc : (Sc & ~r1))), Sa = So | Sc, set = Sa & ~wrong;
  int nopen = sumc(So), mm[4] = {0, PC(Sc & ~C2), PC(Sc & C2 & ~C3), PC(Sc & C3)};
  double D = (double)nopen * alive; int i0 = 0;
  for (int cc = 3; cc >= 1; cc--) { int mk = mm[cc]; D += cc * ((double)mk * alive - ((double)(i0 + 1 + i0 + mk) * mk) / 2); i0 += mk; }
  double v = s.T + hsum + 2 * D + og[so], tail = 2.0 * max(8, alive - i0);
  int usable = sumc(set), sL = sumc(set & DARK_), sR = usable - sL; int f; { int c[64]; for (uint64_t q = set; q; q &= q - 1) { int x = __builtin_ctzll(q); c[x] = (int)((C1 >> x & 1) + (C2 >> x & 1) + (C3 >> x & 1)); } f = bflow(set, c); } (void)sR;
  int sits = min(usable, 2 * f + 1); v -= tail * (usable - sits);
  uint64_t rest = set, start = kb | nbrs(kb), comp = start & set; bool first = comp != 0; int bestc = 0; double hop = 0; int ncomp = 0;
  while (rest) { if (!first) comp = rest & -rest; for (;;) { uint64_t n2 = (comp | nbrs(comp)) & set; if (n2 == comp) break; comp = n2; }
    int cs = sumc(comp & rest); ncomp++;
    if (first) { first = false; bestc = cs; } else { if (bestc == 0) bestc = cs; else hop += min(HOP, tail * min(cs, bestc)); bestc = max(bestc, cs); }
    rest &= ~comp; }
  v -= hop; if (!(AL >> 63)) v -= 3000; bool nofin = !(set & FINZ) && !(kb & (FINZ | nbrs(FINZ))); if (nofin) v -= FINP;
  int z = s.alt[s.pos]; if (!open_ && z < u - 2) v -= PSTUCK;  // the knight is 3 or more below the upper group: no jump leads back up
  int nU = PC(Um), nL = u == l ? 0 : PC(Lm);
  if (open_) { int h = s.alt[H8]; if (h >= 17) { int M, Ds; climb(s, M, Ds); e.dead = Ds < 99 ? 63 : 34 + max(0, min(28, M + 6)); v -= DISTC * min(Ds, 12); } else { e.dead = 64 + max(0, min(19, h + 3)); v -= PABOVE * PC(~cle(s.alt, z + 2)); } u = l = z; Um = ceq(s.alt, z); nU = PC(Um); nL = 0; } else e.dead = min(deadc, 33);
  e.v = (float)v; float* q = e.sc; q[0] = open_ ? -1.f : deadc / 32.f; q[1] = (u - l) / 2.f; q[2] = nU / 32.f; q[3] = nL / 32.f; q[4] = usable / 93.f; q[5] = (usable - sits) / 10.f; q[6] = (float)hop / 100.f;
  q[7] = sumy(Sc) / 60.f; q[8] = z == u ? 1.f : 0.f; q[9] = z == l ? 1.f : 0.f; q[10] = PC(Sa & SG[so ^ 1]) / 16.f; q[11] = (64 - nU - nL - deadc) / 16.f; q[12] = ncomp / 4.f; q[13] = nofin ? 1.f : 0.f;
  { if (open_) Um = Lm = 0; else if (reflev == u) { Lm = Um; Um = 0; } uint64_t Om = rev64(Sc & r1); uint64_t oL = rev64(Lm), oU = rev64(Um), I1 = Om & Lm & oL, II1 = Om & Um & oL, I2 = Om & Um & oU, II2 = Om & Lm & oU;
    q[14] = PC(I1) / 16.f; q[15] = PC(II1) / 16.f; q[16] = PC(I2) / 16.f; q[17] = PC(II2) / 16.f; q[18] = eadj(I1, II1) / 16.f; q[19] = etwo(II1, I1) / 16.f;
    q[20] = eadj(I2, II2) / 16.f; q[21] = etwo(II2, I2) / 16.f; q[22] = eadj(Sa & Um, Sa & Lm) / 32.f; q[23] = (eadj(Sa & Um, Sa & Um) + eadj(Sa & Lm, Sa & Lm)) / 64.f; }
  e.ref = open_ ? OPENL : reflev; e.bk = e.dead; e.uz = e.wc = e.ge = 0;
  if (USTR && !open_ && deadc <= 3) { uint64_t R = Sc & SG[so], X = Sc & SG[so ^ 1]; int uz = 2 * PC(R & r2) + PC(X & r1) + 2 * PC(X & r3) + sumy(Sc & nog); e.uz = (float)uz; e.wc = sumc(X & ~r1) / 3.f;
    { uint64_t OY = rev64(Sc & r1), a = OY & Um, b = OY & Lm; auto two = [](uint64_t m) { return ((m & ~FGH) << 2) | ((m & ~FAB) >> 2) | (m << 16) | (m >> 16); }; e.ge = (float)(PC(a & nbrs(b) & two(b)) + PC(b & nbrs(a) & two(a))); }  // merge squares with a neighbour and a two-step partner in the other group: the knight can circle through them
    e.bk = 84 + deadc * 16 + min(15, uz / 4); }
  return true;
}
// ---- network
static const int H = 256, H2 = 48, H3 = 32, NCODE = 132, NSQ = 64 * NCODE, NPAIR = 32 * 1024, NR = NSQ + NPAIR + 512;
struct Net { float E[NR][H], b1[H], W2[H2][H + NS], b2[H2], W3[H3][H2], b3[H3], w4[H3], b4; };
static float DWO = 0, DLF = 0, DGT = 0, DGE = 0;  /* per-beam ranking changes in the merge phase: per useful merge sit left, per stuck wrong dance square, per minute so far */
static float BETA = 1.f;  /* share of the network correction used in the merge phase (at most 3 dead points); the dance always uses all of it */
static inline float nbeta(int dead) { return dead <= 3 ? BETA : 1.f; }
static bool NETOPEN = true;  // false: the network only scores states with two big levels (no opening states)
static Net* NET = nullptr; typedef int16_t QRow[H]; static QRow* QE = nullptr; static const float QS = 256.f;  // first layer in 1/256 units
static time_t NETM = 0; static string netf; static float NETSCALE = 100;
static bool load_net() {
  if (netf.empty()) return false; struct stat st; if (stat(netf.c_str(), &st)) return false; if (NET && st.st_mtime == NETM) return false;
  FILE* f = fopen(netf.c_str(), "rb"); if (!f) return false; int hd[4]; bool ok = fread(hd, 4, 4, f) == 4 && hd[0] == NR && hd[1] == H && hd[2] == H2 * 1000 + H3 && hd[3] == NS;
  Net* n = (Net*)aligned_alloc(64, (sizeof(Net) + 63) / 64 * 64); if (ok) ok = fread(n, sizeof(Net), 1, f) == 1; fclose(f);
  if (!ok) { free(n); return false; } if (NET) free(NET); NET = n; NETM = st.st_mtime;
  if (!QE) QE = (QRow*)aligned_alloc(64, sizeof(QRow) * (size_t)NR);
  for (int i = 0; i < NR; i++) for (int k = 0; k < H; k++) { float x = n->E[i][k] * QS; QE[i][k] = (int16_t)lrintf(x < -32000 ? -32000 : x > 32000 ? 32000 : x); }
  return true;
}
static inline int rcls(int rel) { return rel <= -3 ? 0 : rel <= 2 ? rel + 3 : rel <= 6 ? 6 : 7; }
static inline void codes(const S& s, uint8_t* cd, int z) { for (int i = 0; i < 64; i++) { int r = s.alt[i] - z; r = r < -16 ? -16 : r > 16 ? 16 : r; cd[i] = (uint8_t)((r + 16) * 4 + (3 - s.vis[i])); } }
struct Acc { alignas(64) int16_t a[H]; uint8_t cd[64], c5[64]; int d, z; };
static inline void addr_(int16_t* a, const int16_t* r) { for (int k = 0; k < H; k++) a[k] = (int16_t)(a[k] + r[k]); }
static inline void subr_(int16_t* a, const int16_t* r) { for (int k = 0; k < H; k++) a[k] = (int16_t)(a[k] - r[k]); }
static inline int pidx(const uint8_t* c5, int x) { int i = x < 32 ? x : 63 - x; return NSQ + i * 1024 + c5[i] * 32 + c5[63 - i]; }
// accumulator of a board seen from altitude z (knight square not included)
static inline void acc_full(const AT* alt, const uint8_t* vis, int z, Acc& A) {
  memset(A.a, 0, sizeof A.a);
  for (int i = 0; i < 64; i++) { int r = alt[i] - z; r = r < -16 ? -16 : r > 16 ? 16 : r; A.cd[i] = (uint8_t)((r + 16) * 4 + (3 - vis[i])); A.c5[i] = (uint8_t)(rcls(r) * 4 + (3 - vis[i])); addr_(A.a, QE[i * NCODE + A.cd[i]]); }
  for (int i = 0; i < 32; i++) addr_(A.a, QE[NSQ + i * 1024 + A.c5[i] * 32 + A.c5[63 - i]]);
}
static inline float net_out(const int16_t* q, const Ev& e) {
  alignas(64) float a[H + NS + 2]; for (int k = 0; k < H; k++) { float x = q[k] * (1.f / QS) + NET->b1[k]; a[k] = x > 0 ? x : 0; } for (int k = 0; k < NS; k++) a[H + k] = e.sc[k];
  alignas(64) float h[H2]; for (int j = 0; j < H2; j++) { const float* w = NET->W2[j]; float u = NET->b2[j]; for (int k = 0; k < H + NS; k++) u += w[k] * a[k]; h[j] = u > 0 ? u : 0; }
  float out = NET->b4; for (int j = 0; j < H3; j++) { const float* w = NET->W3[j]; float u = NET->b3[j]; for (int k = 0; k < H2; k++) u += w[k] * h[k]; if (u > 0) out += NET->w4[j] * u; }
  return out * NETSCALE;
}
static inline int kidx(int pos, int rel) { rel += 2; return NSQ + NPAIR + pos * 8 + (rel < 0 ? 0 : rel > 7 ? 7 : rel); }  // the knight's square and its level against the reference level
static inline float netv(const S& s, const Ev& e) { if (!NET || (!NETOPEN && e.dead >= 34)) return 0; Acc A; acc_full(s.alt, s.vis, e.ref, A); addr_(A.a, QE[kidx(s.pos, s.alt[s.pos] - e.ref)]); return net_out(A.a, e); }
// value of child c of a parent (sit d, jump to q): siblings with the same sit and landing altitude share the accumulator
static inline float netv_child(const S& par, const S& c, int d, int q, const Ev& e, Acc* cache, int& nc) {
  if (!NET || (!NETOPEN && e.dead >= 34)) return 0; int z = e.ref; int j = 0; while (j < nc && !(cache[j].d == d && cache[j].z == z)) j++;
  if (j == nc) { if (nc >= 24) return netv(c, e); acc_full(c.alt, par.vis, z, cache[nc]); cache[nc].d = d; cache[nc].z = z; nc++; }
  const Acc& A = cache[j]; alignas(64) int16_t a[H]; int i = q < 32 ? q : 63 - q; const int16_t *r0 = QE[q * NCODE + A.cd[q]], *r1 = QE[q * NCODE + A.cd[q] - 1], *p0 = QE[pidx(A.c5, q)], *k0 = QE[kidx(q, c.alt[q] - z)];
  int ci = A.c5[i], co = A.c5[63 - i]; if (q < 32) ci--; else co--; const int16_t* p1 = QE[NSQ + i * 1024 + ci * 32 + co];
  for (int k = 0; k < H; k++) a[k] = (int16_t)(A.a[k] - r0[k] + r1[k] - p0[k] + p1[k] + k0[k]);
  return net_out(a, e);
}
struct Cand { float f, v; int par; uint64_t h; int16_t d; uint8_t q, b; };
struct Rec { int par; int16_t d; uint8_t q, kept; float v, bc, fin; };  // bc: best child value seen; fin: best legal finish
struct Smp { uint8_t cd[64]; uint8_t pos, depth, dead, flag; float sc[NS], sc2[NS]; float va, va2, y; };  // sc2, va2: the same for the transposed board
static inline uint64_t mix(uint64_t x) { x ^= x >> 31; x *= 0x7fb5d329728ea185ULL; x ^= x >> 27; x *= 0x81dadef4bc2dd44dULL; x ^= x >> 33; return x; }
static inline uint64_t keyX(const XS& c) { uint64_t h = hashS(c.s); for (int i = 0; i < NP; i++) h = mix(h ^ (c.pd[i] + 0x9e3779b97f4a7c15ULL * (i + 1))); return h; }
static void gen(const S& s, vector<pair<int, int>>& mv) {
  pinned_moves(s, 3, false, mv); size_t k = 0; for (size_t i = 0; i < mv.size(); i++) if (mv[i].first <= DMAX) mv[k++] = mv[i]; mv.resize(k);
  size_t n0 = mv.size(); for (size_t i = 0; i < n0; i++) { int q = mv[i].second; if (mv[i].first == 0 && s.alt[q] == s.alt[s.pos]) for (int d = 1; d <= FREEK; d++) mv.push_back({d, q}); }
}
static const bool CHK = getenv("CHK") != nullptr; static bool WHATIF = getenv("WHATIF") != nullptr;
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Result { long long T = 0; vector<vector<Mv>> tours; vector<long long> Ts; };
// --boards FILE: every state of a beam that is the first gathered board of its line (all live squares on two levels at most 2 apart, or one
// waiting between them) is appended as a 128-byte record: number of moves, then (depth, square) pairs. Input of build/mitm2.
// --split P: with this chance a beam aims at a random split: the groups that the right-half squares (SPQ) form at the start are dealt to two sides,
// and every square that later shares a level with the other side costs SPEN in the ranking
static string SIDES; /* --sides "8 9 11 13": aim at this split (heights of one side; h8 belongs to the other) */ static uint64_t SPA = 0, SPB = 0; static float SPEN = 0; static double PSPLIT = 0, SPLO = 40, SPHI = 200; static uint64_t SPQ = 0;
static inline int mixed(const S& s) { int m = 0; for (uint64_t r = SPA | SPB; r;) { uint64_t l = ceq(s.alt, s.alt[__builtin_ctzll(r)]) & (SPA | SPB); m += min(__builtin_popcountll(l & SPA), __builtin_popcountll(l & SPB)); r &= ~l; } return m; }
static FILE* BOARDS = nullptr; static int BDEAD = 4; static bool LEAFG = false;  /* --leafg: gathered boards end their line (their value is the network's) */
static bool gathered(const S& s) {
  int cn[2] = {0, 0}, lv[2] = {0, 0}; static thread_local std::unordered_map<int, int> c; c.clear(); for (int i = 0; i < 64; i++) c[s.alt[i]]++;
  for (auto& k : c) { if (k.second > cn[0]) { cn[1] = cn[0]; lv[1] = lv[0]; cn[0] = k.second; lv[0] = k.first; } else if (k.second > cn[1]) { cn[1] = k.second; lv[1] = k.first; } }
  int U = max(lv[0], lv[1]), L = min(lv[0], lv[1]); if (U - L > 2 || cn[0] + cn[1] < 58) return false; int mid = 0, dead = 0; for (int i = 0; i < 64; i++) { int a = s.alt[i]; if (a == U || a == L) continue; if (a > U) { if (++dead > BDEAD) return false; } else if (a == L + 1 && ++mid == 1) continue; else return false; } return s.alt[H8] <= U; }
// one beam from the start states (all at depth k0); returns its best gt-valid finishes
static Result beam(const vector<XS>& start, const vector<vector<Mv>>& prefix, int k0, uint64_t seed, vector<Smp>* smp, int nsmp, bool verbose, long long keepT, const vector<XS>* ref = nullptr) {
  vector<XS> cur = start; vector<vector<Rec>> L; { vector<Rec> r0; for (auto& x : start) { Ev e; evalA(x.s, e); float v = e.v + netv(x.s, e); r0.push_back({-1, 0, 0, 0, v, -1e30f, -1e30f}); } L.push_back(r0); }
  struct Fin { int T, layer, idx; int16_t d; }; vector<Fin> fins; int bestT = 0; struct SI { int layer, idx; }; vector<SI> si; double t0 = now(); std::mt19937_64 rg0(seed);
  vector<uint8_t> leaf;
  for (int depth = k0; depth < MAXDEPTH && !cur.empty(); depth++) {
    int n = (int)cur.size(), nt = min(THREADS, max(1, n / 64 + 1)); auto& PR = L.back();
    vector<vector<vector<Cand>>> loc(nt, vector<vector<Cand>>(NB)); vector<vector<Fin>> lf(nt); std::atomic<int> nxt{0};
    size_t capB = WTOT ? max<size_t>(W, WTOT / 4) : W;
    const int dcap = DEADCAP + (int)(max(0, depth + 1 - 75) / 2.4);  // a good tour strands about one point per 3 moves from move ~95 on
    auto work = [&](int th) { vector<pair<int, int>> mv; vector<Acc> ACC(24); auto& LC = loc[th]; vector<float> thr(NB, -1e30f); std::mt19937_64 rg(seed * 1000003 + depth * 131 + th);
      for (;;) { int a = nxt.fetch_add(64); if (a >= n) break; int b = min(n, a + 64);
        for (int i = a; i < b; i++) { if (!leaf.empty() && leaf[i]) { PR[i].bc = PR[i].v; continue; } const XS& xs = cur[i]; const S& s = xs.s; int t = rule::TYPR[s.pos][H8]; bool pok = true; for (int z = 0; z < NP; z++) if (xs.pd[z] >> H8 & 1) pok = false;
          if (t >= 0 && pok) { int diff = s.alt[H8] - s.alt[s.pos], nn = group_n(s, s.pos); auto addf = [&](int d) { int T = s.T + d * nn; PR[i].fin = max(PR[i].fin, (float)T); if (T > bestT - 60) lf[th].push_back({T, depth, i, (int16_t)d}); };
            if (diff == 0) { if (t == 0) addf(0); } else for (int dz : {-2, -1, 0, 1, 2}) { if (!legal_dz(t, dz)) continue; int d = dz - diff; if (d >= 0) addf(d); } }
          gen(s, mv); float bc = -1e30f; int nc = 0;
          for (auto& [d, q] : mv) { XS c = xs; if (!xapply(c, d, q)) continue; Ev e; if (!evalA(c.s, e)) continue; float nv_ = netv_child(s, c.s, d, q, e, ACC.data(), nc), v = e.v + nv_, vr = e.v + nv_ * nbeta(e.dead) + (e.dead <= 3 ? DWO * e.uz - DLF * e.wc + DGT * c.s.T + DGE * e.ge : 0.f); bc = max(bc, v);  /* v: full network value (targets), vr: blended value (ranking) */
            if (CHK) { Ev r; evalA_ref(c.s, r); bool bad = fabs(r.v - e.v) > 0.01 || r.dead != e.dead || r.ref != e.ref; for (int k = 0; k < NS; k++) if (fabs(r.sc[k] - e.sc[k]) > 1e-4) bad = true; static std::atomic<long> nchk{0}; nchk++; if (bad) { printf("EVAL MISMATCH after %ld: v %f %f dead %d %d ref %d %d\n", nchk.load(), r.v, e.v, r.dead, e.dead, r.ref, e.ref); for (int k = 0; k < NS; k++) if (fabs(r.sc[k] - e.sc[k]) > 1e-4) printf(" sc%d %f %f\n", k, r.sc[k], e.sc[k]); exit(1); } }
            if (CHK && NET) { float v2 = e.v + netv(c.s, e); if (fabs(v - v2) > 0.05) { printf("ACC MISMATCH %f %f\n", v, v2); exit(1); } }
            float f = vr - (SPEN > 0 ? SPEN * mixed(c.s) : 0.f) + (NOISE > 0 ? (float)(NOISE * std::normal_distribution<double>(0, 1)(rg)) : 0.f); int bk = min(e.bk, NB - 1); if (e.dead < 34 && e.dead > dcap) continue; if (f <= thr[bk]) continue;
            auto& vv = LC[bk]; vv.push_back({f, v, i, keyX(c), (int16_t)d, (uint8_t)q, (uint8_t)bk});
            if (vv.size() >= 6 * capB) { std::nth_element(vv.begin(), vv.begin() + 3 * capB, vv.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; }); thr[bk] = max(thr[bk], vv[3 * capB].f); vv.resize(3 * capB); } }
          PR[i].bc = bc; } } };
    vector<std::thread> tv; if (nt == 1) work(0); else { for (int t = 0; t < nt; t++) tv.emplace_back(work, t); for (auto& t : tv) t.join(); }
    for (auto& v : lf) for (auto& f : v) { if (f.T > bestT) bestT = f.T; if (f.T > bestT - 60) fins.push_back(f); }
    if (fins.size() > 100000) { std::nth_element(fins.begin(), fins.begin() + 10000, fins.end(), [](const Fin& a, const Fin& b) { return a.T > b.T; }); fins.resize(10000); }
    int nbk = 0; for (int b = 0; b < NB; b++) { bool any = false; for (auto& l : loc) if (!l[b].empty()) any = true; nbk += any; } size_t wb = W; if (WTOT && nbk) { size_t wt = depth > 105 ? (size_t)(WTOT * DANCEW) : WTOT; wb = min(capB, max(depth > 105 ? min<size_t>(W, wt / nbk + 1) : W, wt / nbk)); }
    vector<vector<Cand>> sel(NB); std::atomic<int> bn{0};
    auto mergeB = [&]() { for (;;) { int b = bn.fetch_add(1); if (b >= NB) break; vector<Cand> v; size_t tot = 0; for (auto& l : loc) tot += l[b].size(); if (!tot) continue; v.reserve(tot);
        for (auto& l : loc) { v.insert(v.end(), l[b].begin(), l[b].end()); vector<Cand>().swap(l[b]); }
        size_t wb0 = wb; (void)wb0; size_t wb = (b >= 34 && b <= 62) ? max<size_t>(20, wb0 / 4) : wb0; /* climbs that cannot reach h8 yet: narrow */
        size_t keep = min(v.size(), 4 * wb); if (v.size() > keep) { std::nth_element(v.begin(), v.begin() + keep, v.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; }); v.resize(keep); }
        std::sort(v.begin(), v.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; }); std::unordered_set<uint64_t> seen; seen.reserve(2 * wb); for (auto& c : v) { if (sel[b].size() >= wb) break; if (seen.insert(c.h).second) sel[b].push_back(c); } } };
    if (nt == 1) mergeB(); else { tv.clear(); for (int t = 0; t < min(THREADS, NB); t++) tv.emplace_back(mergeB); for (auto& t : tv) t.join(); }
    vector<Cand> all; for (auto& v : sel) all.insert(all.end(), v.begin(), v.end());
    vector<XS> nx(all.size()); vector<Rec> rec(all.size()); std::atomic<size_t> ai{0};
    auto build = [&]() { for (;;) { size_t a = ai.fetch_add(256); if (a >= all.size()) break; for (size_t i = a; i < min(all.size(), a + 256); i++) { nx[i] = cur[all[i].par]; xapply(nx[i], all[i].d, all[i].q); rec[i] = {all[i].par, all[i].d, all[i].q, 0, all[i].v, -1e30f, -1e30f}; } } };
    if (nt == 1) build(); else { tv.clear(); for (int t = 0; t < nt; t++) tv.emplace_back(build); for (auto& t : tv) t.join(); }
    if (smp && !all.empty()) { int m = min<int>(3 * nsmp, (int)all.size()); float tv_ = -1e30f; for (auto& r : rec) tv_ = max(tv_, r.v);
      for (int k = 0; k < m; k++) { int i = (int)(rg0() % all.size()); if (rec[i].v < tv_ - 400 && rg0() % 4) continue; if (LEAFG && gathered(nx[i].s)) continue; /* mostly states near the top of the layer */ const S& s = nx[i].s; Ev e; evalA(s, e); Smp x; codes(s, x.cd, e.ref); x.pos = s.pos; x.depth = (uint8_t)(depth + 1); x.dead = (uint8_t)e.dead; x.flag = 0; memcpy(x.sc, e.sc, sizeof x.sc); x.va = e.v; x.y = 0;
        { S t = s; for (int q = 0; q < 64; q++) { int r = (q % 8) * 8 + q / 8; t.alt[r] = s.alt[q]; t.vis[r] = s.vis[q]; } t.pos = (uint8_t)((s.pos % 8) * 8 + s.pos / 8); Ev e2; evalA(t, e2); memcpy(x.sc2, e2.sc, sizeof x.sc2); x.va2 = e2.v; } smp->push_back(x); si.push_back({depth + 1 - k0, i}); } }
    if (verbose && (depth % 10 == 0)) { float bf = -1e30f; for (auto& r : rec) bf = max(bf, r.v); string rs; if (ref && depth + 1 < (int)ref->size()) { Ev e; evalA((*ref)[depth + 1].s, e); float v = e.v + netv((*ref)[depth + 1].s, e); uint64_t h = keyX((*ref)[depth + 1]); int b = min(e.bk, NB - 1), rk = -1; for (size_t i = 0; i < sel[b].size(); i++) if (sel[b][i].h == h) { rk = (int)i; break; } char z[96]; snprintf(z, sizeof z, " | ref V %.0f dead %d rank %d of %zu", v, e.dead, rk, sel[b].size()); rs = z; }
      printf("  [%.0fs] depth %d: %zu states, top V %.0f, best finish %d%s\n", now() - t0, depth + 1, all.size(), bf, bestT, rs.c_str()); fflush(stdout); }
    if (BOARDS) { static thread_local vector<uint8_t> was; if (depth == k0) { was.assign(cur.size(), 0); for (size_t i = 0; i < cur.size(); i++) was[i] = gathered(cur[i].s); } vector<uint8_t> is(nx.size()); L.push_back(rec);
      for (size_t i = 0; i < nx.size(); i++) { is[i] = (!LEAFG && was[rec[i].par]) || gathered(nx[i].s); if (!is[i] || was[rec[i].par]) continue; uint8_t b[128]; memset(b, 0, sizeof b); vector<Mv> tail; int j = (int)L.size() - 1, idx = (int)i; while (j > 0) { auto& r = L[j][idx]; tail.push_back({r.d, r.q}); idx = r.par; j--; } int n = (int)(prefix[idx].size() + tail.size()); if (n > 63) continue; b[0] = (uint8_t)n; int k = 1; for (auto& m : prefix[idx]) { b[k++] = (uint8_t)m.d; b[k++] = (uint8_t)m.q; } for (int q = (int)tail.size() - 1; q >= 0; q--) { b[k++] = (uint8_t)tail[q].d; b[k++] = (uint8_t)tail[q].q; } fwrite(b, 1, sizeof b, BOARDS); }
      L.pop_back(); was.swap(is); if (LEAFG) leaf = was; }
    L.push_back(std::move(rec)); cur.swap(nx);
  }
  if (getenv("ENDSTATES")) {  // last layer: best analytic and network values, with prefixes (for judging a phase on its own)
    vector<pair<float, int>> o; vector<Ev> E(cur.size()); for (size_t i = 0; i < cur.size(); i++) { evalA(cur[i].s, E[i]); if (E[i].dead < 34) o.push_back({E[i].v, (int)i}); } std::sort(o.rbegin(), o.rend()); FILE* f = fopen(getenv("ENDSTATES"), "w"); int ne = getenv("NEND") ? atoi(getenv("NEND")) : 2000;
    for (size_t k = 0; k < o.size() && (int)k < ne; k++) { vector<Mv> tail; int j = (int)L.size() - 1, idx = o[k].second; while (j > 0) { auto& r = L[j][idx]; tail.push_back({r.d, r.q}); idx = r.par; j--; } vector<Mv> X = prefix[idx]; for (int q = (int)tail.size() - 1; q >= 0; q--) X.push_back(tail[q]); fprintf(f, "%.0f %zu %.0f\n%s\n", o[k].first, X.size(), o[k].first + netv(cur[o[k].second].s, E[o[k].second]), rule::fmt(X).c_str()); }
    fclose(f); }
  // back up values through the beam's tree
  if (smp) { vector<vector<float>> M(L.size()); vector<vector<uint8_t>> ver(L.size()); for (size_t j = 0; j < L.size(); j++) { M[j].assign(L[j].size(), -1e30f); ver[j].assign(L[j].size(), 0); }
    for (int j = (int)L.size() - 1; j >= 0; j--) for (size_t i = 0; i < L[j].size(); i++) { auto& r = L[j][i]; float m = M[j][i]; bool vf = ver[j][i]; if (m < -1e29f) m = r.bc; if (r.fin > m) { m = r.fin; vf = true; } if (m < -1e29f) m = -1e30f; M[j][i] = m; ver[j][i] = vf;
        if (j > 0 && r.par >= 0) { float g = m < -1e29f ? -1e30f : (float)(LAMBDA * m + (1 - LAMBDA) * r.v); if (g > M[j - 1][r.par]) { M[j - 1][r.par] = g; ver[j - 1][r.par] = vf; } } }
    size_t w = 0;
    for (size_t k = 0; k < si.size(); k++) { float m = M[si[k].layer][si[k].idx]; Smp x = (*smp)[k]; x.y = m < -1e29f ? x.va - 3000 : m; x.flag = ver[si[k].layer][si[k].idx];
      double err = fabs(x.y - L[si[k].layer][si[k].idx].v); if ((double)(rg0() % 10000) / 10000.0 > min(1.0, 0.15 + err / 80)) continue; (*smp)[w++] = x; }  // mostly states whose value was wrong
    smp->resize(w); }
  // best gt-valid finishes
  std::sort(fins.begin(), fins.end(), [](const Fin& a, const Fin& b) { return a.T > b.T; }); Result R; if (WHATIF) { R.T = fins.empty() ? 0 : fins[0].T; return R; } int tried = 0; std::unordered_set<string> seen;
  for (auto& f : fins) { if (tried >= 300 || (int)R.tours.size() >= 8) break; if (!R.tours.empty() && f.T < keepT) break; tried++;
    vector<Mv> tail; tail.push_back({f.d, H8}); int j = f.layer - k0, idx = f.idx; while (j > 0) { auto& r = L[j][idx]; tail.push_back({r.d, r.q}); idx = r.par; j--; }
    vector<Mv> X = prefix[idx]; for (int k = (int)tail.size() - 1; k >= 0; k--) X.push_back(tail[k]);
    long long T = rule::replay(X); if (T != f.T) { printf("MISMATCH %lld vs %d\n", T, f.T); continue; } if (!rule::gt_ok(X)) continue; if (!seen.insert(rule::fmt(X)).second) continue;
    R.T = max(R.T, T); R.tours.push_back(X); R.Ts.push_back(T); }
  return R;
}
// family of a tour: the visits spent when h8 is first lowered (= the climb, whatever its move order)
static uint64_t famkey(const vector<Mv>& X) { S s = start_state(); for (auto& m : X) { if (m.q == H8) break; S t = s; apply_move(t, m.d, m.q); if (t.alt[H8] < 17) break; s = t; } uint64_t h = 1469598103934665603ULL ^ s.pos; const uint64_t* v = (const uint64_t*)s.vis; for (int i = 0; i < 8; i++) h = mix(h ^ v[i]); return h; }
int main(int argc, char** argv) {
  init_board(); init_masks(); rule::rinit(); vector<string> pools; string run = "."; int k0a = 50, k0b = 95, beams = 0, nsmp = 1200, topn = 200; double TL = 0; uint64_t seed = getpid(); bool verbose = false; string outn; double multi = 0.3; string vmod; int perfam = 0; double beta0 = -1, betaw = 0, jit = 0; double ownpow = 3; double pm = 0, pmv = 6, pmg = 2, pmk = 0.3, pma = 4; long long minT = 9000; double nzlo = 0; int wid = -1, ring = 6; string each, labb, labv, labo; bool lab2 = false; int nproc = 1, firstn = 1 << 30;  /* --each: finish every prefix of a file with its own beam */ string opool, climbgen, cpool, prices; double dmargin = 30; int dvar = 4; bool opsave = false; int cdepth = 36, ckeep = 1500; double pc = 0, cskew = 2; int cl0 = 22, cl1 = 33; double po = 0.25, p0 = 0; int ok0a = 15, ok0b = 52, ons = 128;
  for (int a = 1; a < argc; a++) { string s = argv[a]; auto nx = [&]() { return string(argv[++a]); };
    if (s == "--pool") { while (a + 1 < argc && argv[a + 1][0] != '-') pools.push_back(argv[++a]); } else if (s == "--run") run = nx(); else if (s == "--net") netf = nx(); else if (s == "--W") W = stoul(nx()); else if (s == "--Wtot") WTOT = stoul(nx());
    else if (s == "--threads") THREADS = stoi(nx()); else if (s == "--k0") { k0a = stoi(nx()); k0b = stoi(nx()); } else if (s == "--beams") beams = stoi(nx()); else if (s == "--time") TL = stod(nx()); else if (s == "--noise") NOISE = stod(nx()); else if (s == "--noise-lo") nzlo = stod(nx());
    else if (s == "--nsmp") nsmp = stoi(nx()); else if (s == "--seed") seed = stoull(nx()); else if (s == "--lambda") LAMBDA = stod(nx()); else if (s == "--topn") topn = stoi(nx()); else if (s == "--multi") multi = stod(nx()); else if (s == "--minT") minT = stoll(nx()); else if (s == "--free") FREEK = stoi(nx()); else if (s == "--dmax") DMAX = stoi(nx()); else if (s == "--id") wid = stoi(nx()); else if (s == "--ring") ring = stoi(nx()); else if (s == "--each") each = nx(); else if (s == "--boards") BOARDS = fopen(nx().c_str(), "ab"); else if (s == "--bdead") BDEAD = stoi(nx()); else if (s == "--leafg") LEAFG = true; else if (s == "--split") PSPLIT = stod(nx()); else if (s == "--sides") SIDES = nx(); else if (s == "--spen") { SPLO = stod(nx()); SPHI = stod(nx()); } else if (s == "--label" || s == "--label2") { lab2 = s == "--label2"; labb = nx(); labv = nx(); labo = nx(); } else if (s == "--nproc") nproc = stoi(nx()); else if (s == "--first") firstn = stoi(nx()); else if (s == "--opool") opool = nx(); else if (s == "--opsave") opsave = true; else if (s == "--net-open") NETOPEN = stoi(nx()) != 0; else if (s == "--distc") DISTC = stod(nx()); else if (s == "--pabove") PABOVE = stod(nx()); else if (s == "--pstuck") PSTUCK = stod(nx()); else if (s == "--deadcap") DEADCAP = stoi(nx()); else if (s == "--dancew") DANCEW = stod(nx()); else if (s == "--hz") HZ = stoi(nx()); else if (s == "--ustr") USTR = stoi(nx()); else if (s == "--hzall") { HZ = stoi(nx()); HZP = 2; HZK = 200; } else if (s == "--hzp") HZP = stod(nx()); else if (s == "--openl") OPENL = stoi(nx()); else if (s == "--wo") WO = stod(nx()); else if (s == "--lfix") LFIX = stod(nx()); else if (s == "--beta") BETA = (float)stod(nx()); else if (s == "--vmod") vmod = nx(); else if (s == "--pm") pm = stod(nx()); else if (s == "--perfam") perfam = stoi(nx()); else if (s == "--ownpow") ownpow = stod(nx()); else if (s == "--po") po = stod(nx()); else if (s == "--climb-gen") climbgen = nx(); else if (s == "--prices") prices = nx(); else if (s == "--dmargin") dmargin = stod(nx()); else if (s == "--dvar") dvar = stoi(nx()); else if (s == "--sfix") SFIX = true; else if (s == "--cdepth") cdepth = stoi(nx()); else if (s == "--ckeep") ckeep = stoi(nx()); else if (s == "--cpool") cpool = nx(); else if (s == "--pc") pc = stod(nx()); else if (s == "--cl") { cl0 = stoi(nx()); cl1 = stoi(nx()); } else if (s == "--cskew") cskew = stod(nx()); else if (s == "--p0") p0 = stod(nx()); else if (s == "--ok0") { ok0a = stoi(nx()); ok0b = stoi(nx()); } else if (s == "--ons") ons = stoi(nx()); else if (s == "-v") verbose = true; else { printf("unknown option %s\n", s.c_str()); return 1; } }
  if (getenv("VDUMP")) { FILE* f = fopen(getenv("VDUMP"), "wb"); for (auto& X : rule::load(pools[0])) { XS x; x.s = start_state(); for (int i = 0; i < NP; i++) x.pd[i] = 0; int i = 0; for (auto& m : X) { if (m.q == H8) break; xapply(x, m.d, m.q); i++; const S& s = x.s; Ev e; evalA(s, e); Smp z; memset(&z, 0, sizeof z); codes(s, z.cd, e.ref); z.pos = s.pos; z.depth = (uint8_t)i; z.dead = (uint8_t)e.dead; memcpy(z.sc, e.sc, sizeof z.sc); z.va = e.v; z.y = (float)rule::replay(X);
      S t = s; for (int q = 0; q < 64; q++) { int r = (q % 8) * 8 + q / 8; t.alt[r] = s.alt[q]; t.vis[r] = s.vis[q]; } t.pos = (uint8_t)((s.pos % 8) * 8 + s.pos / 8); Ev e2; evalA(t, e2); memcpy(z.sc2, e2.sc, sizeof z.sc2); z.va2 = e2.v; fwrite(&z, sizeof z, 1, f); } } fclose(f); return 0; }
  if (getenv("SHADOW")) { load_net(); auto X = rule::load(pools[0])[0]; XS x; x.s = start_state(); for (int i = 0; i < NP; i++) x.pd[i] = 0; for (int i = 0; i < k0a; i++) xapply(x, X[i].d, X[i].q);
    Ev e; evalA(x.s, e); float v0 = e.v + netv(x.s, e); printf("move %d: V %.0f (A %.0f)\n+1 visit left (used visits > 0)            -1 visit left (visits left > 0)\n", k0a, v0, e.v);
    for (int y = 7; y >= 0; y--) { string l, r; for (int c = 0; c < 8; c++) { int q = c + 8 * y; char b[16]; S s = x.s; if (s.vis[q] > 0 && q != 63) { s.vis[q]--; evalA(s, e); snprintf(b, 16, "%5.0f", e.v + netv(s, e) - v0); l += b; } else l += "    ."; s = x.s; if (s.vis[q] < 3 && q != 63) { s.vis[q]++; evalA(s, e); snprintf(b, 16, "%5.0f", e.v + netv(s, e) - v0); r += b; } else r += "    ."; } printf("%s   |%s\n", l.c_str(), r.c_str()); } return 0; }
  if (getenv("VTRACE")) { load_net(); for (auto& X : rule::load(pools[0])) { XS x; x.s = start_state(); for (int i = 0; i < NP; i++) x.pd[i] = 0; int i = 0; for (auto& m : X) { if (m.q == H8) break; int T0 = x.s.T, p = x.s.pos; xapply(x, m.d, m.q); i++; Ev e; evalA(x.s, e); float nv = netv(x.s, e);
      if (i >= k0a && i <= k0b) printf("%3d %s->%s d %d w %3d T %d A %.0f net %+.0f V %.0f b %d\n", i, nm(p).c_str(), nm(m.q).c_str(), m.d, x.s.T - T0, x.s.T, e.v, nv, e.v + nv, e.dead); } break; } return 0; }
  static double PRICE[64], PRICE2[64]; static bool priced = false;
  if (!prices.empty()) { priced = true; for (int i = 0; i < 64; i++) PRICE[i] = SMASK[i] ? 95 : 45; std::stringstream ss(prices); string w; while (ss >> w) { int q = (w[0] - 'a') + 8 * (w[1] - '1'); PRICE[q] = atof(w.c_str() + 3); size_t k = w.find('+'); if (k != string::npos) PRICE2[q] = atof(w.c_str() + k + 1); } }  // "c1=90+160": 160 more for every visit after the first  // "c1=90 b1=15 ..."
  auto pval = [&](const S& s, double base) { if (!priced) return base; double v = s.T; for (int i = 0; i < 64; i++) v += s.alt[i] - PRICE[i] * s.vis[i] - PRICE2[i] * max(0, s.vis[i] - 1); if (s.alt[H8] >= 17) { int M, Ds; climb(s, M, Ds); v -= DISTC * min(Ds, 12); } return v; };
  if (!climbgen.empty()) {  // enumerate climbs: beam on the analytic opening value only; every move that first lowers h8 ends a climb
    FILE* fo = fopen(climbgen.c_str(), "w"); XS a; a.s = start_state(); for (int i = 0; i < NP; i++) a.pd[i] = 0; vector<XS> cur{a}; vector<vector<Rec>> L; std::mt19937_64 rg(seed);
    for (int depth = 0; depth < cdepth && !cur.empty(); depth++) { struct Ch { float f; int par; uint64_t h; int16_t d; uint8_t q, b; }; int nt = THREADS, n = (int)cur.size(); vector<vector<Ch>> lc(nt), le(nt); std::atomic<int> nx{0};
      auto work = [&](int th) { vector<pair<int, int>> mv; std::mt19937_64 r2(seed * 7919 + depth * 101 + th); for (;;) { int b0 = nx.fetch_add(64); if (b0 >= n) break; for (int i = b0; i < min(n, b0 + 64); i++) { gen(cur[i].s, mv);
          for (auto& [d, q] : mv) { XS c = cur[i]; if (!xapply(c, d, q)) continue; Ev e; if (!evalA(c.s, e)) continue; float ev_ = (float)pval(c.s, e.v); float f = ev_ + (float)(NOISE * std::normal_distribution<double>(0, 1)(r2)); if (c.s.alt[H8] < 17) { le[th].push_back({ev_, i, keyX(c), (int16_t)d, (uint8_t)q, 0}); continue; } if (e.dead < 34 || e.dead > 63) continue; lc[th].push_back({f, i, keyX(c), (int16_t)d, (uint8_t)q, (uint8_t)e.dead}); } } } };
      vector<std::thread> tv; for (int t = 0; t < nt; t++) tv.emplace_back(work, t); for (auto& t : tv) t.join();
      vector<Ch> E, C; for (auto& v : le) E.insert(E.end(), v.begin(), v.end()); for (auto& v : lc) C.insert(C.end(), v.begin(), v.end()); auto cmp = [](const Ch& x, const Ch& y) { return x.f > y.f; }; std::sort(E.begin(), E.end(), cmp); std::sort(C.begin(), C.end(), cmp);
      std::unordered_set<uint64_t> seen; int kept = 0; float topE = E.empty() ? 0 : E[0].f;
      for (auto& c : E) { if (kept >= ckeep) break; if (!seen.insert(c.h).second) continue; vector<Mv> X; X.push_back({c.d, c.q}); int idx = c.par; for (int j = (int)L.size() - 1; j >= 0; j--) { X.push_back({L[j][idx].d, L[j][idx].q}); idx = L[j][idx].par; } std::reverse(X.begin(), X.end()); fprintf(fo, "%.0f %zu\n%s\n", c.f, X.size(), rule::fmt(X).c_str()); kept++; }
      // dominance: the same altitudes and knight square reached earlier (or in this layer) at a clearly better value make a state useless
      static std::unordered_map<uint64_t, pair<float, int>> dom; if (dom.empty()) dom.reserve(1 << 24);
      seen.clear(); vector<int> cnt(NB, 0); vector<Ch> S; for (auto& c : C) { int lim = c.b == 63 ? (int)W : (int)W / 2; if (cnt[c.b] >= lim) continue; if (!seen.insert(c.h).second) continue;
        XS z = cur[c.par]; xapply(z, c.d, c.q); uint64_t ak = 0x9E3779B97F4A7C15ULL ^ z.s.pos; { const uint64_t* w = (const uint64_t*)z.s.alt; for (int i = 0; i < 16; i++) ak = mix(ak ^ w[i]); }
        auto it = dom.find(ak); if (it != dom.end()) { if (c.f < it->second.first - dmargin || it->second.second >= dvar) continue; it->second.first = max(it->second.first, c.f); it->second.second++; } else dom[ak] = {c.f, 1};
        cnt[c.b]++; S.push_back(c); }
      if (!pools.empty()) { static vector<Mv> rt = rule::load(pools[0])[0]; static XS rx = a; if (depth < (int)rt.size()) { xapply(rx, rt[depth].d, rt[depth].q); Ev e; evalA(rx.s, e); float rv = (float)pval(rx.s, e.v); uint64_t h = keyX(rx); int rk = -1, nb = 0; float worst = 1e30f; for (auto& c : S) if (c.b == e.dead) { if (c.h == h) rk = nb; nb++; worst = min(worst, c.f); } printf("   ref: value %.0f bucket %d rank %d of %d (worst kept %.0f)\n", rv, e.dead, rk, nb, worst); } }
      vector<XS> nxs(S.size()); vector<Rec> rec(S.size()); for (size_t i = 0; i < S.size(); i++) { nxs[i] = cur[S[i].par]; xapply(nxs[i], S[i].d, S[i].q); rec[i] = {S[i].par, S[i].d, S[i].q, 0, S[i].f, 0, 0}; } L.push_back(rec); cur.swap(nxs);
      printf("depth %d: %zu climbing states, %zu climbs end here (best A %.0f, kept %d)\n", depth + 1, S.size(), E.size(), topE, kept); fflush(stdout); }
    fclose(fo); return 0; }
  std::mt19937_64 rg(seed); double t0 = now(); mkdir((run + "/samples").c_str(), 0755); if (wid < 0) wid = getpid(); string mypool = run + "/pool_" + to_string(wid) + ".txt"; long long best = 0; double nzhi = NOISE;
  struct Tr { long long T; vector<Mv> X; }; vector<Tr> tours; std::unordered_map<uint64_t, long long> famb; std::unordered_set<string> have; int it = 0; double lastload = -1e9;
  auto loadp = [&]() { vector<string> fs = pools; { string c = "ls " + run + "/pool_*.txt 2>/dev/null"; FILE* p = popen(c.c_str(), "r"); char b[512]; while (p && fgets(b, sizeof b, p)) { string f = b; while (!f.empty() && (f.back() == '\n')) f.pop_back(); fs.push_back(f); } if (p) pclose(p); }
    for (auto& f : fs) { std::ifstream in(f); string l; while (getline(in, l)) { if (l.empty() || l[0] == '#' || l.find('(') == string::npos) continue; if (!have.insert(l).second) continue; auto X = rule::parse(l); if (X.empty()) continue; long long T = rule::replay(X); if (T < minT && minT < 90000) continue; tours.push_back({T, X}); } }
    std::sort(tours.begin(), tours.end(), [](const Tr& a, const Tr& b) { return a.T > b.T; });
    if (perfam > 0) { std::unordered_map<uint64_t, int> c; vector<Tr> k; famb.clear(); for (auto& t : tours) { uint64_t f = famkey(t.X); if (!famb.count(f)) famb[f] = t.T; if (c[f]++ < perfam) k.push_back(t); } tours.swap(k); }
    if ((int)tours.size() > topn) tours.resize(topn); if (!tours.empty()) best = max(best, tours[0].T); lastload = now(); if (perfam > 0) { printf("pool: %zu families, best", famb.size()); vector<long long> b; for (auto& [f, t] : famb) b.push_back(t); std::sort(b.rbegin(), b.rend()); for (size_t i = 0; i < b.size() && i < 12; i++) printf(" %lld", b[i]); printf("\n"); } };
  vector<vector<Mv>> OP; if (!opool.empty()) { OP = rule::load(opool); printf("%zu openings\n", OP.size()); fflush(stdout); }
  // climb pool: prefixes "A length" / moves, grouped by length, best A first
  vector<vector<vector<Mv>>> CP(128); vector<int> cplen; auto loadc = [&]() { if (cpool.empty()) return; for (auto& v : CP) v.clear(); cplen.clear(); std::ifstream in(cpool); string l; while (getline(in, l)) { if (l.find('(') == string::npos) continue; auto X = rule::parse(l); if (X.empty() || X.size() >= 128) continue; CP[X.size()].push_back(X); } int tot = 0; for (int k = 0; k < 128; k++) if (!CP[k].empty()) { cplen.push_back(k); tot += (int)CP[k].size(); } printf("%d climbs\n", tot); fflush(stdout); }; loadc();
  if (!labb.empty()) {  // records of --boards files + one value per line -> training samples (state features, value)
    load_net(); FILE* fb = fopen(labb.c_str(), "rb"); std::ifstream fv(labv); FILE* fo = fopen((labo + ".tmp").c_str(), "wb"); uint8_t b[128]; double y; int n = 0; int8_t md[128]; while (fread(b, 1, 128, fb) == 128 && (!lab2 || fread(md, 1, 128, fb) == 128) && fv >> y) { S s = start_state(); for (int k = 0; k < b[0]; k++) apply_move(s, (int8_t)b[1 + 2 * k], b[2 + 2 * k]);
      if (lab2) for (int q = 0; q < 64; q++) { s.vis[q] = (uint8_t)max(0, min(3, (int)s.vis[q] + md[q])); s.alt[q] = (AT)(s.alt[q] + md[64 + q]); }  /* hypothetical board: visits given back or taken, heights shifted */ Ev e; if (!evalA(s, e)) continue; Smp x; codes(s, x.cd, e.ref); x.pos = s.pos; x.depth = b[0]; x.dead = (uint8_t)e.dead; x.flag = 1; memcpy(x.sc, e.sc, sizeof x.sc); x.va = e.v; x.y = (float)y;
      S t = s; for (int q = 0; q < 64; q++) { int r = (q % 8) * 8 + q / 8; t.alt[r] = s.alt[q]; t.vis[r] = s.vis[q]; } t.pos = (uint8_t)((s.pos % 8) * 8 + s.pos / 8); Ev e2; evalA(t, e2); memcpy(x.sc2, e2.sc, sizeof x.sc2); x.va2 = e2.v; fwrite(&x, sizeof x, 1, fo); n++; if (verbose && NET) printf("%d %.0f %.0f\n", n - 1, y, e.v + netv(s, e)); }
    fclose(fo); rename((labo + ".tmp").c_str(), labo.c_str()); printf("%d samples\n", n); return 0; }
  if (!each.empty()) {  // one small beam per prefix: lines "E number T" and the best tour of each in RUN/each_<id>.txt
    load_net(); std::ifstream in(each); string l; int i = -1; FILE* f = fopen((run + "/each_" + to_string(max(wid, 0)) + ".txt").c_str(), "w"); double bs[3] = {0.0, 0.5, 1.0};
    while (getline(in, l)) { if (l.find('(') == string::npos || l[0] == '#') continue; i++; if (i >= firstn) break; if (i % nproc != max(wid, 0) % nproc) continue; auto X = rule::parse(l); if (X.empty()) continue; XS z; z.s = start_state(); for (int k = 0; k < NP; k++) z.pd[k] = 0; bool ok = true; for (auto& m : X) ok = ok && xapply(z, m.d, m.q); if (!ok) { printf("E %d -1\n", i); continue; }
      vector<XS> st{z}; vector<vector<Mv>> pf{X}; Result B; for (double b : bs) { if (beta0 >= 0 && b > 0 && !NET) break; BETA = (float)b; Result R = beam(st, pf, (int)X.size(), rg(), nullptr, 0, false, 0, nullptr); if (R.T > B.T) B = R; }
      printf("E %d %lld %d\n", i, B.T, z.s.T); if (B.T && !B.tours.empty()) fprintf(f, "%lld\n%s\n", B.T, rule::fmt(B.tours[0]).c_str()); } fclose(f); return 0; }
  while (true) {
    if (beams && it >= beams) break; if (TL > 0 && now() - t0 > TL) break; struct stat sb; if (!stat((run + "/STOP").c_str(), &sb)) break;
    if (now() - lastload > 60 || tours.empty()) loadp(); if (tours.empty()) { printf("empty pool\n"); return 1; } bool nl = load_net(); it++;
    { std::ifstream cf(run + "/ctl.txt"); string k; double v; while (cf >> k >> v) { if (k == "k0a") k0a = (int)v; else if (k == "k0b") k0b = (int)v; else if (k == "p0") p0 = v; else if (k == "po") po = v; else if (k == "pc") pc = v; else if (k == "pm") pm = v; else if (k == "pmv") pmv = v; else if (k == "pmg") pmg = v; else if (k == "pmk") pmk = v; else if (k == "pma") pma = v; else if (k == "cl0") cl0 = (int)v; else if (k == "cl1") cl1 = (int)v; else if (k == "cskew") cskew = v; else if (k == "ons") ons = (int)v; else if (k == "ownpow") ownpow = v; else if (k == "beta") { beta0 = v; } else if (k == "betaw") { betaw = v; } else if (k == "jit") jit = v; else if (k == "noise") nzhi = v; else if (k == "W") W = (size_t)v; else if (k == "Wtot") WTOT = (size_t)v; else if (k == "multi") multi = v; else if (k == "hz") HZ = (int)v; else if (k == "hzp") HZP = v; else if (k == "ok0a") ok0a = (int)v; else if (k == "ok0b") ok0b = (int)v; } }
    int k0 = k0a + (int)(rg() % (uint64_t)(k0b - k0a + 1)); vector<XS> st; vector<vector<Mv>> pf; std::unordered_set<uint64_t> seen; NOISE = nzlo + (nzhi - nzlo) * (double)(rg() % 1000) / 1000.0;
    bool fromop = !OP.empty() && (double)(rg() % 1000) / 1000.0 < po; if (fromop) k0 = ok0a + (int)(rg() % (uint64_t)(ok0b - ok0a + 1));
    if (!fromop && (double)(rg() % 1000) / 1000.0 < p0) k0 = 0;
    bool fromcl = !fromop && !cplen.empty() && (double)(rg() % 1000) / 1000.0 < pc; if (fromcl) { do k0 = cplen[rg() % cplen.size()]; while (k0 < cl0 || k0 > cl1); }
    bool pert = !fromop && !fromcl && (double)(rg() % 1000) / 1000.0 < pm;  /* domain randomization: edit visits, groups and the knight's square of a known state */
    int nst = pert ? 1 : fromop || fromcl ? ons : (double)(rg() % 1000) / 1000.0 < multi ? 64 : 1; vector<XS> ref;
    for (int k = 0; k < nst; k++) { double u = (double)(rg() % 100000) / 100000.0; int j = (int)(tours.size() * pow(u, ownpow)); auto& X = fromop ? OP[rg() % OP.size()] : fromcl ? CP[k0][(size_t)(CP[k0].size() * pow((double)(rg() % 100000) / 100000.0, cskew))] : tours[j].X; if (!fromcl && (int)X.size() <= k0) continue; XS s; s.s = start_state(); for (int i = 0; i < NP; i++) s.pd[i] = 0; bool ok = true; for (int i = 0; i < k0; i++) ok = ok && xapply(s, X[i].d, X[i].q); if (!ok) continue; for (size_t z = 0; z + 3 < vmod.size() + 1 && z + 2 < vmod.size(); z += 4) { int sq = (vmod[z] - 'a') + 8 * (vmod[z + 1] - '1'); if (vmod[z + 2] == '+') { if (s.s.vis[sq]) s.s.vis[sq]--; } else s.s.vis[sq] = (uint8_t)min(3, s.s.vis[sq] + 1); }  /* what-if: "c1+ d2+" gives a visit back, "c1-" takes one */
      if (pert) { S& z = s.s; std::poisson_distribution<int> pv(pmv), pg(pmg); Ev e0; evalA(z, e0);
        for (int n = pv(rg); n > 0; n--) { int q = (int)(rg() % 63); if (rg() & 1) { if (z.vis[q] > 0 && !(q == z.pos && z.vis[q] == 1)) z.vis[q]--; } else if (z.vis[q] < 3) z.vis[q]++; }
        if (e0.dead >= 34 || (rg() % 4) == 0) { std::poisson_distribution<int> pa(pma); for (int n = pa(rg); n > 0; n--) { int q = (int)(rg() % 63); if (q == z.pos) continue; z.alt[q] = (AT)(z.alt[q] + (int)(rg() % 5) - 2); } }
        if (e0.dead < 34) { map<int, int> cn; for (int i = 0; i < 64; i++) cn[z.alt[i]]++; int a = 0, b = 0; for (auto& [l, c] : cn) { if (!a || c > cn[a - 100000]) { b = a; a = l + 100000; } else if (!b || c > cn[b - 100000]) b = l + 100000; } a -= 100000; b -= 100000;
          if (abs(a - b) <= 2) for (int n = pg(rg); n > 0; n--) { int q = (int)(rg() % 64); if (q == z.pos || q == 63 - z.pos) continue; if (z.alt[q] == a) z.alt[q] = (AT)b; else if (z.alt[q] == b) z.alt[q] = (AT)a; }
          if ((double)(rg() % 1000) / 1000.0 < pmk) { for (int t = 0; t < 50; t++) { int q = (int)(rg() % 63); if (z.alt[q] == z.alt[z.pos] && z.vis[q] < 3) { z.vis[q]++; z.pos = (uint8_t)q; break; } } } } }
      if (!seen.insert(keyX(s)).second) continue; st.push_back(s); pf.emplace_back(X.begin(), X.begin() + k0);
      if (verbose && ref.empty()) { XS r; r.s = start_state(); for (int i = 0; i < NP; i++) r.pd[i] = 0; ref.push_back(r); for (auto& m : X) { xapply(r, m.d, m.q); ref.push_back(r); } } }
    if (beta0 >= 0) BETA = (float)max(0.0, min(1.0, beta0 + betaw * ((double)(rg() % 1000) / 1000.0)));  // per beam: beta0 .. beta0 + betaw
    { auto g = [&]() { return std::normal_distribution<double>(0, 1)(rg); }; bool on = jit > 0 && rg() % 3 != 0; DWO = on ? (float)(jit * 7 * g()) : 0; DLF = on ? (float)(jit * 50 * g()) : 0; DGT = on ? (float)(jit * 0.06 * g()) : 0; DGE = on ? (float)(jit * 8 * g()) : 0; }
    if (st.empty()) continue; SPEN = 0; string spt; if ((double)(rg() % 1000) / 1000.0 < PSPLIT) {  // squares of the right half with a starting height of 5 or more
      if (!SPQ) { S z = start_state(); for (int q = 0; q < 63; q++) if (z.alt[q] >= 5 && !(q % 8 <= 3 || q == 60 || q == 52 || q == 61 || q == 53)) SPQ |= 1ULL << q; }
      std::sort(st.begin(), st.end(), [](const XS&, const XS&) { return false; }); const S& z = st[0].s; SPA = SPB = 0; for (uint64_t r = SPQ; r;) { uint64_t l = ceq(z.alt, z.alt[__builtin_ctzll(r)]) & SPQ; bool sd = rg() & 1; (sd ? SPA : SPB) |= l; r &= ~l; if (__builtin_popcountll(l) == 1 && rg() % 2) (sd ? SPA : SPB) &= ~l; /* single squares are often left open */ } if (!SIDES.empty()) { S y = start_state(); bool on[32] = {false}; std::istringstream is(SIDES); int v; while (is >> v) on[v & 31] = true; SPA = SPB = 0; for (int q = 0; q < 63; q++) if (SPQ >> q & 1) (on[y.alt[q]] ? SPA : SPB) |= 1ULL << q; SPB |= 1ULL << 63; } SPEN = (float)(SPLO + (SPHI - SPLO) * (double)(rg() % 1000) / 1000.0); char b[64]; snprintf(b, sizeof b, " split %016llx %.0f", (unsigned long long)SPA, SPEN); spt = b; }
    static const bool wi0 = WHATIF; WHATIF = wi0 || pert; MAXDEPTH = (HZ > 0 && k0 < HZK && (double)(rg() % 1000) / 1000.0 < HZP) ? HZ : 192; vector<Smp> smp; double tb = now(); Result R = beam(st, pf, k0, rg(), nsmp ? &smp : nullptr, nsmp, verbose, best - 60, verbose ? &ref : nullptr);
    printf("[%.0fs] beam %d%s k0 %d starts %zu noise %.0f net %s%s beta %.2f jit %.0f/%.0f/%.2f: best %lld (%zu kept) in %.1fs | record %lld%s\n", now() - t0, it, pert ? " pt" : fromop ? " op" : fromcl ? " cl" : "", k0, st.size(), NOISE, NET ? "on" : "off", nl ? " (new)" : "", BETA, DWO, DLF, DGT, R.T, R.tours.size(), now() - tb, best, spt.c_str()); fflush(stdout);
    if (verbose && !R.tours.empty()) { FILE* f = fopen((run + "/last_" + to_string(wid) + ".txt").c_str(), "w"); fprintf(f, "%s\n", rule::fmt(R.tours[0]).c_str()); fclose(f); }
    if (!R.tours.empty() && (!fromop || opsave)) { FILE* f = fopen(mypool.c_str(), "a"); for (size_t i = 0; i < R.tours.size(); i++) if (perfam > 0 ? (R.Ts[i] >= minT && [&] { uint64_t f = famkey(R.tours[i]); auto it = famb.find(f); bool ok = it == famb.end() || R.Ts[i] > it->second - 3; if (ok && (it == famb.end() || R.Ts[i] > it->second)) famb[f] = R.Ts[i]; return ok; }()) : R.Ts[i] >= max(minT, best - (k0 < 12 || fromcl ? 500 : 150))) fprintf(f, "%lld\n%s\n", R.Ts[i], rule::fmt(R.tours[i]).c_str()); fclose(f);
      if (R.T > best) { best = R.T; FILE* g = fopen((run + "/RECORDS.txt").c_str(), "a"); fprintf(g, "%lld\n%s\n", R.T, rule::fmt(R.tours[0]).c_str()); fclose(g); printf("*** NEW BEST %lld\n", R.T); fflush(stdout); lastload = -1e9; } }
    if (nsmp && !smp.empty()) { string fn = run + "/samples/s_" + to_string(wid) + "_" + to_string(it % ring) /* a small ring of files per worker, overwritten */; FILE* f = fopen((fn + ".tmp").c_str(), "wb"); fwrite(smp.data(), sizeof(Smp), smp.size(), f); fclose(f); rename((fn + ".tmp").c_str(), (fn + ".bin").c_str()); }
  }
  printf("done: %d beams, record %lld\n", it, best);
}
