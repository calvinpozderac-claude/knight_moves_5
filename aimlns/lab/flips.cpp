// flips: what would the best boards be worth if one or two squares stood in the other group, or had more visits left?
//   ./build/flips FILE.tsv [boards 5] [width 600] [threads 12]
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string("data") + WALKNET)) return 1;
  const int most = argc > 2 ? atoi(argv[2]) : 5, width = argc > 3 ? atoi(argv[3]) : 600, threads = argc > 4 ? atoi(argv[4]) : 12;
  ifstream f(argv[1]);
  vector<pair<float, vector<string>>> rows;
  for (string row; getline(f, row);) {
    if (row.empty() || row[0] == '#') continue;
    vector<string> c;
    stringstream ss(row);
    for (string x; getline(ss, x, '\t');) c.push_back(x);
    if (c.size() == 4 && c[1].find_first_of(Families::SIGNS) == string::npos) rows.push_back({-stof(c[0]), c});
  }
  sort(rows.begin(), rows.end());
  set<u64> seen;
  int n = 0;
  for (auto& [v, c] : rows) {
    State s;
    Board b;
    if (n >= most) break;
    if (!replay(parseMoves(c[3]), s) || !readBoard(s, b) || !seen.insert(hashState(s)).second) continue;
    const int family = F.find(c[1], c[2]);
    if (family < 0) continue;
    n++;
    struct Case { int a, b; float v; };
    vector<Case> cases{{-1, -1, 0}};
    for (int a = 1; a < 63; a++)
      if (a != s.pos && s.z[a] <= b.up) {
        cases.push_back({a, -1, 0});
        for (int d = a + 1; d < 63; d++) if (d != s.pos && s.z[d] <= b.up) cases.push_back({a, d, 0});
      }
    for (int a = 1; a < 63; a++) if (!(F.list[family].squares >> a & 1)) cases.push_back({a, 100, 0});  // one more visit
    atomic<size_t> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        auto w = make_unique<AnyWalk>();
        w->net = &wn;
        for (size_t i; (i = next++) < cases.size();) {
          State u = s;
          for (int q : {cases[i].a, cases[i].b}) if (q >= 0 && q < 64 && cases[i].b != 100) u.z[q] = s.z[q] == b.low ? b.up : b.low;
          Board x;
          if (cases[i].b == 100) {
            if (visitsLeft(s, cases[i].a) >= 3) continue;
            x = b, x.visits[cases[i].a]++, x.missing[cases[i].a]--;
          } else if (!readBoard(u, x)) continue;
          float best = predict(*w, F, u, x, family, cases[i].b >= 0 && cases[i].b != 100 ? width / 4 : width);
          cases[i].v = best;
        }
      });
    for (auto& x : th) x.join();
    const float base = cases[0].v;
    printf("board %d: %s minutes, minute %d after %zu jumps, predicted %.0f\n", n, c[0].c_str(), s.T, parseMoves(c[3]).size(), base);
    auto show = [&](const char* what, int kind) {
      vector<Case> x;
      for (auto& y : cases) if ((kind == 0 && y.a >= 0 && y.b < 0) || (kind == 1 && y.b >= 0 && y.b < 64) || (kind == 2 && y.b == 100)) x.push_back(y);
      sort(x.begin(), x.end(), [](const Case& p, const Case& q) { return p.v > q.v; });
      int up = 0;
      for (auto& y : x) up += y.v > base + 20;
      printf("  %s: %d of %zu better by more than 20;", what, up, x.size());
      for (size_t k = 0; k < min<size_t>(12, x.size()); k++)
        printf(" %s%s%s %+.0f", nm(x[k].a).c_str(), kind == 1 ? "," : "", kind == 1 ? nm(x[k].b).c_str() : "", x[k].v - base);
      printf("\n");
    };
    show("one square in the other group", 0), show("two squares", 1), show("one more visit", 2);
    fflush(stdout);
  }
}
