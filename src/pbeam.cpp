// pbeam: beam search over tour prefixes from a1 (pinned moves, <= 3 visits), looking for merged two-level states.
// Identity behind the score: T = 421 + 64 F + R - Psi, where F = floor descent so far, R = total rise of opposite points,
// Psi = sum over points of (altitude - floor). Merging converts Psi into minutes; the dance then adds about 2 floor units
// per sit. Rank: H = T + kappa * Psi - cs * (visits to protected squares) - cz * (zero-wait moves) + noise.
// Every state with >= MINALIVE points in two adjacent levels (h8 among them) is scored V = T + pot3 (idealised dance)
// and the best distinct ones are written out (prefixes, one per line, "V T moves").
#include "eng.h"
#include <array>
#include <chrono>
#include <map>

static int MINALIVE = 60;
static double pot3(const S& s, int* nsits = nullptr) {
  int a = s.alt[s.pos]; int c[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 64; i++) { int d = s.alt[i] - a; if (d >= -2 && d <= 2) c[d + 2]++; }
  int bk = -1, bc = 0; for (int k : {0, 1, 3, 4}) if (c[k] > bc) { bc = c[k]; bk = k; }
  if (bk < 0 || c[2] + bc < MINALIVE) return -1e9;
  int b = a + bk - 2, up = max(a, b), lo = min(a, b), gap = up - lo;
  if (s.alt[H8] != up && s.alt[H8] != lo) return -1e9;
  int grp[64], cap[64]; bool alive[64], open_[64]; int nG[2] = {0, 0};
  for (int i = 0; i < 64; i++) {
    alive[i] = s.alt[i] == up || s.alt[i] == lo; grp[i] = s.alt[i] == up ? 0 : 1;
    if (alive[i]) nG[grp[i]]++;
    cap[i] = alive[i] ? 3 - s.vis[i] + (i == s.pos ? 1 : 0) : 0; if (cap[i] < 0) cap[i] = 0;
  }
  cap[H8] = cap[A1] = 0;
  for (int i = 0; i < 64; i++) open_[i] = alive[i] && !alive[63 - i];
  bool knightUp = s.alt[s.pos] == up;
  if (!knightUp) cap[s.pos] = max(0, cap[s.pos] - 1);
  double fut = 0; int g = 0, sits = 0;
  for (int step = 0; step < 200; step++) {
    int best = -1, bc2 = 0, bestU = -1, bcU = 0;
    if (step == 0 && knightUp && cap[s.pos] > 0) best = s.pos;
    else {
      for (int i = 0; i < 64; i++) { if (!alive[i] || grp[i] != g || cap[i] <= 0) continue;
        if (open_[i]) { if (cap[i] > bc2) { best = i; bc2 = cap[i]; } } else if (cap[i] > bcU) { bestU = i; bcU = cap[i]; } }
      if (best < 0) best = bestU;
    }
    if (best < 0 || cap[best] <= 0) break;
    int n = nG[g], p = 63 - best;
    if (!open_[best]) { if (alive[p]) { if (grp[p] == g) n--; nG[grp[p]]--; alive[p] = false; cap[p] = 0; } open_[best] = true; }
    fut += (step == 0 ? 2 + gap : 4) * (double)n; cap[best]--; g ^= 1; sits++;
  }
  if (nsits) *nsits = sits;
  return s.T + fut;
}

struct Node { S s; int par; uint8_t q; int8_t dz; uint8_t prot, zw; double h; };
static std::mt19937_64 rng;
static uint64_t parse_sqs(const string& v) { uint64_t m = 0; for (size_t k = 0; k + 1 < v.size(); k += 3) m |= 1ULL << ((v[k] - 'a') + 8 * (v[k + 1] - '1')); return m; }

int main(int argc, char** argv) {
  init_board();
  int W = 20000, DEPTH = 110, KEEP = 300; double kappa = 0.5, cs = 70, cz = 0, noise = 5; uint64_t prot = 0; string out = "pbeam.txt"; uint64_t seed = 1;
  double hpen = 0;  // penalty per unit of h8 above the knight (climb guidance)
  double lam = 0, mu = 0;  // lam: weight of the largest two adjacent levels; mu: per unit of h8 above the floor
  for (int a = 1; a < argc; a++) {
    string s = argv[a];
    if (s == "--w") W = atoi(argv[++a]);
    else if (s == "--depth") DEPTH = atoi(argv[++a]);
    else if (s == "--kappa") kappa = atof(argv[++a]);
    else if (s == "--cs") cs = atof(argv[++a]);
    else if (s == "--cz") cz = atof(argv[++a]);
    else if (s == "--noise") noise = atof(argv[++a]);
    else if (s == "--hpen") hpen = atof(argv[++a]);
    else if (s == "--lam") lam = atof(argv[++a]);
    else if (s == "--mu") mu = atof(argv[++a]);
    else if (s == "--protect") prot = parse_sqs(argv[++a]);
    else if (s == "--minalive") MINALIVE = atoi(argv[++a]);
    else if (s == "--keep") KEEP = atoi(argv[++a]);
    else if (s == "--seed") seed = atoll(argv[++a]);
    else if (s == "--out") out = argv[++a];
  }
  rng.seed(seed);
  auto t0 = std::chrono::steady_clock::now();
  auto el = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  vector<vector<Node>> layers; layers.push_back({Node{start_state(), -1, 0, 0, 0, 0, 0}});
  std::multimap<double, pair<int, int>> merged;  // V -> (layer, idx)
  std::unordered_set<uint64_t> mergedSeen;
  vector<pair<int, int>> mv; std::unordered_set<uint64_t> seen;
  for (int d = 0; d < DEPTH; d++) {
    auto& cur = layers.back(); vector<Node> nxt; nxt.reserve(min<size_t>((size_t)W * 8, cur.size() * 10));
    seen.clear();
    for (int k = 0; k < (int)cur.size(); k++) {
      const Node& nd = cur[k]; pinned_moves(nd.s, 3, false, mv);
      for (auto& [dl, q] : mv) {
        Node c; c.s = nd.s; int p = nd.s.pos; apply_move(c.s, dl, q);
        uint64_t h = hashS(c.s); if (!seen.insert(h).second) continue;
        c.par = k; c.q = (uint8_t)q; c.dz = (int8_t)(c.s.alt[q] - c.s.alt[p]);
        c.prot = nd.prot + ((prot >> q) & 1); c.zw = nd.zw + (dl == 0);
        int m = 1 << 30; long long sum = 0; for (int i = 0; i < 64; i++) { sum += c.s.alt[i]; if (c.s.alt[i] < m) m = c.s.alt[i]; }
        double psi = (double)(sum - 64LL * m);
        double hp = hpen > 0 ? hpen * max(0, (int)c.s.alt[H8] - (int)c.s.alt[q]) : 0;
        if (lam != 0) { // largest two adjacent levels (gap 1 or 2)
          int lo2 = m, cnt[64] = {0}; for (int i = 0; i < 64; i++) { int r = c.s.alt[i] - lo2; if (r < 64) cnt[r]++; }
          int g2 = 0; for (int r = 0; r < 62; r++) g2 = max(g2, cnt[r] + max(cnt[r + 1], cnt[r + 2]));
          hp -= lam * g2; }
        if (mu != 0) hp += mu * (c.s.alt[H8] - m);
        c.h = c.s.T + kappa * psi - cs * c.prot - cz * c.zw - hp + noise * std::uniform_real_distribution<double>(0, 1)(rng);
        nxt.push_back(c);
      }
    }
    if (nxt.empty()) break;
    if ((int)nxt.size() > W) { std::nth_element(nxt.begin(), nxt.begin() + W, nxt.end(), [](const Node& x, const Node& y) { return x.h > y.h; }); nxt.resize(W); }
    layers.push_back(std::move(nxt));
    // merged states in this layer
    auto& L = layers.back(); int nm_ = 0; double bestV = -1;
    for (int k = 0; k < (int)L.size(); k++) {
      double v = pot3(L[k].s); if (v < -1e8) continue;
      v -= cs * L[k].prot; nm_++;
      if (v > bestV) bestV = v;
      uint64_t h = hashS(L[k].s, false) ^ L[k].s.pos;
      if ((int)merged.size() >= KEEP && v <= merged.begin()->first) continue;
      if (!mergedSeen.insert(h).second) continue;
      merged.insert({v, {(int)layers.size() - 1, k}});
      if ((int)merged.size() > KEEP) merged.erase(merged.begin());
    }
    double hb = -1e18; long long tb = 0; int ab = 0;
    for (auto& n : L) if (n.h > hb) { hb = n.h; tb = n.s.T; ab = n.s.alt[H8]; }
    printf("[%.0fs] depth %d layer %zu best h %.0f (T %lld h8 %d) merged %d bestV %.0f keep-top %.0f\n", el(), d + 1, L.size(), hb, tb, ab, nm_, bestV,
           merged.empty() ? -1.0 : merged.rbegin()->first);
    fflush(stdout);
  }
  FILE* f = fopen(out.c_str(), "w");
  for (auto it = merged.rbegin(); it != merged.rend(); ++it) {
    int l = it->second.first, k = it->second.second; vector<pair<int, int>> path;  // (q, dz)
    int li = l, ki = k; while (li > 0) { const Node& n = layers[li][ki]; path.push_back({n.q, n.dz}); ki = n.par; li--; }
    std::reverse(path.begin(), path.end());
    // replay to print waits
    S s = start_state(); string o;
    for (size_t i = 0; i < path.size(); i++) {
      int p = s.pos, q = path[i].first, dz = path[i].second; int delta = 0;
      if (!(s.alt[q] == s.alt[p] && q != 63 - p)) delta = dz - (s.alt[q] - s.alt[p]);
      long long T0 = s.T; apply_move(s, delta, q);
      char b[32]; snprintf(b, sizeof b, "%s(%lld, %s)", i ? ", " : "", (long long)(s.T - T0), nm(q).c_str()); o += b;
    }
    fprintf(f, "%.0f %d %zu\n%s\n", it->first, s.T, path.size(), o.c_str());
  }
  fclose(f);
  printf("wrote %zu merged prefixes to %s\n", merged.size(), out.c_str());
}
