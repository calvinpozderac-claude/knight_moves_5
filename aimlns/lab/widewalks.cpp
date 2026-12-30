// widewalks: lessons for the network of the walks (walk2.h) from very wide beams. Build with -DGENERAL.
//   ./build/widewalks OUT THREADS WIDTH HOURS LINES.tsv..      LINES: value, dance squares, last square, moves up to a board (archive.tsv)
//   ./build/widewalks test THREADS WIDTHS LINES.tsv            how far beams of these widths stay behind the best of all (and behind the value of the line)
// Until 2026-12-30 the networks learned from walks that beams of 300 to 2,000 positions had found with the network before them. One stored board in six is more than 30 minutes better than that.
// OUT.lessons: for every position of the best walk its rivals in a narrow beam: board number, count, 25 x (44 rows, known part, weight). OUT.tsv: lines with the minutes of the tour, OUT.tours: tours.
#include "../src/boardvalue.h"
#include "../src/walktrain2.h"
struct Line { float old; string dance, last, moves; };
int main(int argc, char** argv) {
  initTables(), initDance();
  const string out = argv[1];
  const int threads = atoi(argv[2]);
  const bool test = out == "test";
  vector<int> widths;
  { stringstream ss(argv[3]); for (string x; getline(ss, x, ',');) widths.push_back(atoi(x.c_str())); }
  const double hours = test ? 100 : atof(argv[4]);
  WalkNet2 net;
  if (!net.load(getenv("NET") ? getenv("NET") : "data/walknet2.bin")) return printf("no network\n"), 1;
  Families F;
  F.build();
  vector<Line> lines;
  map<tuple<u64, int, int>, int> sets;
  for (int i = test ? 4 : 5; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      stringstream ss(row);
      vector<string> c;
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() < 4 || c[2].size() != 2 || c[3][0] != '(' || c[1].size() < 12) continue;
      if (const size_t at = c[1].find_first_of(Families::SIGNS); at != string::npos) sets[{strtoull(c[1].c_str(), nullptr, 16), (c[2][1] - '1') * 8 + c[2][0] - 'a', (int)(strchr(Families::SIGNS, c[1][at]) - Families::SIGNS) + 1}]++;
      lines.push_back({(float)atof(c[0].c_str()), c[1], c[2], c[3]});
    }
  }
  { vector<pair<int, tuple<u64, int, int>>> s; for (auto& x : sets) s.push_back({-x.second, x.first}); sort(s.begin(), s.end()); if (s.size() > 60) s.resize(60);
    vector<tuple<u64, int, int>> t; for (auto& x : s) t.push_back(x.second); if (!t.empty()) F.addBreaks(t, threads); }
  u64 r0 = getenv("SEED") ? strtoull(getenv("SEED"), nullptr, 10) * 7919 + 3 : 3;
  for (int i = 0; i < 9; i++) rng(r0);
  if (!test) for (size_t i = lines.size(); i > 1; i--) swap(lines[i - 1], lines[rng(r0) % i]);
  printf("%zu lines, %zu dances\n", lines.size(), F.list.size()), fflush(stdout);
  const double t0 = seconds();
  atomic<size_t> next{0};
  mutex mu;
  ofstream lessons, tsv, tours;
  if (!test) lessons.open(out + ".lessons", ios::binary | ios::app), tsv.open(out + ".tsv", ios::app), tours.open(out + ".tours", ios::app);
  long done = 0, taught = 0, written = 0, better = 0;
  int bestT = 0;
  vector<vector<int>> values(lines.size());
  vector<double> spent(widths.size(), 0);
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
    auto w = make_unique<Walk2>();
    w->net = &net;
    u64 r = r0 + 1000003ULL * (t + 1);
    for (int i = 0; i < 9; i++) rng(r);
    for (size_t i; (i = next++) < lines.size() && seconds() - t0 < hours * 3600;) {
      const Line& x = lines[i];
      const auto m = parseMoves(x.moves);
      State s;
      Board b;
      const int k = F.find(x.dance, x.last);
      if (k < 0 || !replay(m, s) || !readBoard(s, b) || !h8Fits(b, F.list[k])) continue;
      const auto& f = F.list[k];
      const Families::Family::Pass* way[3] = {};
      const int ways = f.breaks ? waysToPass(F, s.z, b.visits, b.up, b.low, b.out, f, way, 2) : 1;
      if (!ways) continue;
      const int exchanges = 1;
      if (f.end != 3 && b.visits[0] <= 0 && f.lastUp == b.h8low) continue;
      auto play = [&](int width, vector<pair<int, int>>* steps, const Families::Family::Pass** used, vector<Move>* tour) {
        int best = 0;
        for (int p = 0; p < ways; p++) {
          if (!w->setup(F, k, s.z, b.up, b.low, s.pos, b.visits, b.out, 700 + 380 * PC(b.out), way[p]) || w->run(width, rng(r), exchanges) < -1e8 || !w->playable) continue;
          vector<Move> all = m;
          const int T = playExact(*w, F, s, k, all, 64);
          if (T <= best) continue;
          best = T;
          if (steps) *steps = w->steps(), *used = way[p], *tour = all;
        }
        return best;
      };
      if (test) {
        for (size_t j = 0; j < widths.size(); j++) { const double t1 = seconds(); values[i].push_back(play(widths[j], nullptr, nullptr, nullptr)); lock_guard<mutex> g(mu); spent[j] += seconds() - t1; }
        continue;
      }
      vector<pair<int, int>> steps;
      const Families::Family::Pass* used = nullptr;
      vector<Move> tour;
      const int T = play(widths[rng(r) % widths.size()], &steps, &used, &tour);
      vector<vector<Rival>> groups;
      if (T > 0 && w->setup(F, k, s.z, b.up, b.low, s.pos, b.visits, b.out, 700 + 380 * PC(b.out), used)) {
        vector<Walk2::Pos> path;
        const int usual = w->paths;
        w->paths = 8;
        const bool can = Lab2::translate(*w, steps, s.pos, exchanges, path);
        w->paths = usual;
        static const int narrow[] = {25, 50, 50, 100, 200, 300};
        if (can && path.size() > 4) Lab2::follow(*w, path, narrow[rng(r) % 6], r, &groups);
      }
      lock_guard<mutex> g(mu);
      done++, taught += !groups.empty(), better += T > x.old + 30;
      if (T > 0) tsv << T << '\t' << x.dance << '\t' << x.last << '\t' << x.moves << '\n';
      if (T >= 10250) tours << T << "\t0\t" << x.dance << '\t' << x.last << '\t' << movesText(tour) << '\n';
      if (T > bestT) { bestT = T; printf("*** %d minutes (the line had %.0f): %s\n", T, x.old, movesText(tour).c_str()), fflush(stdout); }
      for (auto& l : groups) {
        struct Item { uint16_t row[44]; float known, weight; };
        const int32_t head[2] = {(int32_t)i, (int32_t)min<size_t>(25, l.size())};
        lessons.write((const char*)head, 8);
        for (int j = 0; j < 25; j++) {
          Item y;
          memset(&y, 255, sizeof y.row), y.known = 0, y.weight = 0;
          if (j < (int)l.size()) { for (int q = 0; q < 44; q++) y.row[q] = q < l[j].n ? l[j].row[q] : 65535; y.known = l[j].known, y.weight = l[j].weight; }
          lessons.write((const char*)&y, sizeof y);
        }
        written++;
      }
      if (done % 1000 == 0) printf("%ld boards, %.1f a second; %ld with lessons, %ld lessons; %ld more than 30 minutes better than before; best %d\n", done, done / (seconds() - t0), taught, written, better, bestT), fflush(stdout), lessons.flush(), tsv.flush(), tours.flush();
    }
  });
  for (auto& x : th) x.join();
  if (test) {
    const int W = widths.size();
    int n = 0;
    vector<double> gap(W, 0), some(W, 0), none(W, 0);
    double above = 0;
    for (size_t i = 0; i < lines.size(); i++) {
      if (values[i].empty()) continue;
      const int top = max(*max_element(values[i].begin(), values[i].end()), getenv("TRUTH") ? (int)lines[i].old : 0);
      if (!top) continue;
      n++, above += top;
      for (int j = 0; j < W; j++) { const double g = min(300, top - values[i][j]); gap[j] += g, some[j] += g > 5, none[j] += !values[i][j]; }
    }
    for (int j = 0; j < W; j++) printf("width %6d: %5.1f minutes behind the best on average, %4.1f%% more than 5, %3.0f without a walk, %.3f s\n", widths[j], gap[j] / n, 100 * some[j] / n, none[j], spent[j] / max<size_t>(1, n));
    printf("%d boards\n", n);
  } else printf("%ld boards, %ld lessons, %ld better by more than 30 minutes, best %d\n", done, written, better, bestT);
}
