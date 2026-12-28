// rejudge: true values for lines of tsv files, with bought visits if WALK_GIFT is set. Build with -DGENERAL.
//   ./build/rejudge OUT.tsv THREADS WIDTH FILES..       value: exact minutes less the price of the bought visits; lines without a walk are left out
//   OUT.tsv.tours: the whole tours of the best 3000: minutes, bought visits, dance squares, last square, moves
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int threads = atoi(argv[2]), width = atoi(argv[3]);
  struct Job { vector<string> c; float v = 0; int bought = 0, minutes = 0; string tour; };
  vector<Job> jobs;
  unordered_set<string> seen;
  for (int i = 4; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      Job j;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) j.c.push_back(x);
      if (j.c.size() >= 4 && j.c[1].find_first_of(Families::SIGNS) == string::npos && seen.insert(j.c[1] + j.c[2] + j.c[3]).second) jobs.push_back(j);
    }
  }
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&] {
      auto w = make_unique<AnyWalk>();
      w->net = &wn;
      for (size_t i; (i = next++) < jobs.size();) {
        Job& j = jobs[i];
        const auto m = parseMoves(j.c[3]);
        State s;
        Board b;
        const int k = F.find(j.c[1], j.c[2]);
        if (k < 0 || !replay(m, s) || !readBoard(s, b)) continue;
        predict(*w, F, s, b, k, width);
        State more = s;
        for (int q = 1; q < 63; q++)
          if (!(F.list[k].squares >> q & 1)) {
            const int x = min(3, visitsLeft(s, q) + (Walk2::gift > 0));
            more.b0 = (more.b0 & ~(1ULL << q)) | (u64)(x & 1) << q, more.b1 = (more.b1 & ~(1ULL << q)) | (u64)(x >> 1) << q;
          }
        vector<Move> all = m;
        j.minutes = playExact(*w, F, more, k, all);
        if (j.minutes <= 0) continue;
        int visits[64] = {};
        for (auto& y : all) visits[y.q]++;
        for (int q = 0; q < 63; q++) j.bought += max(0, visits[q] - 3 + (q == 0));
        j.v = j.minutes - Walk2::gift * j.bought;
        j.tour = movesText(all);
      }
    });
  for (auto& x : th) x.join();
  sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.v > b.v; });
  ofstream out(argv[1]), whole(string(argv[1]) + ".tours");
  int n = 0;
  for (auto& j : jobs) if (j.v > 0) out << (int)j.v << '\t' << j.c[1] << '\t' << j.c[2] << '\t' << j.c[3] << '\n', n++;
  for (int i = 0; i < min(n, 3000); i++) whole << jobs[i].minutes << '\t' << jobs[i].bought << '\t' << jobs[i].c[1] << '\t' << jobs[i].c[2] << '\t' << jobs[i].tour << '\n';
  printf("%zu lines, %d with a walk; best:", jobs.size(), n);
  for (int i = 0; i < min(n, 25); i++) printf(" %d(%d)", (int)jobs[i].v, jobs[i].bought);
  printf("\n");
}
