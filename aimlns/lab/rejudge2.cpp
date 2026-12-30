// rejudge2: all known boards again with a better walk network, in two steps. Dances with hops too. Build with -DGENERAL.
//   ./build/rejudge2 OUT.tsv THREADS WIDTH1 WIDTH2 SECOND LEAST FILES..     lines: value, dance squares, last square, moves up to the board
// Every board with its own dance at WIDTH1; the best SECOND ones again at WIDTH2 and then played by the real rules. OUT.tsv: lines with the exact minutes, OUT.tsv.tours: tours.
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int threads = atoi(argv[2]), w1 = atoi(argv[3]), w2 = atoi(argv[4]), second = atoi(argv[5]);
  const double least = atof(argv[6]);
  struct Job { vector<string> c; float old = 0, v = -1e9; int k = -1, T = 0; };
  vector<Job> jobs;
  unordered_set<string> seen;
  map<tuple<u64, int, int>, int> sets;
  for (int i = 7; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      Job j;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) j.c.push_back(x);
      if (j.c.size() != 4 || j.c[2].size() != 2 || j.c[3][0] != '(' || j.c[1].size() < 12) continue;
      j.old = atof(j.c[0].c_str());
      if (j.old < least || !seen.insert(j.c[1] + j.c[2] + j.c[3]).second) continue;
      const size_t at = j.c[1].find_first_of(Families::SIGNS);
      if (at != string::npos) sets[{strtoull(j.c[1].c_str(), nullptr, 16), (j.c[2][1] - '1') * 8 + j.c[2][0] - 'a', (int)(strchr(Families::SIGNS, j.c[1][at]) - Families::SIGNS) + 1}]++;
      jobs.push_back(j);
    }
  }
  { vector<pair<int, tuple<u64, int, int>>> s; for (auto& x : sets) s.push_back({-x.second, x.first}); sort(s.begin(), s.end()); if (s.size() > 24) s.resize(24);
    vector<tuple<u64, int, int>> t; for (auto& x : s) t.push_back(x.second); if (!t.empty()) F.addBreaks(t, threads); }
  printf("%zu lines\n", jobs.size()), fflush(stdout);
  atomic<size_t> next{0};
  auto pass = [&](size_t n, int width, bool play) {
    next = 0;
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, width, play, n] {
        auto w = make_unique<AnyWalk>();
        w->net = &wn;
        for (size_t i; (i = next++) < n;) {
          Job& j = jobs[i];
          const auto m = parseMoves(j.c[3]);
          State s;
          Board b;
          j.k = F.find(j.c[1], j.c[2]);
          if (j.k < 0 || !replay(m, s) || !readBoard(s, b) || !h8Fits(b, F.list[j.k])) continue;
          j.v = predict(*w, F, s, b, j.k, width);
          if (!play || j.v < 9000) continue;
          vector<Move> all = m;
          j.T = playExact(*w, F, s, j.k, all, 64);
          if (j.T > 0) j.c.resize(4), j.c.push_back(movesText(all));
        }
      });
    for (auto& x : th) x.join();
  };
  const double t0 = seconds();
  pass(jobs.size(), w1, false);
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.v > b.v; });
  printf("width %d done after %.0f s; best:", w1, seconds() - t0);
  for (int i = 0; i < min<int>(12, jobs.size()); i++) printf(" %.0f(was %.0f)", jobs[i].v, jobs[i].old);
  printf("\n"), fflush(stdout);
  if ((int)jobs.size() > second) jobs.resize(second);
  pass(jobs.size(), w2, true);
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.T > b.T; });
  ofstream out(argv[1]), whole(string(argv[1]) + ".tours");
  const int most = getenv("TOURS") ? atoi(getenv("TOURS")) : 3000;   // so many tours are written
  int n = 0;
  for (auto& j : jobs) if (j.T > 0) { out << j.T << '\t' << j.c[1] << '\t' << j.c[2] << '\t' << j.c[3] << '\n'; if (n++ < most) whole << j.T << "\t0\t" << j.c[1] << '\t' << j.c[2] << '\t' << j.c[4] << '\n'; }
  printf("%d played after %.0f s; best:", n, seconds() - t0);
  for (int i = 0; i < min(n, 40); i++) printf(" %d(was %.0f)", jobs[i].T, jobs[i].old);
  printf("\n");
  map<string, int> best;
  for (auto& j : jobs) if (j.T > 0) { int& x = best[j.c[1] + " " + j.c[2]]; x = max(x, j.T); }
  vector<pair<int, string>> r;
  for (auto& x : best) r.push_back({-x.second, x.first});
  sort(r.begin(), r.end());
  for (int i = 0; i < min<int>(30, r.size()); i++) printf("  %d %s\n", -r[i].first, r[i].second.c_str());
}
