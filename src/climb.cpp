// climb (2026-12-25): search for cheap climbs. A climb is the opening of a tour up to the first moment the knight stands level with h8 (height 17 at
// the start), so that h8 can be brought down. Cost of a climb = sum of the prices of the visits it uses (1 = one visit on a square that only serves
// the merge; dance squares cost more). Beam over the moves; states are ranked by cost so far + the cheapest rest in a relaxed board: walk upwards where
// a square may be raised at a price (--c1 per raise, --c2 per level).
// usage: climb OUT.txt [--W 100000] [--max 26] [--threads 4] [--price "f8:5 c3:7 .."] [--slack 3] [--keep 4000] [--ban "f8 .."] [--dmax 14] [--c1 1] [--c2 0.15]
// Output: "cost moves" line + path line, cheapest first (the format vbeam --cpool reads).
#include "rule.h"
#include <atomic>
#include <sstream>
#include <mutex>
#include <thread>
#include <unordered_map>
using rule::Mv;
typedef uint64_t u64;
struct C { int8_t a[64]; u64 v0, v1; float g, f; int par; uint16_t T; uint8_t pos, d; };
struct Nd { int par; uint8_t q, d; };
static float PR[64]; static double c1 = 1.0, c2 = 0.35, c3 = 0.6, wh = 1.0; static u64 BAN = 0, GOAL = ~(1ULL << 63);
static inline u64 mix(u64 x) { x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; x *= 0xd6e8feb86659fd93ULL; x ^= x >> 32; return x; }
static inline int sq(const string& s) { return s[0] - 'a' + 8 * (s[1] - '1'); }

static double far_ = 3, c4 = 6;  // --far: raises are cheap only while the knight is this close to the opposite square; --c4 per square beyond
static inline double dst(int p, int o) { double d = std::max(std::abs(p % 8 - o % 8), std::abs(p / 8 - o / 8)); return d + (d > far_ ? c4 / std::max(1e-9, c3) * (d - far_) : 0); }
// cheapest rest: Dijkstra over (square, level); costs in 1/8 visits, bucket queue
static double rest(const C& s, vector<vector<int>>& B, vector<int>& D) {
  const int LV = 48, OFF = 16; int H = s.a[H8]; D.assign(64 * LV, 1 << 20); for (auto& b : B) b.clear(); auto id = [&](int q, int l) { return q * LV + l + OFF; }; int st = id(s.pos, s.a[s.pos]); D[st] = 0; B[0].push_back(st); static const int AL[3] = {0, 2, 1};
  for (int c = 0; c < (int)B.size(); c++) for (size_t i = 0; i < B[c].size(); i++) { int x = B[c][i]; if (D[x] != c) continue; int q = x / LV, l = x % LV - OFF; if (l >= H && (GOAL >> q & 1)) return c / 8.0;
    for (int k = 0; k < NBN[q]; k++) { int r = NBQ[q][k], t = NBT[q][k]; if (r == H8 || (BAN >> r & 1)) continue; int vis = (int)(s.v0 >> r & 1) + 2 * (int)(s.v1 >> r & 1); if (vis >= 3) continue; int mx = l + AL[t], h = s.a[r]; if (h > mx) continue; int base = c + (int)(PR[r] * 8 + 0.5); { int o = 63 - r; if ((BAN >> o & 1) || ((s.v0 >> o & 1) && (s.v1 >> o & 1) && o != s.pos)) mx = std::min(mx, h); }  /* its opposite can no longer be used to raise it */
      for (int m = h; m <= mx; m++) { int cc = base + (m > h ? (int)(8 * (c1 + PR[63 - r] - 1 + c2 * (m - h) + c3 * dst(s.pos, 63 - r)) + 0.5) : 0); if (cc >= (int)B.size()) break; int y = id(r, m); if (cc < D[y]) { D[y] = cc; B[cc].push_back(y); } } } }
  return 1e9;
}
int main(int argc, char** argv) {
  init_board(); rule::rinit(); if (argc < 2) { printf("usage: climb OUT.txt [options]\n"); return 1; } size_t W = 100000; int MX = 26, TH = 4, dmax = 14, keep = 4000; double slack = 3; int dump = 0; string price, trf, dset;
  for (int i = 2; i < argc; i++) { string k = argv[i]; auto nx = [&] { return string(argv[++i]); }; if (k == "--W") W = std::stoul(nx()); else if (k == "--max") MX = std::stoi(nx()); else if (k == "--threads") TH = std::stoi(nx()); else if (k == "--price") price = nx(); else if (k == "--slack") slack = std::stod(nx()); else if (k == "--keep") keep = std::stoi(nx()); else if (k == "--ban") { std::stringstream ss(nx()); string t; while (ss >> t) BAN |= 1ULL << sq(t); } else if (k == "--dmax") dmax = std::stoi(nx()); else if (k == "--c1") c1 = std::stod(nx()); else if (k == "--c2") c2 = std::stod(nx()); else if (k == "--c3") c3 = std::stod(nx()); else if (k == "--wh") wh = std::stod(nx()); else if (k == "--trace") trf = nx(); else if (k == "--dance") dset = nx(); else if (k == "--far") far_ = std::stod(nx()); else if (k == "--c4") c4 = std::stod(nx()); else if (k == "--dump") dump = std::stoi(nx()); else if (k == "--goal") { std::stringstream ss(nx()); string t; GOAL = 0; while (ss >> t) GOAL |= 1ULL << sq(t); } }
  for (int q = 0; q < 64; q++) PR[q] = 1; for (string t : {"a2", "a3", "a4", "a5", "a6", "a7", "a8", "b2", "b3", "b4", "b5", "b6", "b7", "b8", "c4", "c5", "c6", "c7", "c8", "d6", "d7", "d8", "e7", "e8"}) PR[sq(t)] = 9; for (string t : {"c3", "d4"}) PR[sq(t)] = 6; for (string t : {"d3", "d5"}) PR[sq(t)] = 3; PR[sq("f8")] = 5; PR[sq("f7")] = 2;
  if (!dset.empty()) { for (int q = 0; q < 64; q++) PR[q] = 1; std::stringstream ss(dset); string t; while (ss >> t) PR[sq(t.substr(0, 2))] = t.size() > 3 ? std::stof(t.substr(3)) : 9; }
  { std::stringstream ss(price); string t; while (ss >> t) PR[sq(t.substr(0, 2))] = std::stof(t.substr(3)); }
  S s0 = start_state(); C r; memset(&r, 0, sizeof r); for (int q = 0; q < 64; q++) { r.a[q] = (int8_t)s0.alt[q]; int v = s0.vis[q]; if (v & 1) r.v0 |= 1ULL << q; if (v & 2) r.v1 |= 1ULL << q; } r.pos = (uint8_t)s0.pos; r.T = (uint16_t)s0.T; r.par = -1;
  if (!trf.empty()) {  // cost so far and estimated rest along given climbs
    std::ifstream in(trf); string l; vector<vector<int>> B(8 * 90); vector<int> D; double e2 = 0, e1 = 0; int ne = 0, sh = 0; while (getline(in, l)) { if (l.find('(') == string::npos) continue; auto P = rule::parse(l); S q = start_state(); vector<double> g{0}, e; auto conv = [&] { C c; memset(&c, 0, sizeof c); for (int z = 0; z < 64; z++) { c.a[z] = (int8_t)q.alt[z]; int v = q.vis[z]; if (v & 1) c.v0 |= 1ULL << z; if (v & 2) c.v1 |= 1ULL << z; } c.pos = (uint8_t)q.pos; return c; }; e.push_back(rest(conv(), B, D)); bool done = false; for (auto& m : P) { apply_move(q, m.d, m.q); g.push_back(g.back() + PR[m.q]); if (m.q != H8 && q.alt[m.q] == q.alt[H8]) { done = true; e.push_back(0); break; } e.push_back(rest(conv(), B, D)); } if (!done) continue;
      if (sh++ < 6) { printf("%zu moves, cost %.2f:", g.size() - 1, g.back()); for (size_t i = 0; i < g.size(); i++) printf(" %.1f/%.1f", e[i], g.back() - g[i]); printf("\n"); } for (size_t i = 0; i < g.size(); i++) { double x = min(e[i], 60.0) - (g.back() - g[i]); e1 += x; e2 += x * x; ne++; } }
    printf("%d climbs, estimate - true rest: mean %.2f, rms %.2f\n", sh, e1 / ne, sqrt(e2 / ne)); return 0; }
  vector<vector<Nd>> H(1); H[0].push_back({-1, r.pos, 0}); vector<C> X{r}; struct G { float g; int dep, par; uint8_t q, d; int T; C s; }; vector<G> goals; double bestg = 1e9; std::mutex mu;
  for (int dep = 1; dep <= MX && !X.empty(); dep++) {
    vector<vector<C>> out(TH); std::atomic<size_t> nx{0}; vector<std::thread> tv;
    for (int t = 0; t < TH; t++) tv.emplace_back([&, t] { vector<vector<int>> B(8 * 90); vector<int> D; auto& O = out[t]; for (;;) { size_t a = nx.fetch_add(256); if (a >= X.size()) break; for (size_t i = a; i < min(X.size(), a + 256); i++) { const C& s = X[i]; int p = s.pos, o = 63 - p, h = s.a[p]; bool same = s.a[o] == h; int n = 0; for (int q = 0; q < 64; q++) n += s.a[q] == h && q != o;
          for (int k = 0; k < NBN[p]; k++) { int q = NBQ[p][k], ty = NBT[p][k]; if (q == H8 || (BAN >> q & 1)) continue; int vis = (int)(s.v0 >> q & 1) + 2 * (int)(s.v1 >> q & 1); if (vis >= 3) continue; int ds[32], nd = 0; bool in = s.a[q] == h && q != o;
            if (in) { if (ty != 0) continue; for (int d = 0; d <= dmax; d++) ds[nd++] = d; } else for (int d = 0; d <= dmax; d++) { int zq = s.a[q] + (q == o && !same ? d : 0), dz = zq - (h - d); if (ty == 0 ? dz == 0 : ty == 1 ? (dz == 2 || dz == -2) : (dz == 1 || dz == -1)) ds[nd++] = d; }
            for (int j = 0; j < nd; j++) { int d = ds[j]; if (h - d < -14) continue; C c = s; if (d) { for (int z = 0; z < 64; z++) if (s.a[z] == h && z != o) c.a[z] = (int8_t)(h - d); if (!same) { if (c.a[o] + d > 28) continue; c.a[o] = (int8_t)(c.a[o] + d); } } c.T = (uint16_t)(s.T + d * n); u64 b = 1ULL << q; if (c.v0 & b) { c.v0 ^= b; c.v1 |= b; } else c.v0 |= b; c.pos = (uint8_t)q; c.d = (uint8_t)d; c.par = (int)i; c.g = s.g + PR[q];
              if (c.a[q] == c.a[H8] && (GOAL >> q & 1)) { std::lock_guard<std::mutex> lk(mu); if (c.g <= bestg + slack) { goals.push_back({c.g, dep, (int)i, (uint8_t)q, (uint8_t)d, c.T, c}); bestg = std::min<double>(bestg, c.g); } continue; }
              double e = rest(c, B, D); if (e > 1e8) continue; c.f = (float)(c.g + wh * e); if (c.f > bestg + slack) continue; O.push_back(c); } } } } });
    for (auto& t : tv) t.join(); size_t tot = 0; for (auto& o : out) tot += o.size(); vector<pair<float, pair<int, int>>> K; K.reserve(tot); for (int t = 0; t < TH; t++) for (size_t i = 0; i < out[t].size(); i++) K.push_back({out[t][i].f, {t, (int)i}}); size_t lim = min(K.size(), W * 4); if (K.size() > lim) std::nth_element(K.begin(), K.begin() + lim, K.end(), [](auto& x, auto& y) { return x.first < y.first; }); K.resize(lim); std::sort(K.begin(), K.end(), [](auto& x, auto& y) { return x.first < y.first; });
    std::unordered_set<u64> seen; seen.reserve(W * 2); vector<C> Y; H.push_back({}); for (auto& k : K) { const C& c = out[k.second.first][k.second.second]; u64 x = mix(c.v0 * 3 + c.pos) ^ mix(c.v1 * 7 + 1); for (int j = 0; j < 8; j++) { u64 w; memcpy(&w, c.a + 8 * j, 8); x = mix(x ^ (w + j)); } if (!seen.insert(x).second) continue; H[dep].push_back({c.par, c.pos, c.d}); Y.push_back(c); if (Y.size() >= W) break; }
    X.swap(Y); if (dep == dump) for (int z = 0; z < 6 && z < (int)X.size(); z++) { vector<Mv> P; int i = z; for (int d = dep; d > 0; d--) { P.push_back({H[d][i].d, H[d][i].q}); i = H[d][i].par; } std::reverse(P.begin(), P.end()); printf("  f %.2f g %.2f: %s\n", X[z].f, X[z].g, rule::fmt(P).c_str()); for (int y = 7; y >= 0; y--) { printf("   "); for (int x = 0; x < 8; x++) printf(" %3d", X[z].a[x + 8 * y]); printf("\n"); } } int gd = 0; for (auto& g : goals) gd += g.dep == dep; printf("move %d: %zu successors, %zu kept (f %.2f .. %.2f), %d climbs end here, best cost %.2f\n", dep, tot, X.size(), X.empty() ? 0.0 : X[0].f, X.empty() ? 0.0 : X.back().f, gd, bestg > 1e8 ? 0.0 : bestg); fflush(stdout); }
  std::sort(goals.begin(), goals.end(), [](const G& x, const G& y) { return x.g < y.g; }); std::unordered_set<u64> seen; FILE* f = fopen(argv[1], "w"); int w = 0; std::unordered_map<string, int> ends; std::unordered_map<string, float> eb; std::unordered_map<int, int> per;
  for (auto& g : goals) { if (g.g > bestg + slack || w >= keep) break; u64 x = mix(g.q); x ^= mix(g.s.v0 * 3 + 5) ^ mix(g.s.v1 * 7 + 1); for (int j = 0; j < 8; j++) { u64 wv; memcpy(&wv, g.s.a + 8 * j, 8); x = mix(x ^ (wv + j)); } if (!seen.insert(x).second) continue; vector<Mv> P{{g.d, g.q}}; int i = g.par; for (int d = g.dep - 1; d > 0; d--) { P.push_back({H[d][i].d, H[d][i].q}); i = H[d][i].par; } std::reverse(P.begin(), P.end());
    S q = start_state(); bool ok = true; for (auto& m : P) { int p = q.pos, ty = rule::TYPR[p][m.q]; if (ty < 0 || q.vis[m.q] >= 3) { ok = false; break; } apply_move(q, m.d, m.q); if (!legal_dz(ty, q.alt[m.q] - q.alt[p])) { ok = false; break; } } if (!ok) { printf("illegal climb\n"); continue; }
    fprintf(f, "%.2f %d\n%s\n", g.g, g.dep, rule::fmt(P).c_str()); w++; ends[nm(g.q)]++; if (!eb.count(nm(g.q))) eb[nm(g.q)] = g.g; per[g.dep]++; }
  fclose(f); printf("%zu climbs found, %d written; by last square:", goals.size(), w); for (auto& e : ends) printf(" %s:%d (from %.1f)", e.first.c_str(), e.second, eb[e.first]); printf("\nby moves:"); for (int d = 0; d <= MX; d++) if (per[d]) printf(" %d:%d", d, per[d]); printf("\n");
}
