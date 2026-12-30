// boundtest: how close is the bound of walkbound.h to the best walks that beams find?      ./build/boundtest THREADS WIDTH ITERATIONS[,ITERATIONS..] MANY FILES..   (rows like those of rejudge2)
#include "../src/boardvalue.h"
#include "../src/walkbound.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  WalkNet2 net;
  if (!net.load(getenv("NET") ? getenv("NET") : "data/walknet2.bin")) return 1;
  const int threads = atoi(argv[1]), width = atoi(argv[2]), many = atoi(argv[4]);
  vector<int> its;
  { stringstream ss(argv[3]); for (string x; getline(ss, x, ',');) its.push_back(atoi(x.c_str())); }
  struct Job { float old; string a, b; vector<Move> m; double beam = -1e9; vector<double> bound; vector<double> ms, guided, gms, plain, pms; int waits = 0; };
  vector<Job> jobs;
  for (int i = 5; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row) && (int)jobs.size() < many;) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() < 4 || c[2].size() != 2 || c[1].find_first_of("/+*#~") != string::npos) continue;
      jobs.push_back({(float)atof(c[0].c_str()), c[1], c[2], parseMoves(c[3])});
    }
  }
  atomic<size_t> next{0};
  mutex mu;
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&] {
    auto w = make_unique<Walk2>();
    auto b = make_unique<WalkBound>();
    w->net = &net;
    for (size_t i; (i = next++) < jobs.size();) {
      Job& j = jobs[i];
      State s;
      Board bo;
      const int k = F.find(j.a, j.b);
      if (k < 0 || !replay(j.m, s) || !readBoard(s, bo)) continue;
      if (!w->setup(F, k, s.z, bo.up, bo.low, s.pos, bo.visits, bo.out, 700 + 380 * PC(bo.out))) continue;
      j.beam = width ? w->run(width, 1, 1) : 0;
      for (int it : its) {
        const double t0 = seconds();
        if (!b->setup(*w)) break;
        const double v = b->solve(it, j.beam > -1e8 ? j.beam : -300);
        j.ms.push_back((seconds() - t0) * 1000), j.bound.push_back(v);
      }
      if (getenv("GUIDED") && !j.bound.empty()) {   // the same search, but led by the bound
        b->prepare(*w), w->guide = b.get();
        w->guideShare = getenv("SHARE") ? atof(getenv("SHARE")) : 1;
        stringstream ss(getenv("GUIDED"));
        for (string x; getline(ss, x, ',');) { const double t0 = seconds(); j.guided.push_back(w->run(atoi(x.c_str()), 1, 1)), j.gms.push_back((seconds() - t0) * 1000); }
        w->guide = nullptr;
        for (string x : {"25", "100", "300", "1000", "3000"}) { const double t0 = seconds(); j.plain.push_back(w->run(atoi(x.c_str()), 1, 1)), j.pms.push_back((seconds() - t0) * 1000); }
      }
      lock_guard<mutex> l(mu);
      if (getenv("SHOW")) {
        printf("%5.0f %s %s out %d offset %d | beam %7.1f | bounds", j.old, j.a.c_str(), j.b.c_str(), PC(bo.out), bo.up - bo.low, j.beam);
        for (size_t k2 = 0; k2 < j.bound.size(); k2++) printf(" %7.1f (%.1f ms)", j.bound[k2], j.ms[k2]);
        if (!j.guided.empty()) { printf(" | guided"); for (double x : j.guided) printf(" %.0f", x); printf(" | plain"); for (double x : j.plain) printf(" %.0f", x); }
        printf(" swaps %zu variants %zu\n", b->swaps.size(), b->variants.size()), fflush(stdout);
      }
    }
  });
  for (auto& x : th) x.join();
  if (getenv("GUIDED")) {
    size_t g = 0, p = 5;
    for (auto& j : jobs) g = max(g, j.guided.size());
    for (int kind = 0; kind < 2; kind++) for (size_t k = 0; k < (kind ? p : g); k++) {
      double sum = 0, ms = 0;
      int n = 0, none = 0;
      for (auto& j : jobs) if (!j.guided.empty()) {
        double top = -1e9;
        for (double x : j.guided) top = max(top, x);
        for (double x : j.plain) top = max(top, x);
        if (top < -1e8) continue;
        const double x = kind ? j.plain[k] : j.guided[k];
        n++, ms += kind ? j.pms[k] : j.gms[k];
        if (x < -1e8) none++; else sum += min(300., top - x);
      }
      printf("%s number %zu: %.1f minutes behind the best of all, %d of %d found nothing, %.1f ms each\n", kind ? "network" : "bound", k, sum / max(1, n - none), none, n, ms / max(1, n));
    }
  }
  for (size_t k = 0; k < its.size(); k++) {
    vector<double> gap;
    double ms = 0;
    int below = 0;
    for (auto& j : jobs) if (j.beam > -1e8 && k < j.bound.size()) gap.push_back(j.bound[k] - j.beam), ms += j.ms[k], below += j.bound[k] < j.beam - 0.5;
    if (gap.empty()) continue;
    sort(gap.begin(), gap.end());
    double sum = 0;
    for (double x : gap) sum += x;
    printf("%d iterations: %zu boards, gap mean %.1f, quartiles %.1f %.1f %.1f, most %.1f; %d below the beam (least %.1f); %.2f ms each\n", its[k], gap.size(), sum / gap.size(), gap[gap.size() / 4], gap[gap.size() / 2], gap[gap.size() * 3 / 4], gap.back(), below, gap[0], ms / gap.size());
  }
}
