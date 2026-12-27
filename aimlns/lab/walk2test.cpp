// walk2test: the general walk search (walk2.h) against walk.h on the boards of line files.
//   ./build/walk2test OUT.tsv [--min 10000] [--most 2000] [--width 400] [--threads 24] [--net NET2.bin] [--exchanges 3] [--families FILE] FILES...
// Without --net the network of walk.h is translated. Prints how often 0, 1, 2 .. exchanges are best. Output: best value, value of walk.h, exchanges, family, line.
#include "../src/boardvalue2.h"
struct Job { vector<Move> m; float v; State s; string fam, last; int a = 0, b = 0, e = -1; float p = 0; vector<Move> tour; int by[4] = {}; };
int main(int argc, char** argv) {
  string out, netFile; vector<string> files; float least = 10000; int most = 2000, width = 400, threads = 24, top = 3;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--min") least = atof(argv[++i]); else if (a == "--most") most = atoi(argv[++i]); else if (a == "--width") width = atoi(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (a == "--net") netFile = argv[++i]; else if (a == "--exchanges") top = atoi(argv[++i]); else if (out.empty()) out = a; else files.push_back(a); }
  initTables(), initDance(); Families F; F.build();
  WalkNet wn; if (!wn.load("data/walknet.bin")) return 1;
  WalkNet2 w2; if (netFile.empty()) w2.from(wn); else if (!w2.load(netFile)) return printf("cannot read %s\n", netFile.c_str()), 1;
  set<tuple<u64, int, int>> sets; for (auto& [k, v] : Families::dancesOf(files)) if (v.second && v.first >= least) for (int b = 1; b <= 2; b++) sets.insert({k.first, k.second, b});
  if (!sets.empty()) printf("%d families with breaks\n", F.addBreaks({sets.begin(), sets.end()}, threads));
  vector<Job> jobs; unordered_set<u64> seen;
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() < 4 || atof(c[0].c_str()) < least) continue; Job j{parseMoves(c[3]), (float)atof(c[0].c_str()), {}, c[1], c[2]}; if (F.find(c[1], c[2]) < 0 || !replay(j.m, j.s) || !seen.insert(hashState(j.s) ^ hash<string>()(c[1])).second) continue; jobs.push_back(j); } }
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.v > b.v; }); if ((int)jobs.size() > most) jobs.resize(most);
  printf("%zu boards\n", jobs.size()); fflush(stdout);
  double time[2] = {};
  for (int pass = 0; pass < 2; pass++) { atomic<size_t> next{0}; const double t1 = seconds(); vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&] { auto w = make_unique<Walk>(); w->net = &wn; auto g = make_unique<Walk2>(); g->net = &w2;
      for (size_t i; (i = next++) < jobs.size();) { Job& j = jobs[i]; Board b; if (!readBoard(j.s, b)) continue; const int fam = F.find(j.fam, j.last);
        if (!pass) { predict(*w, F, j.s, b, fam, width); vector<Move> m = j.m; j.a = max(0, playExact(*w, F, j.s, fam, m, 64)); continue; }
        const int par = parityOf(b, F.list[fam]);
        for (int e = 0; e <= top; e++) { if (par != 2 && (e & 1) != par) continue; const float p = predict2(*g, F, j.s, b, fam, width, e); if (p < 0) continue; vector<Move> m = j.m; const int T = playExact(*g, F, j.s, fam, m, 64); j.by[e] = T; if (T > j.b) j.b = T, j.e = e, j.p = p, j.tour = m; } } });
    for (auto& x : th) x.join(); time[pass] = seconds() - t1; }
  int better = 0, worse = 0; double sum = 0, off = 0; int no = 0; map<int, int> h, he; for (auto& j : jobs) { if (j.b > j.a) better++, sum += j.b - j.a; if (j.b < j.a) worse++; h[(int)floor((j.b - j.a) / 20.) * 20]++; if (j.b > 0) he[j.e]++, off += j.b - j.p, no++; }
  printf("%.0f and %.0f s; %d boards better by %.1f on average, %d worse; played - predicted %.1f on average\nexchanges of the best:", time[0], time[1], better, sum / max(1, better), worse, off / max(1, no)); for (auto& [k, n] : he) printf(" %d: %d", k, n);
  printf("\n"); for (int e = 0; e < 4; e++) { int n = 0, m = 0; for (auto& j : jobs) n += j.by[e] > 0, m = max(m, j.by[e]); if (n) printf("  with %d exchanges: %d boards can be played, best %d\n", e, n, m); }
  for (auto& [k, n] : h) printf(" %+d: %d", k, n); printf("\n");
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.b > b.b; }); ofstream f(out); for (auto& j : jobs) f << j.b << '\t' << j.fam << '\t' << j.last << '\t' << movesText(j.m) << '\t' << j.a << '\t' << j.e << '\n';
  printf("best: "); for (int i = 0; i < min<int>(12, jobs.size()); i++) printf(" %d(%d,%d)", jobs[i].b, jobs[i].a, jobs[i].e); printf("\n"); if (!jobs.empty() && !jobs[0].tour.empty()) writeTour(out + ".best.txt", jobs[0].tour, to_string(jobs[0].b) + " minutes");
}
