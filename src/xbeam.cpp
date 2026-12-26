// xbeam (2026-12-24): stratified beam search over moves from a prefix of a tour, for the "roll + dance" family of 9,902.
//
// Depth = number of moves = visits used, so states in one layer have spent the same number of visits. Each layer is split
// into buckets by the number of dead points (stranded above both main groups); each bucket keeps its best W states by
//   V = T + (height still to come off the alive points down to the lower main level)
//         + 2 * sum over future dance sits of the alive points      (ideal two-group dance, 2 floor units per sit)
//         + wo * (visits left on the other side of each pair that the 1-unit roll can still use, parity aware)
//         - lfix * (dance squares stuck in the wrong group for a checkerboard)
// In the roll every sit on X' moves its opposite X to the other group, so a dance square in the wrong group needs an odd
// number of sits on its opposite, one in the right group an even number.
// usage: xbeam --tour FILE --k0 K [--W 5000] [--threads 16] [--wo 22] [--lfix 120] [--free 3] [--dmax 6] [--out FILE]
#include "rule.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
using rule::Mv;
static double WO = 22, LFIX = 120, LISO = 0, NOISE = 0, LBAL = 0; static int BLATE = 4, FREEK = 3, DMAX = 6, THREADS = 16, NB = 34; static size_t W = 5000;
static uint64_t ADJM[64]; static uint64_t FINZ = 0; static double HOP = 110, FINP = 400;
static bool SMASK[64]; static int NADJ[64], ADJ[64][4];
static void init_masks() {
  for (int i = 0; i < 64; i++) { SMASK[i] = false; NADJ[i] = 0; int x = i % 8, y = i / 8;
    const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
    for (int k = 0; k < 4; k++) { int X = x + dx[k], Y = y + dy[k]; if (X >= 0 && X < 8 && Y >= 0 && Y < 8) ADJ[i][NADJ[i]++] = X + 8 * Y; } }
  for (const char* q : {"a2","a3","a4","a5","a6","a7","a8","b2","b3","b4","b5","b6","b7","b8","c3","c4","c5","c6","c7","c8","d3","d4","d5","d6","d7","d8","e7","e8","f7","f8","g8"})
    SMASK[(q[0] - 'a') + 8 * (q[1] - '1')] = true;
  for (int i = 0; i < 64; i++) { ADJM[i] = 0; for (int k = 0; k < NADJ[i]; k++) ADJM[i] |= 1ULL << ADJ[i][k]; }
  for (const char* q : {"f8", "g8", "h7", "h6"}) FINZ |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1'));
}
// a state plus the shift sets of its unpinned free sinks: a free sink on group G stays unpinned while the knight only visits
// squares of G; the first jump to a square outside G pins it (a longer wait would break that jump)
static const int NP = 3;
struct XS { S s; uint64_t pd[NP]; };
static inline bool xapply(XS& c, int d, int q) {
  int p = c.s.pos; bool lvl = c.s.alt[q] == c.s.alt[p] && q != 63 - p; uint64_t g = 0;
  if (d > 0 && lvl) { int a = c.s.alt[p]; for (int i = 0; i < 64; i++) if (c.s.alt[i] == a && i != 63 - p) g |= 1ULL << i; }
  apply_move(c.s, d, q);
  int k = 0; uint64_t bit = 1ULL << q; uint64_t o[NP + 1];
  for (int i = 0; i < NP; i++) if (c.pd[i] & bit) o[k++] = c.pd[i];
  if (g && (g & bit)) { if (k >= NP) return false; bool dup = false; for (int i = 0; i < k; i++) if (o[i] == g) dup = true; if (!dup) o[k++] = g; }
  for (int i = 0; i < NP; i++) c.pd[i] = i < k ? o[i] : 0;
  return true;
}
static inline int npend(const XS& c) { int k = 0; for (int i = 0; i < NP; i++) if (c.pd[i]) k++; return k; }
struct Ev { double v; int dead; };
static inline uint64_t nbrs(uint64_t m) {  // 4-neighbours of a set of squares
  const uint64_t FA = 0x0101010101010101ULL, FH = 0x8080808080808080ULL;
  return ((m & ~FH) << 1) | ((m & ~FA) >> 1) | (m << 8) | (m >> 8); }
// max b-matching between the two colours of the dance squares: node capacity c, edges between orthogonal neighbours
static inline int bflow(uint64_t set, const int* c) {
  const uint64_t DARK = 0xAA55AA55AA55AA55ULL;  // squares with (x + y) even
  uint64_t L = set & DARK, R = set & ~DARK; int capR[64], capL[64]; int fl[64][4]; int f = 0;
  for (uint64_t m = L; m; m &= m - 1) { int x = __builtin_ctzll(m); capL[x] = c[x]; for (int k = 0; k < 4; k++) fl[x][k] = 0; }
  for (uint64_t m = R; m; m &= m - 1) { int x = __builtin_ctzll(m); capR[x] = c[x]; }
  // greedy, squares with the fewest neighbours first
  for (int dg = 1; dg <= 4; dg++) for (uint64_t m = L; m; m &= m - 1) { int x = __builtin_ctzll(m); if (__builtin_popcountll(ADJM[x] & R) != dg) continue;
    for (int k = 0; k < NADJ[x] && capL[x] > 0; k++) { int y = ADJ[x][k]; if (!(R >> y & 1) || capR[y] <= 0) continue; int t = min(capL[x], capR[y]); fl[x][k] += t; capL[x] -= t; capR[y] -= t; f += t; } }
  // augment by BFS
  for (uint64_t m = L; m; m &= m - 1) { int x0 = __builtin_ctzll(m);
    while (capL[x0] > 0) {
      int8_t pr[64], pl[64]; uint64_t seenL = 1ULL << x0, seenR = 0; int qu[64], qh = 0, qt = 0; qu[qt++] = x0; int end = -1;
      while (qh < qt && end < 0) { int x = qu[qh++];
        for (int k = 0; k < NADJ[x]; k++) { int y = ADJ[x][k]; if (!(R >> y & 1) || (seenR >> y & 1)) continue; seenR |= 1ULL << y; pr[y] = (int8_t)x; if (capR[y] > 0) { end = y; break; }
          for (int j = 0; j < NADJ[y]; j++) { int z = ADJ[y][j]; if (!(L >> z & 1) || (seenL >> z & 1)) continue; int kk = 0; while (ADJ[z][kk] != y) kk++; if (fl[z][kk] > 0) { seenL |= 1ULL << z; pl[z] = (int8_t)y; qu[qt++] = z; } } } }
      if (end < 0) break;
      int y = end; capR[y]--; for (;;) { int x = pr[y]; int kk = 0; while (ADJ[x][kk] != y) kk++; fl[x][kk]++; if (x == x0) break; int y2 = pl[x]; kk = 0; while (ADJ[x][kk] != y2) kk++; fl[x][kk]--; y = y2; }
      capL[x0]--; f++; } }
  return f;
}
static inline Ev evalS(const S& s) {
  // main levels: the most populous level and the most populous one within 3 of it
  int lo = 1 << 20, hi = -(1 << 20); for (int i = 0; i < 64; i++) { int a = s.alt[i]; if (a < lo) lo = a; if (a > hi) hi = a; }
  static thread_local int cnt[1024]; int span = hi - lo + 1; if (span > 1000) return {-1e9, 0};
  memset(cnt, 0, sizeof(int) * (span + 8)); for (int i = 0; i < 64; i++) cnt[s.alt[i] - lo + 3]++;
  int m = 3; for (int k = 3; k < span + 3; k++) if (cnt[k] > cnt[m]) m = k;
  int m2 = -1; for (int k = max(0, m - 3); k <= m + 3 && k < span + 6; k++) if (k != m && cnt[k] > 0 && (m2 < 0 || cnt[k] > cnt[m2])) m2 = k;
  int A = m + lo - 3, B = m2 < 0 ? A : m2 + lo - 3; int u = max(A, B), l = min(A, B);
  int alive = 0; long long hsum = 0; bool al[64];
  for (int i = 0; i < 64; i++) { al[i] = s.alt[i] <= u; if (al[i]) { alive++; hsum += s.alt[i] - l; } }
  int c[64]; for (int i = 0; i < 64; i++) c[i] = 3 - s.vis[i]; c[s.pos]++; c[A1] = c[H8] = 0;
  struct PR { int8_t x, cx, cy, sg; bool open; } P[32]; int np = 0; double og[2] = {0, 0};
  int deadc = 64 - alive; bool late = deadc >= BLATE; double wo = late ? 0 : deadc >= BLATE - 1 ? WO * 0.5 : WO;  // in the dance the other sides' visits are worthless and wrong squares stay wrong
  for (int i = 1; i < 32; i++) { int o = 63 - i; int x, y;  // x: dance side, y: other side
    if (!al[i] && !al[o]) continue;
    bool open = !(al[i] && al[o]);
    if (open) { x = al[i] ? i : o; y = 63 - x; }
    else if (c[i] != c[o]) { x = c[i] > c[o] ? i : o; y = 63 - x; }
    else { x = SMASK[i] ? i : o; y = 63 - x; }
    int cx = c[x]; if (cx <= 0) continue;
    int g = s.alt[x] == u ? 1 : s.alt[x] == l ? 0 : -1; int chi = ((x % 8) + (x / 8)) & 1; int sg = g < 0 ? -1 : (g ^ chi);
    int cy = open ? 0 : c[y];
    P[np++] = {(int8_t)x, (int8_t)cx, (int8_t)cy, (int8_t)sg, open};
    // value of the other side's visits in the roll, for both orientations of the final checkerboard
    if (open) { if (sg < 0) { og[0] -= LFIX * cx / 3.0; og[1] -= LFIX * cx / 3.0; } else og[sg ^ 1] -= LFIX * cx / 3.0; }
    else if (sg < 0) { og[0] += wo * cy; og[1] += wo * cy; }
    else { og[sg] += wo * (cy & ~1); og[sg ^ 1] += (cy == 0 || late) ? -LFIX * cx / 3.0 : wo * (cy == 2 ? 1 : cy); }
  }
  int so = og[1] > og[0] ? 1 : 0;
  // dance squares usable in orientation so
  uint64_t set = 0; int nopen = 0, mm[4] = {0, 0, 0, 0}, tot = 0, npairs = 0;
  for (int k = 0; k < np; k++) { auto& q = P[k]; npairs++; if (q.open) nopen += q.cx; else mm[min<int>(q.cx, 3)]++; tot += q.cx;
    bool wrong = q.sg >= 0 && q.sg != so && (q.open || q.cy == 0 || late); if (!wrong) set |= 1ULL << q.x; }
  double D = (double)nopen * alive; int i0 = 0;
  for (int cc = 3; cc >= 1; cc--) { int mk = mm[cc]; D += cc * ((double)mk * alive - ((double)(i0 + 1 + i0 + mk) * mk) / 2); i0 += mk; }
  double v = s.T + hsum + 2 * D + og[so];
  double tail = 2.0 * max(8, alive - i0);  // value of the last dance sits
  // the dance alternates between the colours along orthogonal steps: visits beyond the b-matching are lost
  int usable = 0; for (uint64_t m = set; m; m &= m - 1) usable += c[__builtin_ctzll(m)];
  int f = bflow(set, c); int sits = min(usable, 2 * f + 1); v -= tail * (usable - sits);
  // disconnected parts of the dance region cost a hop each (or are lost)
  uint64_t rest = set, start = (1ULL << s.pos) | nbrs(1ULL << s.pos); uint64_t comp = start & set; bool first = true; int bestc = 0; double hop = 0;
  if (!comp) first = false;
  while (rest) { if (!first) comp = rest & -rest; for (;;) { uint64_t n2 = (comp | nbrs(comp)) & set; if (n2 == comp) break; comp = n2; }
    int cs = 0; for (uint64_t m = comp & rest; m; m &= m - 1) cs += c[__builtin_ctzll(m)];
    if (first) { first = false; bestc = cs; } else { if (bestc == 0) { bestc = cs; hop += (start & set) ? 0 : 0; } else hop += min(HOP, tail * min(cs, bestc)); bestc = max(bestc, cs); }
    rest &= ~comp; }
  v -= hop;
  if (!(set & FINZ) && !((1ULL << s.pos) & (FINZ | nbrs(FINZ)))) v -= FINP;
  return {v, 64 - alive};
}
struct Cand { float f; int par; uint64_t h; int16_t d; uint8_t q, b; };
struct Rec { int par; int16_t d; uint8_t q; };
static inline uint64_t mix(uint64_t x) { x ^= x >> 31; x *= 0x7fb5d329728ea185ULL; x ^= x >> 27; x *= 0x81dadef4bc2dd44dULL; x ^= x >> 33; return x; }
static inline uint64_t keyS(const S& s) { return mix(hashS(s)); }
static inline uint64_t keyX(const XS& c) { uint64_t h = hashS(c.s); for (int i = 0; i < NP; i++) h = mix(h ^ (c.pd[i] + 0x9e3779b97f4a7c15ULL * (i + 1))); return h; }
static void gen(const S& s, vector<pair<int, int>>& mv) {
  pinned_moves(s, 3, false, mv);
  size_t k = 0; for (size_t i = 0; i < mv.size(); i++) if (mv[i].first <= DMAX) mv[k++] = mv[i]; mv.resize(k);
  size_t n0 = mv.size();
  for (size_t i = 0; i < n0; i++) { int q = mv[i].second; if (mv[i].first == 0 && s.alt[q] == s.alt[s.pos]) for (int d = 1; d <= FREEK; d++) mv.push_back({d, q}); }
}
int main(int argc, char** argv) {
  init_board(); init_masks(); rule::rinit(); string tour, out = "xbeam_out.txt"; vector<int> K0{50}; int maxd = 192; uint64_t seed = 1; bool verbose = false; string mask;
  for (int a = 1; a < argc; a++) { string s = argv[a]; auto nx = [&]() { return string(argv[++a]); };
    if (s == "--tour") tour = nx(); else if (s == "--k0") K0[0] = stoi(nx()); else if (s == "--W") W = stoul(nx()); else if (s == "--threads") THREADS = stoi(nx());
    else if (s == "--wo") WO = stod(nx()); else if (s == "--lfix") LFIX = stod(nx()); else if (s == "--free") FREEK = stoi(nx()); else if (s == "--dmax") DMAX = stoi(nx());
    else if (s == "--out") out = nx(); else if (s == "--noise") NOISE = stod(nx()); else if (s == "--seed") seed = stoull(nx()); else if (s == "--lbal") LBAL = stod(nx()); else if (s == "--hop") HOP = stod(nx()); else if (s == "--blate") BLATE = stoi(nx()); else if (s == "--finp") FINP = stod(nx()); else if (s == "-v") verbose = true; }
  auto tours = rule::load(tour); if (tours.empty()) { printf("no tour\n"); return 1; }
  if (getenv("VTRACE")) { XS s; s.s = start_state(); for (int i = 0; i < NP; i++) s.pd[i] = 0; double pv = 0; int i = 0;
    for (auto& m : tours[0]) { int p = s.s.pos, T0 = s.s.T; xapply(s, m.d, m.q); if (m.q == H8) break; Ev e = evalS(s.s); i++;
      if (i >= K0[0]) printf("%3d %s->%s d %d w %3d T %d V %.0f (%+.0f) dead %d\n", i, nm(p).c_str(), nm(m.q).c_str(), m.d, s.s.T - T0, s.s.T, e.v, e.v - pv, e.dead); pv = e.v; }
    return 0; }
  long long refT = rule::replay(tours[0]);
  vector<XS> cur; vector<vector<Mv>> prefixes;
  { std::unordered_set<uint64_t> seen;
    for (auto& X : tours) { if ((int)X.size() <= K0[0]) continue; XS s; s.s = start_state(); for (int i = 0; i < NP; i++) s.pd[i] = 0; for (int i = 0; i < K0[0]; i++) xapply(s, X[i].d, X[i].q);
      if (!seen.insert(keyX(s)).second) continue; cur.push_back(s); prefixes.emplace_back(X.begin(), X.begin() + K0[0]); } }
  printf("%zu start states at move %d, reference T %lld, V(start) %.0f\n", cur.size(), K0[0], refT, evalS(cur[0].s).v); fflush(stdout);
  vector<vector<Rec>> layers; auto t0 = std::chrono::steady_clock::now();
  auto el = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  struct Fin { int T, layer, idx; int16_t d; }; vector<Fin> fins; std::mutex mu; int bestT = 0;
  // reference track: V of the reference tour's own states and whether they are in the beam
  vector<XS> ref; { XS s; s.s = start_state(); for (int i = 0; i < NP; i++) s.pd[i] = 0; ref.push_back(s); for (auto& m : tours[0]) { xapply(s, m.d, m.q); ref.push_back(s); } }
  for (int depth = K0[0]; depth < maxd && !cur.empty(); depth++) {
    int n = (int)cur.size(), nt = min(THREADS, max(1, n / 64 + 1));
    vector<vector<vector<Cand>>> loc(nt, vector<vector<Cand>>(NB)); vector<vector<Fin>> lf(nt);
    std::atomic<int> nxt{0};
    auto work = [&](int th) {
      vector<pair<int, int>> mv; auto& L = loc[th]; vector<float> thr(NB, -1e30f); std::mt19937_64 rg(seed * 1000003 + depth * 131 + th);
      for (;;) { int a = nxt.fetch_add(64); if (a >= n) break; int b = min(n, a + 64);
        for (int i = a; i < b; i++) { const XS& xs = cur[i]; const S& s = xs.s;
          int t = rule::TYPR[s.pos][H8];
          bool pok = true; for (int z = 0; z < NP; z++) if (xs.pd[z] >> H8 & 1) pok = false;
          if (t >= 0 && pok) { int diff = s.alt[H8] - s.alt[s.pos]; int nn = group_n(s, s.pos);
            if (diff == 0) { if (t == 0) lf[th].push_back({s.T, depth, i, 0}); }
            else for (int dz : {-2, -1, 0, 1, 2}) { if (!legal_dz(t, dz)) continue; int d = dz - diff; if (d < 0) continue; int T = s.T + d * nn; if (T > bestT - 200) lf[th].push_back({T, depth, i, (int16_t)d}); } }
          gen(s, mv);
          for (auto& [d, q] : mv) { XS c = xs; if (!xapply(c, d, q)) continue; Ev e = evalS(c.s); if (e.v < -1e8) continue;
            float f = (float)(e.v + (NOISE > 0 ? NOISE * (double)(rg() % 1000) / 1000.0 : 0)); int bk = min(e.dead, NB - 1); if (f <= thr[bk]) continue;
            auto& v = L[bk]; v.push_back({f, i, keyX(c), (int16_t)d, (uint8_t)q, (uint8_t)bk});
            if (v.size() >= 6 * W) { std::nth_element(v.begin(), v.begin() + 3 * W, v.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; }); thr[bk] = max(thr[bk], v[3 * W].f); v.resize(3 * W); }
          } } } };
    vector<std::thread> tv; for (int t = 0; t < nt; t++) tv.emplace_back(work, t); for (auto& t : tv) t.join();
    for (auto& v : lf) for (auto& f : v) { if (f.T > bestT) { bestT = f.T; } fins.push_back(f); }
    if (fins.size() > 200000) { std::nth_element(fins.begin(), fins.begin() + 20000, fins.end(), [](const Fin& a, const Fin& b) { return a.T > b.T; }); fins.resize(20000); }
    // merge buckets
    vector<vector<Cand>> sel(NB); std::atomic<int> bn{0};
    auto mergeB = [&]() { for (;;) { int b = bn.fetch_add(1); if (b >= NB) break; vector<Cand> v; size_t tot = 0; for (auto& L : loc) tot += L[b].size(); if (!tot) continue; v.reserve(tot);
        for (auto& L : loc) { v.insert(v.end(), L[b].begin(), L[b].end()); vector<Cand>().swap(L[b]); }
        size_t keep = min(v.size(), 4 * W); if (v.size() > keep) { std::nth_element(v.begin(), v.begin() + keep, v.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; }); v.resize(keep); }
        std::sort(v.begin(), v.end(), [](const Cand& x, const Cand& y) { return x.f > y.f; });
        std::unordered_set<uint64_t> seen; seen.reserve(2 * W); for (auto& c : v) { if (sel[b].size() >= W) break; if (seen.insert(c.h).second) sel[b].push_back(c); } } };
    tv.clear(); for (int t = 0; t < min(THREADS, NB); t++) tv.emplace_back(mergeB); for (auto& t : tv) t.join();
    vector<Cand> all; for (auto& v : sel) all.insert(all.end(), v.begin(), v.end());
    vector<XS> nx(all.size()); vector<Rec> rec(all.size()); std::atomic<size_t> ai{0};
    auto build = [&]() { for (;;) { size_t a = ai.fetch_add(256); if (a >= all.size()) break; for (size_t i = a; i < min(all.size(), a + 256); i++) { nx[i] = cur[all[i].par]; xapply(nx[i], all[i].d, all[i].q); rec[i] = {all[i].par, all[i].d, all[i].q}; } } };
    tv.clear(); for (int t = 0; t < nt; t++) tv.emplace_back(build); for (auto& t : tv) t.join();
    if (verbose || depth % 10 == 0) { float bf = -1e30f; int bb = 0; for (int b = 0; b < NB; b++) if (!sel[b].empty() && sel[b][0].f > bf) { bf = sel[b][0].f; bb = b; }
      string rs; if (depth + 1 < (int)ref.size()) { Ev e = evalS(ref[depth + 1].s); uint64_t h = keyX(ref[depth + 1]); int rk = -1; int b = min(e.dead, NB - 1); for (size_t i = 0; i < sel[b].size(); i++) if (sel[b][i].h == h) { rk = (int)i; break; }
        char z[128]; snprintf(z, sizeof z, " | ref V %.0f dead %d rank %d of %zu (top %.0f)", e.v, e.dead, rk, sel[b].size(), sel[b].empty() ? 0.0 : sel[b][0].f); rs = z; }
      printf("[%.0fs] depth %d: %zu states, top V %.0f (dead %d), best finish %d%s\n", el(), depth + 1, all.size(), bf, bb, bestT, rs.c_str()); fflush(stdout); }
    layers.push_back(std::move(rec)); cur.swap(nx);
  }
  std::sort(fins.begin(), fins.end(), [](const Fin& a, const Fin& b) { return a.T > b.T; });
  FILE* fo = fopen(out.c_str(), "w"); int ok = 0, tried = 0; long long best = 0;
  for (auto& f : fins) { if (tried >= 400 || ok >= 20) break; tried++;
    vector<Mv> tail; tail.push_back({f.d, H8}); int L = f.layer - K0[0], idx = f.idx; while (L > 0) { auto& r = layers[L - 1][idx]; tail.push_back({r.d, r.q}); idx = r.par; L--; }
    vector<Mv> X = prefixes[idx]; for (int k = (int)tail.size() - 1; k >= 0; k--) X.push_back(tail[k]);
    long long T = rule::replay(X); if (T != f.T) { printf("MISMATCH %lld vs %d\n", T, f.T); continue; }
    if (!rule::gt_ok(X)) continue;
    if (!ok) { best = T; printf("BEST %lld (gt ok, candidate %d), %zu moves\n", T, tried, X.size()); }
    ok++; fprintf(fo, "%lld\n%s\n", T, rule::fmt(X).c_str()); }
  fclose(fo); printf("done in %.0fs: best %lld (ref %lld), raw best finish %d\n", el(), best, refT, fins.empty() ? 0 : fins[0].T);
}
