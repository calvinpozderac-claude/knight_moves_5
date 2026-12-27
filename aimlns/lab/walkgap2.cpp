// walkgap2: walk.h and walk2.h at equal widths: how far they stay below the best known walk, and the time they take.
//   ./build/walkgap2 FILE.tsv BOARDS LEAST THREADS EXCHANGES NET2.bin [NET2.bin ...]      (EXCHANGES: most exchanges for walk2.h)
// Values are minutes of the tour as played, so both searches are measured with the same yardstick.
#include "../src/boardvalue2.h"
struct Job { State s; Board b; int family; vector<Move> m; };
int main(int argc, char** argv) {
  initTables(), initDance(); Families F; F.build(); const size_t want = atoi(argv[2]); const float least = atof(argv[3]); const int threads = atoi(argv[4]), top = atoi(argv[5]);
  const vector<string> files{argv[1]}; set<tuple<u64, int, int>> sets; for (auto& [k, v] : Families::dancesOf(files)) if (v.second && v.first >= least) for (int b = 1; b <= 2; b++) sets.insert({k.first, k.second, b}); if (!sets.empty()) F.addBreaks({sets.begin(), sets.end()}, threads);
  WalkNet wn; if (!wn.load("data/walknet.bin")) return 1; vector<unique_ptr<WalkNet2>> nets; for (int i = 6; i < argc; i++) { nets.push_back(make_unique<WalkNet2>()); if (!nets.back()->load(argv[i])) return printf("cannot read %s\n", argv[i]), 1; }
  vector<Job> jobs; unordered_set<u64> seen; ifstream f(argv[1]);
  for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() < 4 || atof(c[0].c_str()) < least) continue; Job j; j.family = F.find(c[1], c[2]); j.m = parseMoves(c[3]); if (j.family < 0 || !replay(j.m, j.s) || !readBoard(j.s, j.b) || !seen.insert(hashState(j.s) ^ hash<string>()(c[1])).second) continue; jobs.push_back(j); }
  mt19937_64 r(5); shuffle(jobs.begin(), jobs.end(), r); if (jobs.size() > want) jobs.resize(want);
  const int widths[5] = {30, 100, 300, 1000, 3000}, W = 5, nn = nets.size() + 1; vector<vector<float>> v(nn * W, vector<float>(jobs.size(), 0)); vector<double> ms(nn * W); map<int, int> used;
  for (int n = 0; n < nn; n++) for (int w = 0; w < W; w++) { atomic<size_t> next{0}; vector<thread> th; mutex mu; for (int t = 0; t < threads; t++) th.emplace_back([&] { auto k = make_unique<Walk>(); k->net = &wn; auto g = make_unique<Walk2>(); if (n) g->net = nets[n - 1].get(); double z = 0; for (size_t i; (i = next++) < jobs.size();) { Job& j = jobs[i]; timespec a, b; int T = 0;
      auto start = [&] { clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a); }; auto stop = [&] { clock_gettime(CLOCK_THREAD_CPUTIME_ID, &b); z += (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) * 1e-6; };
      if (!n) { start(); predict(*k, F, j.s, j.b, j.family, widths[w]); stop(); vector<Move> m = j.m; T = playExact(*k, F, j.s, j.family, m, 64); }
      else { const int par = parityOf(j.b, F.list[j.family]); int be = 0; for (int e = 0; e <= top; e++) { if (par != 2 && (e & 1) != par) continue; start(); const float p = predict2(*g, F, j.s, j.b, j.family, widths[w], e); stop(); if (p < 0) continue; vector<Move> m = j.m; const int x = playExact(*g, F, j.s, j.family, m, 64); if (x > T) T = x, be = e; } if (n == nn - 1 && w == W - 1) { lock_guard<mutex> l(mu); used[be]++; } }
      v[n * W + w][i] = max(0, T); } lock_guard<mutex> g2(mu); ms[n * W + w] += z; }); for (auto& x : th) x.join(); }
  vector<float> best(jobs.size(), 0); for (auto& x : v) for (size_t i = 0; i < jobs.size(); i++) best[i] = max(best[i], x[i]);
  printf("%zu boards; CPU ms, gap in minutes, share with the best walk\n", jobs.size());
  for (int n = 0; n < nn; n++) { printf("%-28s", n ? argv[5 + n] : "walk.h"); for (int w = 0; w < W; w++) { double gap = 0; int same = 0, m = 0; for (size_t i = 0; i < jobs.size(); i++) { if (best[i] <= 0) continue; m++; gap += min(400.f, best[i] - v[n * W + w][i]); same += best[i] - v[n * W + w][i] < 3; } printf(" | %d: %.1f ms %.1f %.0f%%", widths[w], ms[n * W + w] / jobs.size(), gap / m, 100. * same / m); } printf("\n"); }
  if (top > 1) { printf("exchanges of the best with the last network:"); for (auto& [k, n] : used) printf(" %d: %d", k, n); printf("\n"); }
  float t1 = 0, t2 = 0; for (size_t i = 0; i < jobs.size(); i++) { for (int w = 0; w < W; w++) t1 = max(t1, v[w][i]); for (int n = 1; n < nn; n++) for (int w = 0; w < W; w++) t2 = max(t2, v[n * W + w][i]); } printf("longest tour: walk.h %.0f, walk2.h %.0f\n", t1, t2);
}
