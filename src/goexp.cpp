// goexp: Go-Explore over tour prefixes from a1 (no reference tours). Archive cell = (knight square, h8 height above
// the floor, knight height, highest non-h8 point, largest two adjacent levels / 4, protected-square visits); each cell
// keeps its best state by T - cs * protected visits. Loop: pick a cell (rarely chosen and further along first), random
// walk of up to --walk pinned moves, file every state on the way. Merged states (>= MINALIVE points in two adjacent
// levels with h8) are scored V = T + pot3 - cs * protected visits; the best distinct ones are written as prefixes.
#include "eng.h"
#include <chrono>
#include <unordered_map>
#include <map>

static int MINALIVE = 60;
static double pot3(const S& s) {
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
  double fut = 0; int g = 0;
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
    fut += (step == 0 ? 2 + gap : 4) * (double)n; cap[best]--; g ^= 1;
  }
  return s.T + fut;
}
static uint64_t parse_sqs(const string& v) { uint64_t m = 0; for (size_t k = 0; k + 1 < v.size(); k += 3) m |= 1ULL << ((v[k] - 'a') + 8 * (v[k + 1] - '1')); return m; }

struct Entry { S s; vector<uint8_t> path; int prot; double q; uint32_t chosen = 0, seen = 0; uint64_t key; int g2; int h8h; int cp; int rp; };
static long long MAXCELLS = 2000000; static double VW = 0;
static uint64_t PROT = 0; static double CS = 70, CW = 1.0, FP = 0.3; static int FW = 4;

static inline void features(const S& s, int& h8h, int& kh, int& mh, int& g2, int& m) {
  m = 1 << 30; for (int i = 0; i < 64; i++) if (s.alt[i] < m) m = s.alt[i];
  int cnt[48] = {0}, mx = -1000;
  for (int i = 0; i < 64; i++) { int r = s.alt[i] - m; if (r < 48) cnt[r]++; if (i != H8 && s.alt[i] > mx) mx = s.alt[i]; }
  g2 = 0; for (int r = 0; r < 46; r++) g2 = max(g2, cnt[r] + max(cnt[r + 1], cnt[r + 2]));
  h8h = s.alt[H8] - m; kh = s.alt[s.pos] - m; mh = mx - m;
}
// relaxed climb: from u the knight can reach a neighbour v if alt(v) <= alt(u) + (2 adjacent, 1 two-away, 0 knight
// move) (sinking u first is free here, visits ignored). Returns the highest altitude among reachable points (not h8).
static inline int relaxed_top(const S& s) {
  uint64_t seen = 1ULL << s.pos; int st[64], sp = 0; st[sp++] = s.pos; int top = s.alt[s.pos];
  static const int UP[3] = {0, 2, 1};
  while (sp) { int u = st[--sp];
    for (int k = 0; k < NBN[u]; k++) { int v = NBQ[u][k]; if (v == H8 || (seen >> v & 1)) continue;
      if (s.alt[v] > s.alt[u] + UP[NBT[u][k]]) continue; seen |= 1ULL << v; st[sp++] = v; if (s.alt[v] > top) top = s.alt[v]; } }
  return top;
}
static int LENB = 8; static bool COARSE = false;
static inline uint64_t cellkey(const S& s, int prot, int& g2, int& h8h, int& cp, int& rp, int len = 0) {
  int kh, mh, m; features(s, h8h, kh, mh, g2, m); rp = mh - h8h;
  cp = min(relaxed_top(s) - (int)s.alt[H8], 3);  // climb potential: >= 0 once a point at h8's level is in reach
  auto cl = [](int v, int hi) { return v < 0 ? 0 : (v > hi ? hi : v); };
  uint64_t k = s.pos;
  if (COARSE) { k = k * 32 + cl(h8h, 31); k = k * 16 + cl(kh / 2, 15); k = k * 24 + cl(cp + 20, 23); k = k * 17 + cl(g2 / 4, 16); k = k * 4 + cl(prot, 3); if (LENB > 0) k = k * 32 + cl(len / LENB, 31); return k; }
  k = k * 32 + cl(h8h, 31); k = k * 32 + cl(kh, 31); k = k * 24 + cl(cp + 20, 23); k = k * 32 + cl(mh, 31); k = k * 17 + cl(g2 / 4, 16); k = k * 4 + cl(prot, 3); if (LENB > 0) k = k * 32 + cl(len / LENB, 31);
  return k;
}

int main(int argc, char** argv) {
  init_board();
  double TIME = 60; int WALK = 12; uint64_t seed = 1; string out = "goexp.txt"; int KEEP = 400; double ZWP = 1.0;
  for (int a = 1; a < argc; a++) {
    string s = argv[a];
    if (s == "--time") TIME = atof(argv[++a]);
    else if (s == "--walk") WALK = atoi(argv[++a]);
    else if (s == "--seed") seed = atoll(argv[++a]);
    else if (s == "--out") out = argv[++a];
    else if (s == "--protect") PROT = parse_sqs(argv[++a]);
    else if (s == "--cs") CS = atof(argv[++a]);
    else if (s == "--minalive") MINALIVE = atoi(argv[++a]);
    else if (s == "--keep") KEEP = atoi(argv[++a]);
    else if (s == "--zwp") ZWP = atof(argv[++a]);
    else if (s == "--cw") CW = atof(argv[++a]);
    else if (s == "--fp") FP = atof(argv[++a]);
    else if (s == "--fw") FW = atoi(argv[++a]);
    else if (s == "--lenb") LENB = atoi(argv[++a]);
    else if (s == "--maxcells") MAXCELLS = atoll(argv[++a]);
    else if (s == "--coarse") COARSE = true;
    else if (s == "--vw") VW = atof(argv[++a]);  // relative weight of zero-wait moves in random walks
  }
  std::mt19937_64 rng(seed);
  auto U = [&]() { return std::uniform_real_distribution<double>(0, 1)(rng); };
  auto t0 = std::chrono::steady_clock::now();
  auto el = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  std::unordered_map<uint64_t, int> idx; vector<Entry> arc; arc.reserve(1 << 20);
  std::multimap<double, int> merged; std::unordered_set<uint64_t> mergedSeen;
  vector<pair<double, vector<uint8_t>>> mpaths;
  auto file = [&](const S& s, const vector<uint8_t>& path, int prot) {
    int g2, h8h, cp, rp; uint64_t k = cellkey(s, prot, g2, h8h, cp, rp, (int)path.size() / 2);
    double q = s.T - CS * prot - VW * (double)(path.size() / 2);
    auto it = idx.find(k);
    if (it == idx.end()) { if ((long long)arc.size() >= MAXCELLS) { double v = pot3(s); if (v > -1e8 && mpaths.size() < 200000) mpaths.push_back({v - CS * prot, path}); return; } idx[k] = (int)arc.size(); Entry e; e.s = s; e.path = path; e.prot = prot; e.q = q; e.key = k; e.g2 = g2; e.h8h = h8h; e.cp = cp; e.rp = rp; arc.push_back(std::move(e)); }
    else { Entry& e = arc[it->second]; e.seen++; if (q > e.q) { e.s = s; e.path = path; e.prot = prot; e.q = q; } else return; }
    double v = pot3(s);
    if (v > -1e8) {
      v -= CS * prot;
      uint64_t h = hashS(s, false) ^ ((uint64_t)s.pos << 1);
      if ((int)merged.size() >= KEEP && v <= merged.begin()->first) return;
      if (!mergedSeen.insert(h).second) return;
      merged.insert({v, -1}); // path stored separately below
      // store path text immediately
    }
  };
  auto file2 = [&](const S& s, const vector<uint8_t>& path, int prot) {
    size_t before = merged.size(); double vtop = merged.empty() ? -1e18 : merged.rbegin()->first;
    file(s, path, prot);
    if (merged.size() != before || (!merged.empty() && merged.rbegin()->first != vtop)) {
      double v = pot3(s) - CS * prot; if (v > -1e8) mpaths.push_back({v, path});
    }
  };
  { S s = start_state(); file2(s, {}, 0); }
  vector<pair<int, int>> mv; vector<double> w; vector<int> front;
  long long iters = 0, steps = 0; double lastRep = 0;
  while (el() < TIME) {
    iters++;
    // pick a cell: weight 1/sqrt(1+chosen) * progress bonus; sample among 64 random candidates (tournament)
    int bi = -1; double bw = -1;
    if (iters % 20000 == 1) {  // frontier: cells furthest along the climb (h8 down first, then knight height vs h8)
      front.clear(); int bc = -999;
      for (int i = 0; i < (int)arc.size(); i++) { int c = arc[i].h8h < 15 ? 100 - arc[i].h8h + arc[i].g2 : arc[i].cp * 4 + min(arc[i].rp, 2); if (c > bc) { bc = c; } }
      for (int i = 0; i < (int)arc.size(); i++) { int c = arc[i].h8h < 15 ? 100 - arc[i].h8h + arc[i].g2 : arc[i].cp * 4 + min(arc[i].rp, 2); if (c >= bc - FW) front.push_back(i); }
    }
    if (!front.empty() && U() < FP) bi = front[rng() % front.size()];
    else
    for (int t = 0; t < 32; t++) {
      int i = (int)(rng() % arc.size()); const Entry& e = arc[i];
      double climb = e.h8h < 15 ? 8.0 : (1.0 + CW * max(0, 8 + e.cp) + CW * max(0, 6 + e.rp));
      double wgt = 1.0 / sqrt(1.0 + e.chosen) * (1.0 + 0.15 * (e.g2 / 4)) * climb * (1.0 + 0.002 * max(0.0, e.q));
      if (wgt > bw) { bw = wgt; bi = i; }
    }
    Entry& e0 = arc[bi]; e0.chosen++;
    S s = e0.s; vector<uint8_t> path = e0.path; int prot = e0.prot;
    for (int k = 0; k < WALK; k++) {
      pinned_moves(s, 3, false, mv); if (mv.empty()) break;
      w.resize(mv.size()); double tot = 0;
      for (size_t j = 0; j < mv.size(); j++) { w[j] = mv[j].first == 0 ? ZWP : 1.0; tot += w[j]; }
      double r = U() * tot; size_t j = 0; while (j + 1 < mv.size() && r >= w[j]) { r -= w[j]; j++; }
      int p = s.pos, q = mv[j].second; apply_move(s, mv[j].first, q); steps++;
      path.push_back((uint8_t)q); path.push_back((uint8_t)(int8_t)(s.alt[q] - s.alt[p]));
      if ((PROT >> q) & 1) prot++;
      file2(s, path, prot);
    }
    if (el() - lastRep > 10) {
      lastRep = el(); int best17 = 99; int bg2 = 0, bcp = -99, brp = -99; for (auto& e : arc) { if (e.h8h < best17) best17 = e.h8h; if (e.g2 > bg2) bg2 = e.g2; bcp = max(bcp, e.cp); brp = max(brp, e.rp); }
      printf("[%.0fs] iters %lld steps %lld cells %zu min h8h %d max g2 %d max cp %d max rp %d merged %zu top %.0f\n", el(), iters, steps, arc.size(), best17, bg2, bcp, brp, merged.size(), merged.empty() ? -1.0 : merged.rbegin()->first);
      fflush(stdout);
    }
  }
  std::sort(mpaths.begin(), mpaths.end(), [](auto& a, auto& b) { return a.first > b.first; });
  FILE* f = fopen(out.c_str(), "w"); int nout = 0; std::unordered_set<uint64_t> done;
  for (auto& [v, path] : mpaths) {
    if (nout >= KEEP) break;
    S s = start_state(); string o;
    for (size_t i = 0; i + 1 < path.size(); i += 2) {
      int p = s.pos, q = path[i], dz = (int8_t)path[i + 1]; int delta = 0;
      if (!(s.alt[q] == s.alt[p] && q != 63 - p)) delta = dz - (s.alt[q] - s.alt[p]);
      long long T0 = s.T; apply_move(s, delta, q);
      char b[32]; snprintf(b, sizeof b, "%s(%lld, %s)", i ? ", " : "", (long long)(s.T - T0), nm(q).c_str()); o += b;
    }
    uint64_t h = hashS(s, false); if (!done.insert(h).second) continue;
    fprintf(f, "%.0f\n%s\n", v, o.c_str()); nout++;
  }
  fclose(f);
  printf("done: %zu cells, wrote %d merged prefixes to %s\n", arc.size(), nout, out.c_str());
}
