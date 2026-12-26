// Dance solver, see src/dance.cpp. dnc::finish: best dance for a board whose merge is finished; 0 if there is none.
#pragma once
#include "rule.h"
#include <unordered_map>
namespace dnc {
using rule::Mv;
typedef uint64_t u64;
static u64 KN_[64], NB_[64]; static double HOPP = 10;
#define PC __builtin_popcountll
static inline u64 nbrs(u64 m) { const u64 FA = 0x0101010101010101ULL, FH = 0x8080808080808080ULL; return ((m & ~FH) << 1) | ((m & ~FA) >> 1) | (m << 8) | (m >> 8); }
struct St { u64 l0, l1, dead; int T; int par; uint8_t pos, d, hop, h; };  // l0 / l1: visits left (2 bits), d: depth of the sit that led here, hop: hops used, h: waiting to hop on
struct Best { int T = 0; vector<Mv> tail; };
static inline u64 mix(u64 x) { x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; return x; }
// one beam; A: squares of the group that is upper at the start, B: the other; lev: 1 or 2 levels apart
static Best solve(const S& s0, u64 A, u64 B, int lev, u64 DS, size_t W, int hops, double noise, std::mt19937_64& rg) {
  Best best; vector<vector<St>> L; St a; memset(&a, 0, sizeof a); for (int q = 0; q < 63; q++) { int v = 3 - s0.vis[q]; if (v & 1) a.l0 |= 1ULL << q; if (v & 2) a.l1 |= 1ULL << q; } a.dead = ~(A | B); a.T = s0.T; a.par = -1; a.pos = s0.pos; L.push_back({a});
  struct Fin { int T, layer, idx, d; }; Fin fin{0, 0, 0, 0}; std::uniform_real_distribution<double> un(0, 1);
  auto ideal = [&](const St& s) {  // upper estimate of the minutes still to come
    u64 left = s.l0 | s.l1, live = ~s.dead & DS & left; u64 comp = 1ULL << s.pos; for (;;) { u64 n = comp | (nbrs(comp) & live); if (n == comp) break; comp = n; } comp &= live; double pen = 0; if (s.hop < hops && (live & ~comp)) { /* squares only a hop can reach still count, at a small price */ u64 r = live & ~comp; while (r) { u64 c = r & -r; for (;;) { u64 n = c | (nbrs(c) & r); if (n == c) break; c = n; } r &= ~c; pen += HOPP; } comp |= live; } comp |= 1ULL << s.pos;
    // visits: the knight's own square counts one (it is about to sit there)
    auto cnt = [&](u64 m) { return PC(s.l0 & m) + 2 * PC(s.l1 & m); }; int ra = cnt(comp & A) + ((A >> s.pos & 1) ? 1 : 0), rb = cnt(comp & B) + ((B >> s.pos & 1) ? 1 : 0); bool onA = A >> s.pos & 1; int use = onA ? min(ra, rb + 1) + min(rb, ra) : min(rb, ra + 1) + min(ra, rb);
    u64 op = 0, r = comp; /* squares whose opposite is gone already */ for (u64 m = comp; m; m &= m - 1) { int q = __builtin_ctzll(m); if (s.dead >> (63 - q) & 1) op |= 1ULL << q; } int al = PC(A & ~s.dead) + PC(B & ~s.dead); u64 pb = 1ULL << s.pos; int free_ = cnt(op) + ((op & pb) ? 1 : 0); double v = 0; int rest = use; int k = min(rest, free_); v += 2.0 * al * k; rest -= k;
    u64 nw = r & ~op; for (int c = 4; c >= 1 && rest > 0; c--) for (u64 m = nw; m && rest > 0; m &= m - 1) { int q = __builtin_ctzll(m), n = (int)(s.l0 >> q & 1) + 2 * (int)(s.l1 >> q & 1) + (q == s.pos ? 1 : 0); if (n != c) continue; al--; int t = min(rest, n); v += 2.0 * al * t; rest -= t; }
    return v - pen; };
  static const int F8 = 61, F7 = 53, G8 = 62, H7 = 55, H6 = 47, G6 = 46; u64 cH = (A >> H8 & 1) ? A : B; vector<pair<double, int>> ord; vector<St> nx;
  for (int dep = 0; dep < 130; dep++) { auto& C = L.back(); nx.clear(); vector<double> sc;
    for (int i = 0; i < (int)C.size(); i++) { const St s = C[i]; int p = s.pos, o = 63 - p; bool onA = A >> p & 1; u64 G = (onA ? A : B) & ~s.dead, O = (onA ? B : A) & ~s.dead; int n = PC(G & ~(1ULL << o)); int d = dep == 0 ? lev + 2 : 4;
      auto push = [&](int q, int dd, u64 dead, int T, int hop, int h) { St c = s; c.pos = (uint8_t)q; u64 b = 1ULL << q; if (c.l0 & b) c.l0 ^= b; else { c.l0 |= b; c.l1 ^= b; } c.dead = dead; c.T = T; c.par = i; c.d = (uint8_t)dd; c.hop = (uint8_t)hop; c.h = (uint8_t)h; nx.push_back(c); sc.push_back(T + ideal(c) + noise * un(rg)); };
      u64 left = s.l0 | s.l1;
      if (!s.h || 1) {  // sit and step to a neighbour in the other group, or finish on h8
        if (!((s.dead >> H8) & 1)) { bool same = (cH >> p & 1); int base = dep == 0 ? lev : 2; int df = -1; if (p == G8 || p == H7) df = same ? -1 : base + 2; else if (p == F8 || p == H6) df = same ? -1 : base + 1; else if (p == F7 || p == G6) df = same ? 0 : base; if (df >= 0) { int T = s.T + df * n; if (T > fin.T) fin = {T, dep, i, df}; } }
        if (s.h != 2) { u64 t = NB_[p] & O & left & ~(1ULL << H8); u64 dead = s.dead | (1ULL << o); if ((DS >> p & 1) || (s.dead >> o & 1)) for (; t; t &= t - 1) { int q = __builtin_ctzll(t); if ((DS >> q & 1) || hops > s.hop) push(q, d, dead, s.T + d * n, s.hop + ((DS >> q & 1) ? 0 : 1), 0); } } }
      // hops without a sit: a knight move inside the upper group, or down to the other group and up again
      if (s.hop < hops && dep > 0) { u64 t = KN_[p] & G & left & ~(1ULL << H8); for (; t; t &= t - 1) push(__builtin_ctzll(t), 0, s.dead, s.T, s.hop + 1, 0); }
    }
    if (nx.empty()) break; ord.clear(); for (size_t i = 0; i < nx.size(); i++) ord.push_back({sc[i], (int)i}); size_t keep = min(ord.size(), 3 * W); std::partial_sort(ord.begin(), ord.begin() + keep, ord.end(), [](auto& x, auto& y) { return x.first > y.first; });
    std::unordered_set<u64> seen; vector<St> K; for (size_t k = 0; k < keep && K.size() < W; k++) { const St& c = nx[ord[k].second]; if (fin.T && ord[k].first < fin.T - 1) break; if (!seen.insert(mix(c.l0 * 3 + c.pos) ^ mix(c.l1 * 5 + c.dead * 7)).second) continue; K.push_back(c); }
    if (K.empty()) break; L.push_back(K); }
  if (!fin.T) return best; best.T = fin.T; best.tail.push_back({fin.d, H8}); for (int j = fin.layer, i = fin.idx; j > 0; j--) { const St& s = L[j][i]; best.tail.push_back({(int)s.d, s.pos}); i = s.par; } std::reverse(best.tail.begin(), best.tail.end()); return best;
}
static void init() { for (int p = 0; p < 64; p++) { KN_[p] = NB_[p] = 0; for (int k = 0; k < NBN[p]; k++) if (NBT[p][k] == 0) KN_[p] |= 1ULL << NBQ[p][k]; else if (NBT[p][k] == 1) NB_[p] |= 1ULL << NBQ[p][k]; } }
static Best finish(const S& s, size_t W, int hops, int reps, std::mt19937_64& rg) {
  Best b; int c[2] = {0, 0}, lv[2] = {0, 0}; std::unordered_map<int, int> n; for (int q = 0; q < 64; q++) n[s.alt[q]]++; for (auto& k : n) { if (k.second > c[0]) { c[1] = c[0]; lv[1] = lv[0]; c[0] = k.second; lv[0] = k.first; } else if (k.second > c[1]) { c[1] = k.second; lv[1] = k.first; } }
  int U = max(lv[0], lv[1]), Lo = min(lv[0], lv[1]); if (U - Lo > 2 || s.alt[s.pos] != U) return b; u64 A = 0, B = 0; for (int q = 0; q < 64; q++) if (s.alt[q] == U) A |= 1ULL << q; else if (s.alt[q] == Lo) B |= 1ULL << q;
  // dance squares: of each pair the one that is right for the checkerboard the knight stands on and has more visits left; ties by the a / b / c side
  u64 DS = 0; int col = (s.pos % 8 + s.pos / 8) & 1; for (int q = 1; q < 32; q++) { int o = 63 - q, best = -1, bv = -100; for (int x : {q, o}) { bool live = ((A | B) >> x) & 1; int ch = ((x % 8 + x / 8) & 1); bool right = live && (((A >> x) & 1) == (u64)(ch == col ? 1 : 0)); int left = 3 - s.vis[x] + (x == s.pos ? 1 : 0); int v = right ? 10 * left + ((x % 8) <= 3 ? 1 : 0) - ((x % 8) >= 6 ? 2 : 0) : -50; if (v > bv) { bv = v; best = x; } } if (bv > 0) DS |= 1ULL << best; }
  for (int r = 0; r < reps; r++) { Best c2 = solve(s, A, B, U - Lo, DS, W, hops, r ? 12.0 * r : 0.0, rg); if (c2.T > b.T) b = c2; } return b;
}
}  // namespace dnc
