// linelab: trains the order of the beam in linebeam.h.
//   ./build/linelab lessons OUT.bin THREADS SECONDS WIDTH NET|- CLIMBS.txt[,..] LINES.tsv..     LINES: value, dance squares, last square, moves up to a board
//                                           (plans/train_sides.py trains the network on them)
//   ./build/linelab recall THREADS WIDTH[,WIDTH..] CASES NET|- CLIMBS LINES..                  how often the beam finds a way to the board of a line with just the visits that the line used
//   ./build/linelab fit OUT.txt THREADS WIDTH NET CLIMBS LATEST TOURS..      other beginnings for tours, also for tours that are not legal because they use a square too often:
//                                           the later part stays, from the board on or from one of the LATEST waits after it. TOURS: minutes, visits too many, squares, last, moves
//
// A case is a known way with its board: where every point must end, on which square the way ends, and how many visits it may use. The visits that the way leaves are taken
// away, all of them or a part, as if a walk used them.
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
struct Case { Goal G; int taken[64]; vector<State> aim, starts; };
static vector<State> climbs;
static void readClimbs(const string& files) {
  stringstream ss(files);
  for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { State s; const auto m = parseMoves(l); if (!m.empty() && replay(m, s)) climbs.push_back(s); } }
}
static bool take(State& s, const int* taken) {
  for (int q = 0; q < 63; q++) if (visitsLeft(s, q) - taken[q] < (q == s.pos)) return false;
  for (int q = 0; q < 63; q++) for (int i = 0; i < taken[q]; i++) useVisit(s.b0, s.b1, q);
  return true;
}
static bool makeCase(const vector<Move>& m, u64 dance, double full, size_t most, u64& r, Case& c) {
  int L = m.size() - 1;
  while (L >= 0 && !m[L].w) L--;
  if (L < 25) return false;
  const State s0 = startState();
  State s = s0, n;
  vector<State> all{s0};
  int climb = -1;
  for (int i = 0; i < L; i++) {
    if (climb < 0 && s.z[s.pos] == s.z[63]) climb = i;
    const u64 g = atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos));
    if (m[i].w % PC(g) || !step(s, m[i].w / PC(g), m[i].q, n)) return false;
    s = n, s.in = 0, s.ex = s.pd = 0, all.push_back(s);
  }
  if (climb < 18) return false;
  // the board after the last wait
  const u64 g = atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos));
  const int D = m[L].w / PC(g);
  int16_t z[64];
  memcpy(z, s.z, sizeof z);
  if (s.z[63 - s.pos] != s.z[s.pos]) z[63 - s.pos] += D;
  for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
  Goal& G = c.G;
  G = Goal();
  G.dance = dance, G.rest = ~dance, G.spares = 0;
  G.low = *min_element(z, z + 64), G.up = *max_element(z, z + 64);
  if (G.up - G.low > 2 || G.up == G.low) return false;
  int between = 0;   // points between the groups join the upper one with its next wait
  for (int q = 0; q < 64; q++) between += z[q] != G.low && z[q] != G.up;
  if (between > 4 || z[63] == G.low + 1 && G.up == G.low + 2) return false;
  if (dance >> s.pos & 1) return false;
  for (int q = 0; q < 64; q++) {
    G.end[q] = z[q], G.price[q] = 1.5f * (full > 1 ? 1 : exp(.8f * (float)(uniform01(r) - .5))), G.entry[q] = q == s.pos ? 0 : 1e9f;
    G.label[q][0] = G.label[q][1] = 0;
    if (dance >> q & 1) G.label[q][z[q] == G.low ? 0 : 1] = 200;
    if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
  }
  G.perWait = 4, G.alone = 3, G.mend = 3;
  // lessons: a third of the cases with all visits free, the others with most of those taken that the way leaves
  const bool open = full <= 1 && uniform01(r) < .35;
  const double mostly = full > 1 ? full : .3 + .7 * uniform01(r);
  for (int q = 0; q < 64; q++) {
    const int left = visitsLeft(s, q) - (q == s.pos);
    c.taken[q] = q == 63 || dance >> q & 1 || open ? 0 : uniform01(r) < mostly ? left : (int)(uniform01(r) * (left + 1));
  }
  c.aim.assign(all.begin() + climb, all.end());
  for (auto& x : c.aim) if (!take(x, c.taken)) return false;
  // climbs with the same visits on the dance squares and enough left for the rest
  c.starts.clear();
  const auto used = [&](const State& x) { array<int, 64> u{}; for (int q = 0; q < 64; q++) if (dance >> q & 1) u[q] = 3 - visitsLeft(x, q) + (q == x.pos); return u; };
  const auto mine = used(all[climb]);
  vector<int> ids(climbs.size());
  for (size_t i = 0; i < ids.size(); i++) ids[i] = i;
  for (size_t i = ids.size(); i > 1; i--) swap(ids[i - 1], ids[rng(r) % i]);
  for (int i : ids) {
    if (c.starts.size() >= most) break;
    State x = climbs[i];
    x.in = 0, x.ex = x.pd = 0;
    if (used(x) != mine || !take(x, c.taken)) continue;
    c.starts.push_back(x);
  }
  bool there = false;
  for (auto& x : c.starts) there |= LineBeam::alike(x, c.aim[0]);
  if (!there) c.starts.push_back(c.aim[0]);
  for (auto& x : c.starts) {  // the visits that are taken do not count
    State y = x;
    float cost = 0;
    int first = 0;
    for (int q = 0; q < 64; q++) first += s0.z[q], cost -= y.z[q];
    cost += first - y.T;
    for (int q = 1; q < 63; q++) cost += G.price[q] * (3 - visitsLeft(y, q) - c.taken[q] + (q == y.pos));
    x.sc = cost;
  }
  return true;
}
// The later part of a tour, from wait number L on, as a case. False if the points do not stand in two groups there.
static bool laterPart(const vector<Move>& m, int L, u64 dance, Case& c, vector<int>& levels, int& T0) {
  State s = startState();
  int16_t z[64];
  int p = 0;
  memcpy(z, s.z, sizeof z);
  levels.assign(m.size(), 0);
  T0 = 0;
  int16_t at[64];
  int entry = -1;
  for (size_t i = 0; i < m.size(); i++) {
    const u64 g = atLevel(z, z[p]) & ~(1ULL << (63 - p));
    const int D = m[i].w / PC(g);
    if (m[i].w % PC(g)) return false;
    levels[i] = D;
    if (z[63 - p] != z[p]) z[63 - p] += D;
    for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
    if ((int)i <= L) T0 += m[i].w;
    if ((int)i == L) memcpy(at, z, sizeof at), entry = p;
    p = m[i].q;
  }
  Goal& G = c.G;
  G = Goal();
  G.dance = dance, G.rest = ~dance, G.spares = 0;
  G.low = *min_element(at, at + 64), G.up = *max_element(at, at + 64);
  if (G.up - G.low > 2 || G.up == G.low || dance >> entry & 1 || entry == 0) return false;
  int between = 0;
  for (int q = 0; q < 64; q++) between += at[q] != G.low && at[q] != G.up;
  if (between > 4 || (at[63] != G.low && at[63] != G.up)) return false;
  for (int q = 0; q < 64; q++) {
    static const float visit = getenv("VISIT") ? atof(getenv("VISIT")) : 1.5f;   // small: ways with more minutes first, not those with fewer visits
    G.end[q] = at[q], G.price[q] = visit, G.entry[q] = q == entry ? 0 : 1e9f;
    G.label[q][0] = G.label[q][1] = 0;
    if (dance >> q & 1) G.label[q][at[q] == G.low ? 0 : 1] = 200;
    if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
    c.taken[q] = 0;
  }
  G.perWait = 4, G.alone = 3, G.mend = 3;
  for (size_t i = L; i < m.size(); i++) if (m[i].q != 63) c.taken[m[i].q]++;
  for (int q = 0; q < 63; q++) if (c.taken[q] > 3) return false;
  c.starts.clear(), c.aim.clear();
  int first = 0;
  const State s0 = startState();
  for (int q = 0; q < 64; q++) first += s0.z[q];
  for (auto& y : climbs) {
    State x = y;
    x.in = 0, x.ex = x.pd = 0;
    float cost = first - y.T;
    for (int q = 0; q < 64; q++) cost -= y.z[q];
    for (int q = 1; q < 63; q++) cost += G.price[q] * (3 - visitsLeft(y, q) + (q == y.pos));
    if (!take(x, c.taken)) continue;
    x.sc = cost;
    c.starts.push_back(x);
  }
  return !c.starts.empty();
}
int main(int argc, char** argv) {
  initTables();
  const string mode = argv[1];
  if (mode == "fit") {
    const string out = argv[2];
    const int threads = atoi(argv[3]), width = atoi(argv[4]), latest = atoi(argv[7]);
    LineNet net;
    if (!net.load(argv[5])) return printf("no network\n"), 1;
    readClimbs(argv[6]);
    struct Tour { int T, bought; u64 dance; vector<Move> m; };
    vector<Tour> tours;
    unordered_set<string> seen;
    for (int a = 8; a < argc; a++) {
      ifstream f(argv[a]);
      for (string row; getline(f, row);) {
        vector<string> c;
        stringstream ss(row);
        for (string x; getline(ss, x, '\t');) c.push_back(x);
        if (c.size() < 5 || !seen.insert(c[4]).second) continue;
        tours.push_back({atoi(c[0].c_str()), atoi(c[1].c_str()), strtoull(c[2].c_str(), nullptr, 16), parseMoves(c[4])});
      }
    }
    stable_sort(tours.begin(), tours.end(), [](const Tour& a, const Tour& b) { return a.T - 30 * a.bought > b.T - 30 * b.bought; });
    printf("%zu tours, %zu climbs\n", tours.size(), climbs.size()), fflush(stdout);
    merge_options(3, nullptr, 40, 6);
    mutex mu;
    ofstream f(out, ios::app);
    atomic<size_t> next{0};
    unordered_set<u64> known;
    long parts = 0, none = 0, hits = 0, legal = 0, noClimb = 0;
    int best = 0;
    const double t0 = seconds();
    vector<thread> th;
    for (int k = 0; k < threads; k++)
      th.emplace_back([&, k] {
        LineBeam beam;
        beam.net = &net;
        for (size_t i; (i = next++) < tours.size();) {
          const auto& x = tours[i];
          vector<int> levels;
          int T0, done = 0;
          for (int L = 28; L < (int)x.m.size() - 40 && done <= latest; L++) {
            if (!x.m[L].w) continue;
            Case c;
            const bool any = laterPart(x.m, L, x.dance, c, levels, T0);
            if (!any && c.G.up == c.G.low) continue;
            if (!any && (c.G.up - c.G.low > 2 || !c.starts.empty())) continue;
            u64 h = 77;
            for (int q = 0; q < 64; q++) h = mixKey(h, (u64)(c.G.end[q] + 50) * 8 + c.taken[q], (u64)(c.G.label[q][0] > 0) * 2 + (c.G.entry[q] < 1) + 5);
            {
              lock_guard<mutex> g(mu);
              if (!known.insert(h).second) { done++; continue; }
            }
            done++;
            if (!any) { lock_guard<mutex> g(mu); parts++, noClimb++; continue; }
            beam.G = c.G;
            const int n = beam.run(c.starts, width, 40 + 2 * done, 190, 5 + L, 0, 400);
            lock_guard<mutex> g(mu);
            parts++;
            if (!n) { none++; continue; }
            hits++;
            // the longest of the new beginnings with the old later part, by the real rules
            vector<pair<int, u64>> longest;
            for (auto& y : beam.found) longest.push_back({-y.second.gain, y.first});
            sort(longest.begin(), longest.end());
            for (auto& [g_, key_] : longest) {
              const auto& y = *beam.found.find(key_);
              vector<Move> m;
              int at = y.second.index;
              for (int l = y.second.level; l > 0; l--) m.push_back({beam.hist[l][at].w, beam.hist[l][at].q}), at = beam.hist[l][at].parent;
              const State& start = c.starts[beam.hist[0][at].parent];
              reverse(m.begin(), m.end());
              // the climb as moves: the first one of the list that leads there
              const vector<Move>* climb = nullptr;
              static vector<vector<Move>> texts;
              if (texts.empty()) { stringstream ss(argv[6]); for (string fn; getline(ss, fn, ',');) { ifstream g(fn); for (string l; getline(g, l);) if (l[0] == '(') texts.push_back(parseMoves(l)); } }
              for (auto& t : texts) { State e; if (!t.empty() && t.back().q == start.pos && replay(t, e) && !memcmp(e.z, start.z, sizeof e.z) && e.T == start.T) { State e2 = e; if (take(e2, c.taken) && e2.b0 == start.b0 && e2.b1 == start.b1) { climb = &t; break; } } }
              if (!climb) continue;
              vector<Move> all = *climb;
              all.insert(all.end(), m.begin(), m.end());
              State s;
              if (!replay(all, s)) continue;
              bool ok = true;
              for (size_t j = L; j < x.m.size() && ok; j++) {
                State o;
                const int D = (int)j == L ? y.second.w : levels[j], T = s.T;
                ok = step(s, D, x.m[j].q, o);
                if (ok) all.push_back({o.T - T, x.m[j].q}), s = o;
              }
              if (!ok || s.pos != 63) continue;
              legal++;
              if (s.T > best) { best = s.T, printf("%d minutes: tour %zu (%d with %d too many), %d waits after the board\n", best, i, x.T, x.bought, done - 1), fflush(stdout); }
              if (s.T > 10382) { f << "*** " << s.T << " minutes | " << movesText(all) << "\n", f.flush(); printf("*** %d minutes\n", s.T), fflush(stdout); }
              break;
            }
          }
          lock_guard<mutex> g(mu);
          if (i % 200 == 199) printf("%zu tours: %ld later parts, no climb fits %ld, no beginning %ld, a beginning %ld (%ld legal), best %d, %.0f s\n", i + 1, parts, noClimb, none, hits, legal, best, seconds() - t0), fflush(stdout);
        }
      });
    for (auto& t : th) t.join();
    printf("done: %ld later parts, no climb fits %ld, no beginning %ld, a beginning %ld (%ld legal), best %d, %.0f s\n", parts, noClimb, none, hits, legal, best, seconds() - t0);
    return 0;
  }
  const bool recall = mode == "recall";
  int a = 2;
  const string out = recall ? "" : argv[a++];
  const int threads = atoi(argv[a++]);
  const double limit = recall ? 1e9 : atof(argv[a++]);
  vector<int> widths;
  { stringstream ss(argv[a++]); for (string x; getline(ss, x, ',');) widths.push_back(stoi(x)); }
  const size_t cases = recall ? atol(argv[a++]) : 0;
  const string netFile = argv[a++];
  readClimbs(argv[a++]);
  LineNet net;
  const bool learned = netFile != "-";
  if (learned && !net.load(netFile)) return printf("no network\n"), 1;
  vector<pair<u64, vector<Move>>> lines;
  unordered_set<string> seen;
  for (; a < argc; a++) {
    ifstream f(argv[a]);
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() < 4 || c[3][0] != '(' || !seen.insert(c[3]).second) continue;
      lines.push_back({strtoull(c[1].c_str(), nullptr, 16), parseMoves(c[3])});
    }
  }
  mt19937_64 dice(5);
  shuffle(lines.begin(), lines.end(), dice);
  printf("%zu lines, %zu climbs\n", lines.size(), climbs.size()), fflush(stdout);
  merge_options(3, nullptr, 40, 6);
  mutex mu;
  ofstream f;
  if (!recall) f.open(out, ios::binary);
  const double t0 = seconds();
  const double part = recall ? 1 : .22;   // of the lessons, so that many different ways fit into the memory
  long made = 0, ways = 0, whole = 0, failed = 0;
  atomic<long> taught{0};
  map<int, array<long, 3>> result;   // recall: by width: cases, found, way kept to the end
  atomic<size_t> next{0};
  vector<thread> th;
  for (int k = 0; k < threads; k++)
    th.emplace_back([&, k] {
      u64 r = 1234567 + k * 7919;
      for (int i = 0; i < 5; i++) rng(r);
      LineBeam beam;
      beam.net = learned ? &net : nullptr;
      while (seconds() - t0 < limit) {
        const size_t i = next++;
        if (recall && i >= min(cases, lines.size())) break;
        const auto& l = lines[i % lines.size()];
        Case c;
        if (!makeCase(l.second, l.first, recall ? 1.01 : .7, recall ? 1500 : 400, r, c)) { lock_guard<mutex> g(mu); failed++; continue; }
        beam.G = c.G;
        if (recall) {
          for (int w : widths) {
            int lost;
            const int n = beam.run(c.starts, w, 38, 190, r, 0, 100, &c.aim, nullptr, &lost);
            lock_guard<mutex> g(mu);
            auto& x = result[w];
            x[0]++, x[1] += n > 0, x[2] += lost < 0;
            if (getenv("WHY") && lost >= 0 && lost < 1000 && !n && w == widths.back()) {   // it was made, but not kept
              const State& o = c.aim[lost + 1];
              const auto w2 = reach(c.G, o);
              string how = "other";
              int rank = -1;
              for (size_t i = 0; i < beam.v.size(); i++) (void)i;
              if (!w2.first && w2.second) how = "out of reach (0 of " + to_string(w2.second) + ")";
              printf("lost at jump %d of %zu: %s, %d groups left, may do %d\n", lost, c.aim.size() - 1, how.c_str(), judge(c.G, o.z).groups, max(3, 15 - (int)(.45 * lost))), (void)rank;
            }
            if (getenv("WHY") && lost >= 1000 && w == widths.back()) {   // a move of the known way that the beam does not make
              const int j = lost - 1000;
              const State &s = c.aim[j], &o = c.aim[j + 1];
              const int p = s.pos, A = s.z[p], O2 = 63 - p;
              int D = -1;
              for (int d = 0; d < 30 && D < 0; d++) { State n2; if (step(s, d, o.pos, n2) && LineBeam::alike(n2, o)) D = d; }
              const u64 m = atLevel(s.z, A) & ~(1ULL << O2);
              int deepest = 99;
              for (u64 t = m & c.G.rest & ~c.G.spares; t; t &= t - 1) deepest = min(deepest, A - c.G.end[__builtin_ctzll(t)]);
              const Judged g2 = judge(c.G, o.z);
              printf("jump %d: wait %d of a group of %d%s, may sink %d, judged %s, %d groups of %d, knight on %c%d %s\n", j, D, PC(m), s.z[o.pos] == A ? " (jump inside)" : "", deepest, g2.ok ? "ok" : "dead", g2.groups,
                     max(3, 15 - (int)(.45 * j)), 'a' + p % 8, p / 8 + 1, c.G.dance >> o.pos & 1 ? "-> dance square" : o.pos == 63 ? "-> h8" : "");
            }
          }
          continue;
        }
        vector<LineBeam::Lesson> lessons;
        const int w = widths[0] * (rng(r) % 3 == 0 ? 3 : 1);
        int lost;
        if (learned) {   // is there a cheaper way than the stored one? Then that is the lesson
          float mine = 1e9;
          for (auto& x : c.starts) if (LineBeam::alike(x, c.aim[0])) mine = x.sc;
          for (size_t j = 0; j + 1 < c.aim.size(); j++) {
            const State &a = c.aim[j], &b2 = c.aim[j + 1];
            mine += c.G.price[b2.pos] - max(0, b2.z[63 - a.pos] - a.z[63 - a.pos]);
          }
          beam.run(c.starts, 1500, 38, 190, r, 0, 60);
          const LineBeam::Found* best = nullptr;
          for (auto& y : beam.found) if (!best || y.second.cost < best->cost) best = &y.second;
          // the last wait lifts the opposite of the last square too; both ways end with it, so it is left out of the comparison
          if (best && best->cost + 14 < mine + 14 - 1) {
            vector<State> aim;
            vector<LineBeam::Back> back;
            int at = best->index;
            for (int l = best->level; l > 0; l--) back.push_back(beam.hist[l][at]), at = beam.hist[l][at].parent;
            State s = c.starts[beam.hist[0][at].parent], n;
            aim.push_back(s);
            bool ok = true;
            for (int l = back.size() - 1; l >= 0 && ok; l--) {
              const int A = s.z[s.pos], gsize = PC(atLevel(s.z, A) & ~(1ULL << (63 - s.pos)));
              ok = step(s, back[l].w / gsize, back[l].q, n), n.in = 0, n.ex = n.pd = 0, s = n, aim.push_back(s);
            }
            if (ok && aim.size() > 8) c.aim = aim, taught++;
          }
        }
        beam.run(c.starts, w, 38, 190, r, 0, 100, &c.aim, &lessons, &lost);
        lock_guard<mutex> g(mu);
        ways++, whole += lost < 0;
        for (auto& y : lessons) {
          if (uniform01(r) > part) continue;
          made++;
          y.write(f);
        }
      }
    });
  for (auto& x : th) x.join();
  if (recall) for (auto& [w, x] : result) printf("width %d: %ld cases, a way found in %.1f%%, the known way kept in %.1f%%; %.0f s\n", w, x[0], 100. * x[1] / x[0], 100. * x[2] / x[0], seconds() - t0);
  else printf("%ld lessons from %ld ways (%ld could be followed to the end, %ld from the beam itself), %ld lines without a case\n", made, ways, whole, (long)taught, failed);
}
