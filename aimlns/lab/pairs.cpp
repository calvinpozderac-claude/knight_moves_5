// pairs: known boards with a pair of the dance played early, during the walk (families.h, addPairs): does it bring anything? Build with -DGENERAL.
//   ./build/pairs OUT.tsv THREADS LINES LASTS FILES..      LINES: so many lines of the files, best first      LASTS: f8,f6,e7
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int threads = atoi(argv[2]), most = atoi(argv[3]);
  struct Job { vector<string> c; float plain = -1, pair = -1; int T = 0; string name, last; vector<Move> all; };
  vector<Job> jobs;
  unordered_set<string> seen;
  set<u64> squares;
  for (int i = 5; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      Job j;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) j.c.push_back(x);
      if (j.c.size() != 4 || j.c[3][0] != '(') continue;
      j.c[1] = j.c[1].substr(0, j.c[1].find_first_of("/+*#~"));
      if (seen.insert(j.c[1] + j.c[3]).second) jobs.push_back(j);
    }
  }
  stable_sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return atof(a.c[0].c_str()) > atof(b.c[0].c_str()); });
  if ((int)jobs.size() > most) jobs.resize(most);
  for (auto& j : jobs) squares.insert(strtoull(j.c[1].c_str(), nullptr, 16));
  vector<int> ends;
  { stringstream ss(argv[4]); for (string x; getline(ss, x, ',');) ends.push_back((x[1] - '1') * 8 + x[0] - 'a'); }
  vector<pair<u64, int>> sets;
  for (u64 s : squares) for (int e : ends) if (s >> e & 1) sets.push_back({s, e});
  const int added = F.addPairs(sets, threads);
  map<u64, vector<int>> plain, pairs;
  for (int k = 0; k < (int)F.list.size(); k++)
    if (squares.count(F.list[k].squares) && count(ends.begin(), ends.end(), (int)F.list[k].last)) (F.list[k].pairA >= 0 ? pairs : plain)[F.list[k].squares].push_back(k);
  printf("%zu boards, %zu sets of squares, %d families with a pair\n", jobs.size(), squares.size(), added), fflush(stdout);
  atomic<size_t> next{0};
  mutex mu;
  float top = 0;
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
        if (!replay(m, s) || !readBoard(s, b)) continue;
        const u64 sq = strtoull(j.c[1].c_str(), nullptr, 16);
        for (int k : plain[sq]) if (h8Fits(b, F.list[k])) j.plain = max(j.plain, predict(*w, F, s, b, k, 300));
        vector<pair<float, int>> c;
        for (int k : pairs[sq]) if (h8Fits(b, F.list[k])) c.push_back({-predict(*w, F, s, b, k, 60), k});
        const int widths[] = {300, 1500}, keep[] = {24, 6};
        for (int q = 0; q < 2 && !c.empty(); q++) {
          sort(c.begin(), c.end());
          if ((int)c.size() > keep[q]) c.resize(keep[q]);
          for (auto& x : c) x.first = min(x.first, -predict(*w, F, s, b, x.second, widths[q]));
        }
        sort(c.begin(), c.end());
        if (c.empty()) continue;
        j.pair = -c[0].first, j.name = Families::name(F.list[c[0].second]), j.last = nm(F.list[c[0].second].last);
        predict(*w, F, s, b, c[0].second, 1500);
        j.all = m;
        j.T = playExact(*w, F, s, c[0].second, j.all, 32);
        lock_guard<mutex> g(mu);
        if (j.T > top) top = j.T, printf("%d minutes with %s (predicted %.0f; without a pair %.0f), board %zu of %s\n", j.T, j.name.c_str(), j.pair, j.plain, i, j.c[0].c_str()), fflush(stdout);
        if (j.T > 10382) printf("*** %d minutes: %s\n", j.T, movesText(j.all).c_str()), fflush(stdout);
      }
    });
  for (auto& x : th) x.join();
  ofstream out(argv[1]), more(string(argv[1]) + ".more");   // OUT.tsv: lines for `boards`; OUT.tsv.more: with predictions and whole tours
  map<int, int> h;
  double off = 0;
  int n = 0;
  for (auto& j : jobs) {
    if (j.pair < 0) continue;
    h[(int)floor((j.pair - j.plain) / 20) * 20]++;
    if (j.T > 0) off += j.pair - j.T, n++;
    if (j.T > 0) out << j.T << '\t' << j.name << '\t' << j.last << '\t' << j.c[3] << '\n';
    more << j.T << '\t' << j.name << '\t' << (int)j.pair << '\t' << (int)j.plain << '\t' << j.c[0] << '\t' << j.c[3] << '\t' << (j.T > 0 ? movesText(j.all) : "-") << '\n';
  }
  printf("with a pair against without:");
  for (auto& [k, x] : h) if (k > -400) printf(" %+d:%d", k, x);
  printf("\n%d could be played, %.1f minutes below the prediction on average\n", n, off / max(1, n));
}
