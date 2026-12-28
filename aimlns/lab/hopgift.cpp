// hopgift: every board with every dance over its squares, also those with hops, when visits may be bought (WALK_GIFT). Build with -DGENERAL.
//   ./build/hopgift OUT.tsv THREADS BREAKS LASTS LINES FILES..      LASTS: f8,f6,e7   LINES: so many lines of the files, best first
// OUT.tsv: value, dance, last square, moves up to the board, minutes, bought visits. OUT.tsv.tours: the whole tours, like lab/rejudge
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int threads = atoi(argv[2]), breaks = atoi(argv[3]), most = atoi(argv[5]);
  const string lasts = argv[4];
  struct Job { vector<string> c; };
  vector<Job> jobs;
  unordered_set<string> seen;
  set<u64> squares;
  for (int i = 6; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      Job j;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) j.c.push_back(x);
      if (j.c.size() < 4) continue;
      j.c[1] = j.c[1].substr(0, j.c[1].find_first_of(Families::SIGNS));
      if (seen.insert(j.c[1] + j.c[3]).second) jobs.push_back(j);
    }
  }
  stable_sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return atof(a.c[0].c_str()) > atof(b.c[0].c_str()); });
  if ((int)jobs.size() > most) jobs.resize(most);
  for (auto& j : jobs) squares.insert(strtoull(j.c[1].c_str(), nullptr, 16));
  vector<int> ends;
  { stringstream ss(lasts); for (string x; getline(ss, x, ',');) ends.push_back((x[1] - '1') * 8 + x[0] - 'a'); }
  set<tuple<u64, int, int>> sets;
  for (u64 s : squares) for (int e : ends) for (int b = 1; b <= breaks; b++) sets.insert({s, e, b});
  if (!sets.empty()) F.addBreaks({sets.begin(), sets.end()}, threads);
  map<u64, vector<int>> of;
  for (int k = 0; k < (int)F.list.size(); k++) if (squares.count(F.list[k].squares) && count(ends.begin(), ends.end(), (int)F.list[k].last)) of[F.list[k].squares].push_back(k);
  size_t dances = 0;
  for (auto& x : of) dances += x.second.size();
  printf("%zu boards, %zu sets of squares with %zu dances\n", jobs.size(), squares.size(), dances);
  fflush(stdout);
  atomic<size_t> next{0};
  mutex mu;
  ofstream out(argv[1]), whole(string(argv[1]) + ".tours");
  float best = 0;
  map<int, int> histogram;
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&] {
      auto w = make_unique<AnyWalk>();
      w->net = &wn;
      for (size_t i; (i = next++) < jobs.size();) {
        const Job& j = jobs[i];
        const auto m = parseMoves(j.c[3]);
        State s;
        Board b;
        if (!replay(m, s) || !readBoard(s, b)) continue;
        vector<pair<float, int>> c;
        for (int k : of[strtoull(j.c[1].c_str(), nullptr, 16)]) {
          const auto& f = F.list[k];
          if (!h8Fits(b, f) || roughLoss(b, f) > mostLoss(b)) continue;
          c.push_back({-predict(*w, F, s, b, k, 40), k});
        }
        const int widths[] = {250, 1500}, keep[] = {40, 8};
        for (int q = 0; q < 2 && !c.empty(); q++) {
          sort(c.begin(), c.end());
          if ((int)c.size() > keep[q]) c.resize(keep[q]);
          for (auto& x : c) x.first = min(x.first, -predict(*w, F, s, b, x.second, widths[q]));
        }
        sort(c.begin(), c.end());
        int shown = 0;
        for (auto& x : c) {
          if (shown++ >= 4) break;
          predict(*w, F, s, b, x.second, 1500);
          vector<Move> all = m;
          int bought = 0;
          const float v = playBought(*w, F, s, x.second, all, 32, bought);
          if (v <= 0) continue;
          const string name = Families::name(F.list[x.second]), last = nm(F.list[x.second].last);
          lock_guard<mutex> g(mu);
          histogram[bought]++;
          out << (int)v << '\t' << name << '\t' << last << '\t' << j.c[3] << '\t' << (int)(v + Walk2::gift * bought + .5f) << '\t' << bought << '\n';
          whole << (int)(v + Walk2::gift * bought + .5f) << '\t' << bought << '\t' << name << '\t' << last << '\t' << movesText(all) << '\n';
          if (v > best) best = v, printf("%d minutes with %d bought, %s %s, board %zu (%s)\n", (int)(v + Walk2::gift * bought + .5f), bought, name.c_str(), last.c_str(), i, j.c[0].c_str()), fflush(stdout);
          if (!bought && v > 10382) printf("*** legal: %d minutes, %s %s\n%s\n", (int)v, name.c_str(), last.c_str(), movesText(all).c_str()), fflush(stdout);
        }
        out.flush(), whole.flush();
      }
    });
  for (auto& x : th) x.join();
  printf("done; bought visits:");
  for (auto& x : histogram) printf(" %d: %d", x.first, x.second);
  printf("\n");
}
