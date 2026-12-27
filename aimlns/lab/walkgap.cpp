// walkgap: how far narrow walk searches stay below the best known walk, for one or more walk networks. In parallel, on lines of tsv files.
//   ./build/walkgap FILE.tsv BOARDS LEAST THREADS NET.bin [NET.bin ...]
// For every network and width: milliseconds per board, average gap in minutes, share of boards with the best walk (within 3 minutes).
#include "../src/boardvalue.h"
struct Job { State s; Board b; int family; };
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F; F.build();
  const size_t want = atoi(argv[2]); const float least = atof(argv[3]); const int threads = atoi(argv[4]);
  const vector<string> files{argv[1]}; set<tuple<u64, int, int>> sets;
  for (auto& [k, v] : Families::dancesOf(files)) if (v.second && v.first >= least) for (int b = 1; b <= 2; b++) sets.insert({k.first, k.second, b});
  if (!sets.empty()) F.addBreaks({sets.begin(), sets.end()}, threads);
  vector<unique_ptr<WalkNet>> nets; for (int i = 5; i < argc; i++) { nets.push_back(make_unique<WalkNet>()); if (!nets.back()->load(argv[i])) return printf("cannot read %s\n", argv[i]), 1; }
  vector<Job> jobs; unordered_set<u64> seen; ifstream f(argv[1]);
  for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() < 4 || atof(c[0].c_str()) < least) continue; Job j; j.family = F.find(c[1], c[2]); if (j.family < 0 || !replay(parseMoves(c[3]), j.s) || !readBoard(j.s, j.b) || !seen.insert(hashState(j.s) ^ hash<string>()(c[1])).second) continue; jobs.push_back(j); }
  mt19937_64 r(5); shuffle(jobs.begin(), jobs.end(), r); if (jobs.size() > want) jobs.resize(want);
  const int widths[5] = {30, 100, 300, 1000, 4000}; const int nn = nets.size(), W = 5;
  vector<vector<float>> v(nn * W, vector<float>(jobs.size(), -1e9f)); vector<double> ms(nn * W);
  for (int n = 0; n < nn; n++) for (int w = 0; w < W; w++) { atomic<size_t> next{0}; vector<thread> th; mutex mu; for (int t = 0; t < threads; t++) th.emplace_back([&] { auto k = make_unique<Walk>(); k->net = nets[n].get(); double z = 0; for (size_t i; (i = next++) < jobs.size();) { const double t0 = seconds(); v[n * W + w][i] = predict(*k, F, jobs[i].s, jobs[i].b, jobs[i].family, widths[w]); z += seconds() - t0; } lock_guard<mutex> g(mu); ms[n * W + w] += z; }); for (auto& x : th) x.join(); }
  vector<float> best(jobs.size(), -1e9f); for (auto& x : v) for (size_t i = 0; i < jobs.size(); i++) best[i] = max(best[i], x[i]);
  printf("%zu boards\n", jobs.size());
  for (int n = 0; n < nn; n++) { printf("%-34s", argv[5 + n]); for (int w = 0; w < W; w++) { double gap = 0; int same = 0, m = 0; for (size_t i = 0; i < jobs.size(); i++) { if (best[i] < -1e8) continue; m++; gap += min(400.f, best[i] - v[n * W + w][i]); same += best[i] - v[n * W + w][i] < 3; } printf(" | %d: %.1f ms %.1f %.0f%%", widths[w], ms[n * W + w] * 1000 / jobs.size(), gap / m, 100. * same / m); } printf("\n"); }
}
