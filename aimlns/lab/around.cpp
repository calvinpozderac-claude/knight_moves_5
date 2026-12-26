// around: a board with some squares moved to the other group, and what every further square would do then.
//   ./build/around FILE.tsv "b6 c7" [width 1500] [threads 12]
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  WalkNet wn;
  if (!wn.load("data/walknet.bin")) return 1;
  const int width = argc > 3 ? atoi(argv[3]) : 1500, threads = argc > 4 ? atoi(argv[4]) : 12;
  vector<int> fixed;
  { stringstream ss(argv[2]); for (string x; ss >> x;) fixed.push_back((x[1] - '1') * 8 + x[0] - 'a'); }
  ifstream f(argv[1]);
  for (string row; getline(f, row);) {
    vector<string> c;
    stringstream ss(row);
    for (string x; getline(ss, x, '\t');) c.push_back(x);
    if (c.size() != 4) continue;
    State s;
    Board b;
    if (!replay(parseMoves(c[3]), s) || !readBoard(s, b)) { printf("%s: not a board\n", c[0].c_str()); continue; }
    const int family = F.find(c[1], c[2]);
    auto flip = [&](State& u, int q) { u.z[q] = u.z[q] == b.low ? b.up : b.low; };
    State base = s;
    for (int q : fixed) flip(base, q);
    vector<pair<float, vector<int>>> cases{{0, {}}};
    for (int q = 1; q < 63; q++) if (q != s.pos && !count(fixed.begin(), fixed.end(), q)) cases.push_back({0, {q}});
    for (int q = 1; q < 63; q++) for (int r = q + 1; r < 63; r++) if (q != s.pos && r != s.pos && !count(fixed.begin(), fixed.end(), q) && !count(fixed.begin(), fixed.end(), r)) cases.push_back({0, {q, r}});
    atomic<size_t> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        auto w = make_unique<Walk>();
        w->net = &wn;
        for (size_t i; (i = next++) < cases.size();) {
          State u = base;
          for (int q : cases[i].second) flip(u, q);
          Board x;
          cases[i].first = readBoard(u, x) ? predict(*w, F, u, x, family, cases[i].second.size() == 2 ? width / 5 : width) : -1e9f;
        }
      });
    for (auto& x : th) x.join();
    auto name = [&](int q) { return nm(q) + (s.z[q] == b.low ? "+" : "-"); };  // + moves up, - moves down
    auto w = make_unique<Walk>();
    w->net = &wn;
    printf("%s: minute %d, now %.0f, with", c[0].c_str(), s.T, predict(*w, F, s, b, family, width));
    for (int q : fixed) printf(" %s", name(q).c_str());
    printf(": %.0f\n  one more square, without harm:", cases[0].first);
    sort(cases.begin() + 1, cases.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    for (auto& x : cases) if (x.second.size() == 1 && x.first > cases[0].first - 12) printf(" %s%+.0f", name(x.second[0]).c_str(), x.first - cases[0].first);
    printf("\n  two more squares:");
    int n = 0;
    for (auto& x : cases) if (x.second.size() == 2 && x.first > cases[0].first - 12 && n++ < 60) printf(" %s,%s%+.0f", name(x.second[0]).c_str(), name(x.second[1]).c_str(), x.first - cases[0].first);
    printf("\n");
  }
}
