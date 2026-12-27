// extra: which small sets of additional visits would make the walk from a board longer?
//   ./build/extra FILE.tsv BOARD [width 300] [threads 12]
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string("data") + WALKNET)) return 1;
  const int want = atoi(argv[2]), width = argc > 3 ? atoi(argv[3]) : 300, threads = argc > 4 ? atoi(argv[4]) : 12;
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
    if (!replay(parseMoves(c[3]), s) || !readBoard(s, b) || !seen.insert(hashState(s)).second) continue;
    const int family = F.find(c[1], c[2]);
    if (family < 0 || ++n < want) continue;
    vector<int> sq;
    for (int q = 1; q < 63; q++) if (!(F.list[family].squares >> q & 1) && b.visits[q] < 3) sq.push_back(q);
    for (int q = 1; q < 63; q++) if ((F.list[family].squares >> q & 1) && b.visits[q] < 3) sq.push_back(q);
    vector<vector<int>> cases{{}};
    for (size_t i = 0; i < sq.size(); i++) {
      cases.push_back({sq[i]});
      for (size_t j = i; j < sq.size(); j++) {
        cases.push_back({sq[i], sq[j]});
        for (size_t k = j; k < sq.size(); k++) cases.push_back({sq[i], sq[j], sq[k]});
      }
    }
    vector<float> val(cases.size(), -1e9f);
    atomic<size_t> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        auto w = make_unique<AnyWalk>();
        w->net = &wn;
        for (size_t i; (i = next++) < cases.size();) {
          Board x = b;
          bool ok = true;
          for (int q : cases[i]) ok &= ++x.visits[q] <= 3, x.missing[q]--;
          if (ok) val[i] = predict(*w, F, s, x, family, width);
        }
      });
    for (auto& x : th) x.join();
    const float base = val[0];
    printf("board %d: %s minutes, minute %d after %zu jumps, predicted %.0f; visits left:", n, c[0].c_str(), s.T, parseMoves(c[3]).size(), base);
    for (int q = 1; q < 63; q++) if (!(F.list[family].squares >> q & 1)) printf(" %s%d", nm(q).c_str(), b.visits[q]);
    printf("\n");
    for (size_t size = 1; size <= 3; size++) {
      vector<pair<float, size_t>> o;
      for (size_t i = 0; i < cases.size(); i++) if (cases[i].size() == size && val[i] > -1e8) o.push_back({-val[i], i});
      sort(o.begin(), o.end());
      int up = 0;
      map<int, int> who;
      for (auto& [y, i] : o) if (-y > base + 40) { up++; for (int q : cases[i]) who[q]++; }
      printf("  %zu more: %d of %zu sets give more than 40;", size, up, o.size());
      for (size_t k = 0; k < min<size_t>(14, o.size()); k++) {
        printf(" ");
        for (int q : cases[o[k].second]) printf("%s", nm(q).c_str());
        printf(" %+.0f", -o[k].first - base);
      }
      vector<pair<int, int>> top;
      for (auto& [q, m] : who) top.push_back({-m, q});
      sort(top.begin(), top.end());
      printf(" | most often:");
      for (size_t k = 0; k < min<size_t>(10, top.size()); k++) printf(" %s:%d", nm(top[k].second).c_str(), -top[k].first);
      printf("\n");
    }
    return 0;
  }
}
