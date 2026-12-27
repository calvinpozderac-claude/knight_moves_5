// suspect: plays the boards of a line file with several widths and compares prediction and real length; prints the largest differences.
//   ./build/suspect FILE.tsv NET WIDTH THREADS [LEAST 0]
#include "../src/boardvalue2.h"
struct Job { State s; Board b; int family; vector<Move> m; float v = -1; int T = 0; };
int main(int c, char** a) {
  initTables(), initDance(); Families F; F.build(); WalkNet2 net; if (!net.load(a[2])) return 1; const int width = atoi(a[3]), threads = atoi(a[4]);
  set<tuple<u64, int, int>> sets; for (auto& [k, v] : Families::dancesOf({a[1]})) if (v.second) for (int b = 1; b <= 2; b++) sets.insert({k.first, k.second, b}); if (!sets.empty()) F.addBreaks({sets.begin(), sets.end()}, threads);
  vector<Job> jobs; ifstream f(a[1]); for (string row; getline(f, row);) { vector<string> x; stringstream ss(row); for (string y; getline(ss, y, '\t');) x.push_back(y); if (x.size() < 4 || row[0] == '#') continue; Job j; j.m = parseMoves(x[3]); j.family = F.find(x[1], x[2]); if (j.family < 0 || !replay(j.m, j.s) || !readBoard(j.s, j.b)) continue; jobs.push_back(j); }
  atomic<size_t> next{0}; vector<thread> th; for (int t = 0; t < threads; t++) th.emplace_back([&] { WalkAny w; w.net = &net; for (size_t i; (i = next++) < jobs.size();) { Job& j = jobs[i]; j.v = predict(w, F, j.s, j.b, j.family, width); if (j.v < 0) continue; auto m = j.m; j.T = playExact(w, F, j.s, j.family, m, 64); } }); for (auto& x : th) x.join();
  sort(jobs.begin(), jobs.end(), [](const Job& x, const Job& y) { return x.v > y.v; }); double sum = 0; int n = 0, bad = 0; for (auto& j : jobs) if (j.v > 0 && j.T > 0) sum += j.T - j.v, n++; else if (j.v > 0) bad++;
  printf("%zu boards, %d played, played - predicted %.1f on average, %d cannot be played\n", jobs.size(), n, sum / max(1, n), bad); for (size_t i = 0; i < min<size_t>(12, jobs.size()); i++) printf("predicted %.0f played %d (board at jump %zu, minute %d)\n", jobs[i].v, jobs[i].T, jobs[i].m.size(), jobs[i].s.T);
  sort(jobs.begin(), jobs.end(), [](const Job& x, const Job& y) { return x.v - x.T > y.v - y.T; }); printf("largest differences:\n"); for (size_t i = 0; i < min<size_t>(5, jobs.size()); i++) printf("predicted %.0f played %d | %s\n", jobs[i].v, jobs[i].T, movesText(jobs[i].m).c_str());
}
