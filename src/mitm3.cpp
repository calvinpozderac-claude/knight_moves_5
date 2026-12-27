// mitm3 (2026-12-26): mitm2 with group swaps on ordinary squares too. The opposite of such a square is a dance square; it stays behind one or
// two levels too high and is fetched later by a visit that the dance then lacks. Up to --rmax fetched squares (any number of swaps).
//
// mitm2 (2026-12-25): the merge search of src/mitm.cpp started from very many gathered boards at once.
//
// Same model (two levels U / L, modes A B C, hops, sits I and II, group swaps, recovered strays; see src/mitm.cpp), but visits are counted
// from the start of the tour, values are minutes, and the forward side begins with every board of the input files that has the wanted group
// pattern on the other side of the board. Layers are move numbers, so boards gathered later simply join a later layer. The backward side
// needs only that pattern; its bound uses a few of the most promising start boards.
// Value of a state: minutes so far - dance minutes lost by visits already used on dance squares and by squares left behind too early.
// usage: mitm2 --boards F.bin [F.bin ..] [--pattern K] [--W 2e7] [--m0 72] [--jmax 26] [--rho 0.35] [--ord "c4 d4 .."] [--ends "d4 c4"] [--out FILE] ...
#include "dance.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>
#include <map>
#include <thread>
#include <unordered_map>
using rule::Mv;
typedef uint64_t u64;
enum { MA = 0, MB = 1, MC = 2 };
struct St { u64 g, d0, d1; uint8_t pos, mode, pend, str, sh, act; uint16_t un; uint32_t src, pad; };
static_assert(sizeof(St) == 40, "state size");
struct Cand { u64 h; St s; };
static u64 KN_[64], NB_[64], TW_[64];
static int KMAX = 4;  /* most runs (group swaps + 1) the bound allows for */
static u64 KS = ~0ULL;  /* swap squares whose opposite may be left for good */
static u64 XI = 0; static int COSTX = 12, COSTX2 = 84;  // --xi: dance squares with spare visits that the merge may pass over or sit on by one unit; price in the ranking / added where the halves meet
static u64 SR = 0;  /* ordinary squares that may swap the groups; their opposite, a dance square, is fetched later */ static u64 C0, C1, OT, SW, XS;  // capacity bits, squares that may do I / II sits, swap squares, dance squares
struct Ref { u64 rg, g, l0, l1, pm; int un, mode; }; static vector<Ref> REFS;
static u64 TGT[2], RTGT[2]; static int COSTK[64], COSTR[64];  /* dance value lost by a swap on x (8 minutes): K its opposite is lost early, R it is recovered */
static int CT[8][4][4];  // sits possible: [runs][case: 0 L->U 1 L->L 2 U->U 3 U->L][visits left]
static int THREADS = 16, FMIN = 0; static double t00; static const int OFF = 1000, UNIT = 32; static bool EXACTN = false;  /* --exactn: count the squares of a group instead of 32 minutes per level */ static int NET[8] = {0, 10, -20, -54, -88, -999, -999, -999};  /* best total gain of 0, 1, 2 .. group swaps: one recovered swap, then lost ones at the first dance squares */
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#define PC __builtin_popcountll
static inline u64 rev64(u64 x) { x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1); x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2); x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4); return __builtin_bswap64(x); }
static inline u64 mix(u64 x) { x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; return x; }
static inline u64 key(const St& s) { return mix(s.g * 0x9e3779b97f4a7c15ULL + ((u64)s.pos << 24 | (u64)s.mode << 16 | (u64)s.str << 8 | s.sh)); }  // junction key
static int MAXSW = 9;  /* --maxswaps: most group swaps of a merge; every number of swaps has its own share of a layer */
static inline u64 full(const St& s, bool fw = true) { return mix(key(s) ^ (u64)s.pad * 0x9fb21c651e98df25ULL ^ mix(s.d0 * 0xa0761d6478bd642fULL + s.d1 * 0xe7037ed1a0b428dbULL + (fw ? s.pend : 0))); }
static inline u64 lt_cap(u64 d0, u64 d1) { return (~d1 & C1) | (~(d1 ^ C1) & ~d0 & C0); }
static inline void inc(u64& d0, u64& d1, u64 b) { d1 ^= d0 & b; d0 ^= b; }
static int cmax(int startU, int targetU, int l, int K) {
  if (startU) { if (K == 1) return targetU ? 0 : -1; return cmax(0, targetU, l, K - 1); }
  int lim = targetU ? K : K - 1, c = min(l, lim); if ((c ^ lim) & 1) c--; return c >= 0 ? c : -1;
}
// Balanced bound: in every run the sits alternate between type I (lower group) and type II (upper group), so their numbers differ by a known
// 0 or 1. Squares fall into 32 classes: own group, group of the opposite x, wanted final group of x, visits left. For multipliers lambda (one
// per run) sum(count * best pattern value) + constant is an upper bound on the sits still possible; the smallest over a grid is used.
#include <immintrin.h>
struct Grid { int K, n; vector<int16_t> V; /* n * 32, in half sits */ vector<int16_t> C[3][2]; /* [start mode][ends in B] */ };
static Grid GR[6]; static bool FEAS[6][32]; static uint32_t FMASK[6]; static bool FASTF = false;  /* --rho 0: only the feasibility test is needed */
static void init_grid() {
  for (int K = 1; K <= 5; K++) { Grid& G = GR[K]; G.K = K; vector<int> st = K <= 3 ? vector<int>{-2, -1, 0, 1, 2} : vector<int>{-2, 0, 2}; vector<int> l(K, 0); G.n = 0; size_t tot = 1; for (int r = 0; r < K; r++) tot *= st.size(); tot = tot; vector<vector<int>> L; for (size_t q = 0; q < tot; q++) { size_t z = q; for (int r = 0; r < K; r++) { l[r] = st[z % st.size()]; z /= st.size(); } L.push_back(l); }
    G.n = (int)((L.size() + 31) / 32 * 32); while ((int)L.size() < G.n) L.push_back(L[0]); G.V.assign((size_t)G.n * 32, 0);
    for (int c = 0; c < 32; c++) { int og = c & 1, xg = c >> 1 & 1, tg = c >> 2 & 1, left = c >> 3; vector<int> pats; for (int p = 0; p < (1 << K); p++) { if (__builtin_popcount(p) > left) continue; int g = xg; bool ok = true; for (int r = 0; r < K && ok; r++) { if (p >> r & 1) { if (g) ok = false; g = 1; } if (r < K - 1) g ^= 1; } if (ok && g == tg) pats.push_back(p); }
      FEAS[K][c] = !pats.empty(); if (!pats.empty()) FMASK[K] |= 1u << c; for (int q = 0; q < G.n; q++) { int b = pats.empty() ? 0 : -1000; for (int p : pats) { int v = 0; for (int r = 0; r < K; r++) if (p >> r & 1) v += 2 - L[q][r] * ((og ^ (r & 1)) ? 1 : -1); b = max(b, v); } G.V[(size_t)c * G.n + q] = (int16_t)b; } }
    for (int sm = 0; sm < 3; sm++) for (int eb = 0; eb < 2; eb++) { auto& C = G.C[sm][eb]; C.assign(G.n, 0); for (int q = 0; q < G.n; q++) { int v = 0; for (int r = 0; r < K; r++) { int lo = 0, hi = 1; if (r == 0) { lo = sm == MB ? 1 : 0; hi = sm == MA ? 0 : 1; } if (r == K - 1 && eb) { lo--; hi--; } v += max(L[q][r] * lo, L[q][r] * hi); } C[q] = (int16_t)v; } } }
}
// upper bound on the value still to come: x groups now / wanted (reversed: bit o tells the group of 63 - o), own groups g, visits left l0 / l1;
// parity: -1 any number of swaps, 0 / 1 even / odd; str: stray square whose pair is left out; start mode sm, eb: the way ends in mode B
static inline int bound(u64 rs, u64 rt, u64 g, u64 l0, u64 l1, int parity, int str, int sm, int eb) {
  static const u64 RX = rev64(XS); u64 con = OT & RX, un = OT & ~RX; int extra = 0;
  if (str < 64) { bool ds = XS >> str & 1; u64 b = 1ULL << (ds ? 63 - str : str); con &= ~b; un &= ~b; if (!ds) { extra = (int)((l0 >> str & 1) + 2 * (l1 >> str & 1)); extra = extra > 0 ? extra - 1 : 0; } }  /* a stray dance square: its pair is put right by the visit that fetches it */
  if (FASTF) { u64 L[4] = {~l1 & ~l0, ~l1 & l0, l1 & ~l0, l1 & l0}; uint32_t have = 0; u64 q[4] = {con & ~rs & ~rt, con & rs & ~rt, con & ~rs & rt, con & rs & rt};  /* feasibility does not depend on the own group */
    for (int l = 0; l < 4; l++) for (int k = 0; k < 4; k++) if (q[k] & L[l]) have |= 1u << (8 * l + 2 * k); for (int K = parity > 0 ? 2 : 1; K <= KMAX && K <= 5; K += parity < 0 ? 1 : 2) if (!(have & ~FMASK[K])) return 0; return -1; }
  extra += PC(un & l0) + 2 * PC(un & l1); if (extra > 2) extra = 2;
  alignas(64) u64 m[32]; { __m512i vc = _mm512_set1_epi64((long long)con), G = _mm512_set_epi64((long long)g, (long long)~g, (long long)g, (long long)~g, (long long)g, (long long)~g, (long long)g, (long long)~g), S = _mm512_set_epi64((long long)rs, (long long)rs, (long long)~rs, (long long)~rs, (long long)rs, (long long)rs, (long long)~rs, (long long)~rs), T = _mm512_set_epi64((long long)rt, (long long)rt, (long long)rt, (long long)rt, (long long)~rt, (long long)~rt, (long long)~rt, (long long)~rt);
    __m512i a = _mm512_and_si512(_mm512_and_si512(G, S), _mm512_and_si512(T, vc)); u64 L[4] = {~l1 & ~l0, ~l1 & l0, l1 & ~l0, l1 & l0}; for (int l = 0; l < 4; l++) _mm512_store_si512(m + 8 * l, _mm512_popcnt_epi64(_mm512_and_si512(a, _mm512_set1_epi64((long long)L[l])))); }
  int best = -1, cl[32], nc = 0; for (int c = 0; c < 32; c++) if (m[c]) cl[nc++] = c;
  for (int K = parity > 0 ? 2 : 1; K <= KMAX && K <= 5; K += parity < 0 ? 1 : 2) { const Grid& Q = GR[K]; bool ok = true; for (int i = 0; i < nc; i++) if (!FEAS[K][cl[i]]) { ok = false; break; } if (!ok) continue;
    const int16_t* C = Q.C[sm][eb].data(); __m512i mn = _mm512_set1_epi16(32000); for (int q = 0; q < Q.n; q += 32) { __m512i v = _mm512_loadu_si512(C + q); for (int i = 0; i < nc; i++) v = _mm512_add_epi16(v, _mm512_mullo_epi16(_mm512_set1_epi16((short)m[cl[i]]), _mm512_loadu_si512(Q.V.data() + (size_t)cl[i] * Q.n + q))); mn = _mm512_min_epi16(mn, v); }
    __m256i x = _mm256_min_epi16(_mm512_castsi512_si256(mn), _mm512_extracti64x4_epi64(mn, 1)); __m128i y = _mm_min_epi16(_mm256_castsi256_si128(x), _mm256_extracti128_si256(x, 1)); y = _mm_min_epi16(y, _mm_shuffle_epi32(y, 0x4e)); y = _mm_min_epi16(y, _mm_shuffle_epi32(y, 0xb1)); y = _mm_min_epi16(y, _mm_shufflelo_epi16(y, 0xb1)); int h = (short)_mm_extract_epi16(y, 0); if (h < 0) continue;
    best = max(best, UNIT * (h / 2 + extra) + NET[K - 1]); }
  return best;
}
static inline int potF(const St& s) {  // most minutes the merge can still add (-1: some dance square cannot get into order any more)
  u64 l0 = C0 ^ s.d0, l1 = C1 ^ s.d1 ^ (~C0 & s.d0); inc(l0, l1, 1ULL << s.pos); u64 r = rev64(s.g);
  return max(bound(r, RTGT[0], s.g, l0, l1, -1, s.str, s.mode, 0), bound(r, RTGT[1], s.g, l0, l1, -1, s.str, s.mode, 0));
}
static inline int potB(const St& s) {  // the same for the way from a start board to a backward state: best over the reference boards
  int best = -1; u64 r = rev64(s.g);
  for (auto& R : REFS) { u64 bor = ~R.l0 & s.d0, x0 = R.l0 ^ s.d0, x1 = R.l1 ^ s.d1 ^ bor, neg = (~R.l1 & s.d1) | (~(R.l1 ^ s.d1) & bor); if (neg) continue;  /* needs a visit this start board no longer has */
    inc(x0, x1, R.pm & ~(x0 & x1)); best = max(best, bound(R.rg, r, R.g, x0, x1, (int)((R.g ^ s.g) >> 63 & 1), s.str, R.mode, s.mode == MB)); }
  return best;
}
struct VNet { float E[32][32][64], P[192][64], b1[64], W2[32][64], b2[32], W3[2][32], b3[2]; }; static VNet* VN = nullptr; static double SOLVEW = 60;
static u64 XPAIR = 0;  // for pair i (squares i and 63 - i): 1 if the dance square is i
static inline void vcodes(const St& s, uint8_t* c) { u64 r = rev64(s.g), a0 = s.d0, a1 = s.d1, r0 = rev64(s.d0), r1 = rev64(s.d1);
  for (int i = 0; i < 32; i++) { bool sw = XPAIR >> i & 1; /* o = the other side */ u64 og = sw ? r : s.g, xg = sw ? s.g : r, o0 = sw ? r0 : a0, o1 = sw ? r1 : a1, x0 = sw ? a0 : r0, x1 = sw ? a1 : r1; c[i] = (uint8_t)((og >> i & 1) | (xg >> i & 1) << 1 | (o0 >> i & 1) << 2 | (o1 >> i & 1) << 3 | ((x0 | x1) >> i & 1) << 4); } }
static inline float vnet(const St& s) {  // expected minutes still to come, lowered when a merge is unlikely to be found
  uint8_t c[32]; vcodes(s, c); __m512 h[4]; const float* p = VN->P[s.pos + 64 * s.mode]; for (int k = 0; k < 4; k++) h[k] = _mm512_add_ps(_mm512_loadu_ps(VN->b1 + 16 * k), _mm512_loadu_ps(p + 16 * k));
  for (int i = 0; i < 32; i++) { const float* e = VN->E[i][c[i]]; for (int k = 0; k < 4; k++) h[k] = _mm512_add_ps(h[k], _mm512_loadu_ps(e + 16 * k)); }
  __m512 z = _mm512_setzero_ps(); for (int k = 0; k < 4; k++) h[k] = _mm512_max_ps(h[k], z); alignas(64) float t[32]; for (int j = 0; j < 32; j++) { __m512 a = _mm512_mul_ps(h[0], _mm512_loadu_ps(VN->W2[j])); for (int k = 1; k < 4; k++) a = _mm512_fmadd_ps(h[k], _mm512_loadu_ps(VN->W2[j] + 16 * k), a); t[j] = max(0.f, _mm512_reduce_add_ps(a) + VN->b2[j]); }
  float o[2]; for (int q = 0; q < 2; q++) { o[q] = VN->b3[q]; for (int j = 0; j < 32; j++) o[q] += VN->W3[q][j] * t[j]; } return 100 * o[0] - (float)SOLVEW * log1pf(expf(-o[1]));
}
static inline void mk(St& n, const St& s, u64 g, u64 d0, u64 d1, int q, int mode, int pend, int du, int str, int sh, int act) {
  n.g = g; n.d0 = d0; n.d1 = d1; inc(n.d0, n.d1, 1ULL << q); n.pos = (uint8_t)q; n.mode = (uint8_t)mode; n.pend = (uint8_t)pend; n.un = (uint16_t)(s.un + du); n.src = s.src; n.pad = s.pad + (g == ~s.g ? 1 : 0); n.str = (uint8_t)str; n.sh = (uint8_t)sh; n.act = (uint8_t)act;
}
// jumps from the knight's square (on U or L after its sit) in the new situation; includes the jump to a stray
template <class E> static inline void jumps(const St& s, u64 g, int mode, int pend, int du, u64 d0, u64 d1, int str, int sh, int act, E&& emit) {
  int p = s.pos; bool u = g >> p & 1; u64 same = u ? g : ~g, av = lt_cap(d0, d1); u64 t = ((KN_[p] & same) | ((mode == MA ? TW_[p] : NB_[p]) & ~same)) & av;
  t &= ~XS | XI | (mode != MB && str > 63 ? g : 0); if (pend < 64) t &= ~(1ULL << pend); St n;
  if (str < 64) { u64 sb = 1ULL << str; t &= ~sb; u64 way = u ? (sh == 1 ? TW_[p] : NB_[p]) : (mode == MA && sh == 1 ? NB_[p] : 0); if (way & sb & av) { mk(n, s, g, d0, d1, str, mode, pend, du, str, sh, act); emit(n); } }
  for (; t; t &= t - 1) { mk(n, s, g, d0, d1, __builtin_ctzll(t), mode, pend, du, str, sh, act); emit(n); }
}
template <class E> static inline void fwd(const St& s, E&& emit) {
  int p = s.pos, o = 63 - p; bool pu = s.g >> p & 1, ou = s.g >> o & 1; u64 pb = 1ULL << p, ob = 1ULL << o;
  if (s.str == p) {  // on the stray
    u64 both = pb | ob, av = lt_cap(s.d0, s.d1) & ~XS; St n; int act = 0;
    // pass on without a sit
    u64 t = ((s.sh == 1 ? TW_[p] : NB_[p]) & s.g) | (s.mode == MA && s.sh == 1 ? NB_[p] & ~s.g : 0); t &= av & ~both; if (s.pend < 64) t &= ~(1ULL << s.pend);
    for (u64 m = t; m; m &= m - 1) { mk(n, s, s.g, s.d0, s.d1, __builtin_ctzll(m), s.mode, s.pend, 0, p, s.sh, 0); emit(n); }
    if (s.mode == MA && s.sh == 1) jumps(s, s.g | both, MA, 255, 0, s.d0, s.d1, 255, 0, act = 1, emit);
    if (s.mode == MC && s.sh == 1) { jumps(s, s.g | both, MB, o, 0, s.d0, s.d1, 255, 0, 1, emit);
      for (u64 m = TW_[p] & av & ~both; m; m &= m - 1) { mk(n, s, s.g | both, s.d0, s.d1, __builtin_ctzll(m), MB, p, 0, 255, 0, 2); emit(n); } }
    if (s.sh == 2 && s.mode != MA) jumps(s, s.g | both, s.mode, s.pend, 0, s.d0, s.d1, 255, 0, 2, emit);
    return;
  }
  const int cU = PC(s.g), cL = 64 - cU; const int uI = EXACTN ? cL - 1 : UNIT, uII = EXACTN ? cU - (s.mode == MB ? 1 : 0) : UNIT, uS = EXACTN ? cU - (ou ? 1 : 0) : UNIT;  /* squares that sink: type I, type II, swap */
  bool xs = XS & pb; const int cx = (XI & pb) ? COSTX : 0; if (!xs || cx) jumps(s, s.g, s.mode, s.pend, -cx, s.d0, s.d1, s.str, s.sh, 0, emit);
  if ((OT | XI) & pb) {
    if (s.mode == MA && !pu && !ou) jumps(s, s.g | ob, MB, o, uI - cx, s.d0, s.d1, s.str, s.sh, 1, emit);
    if (s.mode != MA && pu && !ou && !(s.str < 64 && s.sh == 2)) jumps(s, s.g | ob, MA, 255, uII - cx, s.d0, s.d1, s.str, s.str < 64 ? s.sh + 1 : 0, 1, emit);
  }
  if ((SW & pb) && pu && s.mode != MB && s.str > 63 && s.pad < (uint32_t)MAXSW) { int c = COSTK[p], r = xs ? COSTR[p] : COSTR[o]; u64 k0 = (s.d0 & ~ob) | (C0 & ob), k1 = (s.d1 & ~ob) | (C1 & ob);
    if (!(KS & pb)) {} else if (s.mode == MA) { jumps(s, ~s.g, MC, 255, 3 * uS - c, k0, k1, 255, 0, 3, emit); jumps(s, ~s.g, MA, 255, 2 * uS - c, k0, k1, 255, 0, 2, emit); }
    else { jumps(s, ~s.g, MC, 255, 4 * uS - c, k0, k1, 255, 0, 4, emit); jumps(s, ~s.g, MA, 255, 3 * uS - c, k0, k1, 255, 0, 3, emit); }
    if ((xs || (SR & pb)) && ou && (lt_cap(s.d0, s.d1) & ob)) {  // keep the opposite as a stray
      if (s.mode == MA) { jumps(s, ~s.g, MC, 255, 3 * uS - r, s.d0, s.d1, o, 1, 3, emit); jumps(s, ~s.g, MA, 255, 2 * uS - r, s.d0, s.d1, o, 1, 2, emit); }
      else { jumps(s, ~s.g, MC, 255, 4 * uS - r, s.d0, s.d1, o, 2, 4, emit); jumps(s, ~s.g, MA, 255, 3 * uS - r, s.d0, s.d1, o, 2, 3, emit); } } }
}
template <class E> static inline void bwd(const St& b, E&& emit) {
  int q = b.pos; u64 qb = 1ULL << q, g = b.g, d0 = b.d0, d1 = b.d1; inc(d0, d1, qb); u64 av = lt_cap(d0, d1); bool onstr = b.str == q; u64 cand;
  auto put = [&](int p, u64 g2, int mode, int du, int str, int sh) { St n; n.g = g2; n.d0 = d0; n.d1 = d1; n.pos = (uint8_t)p; n.mode = (uint8_t)mode; n.pend = b.pend; n.un = (uint16_t)(b.un + du); n.src = b.src; n.pad = b.pad + (g2 == ~g ? 1 : 0); if (n.pad > (uint32_t)MAXSW) return; n.str = (uint8_t)str; n.sh = (uint8_t)sh; n.act = b.act; emit(n); };
  if (onstr) cand = ((b.sh == 1 ? TW_[q] : NB_[q]) & g) | (b.mode == MA && b.sh == 1 ? NB_[q] & ~g : 0);
  else { u64 same = (g & qb) ? g : ~g; cand = (KN_[q] & same) | ((b.mode == MA ? TW_[q] : NB_[q]) & ~same); }
  if (b.str < 64) cand &= ~(1ULL << b.str);
  for (u64 m = cand & av; m; m &= m - 1) { int p = __builtin_ctzll(m), o = 63 - p; u64 pb = 1ULL << p, ob = 1ULL << o; bool pu = g & pb, ou = g & ob, xs = XS & pb;
    const int cx = (XI & pb) ? COSTX : 0; if (!xs || cx) put(p, g, b.mode, -cx, b.str, b.sh);
    if ((OT | XI) & pb) { if (b.mode == MB && !pu && ou) put(p, g & ~ob, MA, (EXACTN ? 64 - PC(g & ~ob) - 1 : UNIT) - cx, b.str, b.sh);
      if (b.mode == MA && pu && ou && !(b.str < 64 && b.sh == 1)) { int sh = b.str < 64 ? b.sh - 1 : 0; const int cU = PC(g & ~ob); put(p, g & ~ob, MB, (EXACTN ? cU - 1 : UNIT) - cx, b.str, sh); put(p, g & ~ob, MC, (EXACTN ? cU : UNIT) - cx, b.str, sh); } }
    if ((SW & pb) && !pu) { const int uS = EXACTN ? 64 - PC(g) - (ou ? 0 : 1) : UNIT; int c = COSTK[p], r = xs ? COSTR[p] : COSTR[o];
      if (b.str > 63 && (KS & pb) && !((d0 | d1) & ob)) { if (b.mode == MC) { put(p, ~g, MA, 3 * uS - c, 255, 0); put(p, ~g, MC, 4 * uS - c, 255, 0); } if (b.mode == MA) { put(p, ~g, MA, 2 * uS - c, 255, 0); put(p, ~g, MC, 3 * uS - c, 255, 0); } }
      if ((xs || (SR & pb)) && b.str == o && !ou) { if (b.mode == MC && b.sh == 1) put(p, ~g, MA, 3 * uS - r, 255, 0); if (b.mode == MA && b.sh == 1) put(p, ~g, MA, 2 * uS - r, 255, 0); if (b.mode == MC && b.sh == 2) put(p, ~g, MC, 4 * uS - r, 255, 0); if (b.mode == MA && b.sh == 2) put(p, ~g, MC, 3 * uS - r, 255, 0); } }
    if (b.str > 63 && !onstr && pu && ou && (xs ? (SR & ob) != 0 : (XS & SW & ob) != 0)) { u64 g2 = g & ~(pb | ob);  // p was a stray and was sunk onto U
      if (b.mode == MA) put(p, g2, MA, 0, p, 1); if (b.mode == MB) { put(p, g2, MC, 0, p, 1); put(p, g2, MB, 0, p, 2); } if (b.mode == MC) put(p, g2, MC, 0, p, 2); } }
  if (b.str > 63 && b.mode == MB) for (u64 m = TW_[q] & av & g; m; m &= m - 1) { int p = __builtin_ctzll(m), o = 63 - p; u64 pb = 1ULL << p, ob = 1ULL << o; if ((g & ob) && ((XS & pb) ? (SR & ob) != 0 : (XS & SW & ob) != 0)) put(p, g & ~(pb | ob), MC, 0, p, 1); }  // p was sunk to the middle
  if (b.str < 64 && !onstr) { int p = b.str; u64 pb = 1ULL << p; bool u = g & qb; u64 way = u ? (b.sh == 1 ? TW_[q] : NB_[q]) : (b.mode == MA && b.sh == 1 ? NB_[q] : 0); if (way & pb & av) put(p, g, b.mode, 0, p, b.sh); }  // passed over the stray
}
template <class F> static void par(size_t n, size_t grain, F&& f) {
  std::atomic<size_t> nx{0}; vector<std::thread> th; int T = n <= grain ? 1 : THREADS;
  for (int t = 0; t < T; t++) th.emplace_back([&, t] { for (;;) { size_t a = nx.fetch_add(grain); if (a >= n) break; f(t, a, min(n, a + grain)); } });
  for (auto& x : th) x.join();
}
static int NPART = 2048; static const int NQ = 8192; static bool CUT = false, QUIET = false; static int PSH = 53; static double RHO = 0.35, RHO2 = -1;
// one layer: expand all states of X (plus the start boards of this layer) and keep about W of them, ranked by value + rho * potential
template <bool FW> static vector<St> layer(const vector<St>& X, const vector<St>& add, size_t W, u64 salt, const char* tag, int depth) {
  auto ex = [&](const St& s, auto&& emit) { if (FW) fwd(s, emit); else bwd(s, emit); }; auto pot = [&](const St& s) { return FW ? potF(s) : potB(s); };
  const int NR = RHO2 >= 0 ? 2 : 1; double rh[2] = {RHO, RHO2}; auto score = [&](const St& n, int F, int r) { if (FW && VN) return min(NQ - 1, max(0, (int)(n.un + vnet(n)))); return min(NQ - 1, max(0, (int)(n.un + rh[r] * F))); };
  size_t step = max<size_t>(1, X.size() / 400000), ns = (X.size() + step - 1) / step, st2 = max<size_t>(1, add.size() / 400000), na = (add.size() + st2 - 1) / st2; const int NC = 6; auto cls = [&](const St& n) { return min<int>(NC - 1, (int)n.pad); }; vector<vector<double>> hist(THREADS, vector<double>(2 * NC * NQ, 0.0));
  auto cnt = [&](int t, const St& n, double w) { int F = pot(n); if (F >= 0 && n.un + F >= FMIN) for (int r = 0; r < NR; r++) hist[t][(r * NC + cls(n)) * NQ + score(n, F, r)] += w; };
  par(ns, 2000, [&](int t, size_t a, size_t b) { for (size_t i = a; i < b; i++) ex(X[i * step], [&](const St& n) { cnt(t, n, (double)step); }); });
  par(na, 2000, [&](int t, size_t a, size_t b) { for (size_t i = a; i < b; i++) cnt(t, add[i * st2], (double)st2); });
  double tot0 = 0; int thr[2][NC]; double fr[2][NC]; int hi[2] = {0, 0}; for (auto& x : thr) for (int& y : x) y = 0; for (auto& x : fr) for (double& y : x) y = 1; bool all = true; char info[160] = "";
  for (int r = 0; r < NR; r++) { vector<vector<double>> H(NC, vector<double>(NQ, 0.0)); double tc[NC], tot = 0; for (int c = 0; c < NC; c++) { tc[c] = 0; for (auto& h : hist) for (int i = 0; i < NQ; i++) H[c][i] += h[(r * NC + c) * NQ + i]; for (int i = 0; i < NQ; i++) { tc[c] += H[c][i]; if (H[c][i] > 0) hi[r] = max(hi[r], i); } tot += tc[c]; } tot0 = tot; double q = 1.8 * (double)W / NR;
    if (tot <= q) continue; all = false; vector<int> by; for (int c = 0; c < NC; c++) if (tc[c] > 0) by.push_back(c); std::sort(by.begin(), by.end(), [&](int a, int b) { return tc[a] < tc[b]; });  // small classes stay whole, the rest share what is left
    double room = q; int left = (int)by.size(); for (int c : by) { double share = room / left; left--; if (tc[c] <= share) { room -= tc[c]; continue; } room -= share; double got = 0; for (int i = NQ - 1; i >= 0; i--) { if (got + H[c][i] <= share) { got += H[c][i]; continue; } thr[r][c] = i; fr[r][c] = (share - got) / H[c][i]; break; } } }
  if (!all) CUT = true; snprintf(info, sizeof info, "candidates %.1fM, score up to %d, cut at %d", tot0 / 1e6, hi[0] - OFF, thr[0][0] - OFF);
  vector<vector<vector<Cand>>> buf(THREADS, vector<vector<Cand>>(NPART));
  auto take = [&](vector<vector<Cand>>& B, const St& n) { int F = pot(n); if (F < 0 || n.un + F < FMIN) return; u64 h = full(n, FW);
    if (!all) { double z = (double)(mix(h ^ salt) >> 11) * 0x1p-53; bool ok = false; for (int r = 0; r < NR; r++) { int sc = score(n, F, r), c = cls(n); if (sc > thr[r][c] || (sc == thr[r][c] && z < fr[r][c])) ok = true; } if (!ok) return; }
    B[h >> PSH].push_back({h, n}); };
  par(X.size(), 4096, [&](int t, size_t a, size_t e) { auto& B = buf[t]; for (size_t i = a; i < e; i++) ex(X[i], [&](const St& n0) { take(B, n0); }); });
  par(add.size(), 4096, [&](int t, size_t a, size_t e) { for (size_t i = a; i < e; i++) take(buf[t], add[i]); });
  vector<vector<St>> out(NPART);
  par(NPART, 1, [&](int, size_t a, size_t e) { for (size_t k = a; k < e; k++) { vector<Cand> v; size_t n = 0; for (auto& B : buf) n += B[k].size(); v.reserve(n); for (auto& B : buf) { v.insert(v.end(), B[k].begin(), B[k].end()); vector<Cand>().swap(B[k]); }
    std::sort(v.begin(), v.end(), [](const Cand& x, const Cand& y) { return x.h != y.h ? x.h < y.h : x.s.un > y.s.un; }); auto& o = out[k]; for (size_t i = 0; i < v.size(); i++) if (!i || v[i].h != v[i - 1].h) o.push_back(v[i].s); } });
  size_t tot = 0; vector<size_t> off(NPART + 1, 0); for (int k = 0; k < NPART; k++) { off[k] = tot; tot += out[k].size(); } off[NPART] = tot;
  vector<St> R(tot); par(NPART, 8, [&](int, size_t a, size_t e) { for (size_t k = a; k < e; k++) { std::copy(out[k].begin(), out[k].end(), R.begin() + off[k]); vector<St>().swap(out[k]); } });
  if (!QUIET) fprintf(stderr, "[%5.0fs] %s layer %d: %zu states%s | %s\n", now() - t00, tag, depth, tot, all ? " (complete)" : "", info);
  return R;
}
static inline bool within(const St& a, const St& b) { u64 gt = (a.d1 & ~b.d1) | (~(a.d1 ^ b.d1) & a.d0 & ~b.d0); return !gt; }  // visits of a <= visits of b
struct Rec { std::unordered_set<u64> bad; long long nodes = 0; };
// can the rest of a path (visits any = squares still to be visited, left moves) still reach mask goal and gain need?
static inline bool feasible(const St& s, u64 goal, u64 any, int left, int need) {
  if (need > UNIT * left + 64) return false; u64 D = s.g ^ goal; if (D >> 63 & 1) D = ~D; u64 m = any | 1ULL << s.pos; if (s.str < 64) m |= 1ULL << s.str; return !(D & ~(m | rev64(m)) & ~1ULL);
}
static bool dfs1(const St& s, const St& goal, int left, Rec& R, vector<Mv>& path) {  // forward half: ends exactly in the goal state
  if (++R.nodes > 5000000) return false; if (!left) return s.g == goal.g && s.d0 == goal.d0 && s.d1 == goal.d1 && s.pos == goal.pos && s.mode == goal.mode && s.pend == goal.pend && s.str == goal.str && s.sh == goal.sh && s.un == goal.un;
  if (!feasible(s, goal.g, (s.d0 ^ goal.d0) | (s.d1 ^ goal.d1), left, (int)goal.un - s.un)) return false;
  if (!R.bad.insert(mix(full(s) ^ mix(s.un * 131 + left))).second) return false; vector<St> ch; fwd(s, [&](const St& n) { if (within(n, goal)) ch.push_back(n); });
  std::stable_sort(ch.begin(), ch.end(), [](const St& a, const St& b) { return a.un > b.un; });
  for (auto& n : ch) { path.push_back({(int)n.act, n.pos}); if (dfs1(n, goal, left - 1, R, path)) return true; path.pop_back(); } return false;
}
static bool dfs2(const St& s, u64 n0, u64 n1, int un, int left, const St& E, Rec& R, vector<Mv>& path) {  // backward half: exactly the visits n, ends on the finished board E
  if (++R.nodes > 5000000) return false; if (!left) return !(n0 | n1) && s.pos == E.pos && s.mode == E.mode && !((s.g ^ E.g) & XS) && s.un == un && s.str > 63;
  if (!feasible(s, E.g, n0 | n1, left, un - s.un)) return false;
  if (!R.bad.insert(mix(full(s) ^ mix(s.un * 131 + left) ^ mix(n0 * 3 + n1 * 5))).second) return false; vector<St> ch;
  auto em = [&](const St& n) { if ((n0 | n1) >> n.pos & 1) ch.push_back(n); }; fwd(s, em); std::stable_sort(ch.begin(), ch.end(), [](const St& a, const St& b) { return a.un > b.un; });
  for (auto& n : ch) { u64 b = 1ULL << n.pos, m0 = n0 ^ b, m1 = n1; if (!(n0 & b)) m1 ^= b; path.push_back({(int)n.act, n.pos}); if (dfs2(n, m0, m1, un, left - 1, E, R, path)) return true; path.pop_back(); } return false;
}
static const u64 EVENSQ = 0xAA55AA55AA55AA55ULL;
// a dance alternates between the two colours of the board and ends on f8 (h8 in the group of f7) or on f7 (h8 in the group of f8, 32 minutes
// shorter); every visit too many on one colour is lost (64 minutes). used: dance squares visited before the dance; q: where it starts
static int BE = 0, BO = 0, BAL1 = 64, BAL0 = 32;  /* --bal: minutes lost per surplus visit of one colour, and by an end on f7 (measured on finished tours: 96 and 64) */
static inline int balance(u64 used, u64 g, int q, u64 used2 = 0) {  /* used / used2: visits so far as 2-bit numbers */
  int E = 3 * PC(XS & EVENSQ) - PC(used & EVENSQ) - 2 * PC(used2 & EVENSQ) - BE, O = 3 * PC(XS & ~EVENSQ) - PC(used & ~EVENSQ) - 2 * PC(used2 & ~EVENSQ) - BO; bool ev = EVENSQ >> q & 1; if (ev) E++; else O++;  /* the arrival on q is the first dance visit */
  bool h8odd = (g >> 63 & 1) != (ev ? 1 : 0); int d = E - O; if (h8odd) return BAL1 * abs(d - (ev ? 1 : 0)); return (XS >> 62 & 1 ? 0 : BAL0) + BAL1 * abs(d + (ev ? 0 : 1));
}
static int balance0(u64 u, u64 g, int q, u64 u2) { int be = BE, bo = BO; BE = BO = 0; int b = balance(u, g, q, u2); BE = be; BO = bo; return b; }
static int XB0 = 0;  // visits on XI squares before the merge
static inline int xcost(const St& A, const St& B) { if (!XI) return 0; u64 z0 = A.d0 ^ B.d0, z1 = A.d1 ^ B.d1 ^ (A.d0 & B.d0); return COSTX2 * (PC(z0 & XI) + 2 * PC(z1 & XI) - XB0); }
static inline bool meet(const St& A, const St& B, int& u) {
  if (A.pad + B.pad > (uint32_t)MAXSW || A.g != B.g || A.pos != B.pos || A.mode != B.mode || A.str != B.str || A.sh != B.sh) return false; u64 c = A.d0 & B.d0, z0 = A.d0 ^ B.d0, x1 = A.d1 ^ B.d1, z1 = x1 ^ c, over = (A.d1 & B.d1) | (c & x1); if (over | (z1 & ~C1) | (~(z1 ^ C1) & z0 & ~C0)) return false;
  u = A.un + B.un - 2 * OFF; return true;
}
struct Lev { int L, U, mode, pend; u64 g, strays; bool ok; };
static Lev levels(const S& s) {
  std::unordered_map<int, int> c; for (int i = 0; i < 64; i++) c[s.alt[i]]++; vector<pair<int, int>> v; for (auto& k : c) v.push_back({k.second, k.first}); std::sort(v.rbegin(), v.rend());
  Lev r; r.ok = false; if (v.size() < 2) return r; r.L = min(v[0].second, v[1].second); r.U = max(v[0].second, v[1].second); int sep = r.U - r.L; if (sep > 2) return r;
  r.mode = sep == 1 ? MA : MC; r.pend = 255; r.g = 0; r.strays = 0; int mid = 0, mi = -1;
  for (int i = 0; i < 64; i++) { int a = s.alt[i]; if (a == r.U) r.g |= 1ULL << i; else if (a != r.L) { if (sep == 2 && a == r.L + 1) { mid++; mi = i; } r.strays |= 1ULL << i; } }
  if (mid == 1) { r.mode = MB; r.pend = mi; r.g |= 1ULL << mi; r.strays &= ~(1ULL << mi); } else if (mid > 1) return r; r.ok = true; return r;
}
static string mstr(u64 m) { string s; for (; m; m &= m - 1) s += nm(__builtin_ctzll(m)) + " "; return s; }
struct Start { uint8_t n; uint8_t mv[126]; };
static vector<Mv> moves(const Start& b) { vector<Mv> X; for (int k = 0; k < b.n; k++) X.push_back({(int)(int8_t)b.mv[2 * k], b.mv[2 * k + 1]}); return X; }
int main(int argc, char** argv) {
  init_board(); rule::rinit(); t00 = now(); vector<string> files, tfiles; int nend = 4, xcap = 1, xearly = 3; int realk = 0, dw = 300, realmin = 10060; bool relaxv = false, a1ok = false; string xil; int xim = 2; string realout, resv, clf, gift; int GV[64] = {0}; bool exactset = false; string srl, swl, xrep, ordtour, expo, ordkl = "c4:1 d4:2 c5:3 b4:3 d5:3 b3:4 c6:4 b2:6 a2:6", outf = "mitm2_out.txt", endl_ = "d4 c4", yrl = "e4 e5 f5 f4 d3 c3", ordl = "c4 d4 b3 b2 a2 a3 a4 b4 b5 a5 a6 b6 b7 a7 a8 b8 c8 c7 c6 c5 d5 d6 d7 d8 e8 e7 e6 f6 f7 f8";
  size_t W = 5000000, keep = 4000; int m0 = 72, jmax = 26, kmax = 6, rmax = 1, patk = 0, nref = 4, tmin = 0, sc0 = -1, sc1 = -1, half = 23, trace = 0, sdiv = 0; double stime = 1e9; int shuf = 0; bool kinfo = false; string vnf, stin, geno; int ppart = 0, pmod = 1, glo = 52, ghi = 70, gn = 1000, gst = 300, minun = 600, gseed = 1; double early = 0; long long only = -1; double srho = 0.6; string scanout;
  for (int i = 1; i < argc; i++) { string k = argv[i]; auto nx = [&] { return string(argv[++i]); }; if (k == "--boards") { while (i + 1 < argc && argv[i + 1][0] != '-') files.push_back(argv[++i]); } else if (k == "--tours") tfiles.push_back(nx()); else if (k == "--W") W = (size_t)std::stod(nx()); else if (k == "--m0") m0 = std::stoi(nx()); else if (k == "--jmax") jmax = std::stoi(nx()); else if (k == "--threads") THREADS = std::stoi(nx()); else if (k == "--out") outf = nx(); else if (k == "--rho") RHO = std::stod(nx()); else if (k == "--rho2") RHO2 = std::stod(nx()); else if (k == "--keep") keep = std::stoul(nx()); else if (k == "--ends") endl_ = nx(); else if (k == "--ord") ordl = nx(); else if (k == "--ordk") ordkl = nx(); else if (k == "--ordtour") ordtour = nx(); else if (k == "--nend") nend = std::stoi(nx()); else if (k == "--yr") yrl = nx(); else if (k == "--rmax") { rmax = std::stoi(nx()); if (rmax == 2) { NET[2] = 20; NET[3] = -10; NET[4] = -44; NET[5] = -78; } } else if (k == "--runs") KMAX = std::stoi(nx()); else if (k == "--fetch") srl = nx(); else if (k == "--maxswaps") MAXSW = std::stoi(nx()); else if (k == "--exact") exactset = true; else if (k == "--net") { int g = std::stoi(nx()); for (int i = 0; i < 8; i++) NET[i] = i * g; } else if (k == "--kmax") kmax = std::stoi(nx()); else if (k == "--pattern") patk = std::stoi(nx()); else if (k == "--nref") nref = std::stoi(nx()); else if (k == "--scan") { sc0 = std::stoi(nx()); sc1 = std::stoi(nx()); } else if (k == "--only") only = std::stoll(nx()); else if (k == "--half") half = std::stoi(nx()); else if (k == "--quiet") QUIET = true; else if (k == "--sdiv") sdiv = std::stoi(nx()); else if (k == "--stime") stime = std::stod(nx()); else if (k == "--xcap") xcap = std::stoi(nx()); else if (k == "--xearly") xearly = std::stoi(nx()); else if (k == "--xrep") xrep = nx(); else if (k == "--swaps") swl = nx(); else if (k == "--reserve") resv = nx(); else if (k == "--real") { realk = std::stoi(nx()); } else if (k == "--dw") dw = std::stoi(nx()); else if (k == "--realmin") realmin = std::stoi(nx()); else if (k == "--realout") realout = nx(); else if (k == "--clusters") clf = nx(); else if (k == "--relax") relaxv = true; else if (k == "--a1") a1ok = true; else if (k == "--xi") xil = nx(); else if (k == "--xic") { COSTX = std::stoi(nx()); COSTX2 = std::stoi(nx()); } else if (k == "--gift") { gift = nx(); std::istringstream gs(gift); string t; while (gs >> t) GV[(t[0] - 97) + 8 * (t[1] - 49)] = t.size() > 3 ? atoi(t.c_str() + 3) : 1; } else if (k == "--be") BE = std::stoi(nx()); else if (k == "--bo") BO = std::stoi(nx()); else if (k == "--bal") { BAL1 = std::stoi(nx()); BAL0 = std::stoi(nx()); } else if (k == "--exactn") EXACTN = true; else if (k == "--shuffle") shuf = std::stoi(nx()); else if (k == "--kinfo") kinfo = true; else if (k == "--vnet") vnf = nx(); else if (k == "--solvew") SOLVEW = std::stod(nx()); else if (k == "--states") stin = nx(); else if (k == "--part") { ppart = std::stoi(nx()); pmod = std::stoi(nx()); } else if (k == "--gen") { geno = nx(); glo = std::stoi(nx()); ghi = std::stoi(nx()); gn = std::stoi(nx()); } else if (k == "--gstarts") gst = std::stoi(nx()); else if (k == "--minun") minun = std::stoi(nx()); else if (k == "--seed") gseed = std::stoi(nx()); else if (k == "--early") early = std::stod(nx()); else if (k == "--export") expo = nx(); else if (k == "--trace") trace = std::stoi(nx()); else if (k == "--srho") srho = std::stod(nx()); else if (k == "--scanout") scanout = nx(); else if (k == "--tmin") tmin = std::stoi(nx()); else { printf("unknown option %s\n", k.c_str()); return 1; } }
  for (int p = 0; p < 64; p++) { KN_[p] = NB_[p] = TW_[p] = 0; for (int k = 0; k < NBN[p]; k++) (NBT[p][k] == 0 ? KN_ : NBT[p][k] == 1 ? NB_ : TW_)[p] |= 1ULL << NBQ[p][k]; }
  for (int K = 1; K < 8; K++) for (int l = 0; l < 4; l++) { CT[K][0][l] = cmax(0, 1, l, K); CT[K][1][l] = cmax(0, 0, l, K); CT[K][2][l] = cmax(1, 1, l, K); CT[K][3][l] = cmax(1, 0, l, K); }
  auto sqs = [](const string& t) { u64 m = 0; std::istringstream is(t); string q; while (is >> q) m |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1')); return m; };
  int ord[64]; for (int& x : ord) x = 30; XS = sqs(ordl); { std::istringstream is(ordl); string q; int k = 0; while (is >> q) ord[(q[0] - 'a') + 8 * (q[1] - '1')] = ++k; } if (!ordtour.empty()) { auto X = rule::load(ordtour)[0]; vector<S> st; rule::replay(X, &st); const S& z = st.back(); int lo = 1 << 20; for (int i = 0; i < 64; i++) lo = min<int>(lo, z.alt[i]); XS = 0; for (int i = 1; i < 63; i++) if (z.alt[i] <= lo + 3 && z.alt[63 - i] > lo + 3) XS |= 1ULL << i;
    vector<int> od; u64 seen = 0; int first = (int)X.size(); for (int i = (int)X.size() - 1; i > 60; i--) { if (X[i].d == 0) continue; if (X[i].d < 3 || !(XS >> st[i].pos & 1)) break; first = i; } for (int i = first; i < (int)X.size(); i++) { int p = st[i].pos; if ((XS >> p & 1) && X[i].d >= 3 && !(seen >> p & 1)) { seen |= 1ULL << p; od.push_back(p); } }
    /* dance squares first used before that point: put them at the front */ vector<int> pre; for (u64 m = XS & ~seen; m; m &= m - 1) pre.push_back(__builtin_ctzll(m)); od.insert(od.begin(), pre.begin(), pre.end()); for (int& x : ord) x = 30; for (size_t i = 0; i < od.size(); i++) ord[od[i]] = (int)i + 1; ordkl.clear(); endl_.clear(); for (int i = 0; i < nend && i < (int)od.size(); i++) endl_ += nm(od[i]) + " ";
    u64 near = 0; for (u64 m = XS; m; m &= m - 1) { int x = __builtin_ctzll(m); if ((NB_[x] & ~XS) && x != 1 && ord[x] > 0) near |= 1ULL << (63 - x); } if (yrl == "auto") { yrl.clear(); int n = 0; for (u64 m = near; m && n < 9; m &= m - 1) { int o = __builtin_ctzll(m), cx = o % 8, cy = o / 8; if (cx >= 1 && cx <= 6 && cy >= 1 && cy <= 5) { yrl += nm(o) + " "; n++; } } }
    printf("dance set from %s (%d squares):", ordtour.c_str(), PC(XS)); for (int x : od) printf(" %s", nm(x).c_str()); printf(" | starts %s| recover %s\n", endl_.c_str(), yrl.c_str()); }
  u64 ES = sqs(endl_); int ordk[64]; for (int q = 0; q < 64; q++) ordk[q] = ord[q]; { std::istringstream is(ordkl); string q; while (is >> q) ordk[(q[0] - 'a') + 8 * (q[1] - '1')] = q[3] - '0'; }
  for (int q = 0; q < 64; q++) { bool x = XS >> q & 1; COSTK[q] = x ? 122 + 4 * ordk[q] : 180; COSTR[q] = x ? 2 * (64 - ord[q]) : 0; if (x && ordk[q] > kmax) KS &= ~(1ULL << q); }
  C0 = C1 = OT = SW = 0; for (int q = 0; q < 64; q++) { bool x = XS >> q & 1; int c = q == H8 ? 0 : x ? ((xrep.empty() ? ordk[q] <= xearly : (sqs(xrep) >> q & 1)) ? xcap : 1) : 3; if (!x && (sqs(resv) >> q & 1)) c--;  /* one visit kept for the dance */ if (c & 1) C0 |= 1ULL << q; if (c & 2) C1 |= 1ULL << q; if (!x && q != H8 && (q != A1 || a1ok)) OT |= 1ULL << q;  /* --a1: a sit on a1 moves h8 to the upper group */ if (c > 0 && q != A1 && (x || !(XS >> (63 - q) & 1)) && 63 - q != H8) SW |= 1ULL << q; }
  if (!swl.empty()) { u64 a = sqs(swl); SW &= a | ~XS; for (int q = 0; q < 64; q++) if ((XS >> q & 1) && !((a | ES) >> q & 1)) { C0 &= ~(1ULL << q); C1 &= ~(1ULL << q); } }  /* only these dance squares may swap the groups; all others wait for the dance */
  if (!srl.empty()) { SR = sqs(srl) & rev64(XS) & ~XS; SW |= SR; KS &= ~SR; for (u64 m = rev64(SR); m; m &= m - 1) { int q = __builtin_ctzll(m); C0 |= 1ULL << q; } printf("swaps on ordinary squares:"); for (u64 m = SR; m; m &= m - 1) printf(" %s", nm(__builtin_ctzll(m)).c_str()); printf("\n"); }
  const u64 EVEN = 0xAA55AA55AA55AA55ULL; TGT[0] = EVEN; TGT[1] = ~EVEN; RTGT[0] = rev64(TGT[0]); RTGT[1] = rev64(TGT[1]);
  const u64 FREE = rev64(OT) & ~XS & OT;  // pairs without a dance square: their groups do not matter
  dnc::init(); init_grid(); FASTF = RHO == 0 && vnf.empty() && expo.empty() && !kinfo; for (int i = 0; i < 32; i++) if (XS >> i & 1) XPAIR |= 1ULL << i;
  if (!vnf.empty()) { VN = new VNet; FILE* f = fopen(vnf.c_str(), "rb"); if (!f || fread(VN, sizeof(VNet), 1, f) != 1) { printf("cannot read %s\n", vnf.c_str()); return 1; } fclose(f); }
  // finished boards
  u64 YR = (sqs(yrl) & rev64(XS & SW)) | SR; XI = sqs(xil) & XS; vector<u64> yv{0}; if (rmax >= 1) for (u64 m = YR; m; m &= m - 1) yv.push_back(m & -m); if (rmax >= 2) for (u64 m = YR; m; m &= m - 1) for (u64 k = m & (m - 1); k; k &= k - 1) yv.push_back((m & -m) | (k & -k)); if (rmax >= 3) for (u64 m = YR; m; m &= m - 1) for (u64 k = m & (m - 1); k; k &= k - 1) for (u64 l = k & (k - 1); l; l &= l - 1) yv.push_back((m & -m) | (k & -k) | (l & -l));
  if (XI) { u64 P = rev64(XI) & ~YR; vector<u64> z{0}; for (u64 m = P; m; m &= m - 1) z.push_back(m & -m); for (u64 m = P; m; m &= m - 1) for (u64 k = m & (m - 1); k; k &= k - 1) z.push_back((m & -m) | (k & -k)); vector<u64> y2; for (u64 a : yv) for (u64 b : z) if (PC(a) + PC(b) <= max(rmax, xim)) y2.push_back(a | b); yv.swap(y2); }
  if (exactset) yv.assign(1, SR | (sqs(yrl) & rev64(XS & SW)));  /* --exact: every square of --fetch swaps the groups once */
  auto mkends = [&](u64 Gr) { vector<St> ends; for (u64 yy : yv) for (int phi = 0; phi < 2; phi++) for (int c = 0; c < 2; c++) { u64 base = (phi ? ~Gr : Gr) ^ yy, ge = (base & ~XS) | (TGT[c] & XS), fr = rev64(OT) & ~XS & ~1ULL;
    for (u64 sub = fr;; sub = (sub - 1) & fr) { for (u64 m = XS & ge & ES; m; m &= m - 1) for (int md : {MA, MC}) { St e; memset(&e, 0, sizeof e); e.g = (ge & ~fr) | sub; e.pos = (uint8_t)__builtin_ctzll(m); e.mode = (uint8_t)md; e.src = (uint32_t)ends.size(); e.pend = 255; e.str = 255; e.un = (uint16_t)(OFF + (md == MA ? 3 : 4) * (EXACTN ? PC(e.g) - ((e.g >> (63 - e.pos)) & 1 ? 1 : 0) : UNIT)); ends.push_back(e); } if (!sub) break; } } return ends; };
  auto oneref = [&](const St& s) { Ref r; r.g = s.g; r.rg = rev64(s.g); r.l0 = C0 ^ s.d0; r.l1 = C1 ^ s.d1 ^ (~C0 & s.d0); r.pm = 1ULL << (s.pos & 63); r.un = 0; r.mode = s.mode; REFS.assign(1, r); };
  auto best1 = [&](const St& s, int half, int jmax, int& bj) {  // best value (minutes from the start of the tour) of a merge from state s, 0 if none is found
    static const vector<St> none; oneref(s); vector<St> X{s}; for (int i = 1; i <= half && !X.empty(); i++) X = layer<true>(X, none, W, mix(i * 1234567), "forward", i); bj = 0; if (X.empty()) return 0; int bu = 0;
    int LB = 1; while ((1ULL << LB) < X.size()) LB++; vector<uint32_t> head((1ULL << LB) + 1, 0); for (auto& x : X) head[(key(x) >> (64 - LB)) + 1]++; for (size_t i = 0; i < (1ULL << LB); i++) head[i + 1] += head[i]; vector<uint32_t> p(head.begin(), head.end() - 1); vector<St> Z(X.size()); for (auto& x : X) Z[p[key(x) >> (64 - LB)]++] = x;
    vector<St> E = mkends(s.g), Y = E; for (int j = 0; j <= jmax; j++) { if (j) { Y = layer<false>(Y, none, W, mix(j * 7654321 + 5), "backward", j); if (Y.empty()) break; } for (auto& B : Y) { u64 k = key(B) >> (64 - LB); for (uint32_t r = head[k]; r < head[k + 1]; r++) { int u; if (!meet(Z[r], B, u)) continue; u -= balance((Z[r].d0 ^ B.d0) & XS, E[B.src].g, E[B.src].pos, (Z[r].d1 ^ B.d1 ^ (Z[r].d0 & B.d0)) & XS); if (u > bu) { bu = u; bj = j; } } } }
    return bu; };
  if (!stin.empty()) {  // label plain states: "index minutes-to-go moves"
    NPART = 64; PSH = 58; FILE* f = fopen(stin.c_str(), "rb"); St s; long idx = 0; FILE* so = scanout.empty() ? stdout : fopen(scanout.c_str(), "w"); VNet* keepv = VN; VN = nullptr;
    while (fread(&s, sizeof s, 1, f) == 1) { long i = idx++; if (i % pmod != ppart) continue; int m = (int)s.pad, left = 96 - m, h = max(3, (left + 1) / 2), bj; bool ff = FASTF; FASTF = false; int pt = potF(s); FASTF = ff; int b = pt < 0 ? 0 : best1(s, h, h + 1, bj); fprintf(so, "%ld %d %d %d\n", i, b ? b - ((int)s.un - OFF) : 0, pt < 0 ? 0 : bj + h, pt); if (i % 64 == 0) fflush(so); } fclose(so); VN = keepv; return 0; }
  // start boards
  vector<Start> raw; for (auto& f : files) { FILE* fp = fopen(f.c_str(), "rb"); if (!fp) continue; uint8_t b[128]; while (fread(b, 1, 128, fp) == 128) { Start s; s.n = b[0]; memcpy(s.mv, b + 1, 126); if (s.n >= 20 && s.n <= 62) raw.push_back(s); } fclose(fp); }
  size_t nbin = raw.size(); for (auto& f : tfiles) for (auto& X : rule::load(f)) { S s = start_state(); for (int i = 0; i < 62 && i < (int)X.size(); i++) { apply_move(s, X[i].d, X[i].q); if (i < 30) continue; Lev l = levels(s); if (!l.ok || (l.strays & (XS | 1ULL << H8)) || PC(l.strays) > 4 || (XS >> s.pos & 1)) continue; int hi = 0; for (u64 m = l.strays; m; m &= m - 1) if (s.alt[__builtin_ctzll(m)] < l.L) hi = 1; if (hi) continue; Start b; b.n = (uint8_t)(i + 1); memset(b.mv, 0, sizeof b.mv); for (int k = 0; k <= i; k++) { b.mv[2 * k] = (uint8_t)X[k].d; b.mv[2 * k + 1] = (uint8_t)X[k].q; } raw.push_back(b); break; } }
  struct Bd { St s; u64 omask, dead; int T, vis; }; vector<vector<Bd>> loc(THREADS); std::atomic<long long> bad{0};
  auto lostOf = [&](const S& s, const Lev& l) { double lost = -198.0 * (PC(XS) - 30); for (int q = 1; q < 63; q++) if (XS >> q & 1) { int n = s.vis[q] - (q == s.pos ? 1 : 0); if (l.strays >> (63 - q) & 1) lost += 2.0 * (64 - ordk[q]) * n + 6.0 * (ordk[q] - 1); else lost += 2.0 * (64 - ord[q]) * n; } else if ((l.strays >> q & 1) && !(XS >> (63 - q) & 1)) lost += 180; return lost; };
  par(raw.size(), 1024, [&](int t, size_t a, size_t e) { for (size_t i = a; i < e; i++) { S s = start_state(); auto X = moves(raw[i]); for (auto& m : X) apply_move(s, m.d, m.q); Lev l = levels(s); if (!l.ok || (l.strays & (XS | 1ULL << H8)) || (XS >> s.pos & 1)) { bad++; continue; } if (s.T < tmin) continue;
      St n; memset(&n, 0, sizeof n); n.g = l.g; n.pos = s.pos; n.mode = (uint8_t)l.mode; n.pend = (uint8_t)l.pend; n.str = 255; bool ok = true; int vs = 0; for (int q = 0; q < 63; q++) { int v = s.vis[q]; if (GV[q]) v = max(q == s.pos ? 1 : 0, v - GV[q]);  /* what if these visits had not been used */ vs += v; if (XS >> q & 1) { v = min(v, (int)(C0 >> q & 1) + 2 * (int)(C1 >> q & 1)); } else if (l.strays >> q & 1) v = 3; if (v & 1) n.d0 |= 1ULL << q; if (v & 2) n.d1 |= 1ULL << q; } if (!ok) { bad++; continue; }
      double un = OFF + s.T - lostOf(s, l); n.un = (uint16_t)max(0.0, un); n.src = (uint32_t)i; n.act = 0; u64 om = (n.g >> 63 & 1 ? ~l.g : l.g) & ~XS & ~FREE; if (l.strays) om |= 1ULL << 63; /* boards with lost squares do not name a pattern */ loc[t].push_back({n, om, l.strays, s.T, vs}); } });
  // group patterns of the other side (relative to h8), most promising first
  struct P { u64 om; size_t n; int best; }; std::unordered_map<u64, P> pm; vector<Bd> all; { std::unordered_map<u64, size_t> uq; for (auto& v : loc) for (auto& b : v) { u64 h = full(b.s); auto it = uq.find(h); if (it == uq.end()) { uq[h] = all.size(); all.push_back(b); } else if (b.s.un > all[it->second].s.un) all[it->second] = b; } }
  vector<int> scr(all.size()); par(all.size(), 2048, [&](int, size_t a, size_t e) { for (size_t i = a; i < e; i++) { int f = potF(all[i].s); scr[i] = f < 0 ? -1 : (int)(all[i].s.un + srho * f); } });
  if (!expo.empty()) { struct Ex { u64 g, d0, d1, dead; uint32_t src; uint16_t un, T; uint8_t pos, mode, pend, m; uint32_t scr; }; static_assert(sizeof(Ex) == 48, "record"); FILE* fo = fopen(expo.c_str(), "wb"); size_t n = 0; for (size_t i = 0; i < all.size(); i++) { if (scr[i] < 0) continue; auto& b = all[i]; Ex e{b.s.g, b.s.d0, b.s.d1, b.dead, b.s.src, b.s.un, (uint16_t)b.T, b.s.pos, b.s.mode, b.s.pend, raw[b.s.src].n, (uint32_t)scr[i]}; fwrite(&e, sizeof e, 1, fo); n++; } fclose(fo); printf("%zu boards exported\n", n); return 0; }
  for (size_t i = 0; i < all.size(); i++) { if (scr[i] < 0 || all[i].dead) continue; auto& p = pm[all[i].omask]; p.om = all[i].omask; p.n++; p.best = max(p.best, scr[i]); }
  vector<P> pv; for (auto& k : pm) pv.push_back(k.second); std::sort(pv.begin(), pv.end(), [](const P& a, const P& b) { return a.best + 6 * log2((double)a.n) > b.best + 6 * log2((double)b.n); });
  printf("%zu records, %zu different gathered boards, %lld unusable, %zu patterns:", raw.size(), all.size(), (long long)bad, pv.size()); for (size_t i = 0; i < 8 && i < pv.size(); i++) printf(" %zu:%zu(%d)", i, pv[i].n, pv[i].best - OFF); printf("\n");
  for (size_t i = nbin; i < raw.size() && i < nbin + 6; i++) for (auto& b : all) if (b.s.src == i) { int k = -1; for (size_t q = 0; q < pv.size(); q++) if (pv[q].om == b.omask) k = (int)q; printf("  tour board (move %d, T %d): pattern %d, value %d, score %d\n", raw[i].n, b.T, k, b.s.un - OFF, scr[&b - &all[0]] - OFF); } if (patk >= (int)pv.size()) return 1; u64 OM = patk < 0 ? 0 : pv[patk].om;
  vector<vector<St>> at(64); int mlo = 64; vector<pair<int, size_t>> top; size_t ns = 0; for (size_t i = 0; i < all.size(); i++) if (scr[i] >= 0 && (patk < 0 || !((all[i].omask ^ OM) & ~all[i].dead & ~(1ULL << 63)))) { u64 dd = all[i].dead; if (dd && patk >= 0) { bool up = all[i].s.g >> 63 & 1; all[i].s.g = (all[i].s.g & ~dd) | ((up ? ~OM : OM) & dd); } int m = raw[all[i].s.src].n; at[min(m, 63)].push_back(all[i].s); mlo = min(mlo, m); top.push_back({scr[i], i}); ns++; }
  std::sort(top.rbegin(), top.rend()); for (auto& [sc, i] : top) { if ((int)REFS.size() >= nref) break; const St& s = all[i].s; Ref r; r.g = s.g; r.rg = rev64(s.g); r.l0 = C0 ^ s.d0; r.l1 = C1 ^ s.d1 ^ (~C0 & s.d0); r.pm = 1ULL << (s.pos & 63); r.un = 0; r.mode = s.mode; bool same = false; for (auto& q : REFS) if (PC((q.l0 ^ r.l0) | (q.l1 ^ r.l1)) + PC((q.g ^ r.g) & XS) < 4) same = true; if (!same) REFS.push_back(r); }
  if (only >= 0) { size_t w = 1e9; for (size_t i = 0; i < top.size(); i++) if (all[top[i].second].s.src == (uint32_t)only) w = i; if (w == (size_t)1e9) { printf("board %lld is not in this pattern\n", only); return 1; } const St s = all[top[w].second].s; for (auto& v : at) v.clear(); int m = raw[s.src].n; at[m].push_back(s); mlo = m; oneref(s); m0 = m + half; printf("board %lld alone: rank %zu, score %d, T %d, move %d\n", only, w, top[w].first - OFF, all[top[w].second].T, m); }
  u64 Gr = all[top[0].second].s.g; printf("pattern %d: %zu boards from move %d on; best start value %d (T %d, move %d); %zu reference boards\n", patk, ns, mlo, top[0].first - OFF, all[top[0].second].T, raw[all[top[0].second].s.src].n, REFS.size()); fflush(stdout);
  vector<St> ends = mkends(Gr);
  if (!geno.empty()) {  // states for the network: with --vnet one wide guided beam from all boards, else small beams from random boards
    std::mt19937_64 rg(gseed); FILE* fo = fopen(geno.c_str(), "wb"); size_t nout = 0; vector<vector<St>> by(64); int lo = 64; vector<St> pool; for (auto& [sc, i] : top) { St s = all[i].s; if ((int)s.un - OFF < minun) continue; s.pad = raw[s.src].n; pool.push_back(s); }
    printf("%zu boards with start value %d or more\n", pool.size(), minun); auto put = [&](const vector<St>& X, int n, int m) { for (int k = 0; k < n && !X.empty(); k++) { St s = X[rg() % X.size()]; if (s.str < 64) continue; s.pad = (uint32_t)m; fwrite(&s, sizeof s, 1, fo); nout++; } };
    if (!VN) { NPART = 64; PSH = 58; vector<double> w(pool.size()); for (size_t i = 0; i < pool.size(); i++) w[i] = exp(early * ((int)pool[i].un - OFF + 32.0 * (50 - (int)pool[i].pad)) / 100); std::discrete_distribution<size_t> pick(w.begin(), w.end());
      for (int k = 0; k < gst; k++) { St s = pool[pick(rg)]; int m = (int)s.pad; oneref(s); RHO = 0.3 * (double)(rg() % 1000) / 1000; vector<St> X{s}; for (int q = m + 1; q <= ghi && !X.empty(); q++) { X = layer<true>(X, vector<St>(), W, rg(), "gen", q); if (q >= glo) put(X, max(1, gn / (gst * (ghi - glo + 1))), q); } } }
    else { for (auto& s : pool) { by[min<int>((int)s.pad, 63)].push_back(s); lo = min(lo, (int)s.pad); } vector<St> X = by[lo]; for (int q = lo + 1; q <= ghi; q++) { X = layer<true>(X, q < 64 ? by[q] : vector<St>(), W, rg(), "gen", q); if (X.empty()) break; if (q >= glo) { put(X, gn / (2 * (ghi - glo + 1)), q);
          vector<pair<float, uint32_t>> t(X.size()); par(X.size(), 4096, [&](int, size_t a, size_t e) { for (size_t i = a; i < e; i++) t[i] = {X[i].un + vnet(X[i]), (uint32_t)i}; }); size_t nt = min<size_t>(t.size(), (size_t)gn * 4 / (ghi - glo + 1)); std::partial_sort(t.begin(), t.begin() + nt, t.end(), [](auto& a, auto& b) { return a.first > b.first; }); vector<St> best; for (size_t i = 0; i < nt; i++) best.push_back(X[t[i].second]); printf("move %d: %zu states, best predicted total %.0f (value %d), rank %zu: %.0f\n", q, X.size(), t[0].first - OFF, (int)X[t[0].second].un - OFF, nt, t[nt - 1].first - OFF); std::shuffle(best.begin(), best.end(), rg); if (best.size() > nt / 8 + 1) best.resize(nt / 8 + 1); for (auto& s : best) { if (s.str < 64) continue; s.pad = (uint32_t)q; fwrite(&s, sizeof s, 1, fo); nout++; } } } }
    fclose(fo); printf("%zu states written\n", nout); return 0; }
  auto extras = [&](const St& s) { BE = BO = 0; if (s.src >= raw.size()) return; S t = start_state(); for (auto& m : moves(raw[s.src])) apply_move(t, m.d, m.q); for (u64 m = XS; m; m &= m - 1) { int x = __builtin_ctzll(m), v = t.vis[x] - ((int)(C0 >> x & 1) + 2 * (int)(C1 >> x & 1)); if (v > 0) (EVENSQ >> x & 1 ? BE : BO) += v; } };
  if (trace && !tfiles.empty()) {  // follow the first tour of --tours from its gathered board to move `trace`; check both directions
    auto X = rule::load(tfiles[0])[0]; vector<S> sa; rule::replay(X, &sa); int a = raw[nbin].n; St s; bool f = false; for (auto& v : at) for (auto& q : v) if (q.src == nbin) { s = q; f = true; } if (!f) { printf("tour board not among the starts\n"); return 1; } oneref(s); vector<St> path{s};
    for (int i = a; i < trace; i++) { Lev lv = levels(sa[i + 1]); St best; bool got = false; fwd(path.back(), [&](const St& n) { if (n.pos != X[i].q || n.act != X[i].d || (i + 1 < trace && !lv.ok)) return; u64 st = lv.strays; if (((n.g ^ lv.g) & ~st)) return; if (n.str < 64 && !(st >> n.str & 1)) return; if (got && n.str > 63) return; best = n; got = true; }); if (!got) { printf("move %d not in the model\n", i + 1); return 1; } path.push_back(best); }
    int n = (int)path.size() - 1; vector<St> bk(n + 1); u64 d0 = 0, d1 = 0; for (int i = n; i >= 0; i--) { St b = path[i]; b.d0 = d0; b.d1 = d1; b.pend = 255; b.un = (uint16_t)(OFF + path[n].un - path[i].un + (path[n].mode == MA ? 3 : 4) * UNIT); bk[i] = b; inc(d0, d1, 1ULL << path[i].pos); }
    printf("path of %d moves, value %d\n", n, path[n].un - OFF + (path[n].mode == MA ? 3 : 4) * UNIT); for (int i = 0; i <= n; i++) printf("  %2d move %d %s mode %c | forward: value %4d potential %5d score %5.0f | backward (layer %2d): value %4d potential %5d score %5.0f\n", i, a + i, nm(path[i].pos).c_str(), "ABC"[path[i].mode], path[i].un - OFF, potF(path[i]), path[i].un - OFF + RHO * potF(path[i]), n - i, bk[i].un - OFF, potB(bk[i]), bk[i].un - OFF + RHO * potB(bk[i]));
    bool eok = false; for (auto& e : ends) if (e.g == bk[n].g && e.pos == bk[n].pos && e.mode == bk[n].mode) eok = true; printf("finished board among the ends: %d\n", eok); if (!eok) for (auto& e : ends) if (e.pos == bk[n].pos && e.mode == bk[n].mode && PC(e.g ^ bk[n].g) < 6) printf("   nearest end differs in %s\n", mstr(e.g ^ bk[n].g).c_str());
    for (int i = n; i > 0; i--) { bool ok = false; bwd(bk[i], [&](const St& m) { const St& w = bk[i - 1]; if (m.g == w.g && m.pos == w.pos && m.mode == w.mode && m.d0 == w.d0 && m.d1 == w.d1 && m.un == w.un && m.str == w.str && m.sh == w.sh) ok = true; }); if (!ok) printf("backward step %d -> %d missing\n", i, i - 1); }
    return 0; }
  if (kinfo) { for (size_t w = 0; w < top.size() && w < 12; w++) { const St& q = all[top[w].second].s; printf("board %u (T %d, move %d): potential by runs", q.src, all[top[w].second].T, raw[q.src].n); u64 l0 = C0 ^ q.d0, l1 = C1 ^ q.d1 ^ (~C0 & q.d0); inc(l0, l1, 1ULL << q.pos); int km = KMAX; for (int c = 0; c < 2; c++) { printf(" | colour %d:", c); for (int K = 1; K <= 7; K++) { KMAX = K; int b = bound(rev64(q.g), RTGT[c], q.g, l0, l1, (K - 1) & 1, 255, q.mode, 0); KMAX = K - 2; int b0 = K > 2 ? bound(rev64(q.g), RTGT[c], q.g, l0, l1, (K - 1) & 1, 255, q.mode, 0) : -1; printf(" %d%s", b, b == b0 ? "=" : ""); } } KMAX = km; printf("\n"); } return 0; }
  if (sc0 >= 0 && W <= 2000000) { NPART = 64; PSH = 58; }
  if (sc0 >= 0) {  // judge start boards one at a time: rank, record number, move, T, start value, potential, best merge value
    FILE* so = scanout.empty() ? stdout : fopen(scanout.c_str(), "a"); vector<St> none;
    if (shuf) { std::mt19937 rg(shuf); std::shuffle(top.begin(), top.end(), rg); } vector<St> done; double ts = now(); vector<vector<int>> GR;
    if (!clf.empty()) { vector<int> cid(raw.size(), -1); std::ifstream ci(clf, std::ios::binary); ci.read((char*)cid.data(), raw.size() * 4); std::unordered_map<int, int> ix; for (int i = 0; i < (int)top.size(); i++) { int c = cid[all[top[i].second].s.src]; if (c < 0) continue; auto it = ix.find(c); if (it == ix.end()) { ix[c] = (int)GR.size(); GR.push_back({i}); } else GR[it->second].push_back(i); } std::sort(GR.begin(), GR.end(), [&](auto& x, auto& y) { return cid[all[top[x[0]].second].s.src] < cid[all[top[y[0]].second].s.src]; }); }
    else for (int i = 0; i < (int)top.size(); i++) GR.push_back({i});
    for (int gw = sc0; gw <= sc1 && gw < (int)GR.size() && now() - ts < stime; gw++) { int w = GR[gw][0]; for (int i : GR[gw]) if (all[top[i].second].s.un > all[top[w].second].s.un) w = i; const Bd* Bp = &all[top[w].second]; St s = Bp->s;
      vector<vector<St>> ac(80); int m1 = 99, m2 = 0; std::unordered_map<uint32_t, St> sof; for (int i : GR[gw]) { const St& q = all[top[i].second].s; int mq = raw[q.src].n; ac[mq].push_back(q); m1 = min(m1, mq); m2 = max(m2, mq); sof[q.src] = q; } int mj = max(m1 + half, m2 + 1); vector<int> minv; { bool near = false; for (size_t i = done.size(); i-- > 0 && !near;) if (PC((done[i].d0 ^ s.d0) | (done[i].d1 ^ s.d1)) + PC((done[i].g ^ s.g) & XS) < sdiv) near = true; if (near && clf.empty()) continue; done.push_back(s); }
      { St r = s; for (int i : GR[gw]) { const St& q = all[top[i].second].s; u64 gt = (r.d1 & ~q.d1) | (~(r.d1 ^ q.d1) & r.d0 & ~q.d0); r.d0 = (r.d0 & ~gt) | (q.d0 & gt); r.d1 = (r.d1 & ~gt) | (q.d1 & gt); } oneref(r); for (int i : GR[gw]) REFS[0].pm |= 1ULL << all[top[i].second].s.pos;
        if (relaxv) { std::map<int, St> bp; for (auto& v : ac) for (auto& q : v) { St z = q; z.d0 = r.d0; z.d1 = r.d1; u64 pb = 1ULL << z.pos; if (!((z.d0 | z.d1) & pb)) z.d0 |= pb; int k = z.pos * 1024 + z.mode * 256 + z.pend; auto it = bp.find(k); if (it == bp.end() || it->second.un < z.un) bp[k] = z; } for (auto& v : ac) v.clear(); sof.clear(); m1 = 99; m2 = 0; for (auto& k : bp) { int mq = raw[k.second.src].n; ac[mq].push_back(k.second); m1 = min(m1, mq); m2 = max(m2, mq); sof[k.second.src] = k.second; } mj = max(m1 + half, m2 + 1);
          minv.assign(64, 3); for (int i : GR[gw]) { S t = start_state(); for (auto& mv : moves(raw[all[top[i].second].s.src])) apply_move(t, mv.d, mv.q); for (int z = 0; z < 64; z++) minv[z] = min<int>(minv[z], t.vis[z]); } } }  /* fewest visits of all starts */
      extras(s); XB0 = PC(s.d0 & XI) + 2 * PC(s.d1 & XI); int m = raw[s.src].n; vector<St> X = ac[m1]; for (int i = m1 + 1; i <= mj && !X.empty(); i++) X = layer<true>(X, i < 80 ? ac[i] : none, W, mix(i * 1234567), "forward", i); int bu = 0, bj = 0, bend = 0; struct RH { int u, j; St f, b; }; vector<RH> hs; std::mutex hmx; std::atomic<int> hfloor{0};
      if (!X.empty()) { std::unordered_map<u64, uint32_t> hd; int LB = 1; while ((1ULL << LB) < X.size()) LB++; vector<uint32_t> head((1ULL << LB) + 1, 0); for (auto& x : X) head[(key(x) >> (64 - LB)) + 1]++; for (size_t i = 0; i < (1ULL << LB); i++) head[i + 1] += head[i]; vector<uint32_t> p(head.begin(), head.end() - 1); vector<St> Z(X.size()); for (auto& x : X) Z[p[key(x) >> (64 - LB)]++] = x;
        vector<St> Y; u64 flip = 0; (void)flip; ends = mkends(s.g); for (auto& e : ends) Y.push_back(e);
        for (int j = 0; j <= jmax; j++) { if (j) { Y = layer<false>(Y, none, W, mix(j * 7654321 + 5), "backward", j); if (Y.empty()) break; } std::atomic<int> bb{0}; par(Y.size(), 8192, [&](int, size_t x, size_t y) { int b = 0, be = 0; vector<RH> lc; for (size_t i = x; i < y; i++) { const St& B = Y[i]; u64 k = key(B) >> (64 - LB); for (uint32_t r = head[k]; r < head[k + 1]; r++) { const St& A = Z[r]; int u; if (!meet(A, B, u)) continue; const St& E = ends[B.src]; u -= xcost(A, B) + balance((A.d0 ^ B.d0) & XS, E.g, E.pos, (A.d1 ^ B.d1 ^ (A.d0 & B.d0)) & XS); if (u > b) { b = u; be = (int)B.src; } if (realk && u >= hfloor) lc.push_back({u, j, A, B}); } } if (!lc.empty()) { std::lock_guard<std::mutex> lk(hmx); hs.insert(hs.end(), lc.begin(), lc.end()); if ((int)hs.size() > 6 * realk) { std::nth_element(hs.begin(), hs.begin() + realk, hs.end(), [](const RH& p, const RH& q) { return p.u > q.u; }); hs.resize(realk); int m = 1 << 30; for (auto& h : hs) m = min(m, h.u); hfloor = m; } } int v = b << 12 | (be & 4095), o = bb; while (v > o && !bb.compare_exchange_weak(o, v)) {} }); if ((bb >> 12) > bu) { bu = bb >> 12; bj = j; bend = bb & 4095; } } }
      if (realk && !hs.empty()) {  // finish the best merges: the board is scored by its best complete tour
        std::sort(hs.begin(), hs.end(), [](const RH& p, const RH& q) { return p.u > q.u; }); if ((int)hs.size() > realk) hs.resize(realk); std::mutex rm; std::unordered_set<string> sn; int Tb = 0; vector<Mv> Xb; uint32_t sb = s.src;
        par(hs.size(), 4, [&](int t, size_t x, size_t y) { std::mt19937_64 rg(77 + t + x); for (size_t i = x; i < y; i++) { auto& h = hs[i]; vector<Mv> p1, p2; Rec r1, r2; const St& s0 = sof.at(h.f.src); vector<Mv> pre = moves(raw[s0.src]); if (!dfs1(s0, h.f, mj - (int)pre.size(), r1, p1)) continue; const St& E = ends[h.b.src]; if (!dfs2(h.f, h.b.d0, h.b.d1, (int)h.f.un + (int)h.b.un - (int)E.un, h.j, E, r2, p2)) continue; vector<Mv> Z = pre; Z.insert(Z.end(), p1.begin(), p1.end()); Z.insert(Z.end(), p2.begin(), p2.end());
            S q = start_state(); bool ok = true; size_t zi = 0; for (auto& m : Z) { if (relaxv && zi++ == pre.size()) for (int z = 0; z < 63; z++) q.vis[z] = max(z == q.pos ? 1 : 0, minv[z]); if (!relaxv && !gift.empty() && zi++ == pre.size()) for (int z = 0; z < 63; z++) if (GV[z]) q.vis[z] = max(z == q.pos ? 1 : 0, (int)q.vis[z] - GV[z]); int p = q.pos, ty = rule::TYPR[p][m.q]; if (ty < 0 || q.vis[m.q] >= 3) { ok = false; break; } apply_move(q, m.d, m.q); if (!legal_dz(ty, q.alt[m.q] - q.alt[p])) { ok = false; break; } } if (!ok) continue;
            string kf((const char*)q.vis, 64); kf += (char)q.pos; int lo = q.alt[0]; for (int a = 0; a < 64; a++) lo = min<int>(lo, q.alt[a]); for (int a = 0; a < 64; a++) kf += (char)min(q.alt[a] - lo, 9); { std::lock_guard<std::mutex> lk(rm); if (!sn.insert(kf).second) continue; }
            auto b = dnc::finish(q, dw, 4, 1, rg); if (b.T <= Tb) continue; vector<Mv> X = Z; X.insert(X.end(), b.tail.begin(), b.tail.end()); if (gift.empty() && !relaxv && (rule::replay(X) != b.T || !rule::gt_ok(X))) continue; std::lock_guard<std::mutex> lk(rm); if (b.T > Tb) { Tb = b.T; Xb = X; sb = s0.src; } } });
        if (sb != s.src) { for (int i : GR[gw]) if (all[top[i].second].s.src == sb) { w = i; Bp = &all[top[i].second]; } s = Bp->s; m = raw[s.src].n; } bu = Tb ? max(1, Tb - 8566) : 0; if (Tb >= realmin && !realout.empty()) { FILE* f = fopen(realout.c_str(), "a"); fprintf(f, "%d\n%s\n", Tb, rule::fmt(Xb).c_str()); fclose(f); } }
      u64 r = rev64(s.g), con = OT & rev64(XS); int f[16] = {0}; for (u64 m2 = con; m2; m2 &= m2 - 1) { int o = __builtin_ctzll(m2); int l = 3 - (int)(s.d0 >> o & 1) - 2 * (int)(s.d1 >> o & 1); bool xU = r >> o & 1, xe = EVENSQ >> (63 - o) & 1; f[(xU ? 1 : 0) + (xe ? 2 : 0) + 4 * l]++; }
      fprintf(so, "%d %u %d %d %d %d %d %d %d %d |", clf.empty() ? w : gw, s.src, m, Bp->T, (int)s.un - OFF, (int)((top[w].first - s.un) / srho), bu, bj, (int)s.pos, (int)s.mode); for (int q = 0; q < 16; q++) fprintf(so, " %d", f[q]); int ec = bu ? (EVENSQ >> ends[bend].pos & 1) : -1, ef = bu ? (int)((ends[bend].g ^ s.g) >> 63 & 1) : -1; fprintf(so, " | %016llx %016llx %016llx | %d %d %d\n", (unsigned long long)s.g, (unsigned long long)s.d0, (unsigned long long)s.d1, bu ? (int)ends[bend].pos : -1, ec, ef); fflush(so); }
    return 0; }
  { bool one = false; for (auto& v : at) for (auto& q : v) if (!one) { extras(q); one = true; } }  /* visits a start board already spent on dance squares that may not be used here (the start boards of one run are taken to agree) */
  // forward
  vector<St> X = at[mlo]; for (int m = mlo + 1; m <= m0; m++) { X = layer<true>(X, m < 64 ? at[m] : vector<St>(), W, mix(m * 1234567), "forward", m); if (X.empty()) { printf("forward side died at move %d\n", m); return 1; } }
  bool cutF = CUT; CUT = false; int LB = 1; while ((1ULL << LB) < X.size()) LB++; LB = min(LB, 27); vector<uint32_t> head((1ULL << LB) + 1, 0);
  { vector<uint32_t> kx(X.size()); par(X.size(), 65536, [&](int, size_t x, size_t y) { for (size_t i = x; i < y; i++) kx[i] = (uint32_t)(key(X[i]) >> (64 - LB)); }); for (auto k : kx) head[k + 1]++; for (size_t i = 0; i < (1ULL << LB); i++) head[i + 1] += head[i]; vector<uint32_t> p(head.begin(), head.end() - 1); vector<St> Y(X.size()); for (size_t i = 0; i < X.size(); i++) Y[p[kx[i]]++] = X[i]; X.swap(Y); }
  struct Hit { int un, j; St f, b; }; vector<Hit> hits; std::mutex hm; std::atomic<int> floorU{keep ? 0 : 99999}; vector<long long> hist(NQ, 0); vector<St> Y = ends, none; string jl;
  for (int j = 0; j <= jmax; j++) {
    if (j) { Y = layer<false>(Y, none, W, mix(j * 7654321 + 5), "backward", j); if (Y.empty()) break; }
    vector<vector<long long>> hh(THREADS, vector<long long>(NQ, 0));
    par(Y.size(), 8192, [&](int t, size_t x, size_t y) { vector<Hit> lc; for (size_t i = x; i < y; i++) { const St& B = Y[i]; u64 k = key(B) >> (64 - LB); for (uint32_t r = head[k]; r < head[k + 1]; r++) { const St& A = X[r]; int u; if (!meet(A, B, u)) continue; const St& E = ends[B.src]; u -= xcost(A, B) + balance((A.d0 ^ B.d0) & XS, E.g, E.pos, (A.d1 ^ B.d1 ^ (A.d0 & B.d0)) & XS); if (u < 0) u = 0; hh[t][min(u, NQ - 1)]++; if (u >= floorU) lc.push_back({u, j, A, B}); } }
      if (!lc.empty()) { std::lock_guard<std::mutex> lk(hm); hits.insert(hits.end(), lc.begin(), lc.end()); if (hits.size() > 4 * keep) { std::nth_element(hits.begin(), hits.begin() + keep, hits.end(), [](const Hit& p, const Hit& q) { return p.un > q.un; }); hits.resize(keep); int m = NQ; for (auto& h : hits) m = min(m, h.un); floorU = m; } } });
    long long n = 0; int bu = 0; for (auto& h : hh) for (int u = 0; u < NQ; u++) if (h[u]) { hist[u] += h[u]; n += h[u]; bu = max(bu, u); } if (n) { char z[64]; snprintf(z, sizeof z, " %d:%d", j, bu); jl += z; } }
  printf("best value by length of the second half:%s\n%s; merges by value:", jl.c_str(), cutF || CUT ? "beams were cut" : "complete enumeration"); { int k = 0; for (int u = NQ - 1; u >= 0 && k < 14; u--) if (hist[u]) printf(" %d:%lld", u, hist[u]), k++; } printf("\n"); fflush(stdout); if (!keep) return 0;
  std::sort(hits.begin(), hits.end(), [](const Hit& p, const Hit& q) { return p.un > q.un; }); if (hits.size() > keep) hits.resize(keep);
  std::unordered_map<uint32_t, St> st0; for (auto& v : at) for (auto& s : v) st0[s.src] = s;
  struct Out { double est; int T, un, n; string s; }; std::mutex om; vector<Out> res; std::atomic<int> nb{0}, nb1{0}, nl{0}; std::unordered_map<string, size_t> seen;
  par(hits.size(), 1, [&](int, size_t x, size_t y) { for (size_t i = x; i < y; i++) { auto& h = hits[i]; vector<Mv> p1, p2; Rec r1, r2; const Start& b = raw[h.f.src]; const St& f0 = st0.at(h.f.src); if (!dfs1(f0, h.f, m0 - b.n, r1, p1)) { nb1++; continue; }
        const St& E = ends[h.b.src]; if (!dfs2(h.f, h.b.d0, h.b.d1, (int)h.f.un + (int)h.b.un - (int)E.un, h.j, E, r2, p2)) { nb++; continue; }
        vector<Mv> Z = moves(b); Z.insert(Z.end(), p1.begin(), p1.end()); Z.insert(Z.end(), p2.begin(), p2.end()); S s = start_state(); bool ok = true;
        for (auto& m : Z) { int p = s.pos, t = rule::TYPR[p][m.q]; if (t < 0 || s.vis[m.q] >= 3) { ok = false; break; } apply_move(s, m.d, m.q); if (!legal_dz(t, s.alt[m.q] - s.alt[p])) { ok = false; break; } } if (!ok) { nl++; continue; }
        Lev ls = levels(s); u64 us = 0, us2 = 0; for (int q = 0; q < 64; q++) if (XS >> q & 1) { us |= (u64)(s.vis[q] & 1) << q; us2 |= (u64)(s.vis[q] >> 1 & 1) << q; } double est = s.T - lostOf(s, ls) + (EXACTN ? (ls.mode == MA ? 3 : 4) * group_n(s, s.pos) : ls.mode == MA ? 96 : 128) - balance0(us, ls.g, s.pos, us2);
        string kf((const char*)s.vis, 64); kf += (char)s.pos; int lo = s.alt[0]; for (int q = 0; q < 64; q++) lo = min<int>(lo, s.alt[q]); for (int q = 0; q < 64; q++) kf += (char)min(s.alt[q] - lo, 9);
        std::lock_guard<std::mutex> lk(om); auto it = seen.find(kf); Out o{est, s.T, h.un, (int)Z.size(), rule::fmt(Z)}; if (it == seen.end()) { seen[kf] = res.size(); res.push_back(o); } else if (est > res[it->second].est) res[it->second] = o; } });
  std::sort(res.begin(), res.end(), [](const Out& p, const Out& q) { return p.est > q.est; }); printf("%zu merges rebuilt: %zu different finished boards, %d + %d without a path (first / second half), %d illegal\n", hits.size(), res.size(), nb1.load(), nb.load(), nl.load());
  FILE* o = fopen(outf.c_str(), "w"); for (auto& r : res) fprintf(o, "%.0f %d\n%s\n", r.est, r.n, r.s.c_str()); fclose(o); if (!res.empty()) printf("best estimate %.0f (T %d at the dance start, %d moves, value %d); written to %s (%.0fs)\n", res[0].est, res[0].T, res[0].n, res[0].un, outf.c_str(), now() - t00);
}
