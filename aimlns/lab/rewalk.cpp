// rewalk: looks again at the boards of niches.tsv / archive.tsv files, with more dance families and wider walk searches.
//
//   ./build/rewalk OUT.tsv --net DIR/net.bin [--min 10000] [--most 100000] [--families 60] [--second 8] [--third 3]
//        [--widths 100,1000,6000] [--breaks N] [--knight-ends 1] [--threads 24] FILES...
//
// For every board: the families that the board network likes best get a narrow walk search, the best of those a wider
// one, and so on. The best results are played. Output: the same format as archive.tsv, best first.
#include "../src/boardvalue.h"
#include "../src/valuenet.h"

struct Job { vector<Move> moves; float value; State s; string family, last; };
struct Res { float value; int family; vector<Move> moves, tour; float before; };

int main(int argc, char** argv) {
  string out, netFile, dataDir = "data";
  vector<string> files;
  float least = 10000;
  int most = 100000, nf = 60, second = 8, third = 3, breaks = 0, threads = 24, knight = 0;
  int widths[3] = {100, 1000, 6000};
  for (int i = 1; i < argc; i++) {
    string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a.compare(0, 2, "--")) { (out.empty() ? out : files.emplace_back()) = a; continue; }
    i++;
    if (a == "--net") netFile = v;
    else if (a == "--min") least = stof(v);
    else if (a == "--most") most = stoi(v);
    else if (a == "--families") nf = stoi(v);
    else if (a == "--second") second = stoi(v);
    else if (a == "--third") third = stoi(v);
    else if (a == "--breaks") breaks = stoi(v);
    else if (a == "--threads") threads = stoi(v);
    else if (a == "--knight-ends") knight = stoi(v);
    else if (a == "--widths") sscanf(v.c_str(), "%d,%d,%d", widths, widths + 1, widths + 2);
    else return fprintf(stderr, "unknown option %s\n", a.c_str()), 1;
  }
  initTables();
  initDance();
  Families F;
  F.knightEnds = knight;
  F.build();
  if (breaks) {
    vector<tuple<float, u64, int>> order;
    for (auto& x : Families::dancesOf(files)) order.push_back({-x.second.first, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    for (int i = 0; i < min<int>(breaks, order.size()); i++)
      for (int k = 1; k <= 2; k++) sets.push_back({get<1>(order[i]), get<2>(order[i]), k});
    printf("%d families with breaks\n", F.addBreaks(sets, threads));
  }
  WalkNet wn;
  if (!wn.load(dataDir + "/walknet.bin")) return fprintf(stderr, "no walk network\n"), 1;
  ValueNet vn;
  if (!vn.load(netFile)) return fprintf(stderr, "no board network\n"), 1;
  vector<Job> jobs;
  unordered_map<u64, int> known;
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || stof(c[0]) < least) continue;
      Job j{parseMoves(c[3]), stof(c[0]), {}, c[1], c[2]};
      if (!replay(j.moves, j.s)) continue;
      const u64 h = hashState(j.s);
      auto it = known.find(h);
      if (it != known.end()) {
        if (jobs[it->second].value < j.value) jobs[it->second].value = j.value, jobs[it->second].family = c[1], jobs[it->second].last = c[2];
        continue;
      }
      known[h] = jobs.size();
      jobs.push_back(j);
    }
  }
  sort(jobs.begin(), jobs.end(), [](const Job& x, const Job& y) { return x.value > y.value; });
  if ((int)jobs.size() > most) jobs.resize(most);
  printf("%zu families, %zu different boards from %.0f to %.0f\n", F.list.size(), jobs.size(), jobs[0].value, jobs.back().value);
  fflush(stdout);
  atomic<size_t> next{0};
  mutex mu;
  vector<Res> results;
  double t0 = seconds(), said = t0;
  int better = 0;
  float top = 0;
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&] {
      auto w = make_unique<Walk>();
      w->net = &wn;
      ValueNet::Table tables[2];
      for (size_t i; (i = next++) < jobs.size();) {
        Job& j = jobs[i];
        Board b;
        if (!readBoard(j.s, b)) continue;
        for (int side = 0; side < 2; side++) vn.prepare(b.code, side, b.pos, b.up - b.low, tables[side]);
        vector<pair<float, int>> list;
        const int own = F.find(j.family, j.last);
        for (int k = 0; k < (int)F.list.size(); k++) {
          const auto& f = F.list[k];
          if (!h8Fits(b, f) || roughLoss(b, f) > mostLoss(b)) continue;
          list.push_back({k == own ? -1e6f : -vn.eval(tables[ValueNet::sideOf(f.last)], f.choice, f.last), k});
        }
        int keep = nf;
        for (int round = 0; round < 3; round++) {
          sort(list.begin(), list.end());
          if ((int)list.size() > keep) list.resize(keep);
          for (auto& x : list) x.first = min(round ? x.first : 1e9f, -predict(*w, F, j.s, b, x.second, widths[round]));
          keep = round ? third : second;
        }
        sort(list.begin(), list.end());
        Res r{-1, -1, j.moves, {}, j.value};
        for (int k = 0; k < min<int>(3, list.size()); k++)
          for (int plain = 0; plain < 2; plain++) {
            w->net = plain ? nullptr : &wn;
            w->weights = Walk::Weights();
            predict(*w, F, j.s, b, list[k].second, plain ? 1500 : widths[2]);
            vector<Move> m = j.moves;
            const int T = playExact(*w, F, j.s, list[k].second, m, 64);
            w->net = &wn;
            if (T > r.value) r.value = T, r.family = list[k].second, r.tour = m;
          }
        lock_guard<mutex> g(mu);
        if (r.value > 0) results.push_back(r);
        better += r.value > j.value + .5;
        if (r.value > top) {
          top = r.value;
          printf("*** %.0f (was %.0f) with %s %s\n", r.value, j.value, Families::name(F.list[r.family]).c_str(), nm(F.list[r.family].last).c_str());
          fflush(stdout);
        }
        if (seconds() - said > 60) {
          said = seconds();
          printf("%.1f min: %zu boards done, %d better than before, top %.0f\n", (said - t0) / 60, (size_t)next, better, top);
          fflush(stdout);
        }
      }
    });
  for (auto& x : th) x.join();
  sort(results.begin(), results.end(), [](const Res& x, const Res& y) { return x.value > y.value; });
  ofstream f(out);
  for (auto& r : results)
    f << (int)r.value << '\t' << Families::name(F.list[r.family]) << '\t' << nm(F.list[r.family].last) << '\t' << movesText(r.moves) << '\n';
  if (!results.empty()) writeTour(out + ".best.txt", results[0].tour, to_string((int)results[0].value) + " minutes");
  printf("done in %.1f min: %d of %zu boards better than before; top", (seconds() - t0) / 60, better, results.size());
  for (size_t i = 0; i < min<size_t>(15, results.size()); i++) printf(" %.0f(%.0f)", results[i].value, results[i].before);
  printf("\n");
}
