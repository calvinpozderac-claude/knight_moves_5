// finish: complete tours from the lines of niches.tsv / archive.tsv files.
//   ./build/finish OUT.txt MIN PER_FAMILY [threads 12] [breaks 14] FILES...
// Output: one tour per line ("minutes<TAB>family<TAB>moves"), the best PER_FAMILY of every family with different boards.
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.knightEnds = true;
  F.build();
  const float least = atof(argv[2]);
  const int per = atoi(argv[3]), threads = atoi(argv[4]), breaks = atoi(argv[5]);
  vector<string> files(argv + 6, argv + argc);
  if (breaks) {
    vector<tuple<float, u64, int>> order;
    for (auto& x : Families::dancesOf(files)) if (x.second.second) order.push_back({-x.second.first, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    for (int i = 0; i < min<int>(breaks, order.size()); i++) for (int k = 1; k <= 2; k++) sets.push_back({get<1>(order[i]), get<2>(order[i]), k});
    printf("%d families with breaks\n", F.addBreaks(sets, threads));
  }
  WalkNet wn;
  if (!wn.load("data/walknet.bin")) return 1;
  struct Row { float v; int family; vector<Move> m; };
  map<int, vector<Row>> rows;
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || stof(c[0]) < least) continue;
      const int k = F.find(c[1], c[2]);
      if (k >= 0) rows[k].push_back({stof(c[0]), k, parseMoves(c[3])});
    }
  }
  vector<Row> jobs;
  for (auto& [k, v] : rows) {
    sort(v.begin(), v.end(), [](const Row& x, const Row& y) { return x.v > y.v; });
    set<u64> seen;
    int n = 0;
    for (auto& r : v) {
      State s;
      if (n >= per) break;
      if (!replay(r.m, s) || !seen.insert(hashHeights(s.z) ^ s.b0 * 0x9E3779B97F4A7C15ULL ^ s.b1).second) continue;
      jobs.push_back(r), n++;
    }
  }
  printf("%zu families, %zu lines\n", rows.size(), jobs.size());
  vector<pair<int, string>> out(jobs.size());
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&] {
      auto w = make_unique<Walk>();
      for (size_t i; (i = next++) < jobs.size();) {
        State s;
        Board b;
        replay(jobs[i].m, s);
        if (!readBoard(s, b)) continue;
        for (int r = 0; r < 3; r++) {
          w->net = r < 2 ? &wn : nullptr;
          predict(*w, F, s, b, jobs[i].family, r == 0 ? 500 : r == 1 ? 3000 : 1500);
          vector<Move> m = jobs[i].m;
          const int T = playExact(*w, F, s, jobs[i].family, m, 64);
          if (T > out[i].first) out[i] = {T, to_string(T) + "\t" + Families::name(F.list[jobs[i].family]) + "\t" + movesText(m)};
          if (T >= jobs[i].v) break;
        }
      }
    });
  for (auto& x : th) x.join();
  sort(out.rbegin(), out.rend());
  ofstream f(argv[1]);
  int n = 0;
  for (auto& x : out) if (x.first >= least - 60) f << x.second << "\n", n++;
  printf("%d tours written, best %d\n", n, out.empty() ? 0 : out[0].first);
}
