// mitm (2026-12-25): meet-in-the-middle search for the merge ("roll") phase between a gathered board and the dance.
//
// Model: every live square is on one of two levels, so a board is a 64-bit mask (bit = upper group U) plus visit counts.
//   mode A: L = 0, U = 1.   mode B: L = 0, U = 2, waiting square(s) at 1 (counted as U).   mode C: L = 0, U = 2.
//   hop     no wait; knight move inside the own group, or to the other group (A: two-step jump, B and C: neighbour)
//   I       mode A, knight on L, opposite x on L: sink 1, x stays behind as the waiting square                     -> B
//   II      mode B or C, knight on U, opposite x on L: sink 1, U meets the waiting square, x rises and joins U     -> A
//   swap    knight on U at a dance square x (or a free square): the groups change roles; its opposite y stays behind, either for
//           good (y is finished) or as a "stray" 1 or 2 above the new U:  A: sink 3 -> C or 2 -> A;  C: sink 4 -> C or 3 -> A
//   recover the knight visits the stray y and sinks it alone: y and x both end up in U
// A merge ends when all dance squares are in checkerboard order and the knight arrives on one of them in U; the dance itself is left to
// build/vbeam (--cpool). Value in steps of 8 minutes: 4 per unit of depth, minus the dance minutes lost by a visit used on a dance square.
// Forward layers start at the tour's board after its first a moves, backward layers at all finished checkerboards. Both sides keep their
// best states by an upper bound (visits left, needed parity of every dance square, number of swaps); states meet when mask, knight and
// mode are equal and no square is visited more than three times. Every merge printed was replayed with the real rules.
// usage: mitm TOUR.txt a [--line N] [--W 3000000] [--i0 22] [--jmax 30] [--threads 12] [--out FILE] [--rho 0.5] [--rho2 R] [--keep 4000] [--xs "a2 a3 .."] [--fmin F]
#include "rule.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
using rule::Mv;
typedef uint64_t u64;
enum { MA = 0, MB = 1, MC = 2 };
struct St { u64 g, d0, d1; uint8_t pos, mode, pend, un, F, str, sh, act; };
static_assert(sizeof(St) == 32, "state size");
struct Cand { u64 h; St s; };
static u64 KN_[64], NB_[64], TW_[64];
static u64 KS = ~0ULL;  /* swap squares whose opposite may be left for good */
static u64 C0, C1, OT, SW, XS;  // capacity bits, squares that may do I / II sits, swap squares, dance squares
static u64 G0, RG0, TGT[2], RTGT[2]; static int P0, PEND0, MODE0, COSTK[64], COSTR[64];  /* dance value lost by a swap on x (8 minutes): K its opposite is lost early, R it is recovered */
static int CT[8][4][4];  // sits possible: [runs][case: 0 L->U 1 L->L 2 U->U 3 U->L][visits left]
static int THREADS = 12, FMIN = 0; static double t00; static const int OFF = 80; static int SWNET = 3;
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#define PC __builtin_popcountll
static inline u64 rev64(u64 x) { x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1); x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2); x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4); return __builtin_bswap64(x); }
static inline u64 mix(u64 x) { x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; return x; }
static inline u64 key(const St& s) { return mix(s.g * 0x9e3779b97f4a7c15ULL + ((u64)s.pos << 24 | (u64)s.mode << 16 | (u64)s.str << 8 | s.sh)); }  // junction key
static inline u64 full(const St& s, bool fw = true) { return mix(key(s) ^ mix(s.d0 * 0xa0761d6478bd642fULL + s.d1 * 0xe7037ed1a0b428dbULL + (fw ? s.pend : 0))); }
static inline u64 lt_cap(u64 d0, u64 d1) { return (~d1 & C1) | (~(d1 ^ C1) & ~d0 & C0); }
static inline void inc(u64& d0, u64& d1, u64 b) { d1 ^= d0 & b; d0 ^= b; }
static int cmax(int startU, int targetU, int l, int K) {
  if (startU) { if (K == 1) return targetU ? 0 : -1; return cmax(0, targetU, l, K - 1); }
  int lim = targetU ? K : K - 1, c = min(l, lim); if ((c ^ lim) & 1) c--; return c >= 0 ? c : -1;
}
// upper bound on the value still to come: start mask -> target mask (both reversed: bit o tells the group of 63 - o), visits left l0 / l1;
// parity: -1 any number of swaps, 0 / 1 even / odd; str: stray square whose pair is left out of the parity check
static inline int bound(u64 rs, u64 rt, u64 l0, u64 l1, int parity, int str) {
  u64 con = OT & rev64(XS), un = OT & ~con; int extra = 0;
  if (str < 64) { u64 b = 1ULL << str; con &= ~b; un &= ~b; extra = (int)((l0 >> str & 1) + 2 * (l1 >> str & 1)); extra = extra > 0 ? extra - 1 : 0; }
  u64 L[4] = {~l1 & ~l0, ~l1 & l0, l1 & ~l0, l1 & l0}; u64 cs[4] = {con & ~rs & rt, con & ~rs & ~rt, con & rs & rt, con & rs & ~rt}; int cnt[4][4], cu[4];
  for (int a = 0; a < 4; a++) for (int l = 0; l < 4; l++) cnt[a][l] = PC(cs[a] & L[l]);
  for (int l = 0; l < 4; l++) cu[l] = PC(un & L[l]);
  int best = -1;
  for (int K = parity > 0 ? 2 : 1; K <= 7; K += parity < 0 ? 1 : 2) { int v = 0; bool ok = true;
    for (int a = 0; a < 4 && ok; a++) for (int l = 0; l < 4; l++) if (cnt[a][l]) { if (CT[K][a][l] < 0) { ok = false; break; } v += cnt[a][l] * CT[K][a][l]; }
    if (!ok) continue; for (int l = 1; l < 4; l++) v += cu[l] * min(l, K); best = max(best, 4 * (v + extra) + SWNET * (K - 1)); }
  return best;
}
static inline int boundF(const St& s) {
  u64 l0 = C0 ^ s.d0, l1 = C1 ^ s.d1 ^ (~C0 & s.d0); inc(l0, l1, 1ULL << s.pos); u64 r = rev64(s.g);
  int b = max(bound(r, RTGT[0], l0, l1, -1, s.str), bound(r, RTGT[1], l0, l1, -1, s.str)); return b < 0 ? -1 : s.un + b + 16;
}
static inline int boundB(const St& s) {
  u64 l0 = C0 ^ s.d0, l1 = C1 ^ s.d1 ^ (~C0 & s.d0); inc(l0, l1, 1ULL << P0);
  int b = bound(RG0, rev64(s.g), l0, l1, (int)((G0 ^ s.g) >> 63 & 1), s.str); return b < 0 ? -1 : s.un + b;
}
static inline void mk(St& n, const St& s, u64 g, u64 d0, u64 d1, int q, int mode, int pend, int du, int str, int sh, int act) {
  n.g = g; n.d0 = d0; n.d1 = d1; inc(n.d0, n.d1, 1ULL << q); n.pos = (uint8_t)q; n.mode = (uint8_t)mode; n.pend = (uint8_t)pend; n.un = (uint8_t)(s.un + du); n.F = 0; n.str = (uint8_t)str; n.sh = (uint8_t)sh; n.act = (uint8_t)act;
}
// jumps from the knight's square (on U or L after its sit) in the new situation; includes the jump to a stray
template <class E> static inline void jumps(const St& s, u64 g, int mode, int pend, int du, u64 d0, u64 d1, int str, int sh, int act, E&& emit) {
  int p = s.pos; bool u = g >> p & 1; u64 same = u ? g : ~g, av = lt_cap(d0, d1); u64 t = ((KN_[p] & same) | ((mode == MA ? TW_[p] : NB_[p]) & ~same)) & av;
  t &= ~XS | (mode != MB && str > 63 ? g : 0); if (pend < 64) t &= ~(1ULL << pend); St n;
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
  bool xs = XS & pb; if (!xs) jumps(s, s.g, s.mode, s.pend, 0, s.d0, s.d1, s.str, s.sh, 0, emit);
  if (OT & pb) {
    if (s.mode == MA && !pu && !ou) jumps(s, s.g | ob, MB, o, 4, s.d0, s.d1, s.str, s.sh, 1, emit);
    if (s.mode != MA && pu && !ou && !(s.str < 64 && s.sh == 2)) jumps(s, s.g | ob, MA, 255, 4, s.d0, s.d1, s.str, s.str < 64 ? s.sh + 1 : 0, 1, emit);
  }
  if ((SW & pb) && pu && s.mode != MB && s.str > 63) { int c = COSTK[p], r = COSTR[p]; u64 k0 = (s.d0 & ~ob) | (C0 & ob), k1 = (s.d1 & ~ob) | (C1 & ob);
    if (!(KS & pb)) {} else if (s.mode == MA) { jumps(s, ~s.g, MC, 255, 12 - c, k0, k1, 255, 0, 3, emit); jumps(s, ~s.g, MA, 255, 8 - c, k0, k1, 255, 0, 2, emit); }
    else { jumps(s, ~s.g, MC, 255, 16 - c, k0, k1, 255, 0, 4, emit); jumps(s, ~s.g, MA, 255, 12 - c, k0, k1, 255, 0, 3, emit); }
    if (xs && ou && (lt_cap(s.d0, s.d1) & ob)) {  // keep the opposite as a stray
      if (s.mode == MA) { jumps(s, ~s.g, MC, 255, 12 - r, s.d0, s.d1, o, 1, 3, emit); jumps(s, ~s.g, MA, 255, 8 - r, s.d0, s.d1, o, 1, 2, emit); }
      else { jumps(s, ~s.g, MC, 255, 16 - r, s.d0, s.d1, o, 2, 4, emit); jumps(s, ~s.g, MA, 255, 12 - r, s.d0, s.d1, o, 2, 3, emit); } } }
}
template <class E> static inline void bwd(const St& b, E&& emit) {
  int q = b.pos; u64 qb = 1ULL << q, g = b.g, d0 = b.d0, d1 = b.d1; inc(d0, d1, qb); u64 av = lt_cap(d0, d1); bool onstr = b.str == q; u64 cand;
  auto put = [&](int p, u64 g2, int mode, int du, int str, int sh) { St n; n.g = g2; n.d0 = d0; n.d1 = d1; n.pos = (uint8_t)p; n.mode = (uint8_t)mode; n.pend = b.pend; n.un = (uint8_t)(b.un + du); n.F = 0; n.str = (uint8_t)str; n.sh = (uint8_t)sh; n.act = b.act; emit(n); };
  if (onstr) cand = ((b.sh == 1 ? TW_[q] : NB_[q]) & g) | (b.mode == MA && b.sh == 1 ? NB_[q] & ~g : 0);
  else { u64 same = (g & qb) ? g : ~g; cand = (KN_[q] & same) | ((b.mode == MA ? TW_[q] : NB_[q]) & ~same); }
  if (b.str < 64) cand &= ~(1ULL << b.str);
  for (u64 m = cand & av; m; m &= m - 1) { int p = __builtin_ctzll(m), o = 63 - p; u64 pb = 1ULL << p, ob = 1ULL << o; bool pu = g & pb, ou = g & ob, xs = XS & pb;
    if (!xs) put(p, g, b.mode, 0, b.str, b.sh);
    if (OT & pb) { if (b.mode == MB && !pu && ou) put(p, g & ~ob, MA, 4, b.str, b.sh);
      if (b.mode == MA && pu && ou && !(b.str < 64 && b.sh == 1)) { int sh = b.str < 64 ? b.sh - 1 : 0; put(p, g & ~ob, MB, 4, b.str, sh); put(p, g & ~ob, MC, 4, b.str, sh); } }
    if ((SW & pb) && !pu) { int c = COSTK[p], r = COSTR[p];
      if (b.str > 63 && (KS & pb) && !((d0 | d1) & ob)) { if (b.mode == MC) { put(p, ~g, MA, 12 - c, 255, 0); put(p, ~g, MC, 16 - c, 255, 0); } if (b.mode == MA) { put(p, ~g, MA, 8 - c, 255, 0); put(p, ~g, MC, 12 - c, 255, 0); } }
      if (xs && b.str == o && !ou) { if (b.mode == MC && b.sh == 1) put(p, ~g, MA, 12 - r, 255, 0); if (b.mode == MA && b.sh == 1) put(p, ~g, MA, 8 - r, 255, 0); if (b.mode == MC && b.sh == 2) put(p, ~g, MC, 16 - r, 255, 0); if (b.mode == MA && b.sh == 2) put(p, ~g, MC, 12 - r, 255, 0); } }
    if (b.str > 63 && !onstr && !xs && pu && ou && (XS & SW & ob)) { u64 g2 = g & ~(pb | ob);  // p was a stray and was sunk onto U
      if (b.mode == MA) put(p, g2, MA, 0, p, 1); if (b.mode == MB) { put(p, g2, MC, 0, p, 1); put(p, g2, MB, 0, p, 2); } if (b.mode == MC) put(p, g2, MC, 0, p, 2); } }
  if (b.str > 63 && b.mode == MB) for (u64 m = TW_[q] & av & g & ~XS; m; m &= m - 1) { int p = __builtin_ctzll(m), o = 63 - p; u64 pb = 1ULL << p, ob = 1ULL << o; if ((g & ob) && (XS & SW & ob)) put(p, g & ~(pb | ob), MC, 0, p, 1); }  // p was sunk to the middle
  if (b.str < 64 && !onstr) { int p = b.str; u64 pb = 1ULL << p; bool u = g & qb; u64 way = u ? (b.sh == 1 ? TW_[q] : NB_[q]) : (b.mode == MA && b.sh == 1 ? NB_[q] : 0); if (way & pb & av) put(p, g, b.mode, 0, p, b.sh); }  // passed over the stray
}
template <class F> static void par(size_t n, size_t grain, F&& f) {
  std::atomic<size_t> nx{0}; vector<std::thread> th; int T = n <= grain ? 1 : THREADS;
  for (int t = 0; t < T; t++) th.emplace_back([&, t] { for (;;) { size_t a = nx.fetch_add(grain); if (a >= n) break; f(t, a, min(n, a + grain)); } });
  for (auto& x : th) x.join();
}
static const int NPART = 2048; static bool CUT = false; static double RHO = 0.5, RHO2 = -1;
// one layer: expand all states of X and keep about W of them, ranked by value so far + rho * potential (ties at random); with --rho2 half
// of the places go to a second ranking
template <bool FW> static vector<St> layer(const vector<St>& X, size_t W, u64 salt, const char* tag, int depth) {
  auto ex = [&](const St& s, auto&& emit) { if (FW) fwd(s, emit); else bwd(s, emit); }; auto bd = [&](const St& s) { return FW ? boundF(s) : boundB(s); };
  const int NR = RHO2 >= 0 ? 2 : 1; double rh[2] = {RHO, RHO2}; auto score = [&](const St& n, int F, int r) { return min(2047, max(0, (int)(4 * (n.un + rh[r] * (F - n.un))))); };
  size_t step = max<size_t>(1, X.size() / 400000), ns = (X.size() + step - 1) / step; vector<vector<double>> hist(THREADS, vector<double>(2 * 2048, 0.0));
  par(ns, 2000, [&](int t, size_t a, size_t b) { for (size_t i = a; i < b; i++) ex(X[i * step], [&](const St& n) { int F = bd(n); if (F >= FMIN) for (int r = 0; r < NR; r++) hist[t][r * 2048 + score(n, F, r)] += (double)step; }); });
  double tot0 = 0; int thr[2] = {0, 0}; double fr[2] = {1, 1}; int hi[2] = {0, 0}; bool all = true; char info[160] = "";
  for (int r = 0; r < NR; r++) { vector<double> H(2048, 0.0); for (auto& h : hist) for (int i = 0; i < 2048; i++) H[i] += h[r * 2048 + i]; double tot = 0; for (double x : H) tot += x; tot0 = tot; double q = 1.8 * (double)W / NR; for (int i = 0; i < 2048; i++) if (H[i] > 0) hi[r] = i;
    if (tot <= 1.8 * (double)W) continue; all = false; double got = 0; for (int i = 2047; i >= 0; i--) { if (got + H[i] <= q) { got += H[i]; continue; } thr[r] = i; fr[r] = (q - got) / H[i]; break; } }
  if (!all) CUT = true; snprintf(info, sizeof info, "candidates %.1fM, score up to %.1f, cut at %.1f", tot0 / 1e6, hi[0] / 4.0 - OFF, thr[0] / 4.0 - OFF);
  vector<vector<vector<Cand>>> buf(THREADS, vector<vector<Cand>>(NPART));
  par(X.size(), 4096, [&](int t, size_t a, size_t e) { auto& B = buf[t]; for (size_t i = a; i < e; i++) ex(X[i], [&](const St& n0) { int F = bd(n0); if (F < FMIN || F < 0) return; u64 h = full(n0, FW);
    if (!all) { double z = (double)(mix(h ^ salt) >> 11) * 0x1p-53; bool ok = false; for (int r = 0; r < NR; r++) { int sc = score(n0, F, r); if (sc > thr[r] || (sc == thr[r] && z < fr[r])) ok = true; } if (!ok) return; }
    St n = n0; n.F = (uint8_t)min(F, 255); B[h >> 53].push_back({h, n}); }); });
  vector<vector<St>> out(NPART);
  par(NPART, 1, [&](int, size_t a, size_t e) { for (size_t k = a; k < e; k++) { vector<Cand> v; size_t n = 0; for (auto& B : buf) n += B[k].size(); v.reserve(n); for (auto& B : buf) { v.insert(v.end(), B[k].begin(), B[k].end()); vector<Cand>().swap(B[k]); }
    std::sort(v.begin(), v.end(), [](const Cand& x, const Cand& y) { return x.h != y.h ? x.h < y.h : x.s.un > y.s.un; }); auto& o = out[k]; for (size_t i = 0; i < v.size(); i++) if (!i || v[i].h != v[i - 1].h) o.push_back(v[i].s); } });
  size_t tot = 0; vector<size_t> off(NPART + 1, 0); for (int k = 0; k < NPART; k++) { off[k] = tot; tot += out[k].size(); } off[NPART] = tot;
  vector<St> R(tot); par(NPART, 8, [&](int, size_t a, size_t e) { for (size_t k = a; k < e; k++) { std::copy(out[k].begin(), out[k].end(), R.begin() + off[k]); vector<St>().swap(out[k]); } });
  fprintf(stderr, "[%5.0fs] %s layer %d: %zu states%s | %s\n", now() - t00, tag, depth, tot, all ? " (complete)" : "", info);
  return R;
}
static inline bool within(const St& a, const St& b) { u64 gt = (a.d1 & ~b.d1) | (~(a.d1 ^ b.d1) & a.d0 & ~b.d0); return !gt; }  // visits of a <= visits of b
struct Rec { std::unordered_set<u64> bad; long long nodes = 0; };
// can the rest of a path (visits any = squares still to be visited, left moves) still reach mask goal and gain need?
static inline bool feasible(const St& s, u64 goal, u64 any, int left, int need) {
  if (need > 4 * left + 8) return false; u64 D = s.g ^ goal; if (D >> 63 & 1) D = ~D; u64 m = any | 1ULL << s.pos; if (s.str < 64) m |= 1ULL << s.str; return !(D & ~(m | rev64(m)) & ~1ULL);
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
struct Lev { int L, U, mode, pend; u64 g, strays; bool ok; };
static Lev levels(const S& s) {
  std::unordered_map<int, int> c; for (int i = 0; i < 64; i++) c[s.alt[i]]++; vector<pair<int, int>> v; for (auto& k : c) v.push_back({k.second, k.first}); std::sort(v.rbegin(), v.rend());
  Lev r; r.ok = false; if (v.size() < 2) return r; r.L = min(v[0].second, v[1].second); r.U = max(v[0].second, v[1].second); int sep = r.U - r.L; if (sep > 2) return r;
  r.mode = sep == 1 ? MA : MC; r.pend = 255; r.g = 0; r.strays = 0; int mid = 0, mi = -1;
  for (int i = 0; i < 64; i++) { int a = s.alt[i]; if (a == r.U) r.g |= 1ULL << i; else if (a != r.L) { if (sep == 2 && a == r.L + 1) { mid++; mi = i; } r.strays |= 1ULL << i; } }
  if (mid == 1) { r.mode = MB; r.pend = mi; r.g |= 1ULL << mi; r.strays &= ~(1ULL << mi); } else if (mid > 1) return r; r.ok = true; return r;
}
static string mstr(u64 m) { string s; for (; m; m &= m - 1) s += nm(__builtin_ctzll(m)) + " "; return s; }
int main(int argc, char** argv) {
  init_board(); rule::rinit(); t00 = now(); if (argc < 3) { printf("usage: mitm TOUR.txt a [options]\n"); return 1; }
  string fa = argv[1], outf = "mitm_out.txt", xsl, endl_; string ordl; int nend = 4; string yrl = "e4 e5 f5 f4 d3 c3"; int kmax = 99, trace = 0, rmax = 1; int a = atoi(argv[2]), line = 0; size_t W = 3000000; int i0 = 22, jmax = 30, xcap = 1; size_t keep = 4000;
  for (int i = 3; i < argc; i++) { string k = argv[i]; auto nx = [&] { return string(argv[++i]); }; if (k == "--W") W = (size_t)std::stod(nx()); else if (k == "--i0") i0 = std::stoi(nx()); else if (k == "--jmax") jmax = std::stoi(nx()); else if (k == "--threads") THREADS = std::stoi(nx()); else if (k == "--out") outf = nx(); else if (k == "--rho") RHO = std::stod(nx()); else if (k == "--rho2") RHO2 = std::stod(nx()); else if (k == "--keep") keep = std::stoul(nx()); else if (k == "--line") line = std::stoi(nx()); else if (k == "--xs") xsl = nx(); else if (k == "--fmin") FMIN = std::stoi(nx()); else if (k == "--xcap") xcap = std::stoi(nx()); else if (k == "--ends") endl_ = nx(); else if (k == "--kmax") kmax = std::stoi(nx()); else if (k == "--swnet") SWNET = std::stoi(nx()); else if (k == "--trace") trace = std::stoi(nx()); else if (k == "--yr") yrl = nx(); else if (k == "--ord") ordl = nx(); else if (k == "--nend") nend = std::stoi(nx()); else if (k == "--rmax") rmax = std::stoi(nx()); else { printf("unknown option %s\n", k.c_str()); return 1; } }
  for (int p = 0; p < 64; p++) { KN_[p] = NB_[p] = TW_[p] = 0; for (int k = 0; k < NBN[p]; k++) (NBT[p][k] == 0 ? KN_ : NBT[p][k] == 1 ? NB_ : TW_)[p] |= 1ULL << NBQ[p][k]; }
  for (int K = 1; K < 8; K++) for (int l = 0; l < 4; l++) { CT[K][0][l] = cmax(0, 1, l, K); CT[K][1][l] = cmax(0, 0, l, K); CT[K][2][l] = cmax(1, 1, l, K); CT[K][3][l] = cmax(1, 0, l, K); }
  auto TA = rule::load(fa); if ((int)TA.size() <= line) { printf("no tour\n"); return 1; } auto& XA = TA[line]; vector<S> sa; int Ta = rule::replay(XA, &sa); if (Ta < 0) { printf("illegal tour\n"); return 1; }
  const S& s0 = sa[a]; Lev l0 = levels(s0); XS = 0; int ord[64]; for (int& x : ord) x = 30;
  if (!xsl.empty()) { std::istringstream is(xsl); string q; while (is >> q) XS |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1')); }
  else { const S& z = sa.back(); int lo = 1 << 20; for (int i = 0; i < 64; i++) lo = min<int>(lo, z.alt[i]); for (int i = 1; i < 63; i++) if (z.alt[i] <= lo + 3 && z.alt[63 - i] > lo + 3) XS |= 1ULL << i; }
  { int k = 0; u64 seen = 0; const S* p = nullptr; for (size_t i = 0; i < sa.size(); i++) { if (p && i > 80) { int q = p->pos; if (sa[i].T - p->T >= 40 && (XS >> q & 1) && !(seen >> q & 1)) { seen |= 1ULL << q; ord[q] = ++k; } } p = &sa[i]; } }
  if (!ordl.empty()) { for (int& x : ord) x = 30; std::istringstream is(ordl); string q; int k = 0; while (is >> q) ord[(q[0] - 'a') + 8 * (q[1] - '1')] = ++k; }  /* planned order of the dance squares */
  for (int q = 0; q < 64; q++) { bool x = XS >> q & 1; COSTK[q] = x ? (int)std::lround((122.0 + 4 * ord[q]) / 8) : 22;  /* a square outside the dance that is left behind is missing in all 90 dance sits */ COSTR[q] = x ? (int)std::lround(2.0 * (64 - ord[q]) / 8) : 0; }
  printf("tour %d cut %d (knight %s, T %d) mode %c ok %d strays %s| %d dance squares: %s\n", Ta, a, nm(s0.pos).c_str(), s0.T, "ABC"[l0.mode], l0.ok, mstr(l0.strays).c_str(), PC(XS), mstr(XS).c_str());
  if (!l0.ok) { printf("cut not usable\n"); return 1; } if (l0.strays & XS) { printf("dance squares not in a group: %s\n", mstr(l0.strays & XS).c_str()); return 1; }
  P0 = s0.pos; G0 = l0.g; RG0 = rev64(G0); PEND0 = l0.pend; MODE0 = l0.mode; C0 = C1 = OT = SW = 0; int nv = 0; const u64 EVEN = 0xAA55AA55AA55AA55ULL; TGT[0] = EVEN; TGT[1] = ~EVEN; RTGT[0] = rev64(TGT[0]); RTGT[1] = rev64(TGT[1]);
  for (int q = 0; q < 64; q++) { bool x = XS >> q & 1; int c = q == H8 || q == A1 ? 0 : 3 - s0.vis[q]; if (q == A1) c = 3 - s0.vis[q]; if (x) c = min(c, xcap); if (l0.strays >> q & 1) c = 0; c = max(c, 0); if (c & 1) C0 |= 1ULL << q; if (c & 2) C1 |= 1ULL << q; if (!x) nv += c;
    if (!x && q != H8 && q != A1) OT |= 1ULL << q; if (c > 0 && q != A1 && (x || !(XS >> (63 - q) & 1)) && 63 - q != H8) SW |= 1ULL << q; }
  if (!(XS >> P0 & 1)) OT |= 1ULL << P0; for (int q = 0; q < 64; q++) if ((XS >> q & 1) && ord[q] > kmax) KS &= ~(1ULL << q); u64 ES = 0; { std::istringstream is(endl_); string q; while (is >> q) ES |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1')); } if (!ES) ES = XS; else for (int q = 0; q < 64; q++) if ((XS >> q & 1) && ord[q] <= nend) ES |= 1ULL << q; printf("other-side visits left %d | swap squares %s\n", nv, mstr(SW).c_str());
  St f0; memset(&f0, 0, sizeof f0); f0.g = G0; f0.pos = (uint8_t)P0; f0.mode = (uint8_t)MODE0; f0.pend = (uint8_t)PEND0; f0.str = 255; f0.un = OFF;
  u64 YR = 0; { std::istringstream is(yrl); string q; while (is >> q) YR |= 1ULL << ((q[0] - 'a') + 8 * (q[1] - '1')); } YR &= rev64(XS & SW) & (C0 | C1); vector<u64> yv{0}; if (rmax >= 1) for (u64 m = YR; m; m &= m - 1) yv.push_back(m & -m); if (rmax >= 2) for (u64 m = YR; m; m &= m - 1) for (u64 k = m & (m - 1); k; k &= k - 1) yv.push_back((m & -m) | (k & -k));
  // a recovered stray y ends in the group its partner needs, so every set of recovered squares gives its own finished boards
  vector<St> ends; for (u64 yy : yv) for (int phi = 0; phi < 2; phi++) for (int c = 0; c < 2; c++) { u64 base = (phi ? ~G0 : G0) ^ yy, ge = (base & ~XS) | (TGT[c] & XS), fr = rev64(OT & (C0 | C1 | 1ULL << P0)) & ~XS & ~(1ULL << H8) & ~1ULL;
    for (u64 sub = fr;; sub = (sub - 1) & fr) { for (u64 m = XS & ge & ES; m; m &= m - 1) for (int md : {MA, MC}) { int q = __builtin_ctzll(m); if (!((C0 | C1) >> q & 1)) continue; St e; memset(&e, 0, sizeof e); e.g = (ge & ~fr) | sub; e.pos = (uint8_t)q; e.mode = (uint8_t)md; e.pend = (uint8_t)(ends.size() & 255); e.act = (uint8_t)(ends.size() >> 8); e.str = 255; e.un = OFF + (md == MA ? 12 : 16); ends.push_back(e); } if (!sub) break; } }
  printf("bound from the start board: value %d = %d minutes for merge and first dance sit; %zu finished boards\n", boundF(f0) - OFF, 8 * (boundF(f0) - OFF), ends.size()); fflush(stdout);
  if (trace) {  // the tour's own merge as model states: value so far, bound and potential in both directions
    vector<St> path{f0}; for (int i = a; i < trace; i++) { Lev lv = levels(sa[i + 1]); St best; bool got = false; fwd(path.back(), [&](const St& n) { if (n.pos != XA[i].q || n.act != XA[i].d) return; if (i + 1 < trace && !lv.ok) return; u64 st = lv.strays; bool stray = st >> (n.str & 63) & 1 && n.str < 64; if (((n.g ^ lv.g) & ~st)) return; if (n.str < 64 && !stray) return; if (got && n.str > 63) return; best = n; got = true; });
      if (!got) { printf("move %d (%d, %s) is not in the model\n", i + 1, XA[i].d, nm(XA[i].q).c_str()); break; } path.push_back(best); }
    int n = (int)path.size() - 1; printf("path of %d moves in the model, value %d\n", n, path[n].un - OFF + (path[n].mode == MA ? 12 : 16)); vector<St> bk(n + 1); u64 d0 = 0, d1 = 0; for (int i = n; i >= 0; i--) { St b = path[i]; b.d0 = d0; b.d1 = d1; b.pend = 255; b.un = (uint8_t)(OFF + path[n].un - path[i].un + (path[n].mode == MA ? 12 : 16)); bk[i] = b; inc(d0, d1, 1ULL << path[i].pos); }
    for (int i = 0; i <= n; i++) printf("  %2d %s mode %c str %s | forward: value %3d bound %3d | backward (layer %2d): value %3d bound %3d\n", i, nm(path[i].pos).c_str(), "ABC"[path[i].mode], path[i].str < 64 ? nm(path[i].str).c_str() : "--", path[i].un - OFF, boundF(path[i]) - OFF, n - i, bk[i].un - OFF, boundB(bk[i]) - OFF);
    for (int i = n; i > 0; i--) { bool ok = false; bwd(bk[i], [&](const St& m) { const St& w = bk[i - 1]; if (m.g == w.g && m.pos == w.pos && m.mode == w.mode && m.d0 == w.d0 && m.d1 == w.d1 && m.un == w.un && m.str == w.str && m.sh == w.sh) ok = true; }); if (!ok) { printf("backward step %d -> %d missing (%s <- %s); looked for mode %c str %d sh %d un %d\n", i, i - 1, nm(bk[i].pos).c_str(), nm(bk[i - 1].pos).c_str(), "ABC"[bk[i - 1].mode], bk[i - 1].str, bk[i - 1].sh, bk[i - 1].un - OFF); bwd(bk[i], [&](const St& m) { if (m.pos == bk[i - 1].pos) printf("     have mode %c str %d sh %d un %d same mask %d\n", "ABC"[m.mode], m.str, m.sh, m.un - OFF, m.g == bk[i - 1].g); }); } }
    return 0; }
  if (FMIN > 0) FMIN += OFF;
  vector<St> X{f0}; for (int i = 1; i <= i0; i++) { X = layer<true>(X, W, mix(i * 1234567), "forward", i); if (X.empty()) { printf("forward side died at layer %d\n", i); return 1; } }
  bool cutF = CUT; CUT = false;
  int LB = 1; while ((1ULL << LB) < X.size()) LB++; LB = min(LB, 27); vector<uint32_t> head((1ULL << LB) + 1, 0);
  { vector<uint32_t> kx(X.size()); par(X.size(), 65536, [&](int, size_t x, size_t y) { for (size_t i = x; i < y; i++) kx[i] = (uint32_t)(key(X[i]) >> (64 - LB)); }); for (auto k : kx) head[k + 1]++; for (size_t i = 0; i < (1ULL << LB); i++) head[i + 1] += head[i]; vector<uint32_t> p(head.begin(), head.end() - 1); vector<St> Y(X.size()); for (size_t i = 0; i < X.size(); i++) Y[p[kx[i]]++] = X[i]; X.swap(Y); }
  struct Hit { int un, j; St f, b; }; vector<Hit> hits; std::mutex hm; std::atomic<int> floorU{keep ? 0 : 9999}; vector<long long> hist(512, 0); vector<St> Y = ends;
  for (int j = 0; j <= jmax; j++) {
    if (j) { Y = layer<false>(Y, W, mix(j * 7654321 + 5), "backward", j); if (Y.empty()) break; }
    std::atomic<long long> eq{0}; vector<vector<long long>> hh(THREADS, vector<long long>(512, 0));
    par(Y.size(), 8192, [&](int t, size_t x, size_t y) { vector<Hit> loc; long long e = 0; for (size_t i = x; i < y; i++) { const St& B = Y[i]; u64 k = key(B) >> (64 - LB); for (uint32_t r = head[k]; r < head[k + 1]; r++) { const St& A = X[r]; if (A.g != B.g || A.pos != B.pos || A.mode != B.mode || A.str != B.str || A.sh != B.sh) continue; e++;
        u64 c = A.d0 & B.d0, z0 = A.d0 ^ B.d0, x1 = A.d1 ^ B.d1, z1 = x1 ^ c, over = (A.d1 & B.d1) | (c & x1); if (over | (z1 & ~C1) | (~(z1 ^ C1) & z0 & ~C0)) continue; int u = A.un + B.un - 2 * OFF; if (u < 0) u = 0; hh[t][u]++; if (u >= floorU) loc.push_back({u, j, A, B}); } }
      eq += e; if (!loc.empty()) { std::lock_guard<std::mutex> lk(hm); hits.insert(hits.end(), loc.begin(), loc.end()); if (hits.size() > 4 * keep) { std::nth_element(hits.begin(), hits.begin() + keep, hits.end(), [](const Hit& p, const Hit& q) { return p.un > q.un; }); hits.resize(keep); int m = 511; for (auto& h : hits) m = min(m, h.un); floorU = m; } } });
    long long n = 0; int bu = 0; for (auto& h : hh) for (int u = 0; u < 512; u++) if (h[u]) { hist[u] += h[u]; n += h[u]; bu = max(bu, u); }
    if (eq) printf("junction %d + %d moves: %lld equal boards, %lld fit, best value %d\n", i0, j, (long long)eq, n, bu); fflush(stdout); }
  printf("%s; merges by value:", cutF || CUT ? "beams were cut" : "complete enumeration"); { int k = 0; for (int u = 511; u >= 0 && k < 14; u--) if (hist[u]) printf(" %d:%lld", u, hist[u]), k++; } printf("\n"); if (!keep) return 0;
  std::sort(hits.begin(), hits.end(), [](const Hit& p, const Hit& q) { return p.un > q.un; }); if (hits.size() > keep) hits.resize(keep);
  struct Out { double est; int T, un, n; string s; }; std::mutex om; vector<Out> res; std::atomic<int> nb{0}, nb1{0}, nl{0}; std::unordered_map<string, size_t> seen;
  par(hits.size(), 1, [&](int, size_t x, size_t y) { for (size_t i = x; i < y; i++) { auto& h = hits[i]; vector<Mv> p1, p2; Rec r1, r2; if (!dfs1(f0, h.f, i0, r1, p1)) { nb1++; continue; }
        const St& E = ends[h.b.pend | (size_t)h.b.act << 8]; bool done = dfs2(h.f, h.b.d0, h.b.d1, (int)h.f.un + (int)h.b.un - (int)E.un, h.j, E, r2, p2);
        if (!done) { nb++; continue; }
        vector<Mv> Z(XA.begin(), XA.begin() + a); Z.insert(Z.end(), p1.begin(), p1.end()); Z.insert(Z.end(), p2.begin(), p2.end()); S s = start_state(); bool ok = true;
        for (auto& m : Z) { int p = s.pos, t = rule::TYPR[p][m.q]; if (t < 0 || s.vis[m.q] >= 3) { ok = false; break; } apply_move(s, m.d, m.q); if (!legal_dz(t, s.alt[m.q] - s.alt[p])) { ok = false; break; } } if (!ok) { nl++; continue; }
        Lev ls = levels(s); double lost = 0; for (int q = 0; q < 64; q++) if (XS >> q & 1) { lost += 2.0 * (64 - ord[q]) * (s.vis[q] - (q == s.pos ? 1 : 0)); if (ls.strays >> (63 - q) & 1) lost += 6.0 * (ord[q] - 1); } else if ((ls.strays & ~l0.strays) >> q & 1 && !(XS >> (63 - q) & 1)) lost += 180; double est = s.T - lost + (ls.mode == MA ? -30 : 0);
        string kf((const char*)s.vis, 64); kf += (char)s.pos; int lo = s.alt[0]; for (int q = 0; q < 64; q++) lo = min<int>(lo, s.alt[q]); for (int q = 0; q < 64; q++) kf += (char)min(s.alt[q] - lo, 9);
        std::lock_guard<std::mutex> lk(om); auto it = seen.find(kf); Out o{est, s.T, h.un, (int)Z.size(), rule::fmt(Z)}; if (it == seen.end()) { seen[kf] = res.size(); res.push_back(o); } else if (est > res[it->second].est) res[it->second] = o; } });
  std::sort(res.begin(), res.end(), [](const Out& p, const Out& q) { return p.est > q.est; }); printf("%zu merges rebuilt: %zu different finished boards, %d + %d without a path (first / second half), %d illegal\n", hits.size(), res.size(), nb1.load(), nb.load(), nl.load());
  FILE* o = fopen(outf.c_str(), "w"); for (auto& r : res) fprintf(o, "%.0f %d\n%s\n", r.est, r.n, r.s.c_str()); fclose(o); if (!res.empty()) printf("best estimate %.0f (T %d at the dance start, %d moves, value %d); written to %s (%.0fs)\n", res[0].est, res[0].T, res[0].n, res[0].un, outf.c_str(), now() - t00);
}
