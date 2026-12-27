// ideal: the best assignment of squares to the two groups for the visits and minutes of a given board (annealing).
//   ./build/ideal FILE.tsv BOARD(1..) [seconds 60] [threads 12] [width 120] [extra visits per ordinary square 0] [family of the rows] [family to use instead, SQUARES:LAST] [1: h8 in the other group]
// Tells how much a better composed board could still bring, and how far away it is.
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.knightEnds = true;
  F.build();
  AnyNet wn;
  if (!wn.load(string("data") + WALKNET)) return 1;
  const int want = atoi(argv[2]), threads = argc > 4 ? atoi(argv[4]) : 12, width = argc > 5 ? atoi(argv[5]) : 120;
  const double limit = argc > 3 ? atof(argv[3]) : 60;
  const int extra = argc > 6 ? atoi(argv[6]) : 0;
  const string only = argc > 7 ? argv[7] : "";  // a family, also one with breaks
  if (only.find_first_of(Families::SIGNS) != string::npos) {
    const size_t k = only.find_first_of(Families::SIGNS);
    for (int last = 1; last < 63; last++)
      if ((strtoull(only.c_str(), nullptr, 16) >> last & 1) && (jumpType[last][63] == 1 || jumpType[last][63] == 2))
        F.addBreaks({{strtoull(only.c_str(), nullptr, 16), last, (int)(strchr(Families::SIGNS, only[k]) - Families::SIGNS) + 1}}, 4);
  }
  ifstream f(argv[1]);
  vector<pair<float, vector<string>>> rows;
  for (string row; getline(f, row);) {
    if (row.empty() || row[0] == '#') continue;
    vector<string> c;
    stringstream ss(row);
    for (string x; getline(ss, x, '\t');) c.push_back(x);
    if (c.size() == 4 && (only.empty() || c[1] == only)) rows.push_back({-stof(c[0]), c});
  }
  sort(rows.begin(), rows.end());
  set<u64> seen;
  int n = 0;
  for (auto& [v, c] : rows) {
    State s;
    Board b;
    if (!replay(parseMoves(c[3]), s) || !readBoard(s, b) || !seen.insert(hashState(s)).second) continue;
    const string other = argc > 8 ? argv[8] : "";
    const int family = other.size() > 3 ? F.find(other.substr(0, other.size() - 3), other.substr(other.size() - 2)) : F.find(c[1], c[2]);
    if (family < 0) return printf("unknown family\n"), 1;
    if (argc > 9 && atoi(argv[9])) s.z[63] = s.z[63] == b.low ? b.up : b.low, readBoard(s, b);
    if (family < 0 || ++n < want) continue;
    auto more = [&](Board& x) {
      for (int q = 1; q < 63; q++)
        if (!(F.list[family].squares >> q & 1)) x.visits[q] = min(3, x.visits[q] + extra), x.missing[q] = max(0, x.missing[q] - extra);
    };
    more(b);
    auto w0 = make_unique<AnyWalk>();
    w0->net = &wn;
    const float base = predict(*w0, F, s, b, family, 1000);
    printf("board %d: %s minutes, minute %d after %zu jumps, predicted %.0f\n", n, c[0].c_str(), s.T, parseMoves(c[3]).size(), base);
    vector<int> free;
    for (int q = 1; q < 63; q++) if (q != s.pos && s.z[q] <= b.up) free.push_back(q);
    mutex mu;
    vector<tuple<float, int, u64>> found;  // value, distance, changed squares
    const double t0 = seconds();
    vector<thread> th;
    atomic<long> evals{0};
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, t] {
        auto w = make_unique<AnyWalk>();
        w->net = &wn;
        u64 r = 1234567 + t * 7919;
        for (int i = 0; i < 5; i++) rng(r);
        auto value = [&](u64 ch, int wd) {
          State u = s;
          for (u64 m = ch; m; m &= m - 1) { int q = __builtin_ctzll(m); u.z[q] = s.z[q] == b.low ? b.up : b.low; }
          Board x;
          evals++;
          if (!readBoard(u, x)) return -1e9f;
          more(x);
          return predict(*w, F, u, x, family, wd);
        };
        while (seconds() - t0 < limit) {
          u64 cur = 0;
          float v = base, best = -1e9;
          u64 bestAt = 0;
          const int steps = 1500;
          const float price = (rng(r) % 3) * 4;  // minutes per changed square, so that near solutions are found too
          for (int k = 0; k < steps && seconds() - t0 < limit; k++) {
            const float T = 40 * pow(0.05f, k / (float)steps);
            u64 ch = cur;
            for (int m = 1 + rng(r) % 3; m > 0; m--) ch ^= 1ULL << free[rng(r) % free.size()];
            const float y = value(ch, width) - price * PC(ch);
            if (y >= v || (rng(r) >> 11) * 0x1.0p-53 < exp((y - v) / T)) cur = ch, v = y;
            if (v > best) best = v, bestAt = cur;
          }
          const float y = value(bestAt, 1500);
          lock_guard<mutex> g(mu);
          found.push_back({-y, PC(bestAt), bestAt});
        }
      });
    for (auto& x : th) x.join();
    sort(found.begin(), found.end());
    printf("%ld evaluations, %zu descents; best compositions (value, squares changed):\n", (long)evals, found.size());
    set<u64> shown;
    map<int, float> near;
    for (auto& [y, d, ch] : found) {
      near[d] = max(near.count(d) ? near[d] : -1e9f, -y);
      if (shown.size() >= 8 || !shown.insert(ch).second) continue;
      printf("  %.0f  %d:", -y, d);
      for (u64 m = ch; m; m &= m - 1) { int q = __builtin_ctzll(m); printf(" %s%s", nm(q).c_str(), s.z[q] == b.low ? "+" : "-"); }
      printf("\n");
    }
    printf("best by number of changed squares:");
    for (auto& [d, y] : near) printf(" %d:%.0f", d, y);
    printf("\n");
    return 0;
  }
}
