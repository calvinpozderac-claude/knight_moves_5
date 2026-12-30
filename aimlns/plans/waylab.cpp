// waylab: how well does the learned beam over the ways to a board (linebeam.h) work for boards and prices of every kind, and lessons to make it better.
//   ./build/waylab test THREADS WIDTH[,WIDTH..] CASES NET CLIMBS PRICES LINES..             PRICES: files OUT.prices of twosides.cpp and OUT.duals of patterns.cpp, or none
//   ./build/waylab lessons OUT.ways THREADS SECONDS TEACHER NET CLIMBS PRICES LINES..       TEACHER: width of the beam that looks for something better than the known way
// LINES: rows with 4 columns (value, dance squares, last square, moves up to a board) or 5 (minutes, visits too many, dance squares, last square, moves of a tour).
//
// The networks before this had learned from the linear programs that used them. For boards of tours that nearly fit (10,434 minutes with one visit too many) and equal prices for all visits
// they lost the known way within five jumps and found no other one, even with 10,000 positions (2026-12-30). So here every known way counts, with prices and conditions of every kind.
// One board in 20 (by its heights) is kept for the tests and never used for a lesson.
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
static double normal(u64& r) { return sqrt(-2 * log(max(1e-12, uniform01(r)))) * cos(6.283185307 * uniform01(r)); }
struct Climb { State s; vector<Move> m; int shape = 0; };
static vector<Climb> climbs;
static int climbShapes = 0;
struct Known { u64 dance = 0, key = 0; vector<Move> m; vector<int8_t> Ls; int kind = 0; };   // m[L] for L in Ls: waits after which the points stand in two groups; kind: 0 stored board, 1 legal tour, 2 tour with visits too many
struct Prices { array<array<float, 64>, 3> by{}; array<float, 64> low{}, at{}; bool full = false; };
static vector<Prices> library;
struct Case { Goal G; vector<State> aim, starts; float own = 0; int kind = 0; bool open = false; int left[64]; array<array<float, 64>, 3> by; };

// heights after the wait number L
static bool boardOf(const vector<Move>& m, int L, u64 dance, int16_t* z, int& entry) {
  const State s0 = startState();
  memcpy(z, s0.z, 128);
  int p = 0;
  for (int i = 0; i <= L; i++) {
    const u64 g = atLevel(z, z[p]) & ~(1ULL << (63 - p));
    if (m[i].w % PC(g)) return false;
    const int D = m[i].w / PC(g);
    if (z[63 - p] != z[p]) z[63 - p] += D;
    for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
    entry = p, p = m[i].q;
  }
  const int low = *min_element(z, z + 64), up = *max_element(z, z + 64);
  int between = 0;
  for (int q = 0; q < 64; q++) between += z[q] != low && z[q] != up;
  return up - low <= 2 && up > low && between <= 4 && !(dance >> entry & 1) && entry && (z[63] == low || z[63] == up);
}
static float firstSum() { static const float f = [] { const State s = startState(); float r = 0; for (int q = 0; q < 64; q++) r += s.z[q]; return r; }(); return f; }

static bool makeCase(const Known& k, u64& r, Case& c, bool lessons) {
  int16_t z[64];
  int entry = 0;
  const int L = k.Ls[(size_t)(pow(uniform01(r), 1.3) * k.Ls.size())];   // rather one of the first
  if (!boardOf(k.m, L, k.dance, z, entry)) return false;
  State s = startState(), n;
  vector<State> all{s};
  int climb = -1;
  for (int i = 0; i < L; i++) {
    if (climb < 0 && s.z[s.pos] == s.z[63]) climb = i;
    const u64 g = atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos));
    if (!step(s, k.m[i].w / PC(g), k.m[i].q, n)) return false;
    s = n, s.in = 0, s.ex = s.pd = 0, all.push_back(s);
  }
  if (climb < 18) return false;
  const u64 dance = k.dance;
  for (size_t i = climb + 1; i < all.size(); i++) if (dance >> all[i].pos & 1) return false;   // the beam makes no such ways
  for (int q = 1; q < 63; q++) if (!(dance >> q & 1) && visitsLeft(s, q) < (q == s.pos)) return false;
  Goal& G = c.G;
  G = Goal();
  G.dance = dance, G.rest = ~dance, G.spares = 0;
  G.low = *min_element(z, z + 64), G.up = *max_element(z, z + 64);
  G.perWait = 4, G.alone = 3, G.mend = 3, G.stepped = true;
  // prices
  const double kind = uniform01(r);
  if (kind < .5 || library.empty()) {
    const float level = 45 * uniform01(r), spread = .6 * uniform01(r);
    const bool flat = uniform01(r) < .6;
    for (int q = 0; q < 64; q++) { const float p = level * exp(spread * normal(r)); for (int j = 0; j < 3; j++) c.by[j][q] = flat ? p : p * 2 * uniform01(r); }
    c.kind = 0;
  } else {
    const Prices& p = library[rng(r) % library.size()];
    const float level = .5f + (float)uniform01(r), spread = .35 * uniform01(r);
    for (int q = 0; q < 64; q++) { const float x = level * exp(spread * normal(r)); for (int j = 0; j < 3; j++) c.by[j][q] = p.by[j][q] * x; }
    c.kind = 1;
  }
  for (int q = 0; q < 64; q++) if (dance >> q & 1 || !q || q == 63) for (int j = 0; j < 3; j++) c.by[j][q] = 0;
  // limits: some squares may be visited just as often as the known way does, or once more
  const double tight = uniform01(r) < .5 ? 0 : uniform01(r);
  for (int q = 0; q < 64; q++) {
    const int used = q ? 3 - visitsLeft(s, q) + (q == s.pos) : 0;
    c.left[q] = q && q < 63 && !(dance >> q & 1) && uniform01(r) < tight ? min(3, used + (int)(rng(r) % 4 == 0)) : 3;
  }
  for (int q = 0; q < 64; q++) {
    const bool has = q && q < 63 && !(dance >> q & 1);
    G.end[q] = dance >> q & 1 ? 0 : z[q];
    G.price[q] = has ? (c.by[0][q] + c.by[1][q] + c.by[2][q]) / 3 : 0;
    for (int v = 0; v < 4; v++) G.step[q][v] = G.view[q][v] = has ? c.by[max(0, min(2, c.left[q] - max(v, 1)))][q] : 0;
    if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
    G.label[q][0] = G.label[q][1] = 0, G.entry[q] = q == entry ? 0 : 1e9f;
  }
  // which of the groups of dance squares are given
  c.open = uniform01(r) < .4;
  const double forced = c.open ? pow(uniform01(r), 1.5) : 2, size = c.open && uniform01(r) < .7 ? 25 * uniform01(r) : 0;
  for (u64 t = dance; t; t &= t - 1) {
    const int q = __builtin_ctzll(t);
    if (z[q] != G.low && z[q] != G.up) continue;
    if (uniform01(r) < forced) G.label[q][z[q] == G.low ? 0 : 1] = 2000;
    else G.label[q][1] = size * normal(r);
  }
  if (c.open && uniform01(r) < .7) {
    const float wide = 40 * uniform01(r);
    for (int q = 1; q < 63; q++) if (q != entry && !(dance >> q & 1)) G.entry[q] = wide * normal(r);
    G.entry[entry] = -wide * uniform01(r);
  }
  static const int easy = getenv("EASY") ? atoi(getenv("EASY")) : 0;   // tests: 1: all groups and arrival squares open, equal prices of 25; 2: only equal prices; 3: only open
  if (easy) {
    if (easy != 3) for (int q = 0; q < 64; q++) { c.left[q] = 3; const bool has = q && q < 63 && !(dance >> q & 1); G.price[q] = has ? 25 : 0; for (int j = 0; j < 3; j++) c.by[j][q] = has ? 25 : 0; for (int v = 0; v < 4; v++) G.step[q][v] = G.view[q][v] = has ? 25 : 0; }
    if (easy != 2) for (int q = 0; q < 64; q++) G.label[q][0] = G.label[q][1] = 0, G.entry[q] = 0;
  }
  auto taken = [&](State x) { for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int j = c.left[q]; j < 3; j++) if (visitsLeft(x, q)) useVisit(x.b0, x.b1, q); x.in = 0, x.ex = x.pd = 0; return x; };
  auto costOf = [&](const State& x) {   // of a climb, before the visits are taken off
    float cost = firstSum() - x.T;
    for (int q = 0; q < 64; q++) cost -= x.z[q];
    for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) { const int v = 3 - visitsLeft(x, q) + (q == x.pos); for (int j = 0; j < v && j < 3; j++) cost += c.by[j][q]; }
    return cost;
  };
  c.aim.clear(), c.starts.clear();
  for (size_t i = climb; i < all.size(); i++) c.aim.push_back(taken(all[i]));
  // what the known way costs
  c.own = costOf(all[climb]);
  for (size_t j = 0; j + 1 < c.aim.size(); j++) { const State &a = c.aim[j], &b = c.aim[j + 1]; c.own += G.step[b.pos][visitsLeft(a, b.pos)] - max(0, b.z[63 - a.pos] - a.z[63 - a.pos]); }
  const State& last = c.aim.back();
  c.own -= max(0, z[63 - last.pos] - last.z[63 - last.pos]);
  c.own += G.entry[entry];
  for (u64 t = dance; t; t &= t - 1) { const int q = __builtin_ctzll(t); c.own += G.label[q][z[q] == G.low]; }
  // climbs: the cheapest two of every shape, and some others
  int used[64];
  for (int q = 0; q < 64; q++) used[q] = dance >> q & 1 ? 3 - visitsLeft(all[climb], q) + (q == all[climb].pos) : 0;
  static thread_local vector<pair<float, int>> order;
  order.clear();
  for (int i = 0; i < (int)climbs.size(); i++) {
    const State& x = climbs[i].s;
    bool room = true;
    for (int q = 0; q < 63 && room; q++) { const int v = 3 - visitsLeft(x, q) + (q == x.pos); room = dance >> q & 1 ? v == used[q] || (v < used[q] && q != 61) : v <= c.left[q]; }
    if (room) order.push_back({costOf(x), i});
  }
  sort(order.begin(), order.end());
  static thread_local vector<int8_t> had;
  had.assign(climbShapes, 0);
  size_t first = 0;
  for (size_t i = 0; i < order.size(); i++) if (auto& h = had[climbs[order[i].second].shape]; h < 2) h++, swap(order[first++], order[i]);
  const size_t many = min(order.size(), max<size_t>(first + 200, 1200));
  for (size_t i = first; i < many; i++) swap(order[i], order[i + rng(r) % (order.size() - i)]);
  bool there = false;
  for (size_t i = 0; i < many; i++) { c.starts.push_back(taken(climbs[order[i].second].s)), c.starts.back().sc = order[i].first; there |= LineBeam::alike(c.starts.back(), c.aim[0]); }
  if (!there && lessons) c.starts.push_back(c.aim[0]), c.starts.back().sc = costOf(all[climb]);
  return true;
}
static float scaleOf(const Case& c) { float sum = 0; int n = 0; for (int q = 1; q < 63; q++) if (!(c.G.dance >> q & 1)) sum += c.G.price[q], n++; return max(1.f, sum / n / 1.5f); }
static void setUp(LineBeam& b, const Case& c) { b.G = c.G, b.gift = 0, b.mostGifts = 0, b.scale = scaleOf(c), b.loose = 0, b.someone = false, b.caps.clear(), b.toll = nullptr; }
static float bestCost(const LineBeam& b, const LineBeam::Found** which = nullptr) { float top = 1e9; for (auto& y : b.found) if (y.second.cost < top) { top = y.second.cost; if (which) *which = &y.second; } return top; }

int main(int argc, char** argv) {
  initTables();
  const string mode = argc > 1 ? argv[1] : "";
  if (argc < 8 || (mode != "test" && mode != "lessons")) return printf("see the head of plans/waylab.cpp\n"), 1;
  const bool test = mode == "test";
  int a = 2;
  const string out = test ? "" : argv[a++];
  const int threads = atoi(argv[a++]);
  const double limit = test ? 1e9 : atof(argv[a++]);
  vector<int> widths;
  { stringstream ss(argv[a++]); for (string x; getline(ss, x, ',');) widths.push_back(stoi(x)); }
  const size_t cases = test ? atol(argv[a++]) : 0;
  vector<unique_ptr<LineNet>> nets;
  { stringstream ss(argv[a++]); for (string x; getline(ss, x, ',');) { nets.push_back(make_unique<LineNet>()); if (!nets.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  { stringstream ss(argv[a++]); unordered_set<u64> known; for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { Climb c; c.m = parseMoves(l); if (!c.m.empty() && replay(c.m, c.s) && known.insert(hashState(c.s)).second) climbs.push_back(c); } } }
  { unordered_map<u64, int> n; for (auto& c : climbs) c.shape = n.emplace(hashHeights(c.s.z) ^ ZP[c.s.pos], (int)n.size()).first->second; climbShapes = n.size(); }
  { stringstream ss(argv[a++]); for (string fn; getline(ss, fn, ',');) {
      ifstream f(fn);
      for (string l; getline(f, l);) {
        const size_t bar = l.rfind('|');
        if (bar == string::npos) continue;
        stringstream s2(l.substr(bar + 1));
        vector<float> x;
        for (float y; s2 >> y;) x.push_back(y);
        Prices p;
        if (x.size() == 64) for (int q = 0; q < 64; q++) p.by[0][q] = p.by[1][q] = p.by[2][q] = x[q];
        else if (x.size() == 192) for (int q = 0; q < 64; q++) p.by[0][q] = p.by[1][q] = p.by[2][q] = x[q], p.low[q] = x[64 + q], p.at[q] = x[128 + q], p.full = true;
        else if (x.size() == 320) { int i = 0; for (auto* v : {&p.by[0], &p.by[1], &p.by[2], &p.low, &p.at}) for (float& y : *v) y = x[i++]; p.full = true; }
        else continue;
        library.push_back(p);
      }
    } }
  vector<Known> lines[2];   // for lessons / for tests
  unordered_set<u64> seen;
  size_t bad = 0;
  for (; a < argc; a++) {
    ifstream f(argv[a]);
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if ((c.size() != 4 && c.size() != 5) || c.back().empty() || c.back()[0] != '(') continue;
      Known k;
      string d = c.size() == 4 ? c[1] : c[2];
      if (const size_t p = d.find_first_of("/+*#~"); p != string::npos) d = d.substr(0, p);
      k.dance = strtoull(d.c_str(), nullptr, 16), k.kind = c.size() == 4 ? 0 : atoi(c[1].c_str()) ? 2 : 1;
      k.m = parseMoves(c.back());
      if (c.size() == 5 && string(argv[a]).find("stored") != string::npos) k.kind = 0;
      int16_t z[64];
      int entry = 0;
      if (c.size() == 4) { int L = k.m.size() - 1; while (L >= 0 && !k.m[L].w) L--; if (L >= 25 && boardOf(k.m, L, k.dance, z, entry)) k.Ls.push_back(L); }
      else for (int i = 28; i < (int)k.m.size() && i < 72 && k.Ls.size() < 7; i++) if (k.m[i].w && boardOf(k.m, i, k.dance, z, entry)) k.Ls.push_back(i);
      if (k.Ls.empty()) { bad++; continue; }
      boardOf(k.m, k.Ls[0], k.dance, z, entry);
      k.m.resize(k.Ls.back() + 1);
      u64 way = 7;
      for (auto& x : k.m) way = mixKey(way, x.q + 100, x.w + 7);
      if (!seen.insert(way).second) continue;
      k.key = hashHeights(z) ^ k.dance;
      lines[((k.key ^ k.key >> 31) * 0x9E3779B97F4A7C15ULL >> 33) % 20 == 0].push_back(k);
    }
  }
  printf("%zu ways for lessons, %zu for tests, %zu lines without a board; %zu climbs of %d shapes, %zu sets of prices\n", lines[0].size(), lines[1].size(), bad, climbs.size(), climbShapes, library.size()), fflush(stdout);
  merge_options(3, nullptr, 40, 6);
  const auto& L = lines[test && !getenv("SEEN")];   // SEEN=1: a test on boards that the lessons came from
  if (L.empty()) return 1;
  // kinds are drawn equally often: stored boards, legal tours, tours with visits too many
  vector<int> of[3];
  for (int i = 0; i < (int)L.size(); i++) of[L[i].kind].push_back(i);
  for (auto& x : of) if (x.empty()) for (int i = 0; i < (int)L.size(); i++) x.push_back(i);
  mutex mu;
  const double t0 = seconds();
  atomic<size_t> next{0};
  if (test) {
    struct Sum { long n = 0, none = 0, good = 0; double gap = 0, ms = 0; };
    map<array<int, 4>, Sum> sums;   // network, width, kind of way (0-2, 3: all), open or not / kind of prices
    vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&] {
      LineBeam b;
      for (size_t i; (i = next++) < cases;) {
        u64 r = 88172645463325252ULL ^ (i + 1) * 0x9E3779B97F4A7C15ULL;
        for (int k = 0; k < 6; k++) rng(r);
        const auto& pick = of[i % 3];
        Case c;
        if (!makeCase(L[pick[rng(r) % pick.size()]], r, c, false)) continue;
        if (getenv("RULES")) {   // does `judge` call a position of the known way dead?
          for (size_t j = 0; j + 1 < c.aim.size(); j++) {
            const State& e = c.aim[j + 1];
            const u64 can = (e.b0 | e.b1) & ~c.G.dance & ~(1ULL << 63);
            const bool plain = judge(c.G, e.z).ok, strict = judge(c.G, e.z, can).ok;
            if (plain && strict) continue;
            lock_guard<mutex> g(mu);
            printf("case %zu, jump %zu of %zu: dead by %s; groups %d/%d;", i, j, c.aim.size() - 1, plain ? "the new rules" : "the old rules", c.G.low, c.G.up);
            for (u64 t2 = c.G.dance; t2; t2 &= t2 - 1) { const int s2 = __builtin_ctzll(t2), o = 63 - s2; const bool ml = c.G.label[s2][0] >= 1000, mu2 = c.G.label[s2][1] >= 1000; if (ml || mu2) { const int e2 = [&] { for (int q = 0; q < 64; q++) if (!(c.G.dance >> q & 1) && e.z[q] == e.z[s2]) return c.G.end[q]; return 127; }(); if (e2 != 127 ? e2 != (ml ? c.G.low : c.G.up) : e.z[s2] > c.G.up || (mu2 && e.z[s2] < c.G.up)) printf(" %d(%s) at %d with %d, opposite at %d ends %d visits %d;", s2, ml ? "low" : "up", (int)e.z[s2], e2, (int)e.z[o], c.G.end[o], visitsLeft(e, o)); } }
            printf("\n");
            if (plain) {   // which square and rule?
              const Goal& G = c.G;
              int top[2] = {-100, -100};
              for (u64 t2 = G.rest; t2; t2 &= t2 - 1) { const int q = __builtin_ctzll(t2); if (e.z[q] != G.end[q]) { int& m = top[G.end[q] != G.low]; m = max<int>(m, e.z[q]); } }
              printf("   highest that go down / up: %d %d;", top[0], top[1]);
              for (u64 t2 = G.dance; t2; t2 &= t2 - 1) {
                const int s2 = __builtin_ctzll(t2), y = e.z[s2], o = 63 - s2;
                const bool ml = G.label[s2][0] >= 1000, mu2 = G.label[s2][1] >= 1000;
                if (!ml && !mu2) continue;
                int e2 = 127;
                for (u64 t3 = G.rest & ~G.spares; t3; t3 &= t3 - 1) if (e.z[__builtin_ctzll(t3)] == y) e2 = G.end[__builtin_ctzll(t3)];
                const bool lift = can >> o & 1 && e.z[o] > G.end[o];
                if (e2 != 127 && e2 != (ml ? G.low : G.up)) { if (!lift || (ml && top[0] <= y)) printf(" %s must be %s, at %d with those that end at %d, lift %d;", nm(s2).c_str(), ml ? "low" : "up", y, e2, lift); }
                else if (e2 == 127 && (ml ? y > G.low && top[0] < y : (y > G.up && top[1] < y) || (y < G.up && !lift))) printf(" %s must be %s, alone at %d, lift %d;", nm(s2).c_str(), ml ? "low" : "up", y, lift);
              }
              printf("\n");
            }
            if (!plain || getenv("ALLHEIGHTS")) {
              printf("   knight %d -> %d; heights (d: dance):", (int)c.aim[j].pos, (int)e.pos);
              for (int y = 30; y >= -12; y--) { bool any = false; for (int q = 0; q < 64; q++) if (e.z[q] == y) { if (!any) printf(" | %d:", y), any = true; printf(" %c%d%s", 'a' + q % 8, q / 8 + 1, c.G.dance >> q & 1 ? "d" : c.G.end[q] == c.G.up ? "U" : "L"); } }
              printf("\n");
            }
            break;
          }
          continue;
        }
        if (getenv("WHY")) {   // can the beam finish the known way at all?
          setUp(b, c), b.net = nets[0].get();
          vector<State> only{c.aim.back()};
          only[0].sc = 0;
          b.run(only, 10, 1, 1e9, r, 0, 400);
          const State& e = c.aim.back();
          string t = b.found.empty() ? "NOT FINISHED" : "finished";
          int16_t z2[64];
          memcpy(z2, e.z, sizeof z2);
          const int A = e.z[e.pos], O = 63 - e.pos;
          u64 g2 = atLevel(e.z, A) & ~(1ULL << O);
          int goal = -100, deepest = 60;
          for (u64 t2 = g2 & c.G.rest; t2; t2 &= t2 - 1) { const int q = __builtin_ctzll(t2); goal = max(goal, c.G.end[q]), deepest = min(deepest, A - c.G.end[q]); }
          lock_guard<mutex> g(mu);
          printf("%s: knight on %d at level %d, group of %d, goal %d, may sink %d; ends %d/%d; opposite %d at %d;", t.c_str(), (int)e.pos, A, (int)PC(g2), goal, deepest, c.G.low, c.G.up, O, (int)e.z[O]);
          int left = 0;
          for (int q = 0; q < 64; q++) if (!(c.G.dance >> q & 1) && e.z[q] != c.G.end[q] && !(g2 >> q & 1)) left++, printf(" %d at %d should be at %d", q, (int)e.z[q], c.G.end[q]);
          printf(" | %d points off the dance are elsewhere\n", left), fflush(stdout);
        }
        if (getenv("LOSTAT")) {   // after which jump is the known way gone? and is another one found that is as good?
          string line = to_string(L[pick[0]].kind);
          setUp(b, c), b.net = nets[0].get();
          for (int w : widths) { int lost; b.run(c.starts, w, 40, 1e9, r, 0, 400, &c.aim, nullptr, &lost); line += " " + to_string(lost) + (bestCost(b) < c.own + 1 ? "+" : bestCost(b) < c.own + 1000 ? "o" : "-"); }
          lock_guard<mutex> g(mu);
          printf("lost %s of %zu\n", line.c_str(), c.aim.size() - 1);
          continue;
        }
        // the best answer of all, the known way included, is what every beam is measured against
        vector<pair<array<int, 2>, pair<float, double>>> got;
        float top = c.own;
        for (int k = 0; k < (int)nets.size(); k++) for (int w : widths) {
          setUp(b, c), b.net = nets[k].get();
          const double t1 = seconds();
          b.run(c.starts, w, 40, 1e9, r, 0, 400);
          const float x = bestCost(b);
          got.push_back({{k, w}, {x, (seconds() - t1) * 1000}}), top = min(top, x);
        }
        lock_guard<mutex> g(mu);
        for (auto& [id, x] : got) for (const array<int, 4>& key : {array<int, 4>{id[0], id[1], (int)(i % 3), 9}, array<int, 4>{id[0], id[1], 3, 9}, array<int, 4>{id[0], id[1], 3, c.open}, array<int, 4>{id[0], id[1], 3, 2 + c.kind}}) {
          auto& s = sums[key];
          const bool none = x.first > 1000 + c.own;
          s.n++, s.none += none, s.good += x.first < top + 1, s.gap += min(200.f, x.first - top), s.ms += x.second;
        }
      }
    });
    for (auto& x : th) x.join();
    static const char* const kinds[] = {"stored boards", "legal tours", "tours with visits too many", "all"}, *const what[] = {", groups given", ", groups open", ", simple prices", ", prices of linear programs"};
    for (auto& [k, s] : sums) printf("network %d width %5d, %s%s: %ld cases, nothing found %.1f%%, within a minute of the best %.1f%%, minutes behind %.1f, %.0f ms\n", k[0], k[1], kinds[k[2]], k[3] == 9 ? "" : what[k[3]], s.n, 100. * s.none / s.n, 100. * s.good / s.n, s.gap / s.n, s.ms / s.n);
    return 0;
  }
  ofstream f(out, ios::binary | ios::app);
  long made = 0, ways = 0, better = 0, kept = 0, none = 0;
  double told = seconds();
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
    u64 r = (u64)time(nullptr) * 0x9E3779B97F4A7C15ULL ^ (t + 1) * 0xD1B54A32D192ED03ULL;
    for (int k = 0; k < 9; k++) rng(r);
    LineBeam b;
    while (seconds() - t0 < limit && access((out + ".STOP").c_str(), F_OK)) {
      const auto& pick = of[rng(r) % 3];
      Case c;
      if (!makeCase(L[pick[rng(r) % pick.size()]], r, c, true)) continue;
      const LineNet* net = nets[rng(r) % nets.size()].get();
      setUp(b, c), b.net = net;
      bool other = false;
      static const double share = getenv("TEACH_SHARE") ? atof(getenv("TEACH_SHARE")) : 1;   // the teacher looks at so many of the cases
      if (widths[0] > 0 && uniform01(r) < share) {   // a cheaper way than the known one? Then that is the lesson
        b.run(c.starts, widths[0], 40, 1e9, r, 0, 200);
        const LineBeam::Found* y = nullptr;
        if (bestCost(b, &y) < c.own - .5f && y) {
          vector<State> aim;
          vector<LineBeam::Back> back;
          int at = y->index;
          for (int l = y->level; l > 0; l--) back.push_back(b.hist[l][at]), at = b.hist[l][at].parent;
          State s = c.starts[b.hist[0][at].parent], n;
          aim.push_back(s);
          bool ok = true;
          for (int l = back.size() - 1; l >= 0 && ok; l--) ok = step(s, back[l].w / PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), back[l].q, n), n.in = 0, n.ex = n.pd = 0, s = n, aim.push_back(s);
          if (ok && aim.size() > 6) c.aim = aim, other = true;
        } else if (!y) { lock_guard<mutex> g(mu); none++; }
      }
      vector<LineBeam::Lesson> lessons;
      static const int ws[] = {60, 100, 150, 300, 600};
      int lost;
      b.run(c.starts, ws[rng(r) % 5], c.aim.size() + 1, 1e9, r, 0, 60, &c.aim, &lessons, &lost);
      lock_guard<mutex> g(mu);
      ways++, better += other, kept += lost < 0;
      static const double part = getenv("PART") ? atof(getenv("PART")) : 1;   // so many of the lessons are written: more different ways for the same memory
      for (auto& y : lessons) if (uniform01(r) < part) made++, y.write(f);
      if (seconds() - told > 60) told = seconds(), printf("%.0f s: %ld ways, a cheaper one found for %.0f%%, no way found for %.0f%%, followed to the end by the narrow beam %.0f%%; %ld lessons\n", seconds() - t0, ways, 100. * better / ways, 100. * none / ways, 100. * kept / ways, made), fflush(stdout);
    }
  });
  for (auto& x : th) x.join();
  printf("%ld ways, a cheaper one found for %.0f%%, no way found for %.0f%%; %ld lessons\n", ways, 100. * better / max(1L, ways), 100. * none / max(1L, ways), made);
}
