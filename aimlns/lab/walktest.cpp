// walktest: compares the walk search with and without the extra kinds of exchanges (Walk::wide, or Walk::delayed with --delayed 1; --delayed 2 --net FILE compares two networks, 3: only the second) on the boards of line files.
//   ./build/walktest OUT.tsv [--min 10000] [--most 3000] [--width 1000] [--threads 24] FILES...
// Output: played value with and without, family, line.
#include "../src/boardvalue.h"
struct Job { vector<Move> m; float v; State s; string fam, last; int a = 0, b = 0; vector<Move> tour; };
int main(int argc, char** argv) {
  string out; vector<string> files; float least = 10000; int most = 3000, width = 1000, threads = 24, delayed = 0; string netFile = "data/walknet.bin";
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--min") least = atof(argv[++i]); else if (a == "--most") most = atoi(argv[++i]); else if (a == "--width") width = atoi(argv[++i]); else if (a == "--net") netFile = argv[++i]; else if (a == "--delayed") delayed = atoi(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (out.empty()) out = a; else files.push_back(a); }
  initTables(), initDance(); Families F; F.build(); Walk::delayed = true;
  WalkNet wn, wn0; if (!wn.load(netFile) || !wn0.load("data/walknet.bin")) return 1;
  vector<Job> jobs; unordered_set<u64> seen; set<tuple<u64, int, int>> sets;
  for (auto& [k, v] : Families::dancesOf(files)) if (v.second) for (int b = 1; b <= 2; b++) sets.insert({k.first, k.second, b});
  if (!sets.empty()) printf("%d families with breaks\n", F.addBreaks({sets.begin(), sets.end()}, threads));
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() < 4 || atof(c[0].c_str()) < least) continue; Job j{parseMoves(c[3]), (float)atof(c[0].c_str()), {}, c[1], c[2]}; if (F.find(c[1], c[2]) < 0 || !replay(j.m, j.s) || !seen.insert(hashState(j.s) ^ hash<string>()(c[1])).second) continue; jobs.push_back(j); } }
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.v > b.v; }); if ((int)jobs.size() > most) jobs.resize(most);
  printf("%zu boards\n", jobs.size()); fflush(stdout);
  atomic<size_t> next{0}; double t0 = seconds(); double time[2] = {};
  for (int pass = delayed == 3; pass < 2; pass++) { if (delayed >= 2) (void)0; else (delayed ? Walk::delayed : Walk::wide) = pass; next = 0; double t1 = seconds(); vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&] { auto w = make_unique<Walk>(); w->net = &wn; for (size_t i; (i = next++) < jobs.size();) { Job& j = jobs[i]; Board b; if (!readBoard(j.s, b)) continue; const int fam = F.find(j.fam, j.last); int best = 0; vector<Move> bt;
      for (int plain = 0; plain < 2; plain++) { w->net = plain ? nullptr : delayed == 2 && !pass ? &wn0 : &wn; w->weights = Walk::Weights(); predict(*w, F, j.s, b, fam, plain ? 2 * width : width); vector<Move> m = j.m; const int T = playExact(*w, F, j.s, fam, m, 64); if (T > best) best = T, bt = m; } w->net = &wn;
      (pass ? j.b : j.a) = best; if (pass && j.b > j.a) j.tour = bt; } });
    for (auto& x : th) x.join(); time[pass] = seconds() - t1; }
  int better = 0, worse = 0; double sum = 0; map<int, int> h; for (auto& j : jobs) { if (j.b > j.a) better++, sum += j.b - j.a; if (j.b < j.a) worse++; h[(j.b - j.a) / 20 * 20]++; }
  printf("%.0f and %.0f s; %d boards better by %.1f on average, %d worse\n", time[0], time[1], better, sum / max(1, better), worse); for (auto& [k, n] : h) printf(" %+d: %d", k, n); printf("\n");
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.b > b.b; }); ofstream f(out); for (auto& j : jobs) f << j.b << '\t' << j.fam << '\t' << j.last << '\t' << movesText(j.m) << '\t' << j.a << '\n';
  printf("best with: "); for (int i = 0; i < min<int>(12, jobs.size()); i++) printf(" %d(%d)", jobs[i].b, jobs[i].a); printf("\n"); for (auto& j : jobs) if (!j.tour.empty()) { writeTour(out + ".best.txt", j.tour, to_string(j.b) + " minutes"); break; }
}
