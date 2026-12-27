// reroute: the same waits, other ways between them. For every line of the files the waits stay as they are (square and depth); every
// other route of the knight between two waits is tried, so that the board has the same heights but other visits left.
//
//   ./build/reroute OUT.tsv --net NET.bin [--min 10150] [--most 1000] [--merit 720] [--extra 1] [--keep 20000] [--walks 3000] [--families 3]
//        [--breaks 14] [--threads 24] [--done FILE] FILES...
#include "../src/boardvalue.h"
#include "../src/valuenet.h"
struct Row { float v; string family, last; vector<Move> m; float merit = 0; u64 key = 0; };
struct Node { State s; int par; };
int main(int argc, char** argv) {
  string out, netFile, doneFile;  // doneFile: lines that were tried before, skipped and added to
  vector<string> files;
  float least = 10150;
  float merit = -1e9;  // only lines with so many minutes (less 19.5 for every jump after the 47th, 80 for every dance visit used), best first
  int most = 1000, extra = 1, keep = 20000, walks = 3000, nf = 3, breaks = 0, threads = 24;
  for (int i = 1; i < argc; i++) {
    string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a.compare(0, 2, "--")) { (out.empty() ? out : files.emplace_back()) = a; continue; }
    i++;
    if (a == "--net") netFile = v;
    else if (a == "--min") least = stof(v);
    else if (a == "--most") most = stoi(v);
    else if (a == "--merit") merit = stof(v);
    else if (a == "--done") doneFile = v;
    else if (a == "--extra") extra = stoi(v);
    else if (a == "--keep") keep = stoi(v);
    else if (a == "--walks") walks = stoi(v);
    else if (a == "--families") nf = stoi(v);
    else if (a == "--breaks") breaks = stoi(v);
    else if (a == "--threads") threads = stoi(v);
    else return fprintf(stderr, "unknown option %s\n", a.c_str()), 1;
  }
  initTables(), initDance();
  Families F;
  F.build();
  if (breaks) {
    vector<tuple<float, u64, int>> order;
    for (auto& x : Families::dancesOf(files)) if (x.second.second) order.push_back({-x.second.first, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    for (int i = 0; i < min<int>(breaks, order.size()); i++) for (int k = 1; k <= 2; k++) sets.push_back({get<1>(order[i]), get<2>(order[i]), k});
    printf("%d families with breaks\n", F.addBreaks(sets, threads));
  }
  AnyNet wn;
  ValueNet vn;
  if (!wn.load(string("data") + WALKNET) || !vn.load(netFile)) return fprintf(stderr, "a network is missing\n"), 1;
  vector<Row> rows;
  set<string> seenLine;
  unordered_set<u64> done;
  if (!doneFile.empty()) {
    ifstream f(doneFile);
    for (string x; f >> x;) done.insert(strtoull(x.c_str(), nullptr, 16));
  }
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || stof(c[0]) < least) continue;
      auto m = parseMoves(c[3]);
      // one line per sequence of waits and family
      State s = startState(), t;
      string key = c[1];
      for (auto& x : m) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        if (x.w) key += " " + nm(s.pos) + to_string(x.w / n);
        if (!step(s, x.w / n, x.q, t)) break;
        s = t;
      }
      float value = s.T - 19.5f * ((int)m.size() - 47);
      if (merit > -1e8) {
        const int k = F.find(c[1], c[2]);
        Board b;
        if (k < 0 || !readBoard(s, b)) continue;
        for (u64 y = F.list[k].squares; y; y &= y - 1) value -= 80 * b.missing[__builtin_ctzll(y)];
        value -= 170 * PC(b.out);
        if (value < merit) continue;
      }
      u64 h = 1469598103934665603ULL;
      for (char x : key) h = (h ^ (u64)x) * 1099511628211ULL;
      if (done.count(h)) continue;
      if (seenLine.insert(key).second) rows.push_back({stof(c[0]), c[1], c[2], m, value, h});
    }
  }
  sort(rows.begin(), rows.end(), [&](const Row& x, const Row& y) { return merit > -1e8 ? x.merit > y.merit : x.v > y.v; });
  if ((int)rows.size() > most) rows.resize(most);
  printf("%zu lines with different waits, from %.0f to %.0f\n", rows.size(), rows.empty() ? 0 : rows[0].v, rows.empty() ? 0 : rows.back().v);
  fflush(stdout);
  atomic<size_t> next{0};
  mutex mu;
  vector<tuple<float, int, vector<Move>, float>> results;
  float top = 0;
  int better = 0;
  double sumStates = 0, t0 = seconds(), said = t0;
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&, t] {
      auto w = make_unique<AnyWalk>();
      w->net = &wn;
      u64 r = 77 + t * 7919;
      for (int i = 0; i < 5; i++) rng(r);
      for (size_t i; (i = next++) < rows.size();) {
        const Row& row = rows[i];
        const int own = F.find(row.family, row.last);
        if (own < 0) continue;
        // the waits: square, depth, moves up to the next wait
        struct Sit { int q, D, len; };
        vector<Sit> sits{{0, 0, 0}};
        {
          State s = startState(), o;
          for (auto& x : row.m) {
            const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = x.w / n;
            if (D) sits.push_back({s.pos, D, 0});
            sits.back().len++;
            step(s, D, x.q, o);
            s = o;
          }
        }
        vector<vector<Node>> level(1);
        level[0].push_back({startState(), -1});
        vector<vector<int8_t>> route;  // of every node: squares from the wait before
        vector<vector<vector<int8_t>>> routes(1, vector<vector<int8_t>>(1));
        bool dead = false;
        for (size_t k = 0; k < sits.size() && !dead; k++) {
          const bool lastOne = k + 1 == sits.size();
          const int goal = lastOne ? -1 : sits[k + 1].q, longest = sits[k].len + (lastOne ? 0 : extra);
          vector<Node> nx;
          vector<vector<int8_t>> nr;
          unordered_set<u64> met;
          auto arrive = [&](const State& s, int par, const vector<int8_t>& path) {
            if (!met.insert(s.b0 * 0x9E3779B97F4A7C15ULL ^ (s.b1 + 77) * 0xC2B2AE3D27D4EB4FULL ^ ZP[s.pos] ^ (s.in ? 5 : 0)).second) return;
            nx.push_back({s, par}), nr.push_back(path);
          };
          for (int n = 0; n < (int)level[k].size(); n++) {
            vector<int8_t> path;
            auto go = [&](auto& self, const State& s, int left, int D) -> void {
              for (int q : neighbours[s.pos]) {
                if (q == 63) continue;
                State o;
                if (!step(s, D, q, o)) continue;
                path.push_back(q);
                if (lastOne ? (int)path.size() == sits[k].len : q == goal) arrive(o, n, path);
                if (left > 1) self(self, o, left - 1, 0);
                path.pop_back();
              }
            };
            go(go, level[k][n].s, longest, sits[k].D);
          }
          if ((int)nx.size() > keep) {  // a random part, but never more moves than needed first
            vector<int> id(nx.size());
            iota(id.begin(), id.end(), 0);
            vector<pair<int, u64>> o(nx.size());
            for (size_t q = 0; q < nx.size(); q++) o[q] = {nx[q].s.jj, rng(r)};
            sort(id.begin(), id.end(), [&](int x, int y) { return o[x].first / 2 != o[y].first / 2 ? o[x].first / 2 < o[y].first / 2 : o[x].second < o[y].second; });
            id.resize(keep);
            vector<Node> a;
            vector<vector<int8_t>> b;
            for (int q : id) a.push_back(nx[q]), b.push_back(nr[q]);
            nx.swap(a), nr.swap(b);
          }
          dead = nx.empty();
          level.push_back(nx), routes.push_back(nr);
        }
        if (dead) continue;
        auto& ends = level.back();
        struct Pick { float v; int node, family; };
        vector<Pick> c;
        ValueNet::Table tables[2];
        for (int n = 0; n < (int)ends.size(); n++) {
          Board b;
          if (ends[n].s.in || !readBoard(ends[n].s, b)) continue;
          float sum[ValueNet::D1];
          const auto& f = F.list[own];
          if (h8Fits(b, f) && roughLoss(b, f) <= mostLoss(b)) {
            vn.firstLayer(b.code, f.squares, f.flip, f.last, b.pos, b.up - b.low, sum);
            c.push_back({DANCE + b.minute + vn.rest(sum), n, own});
          }
        }
        auto down = [](const Pick& x, const Pick& y) { return x.v > y.v; };
        const size_t made = c.size();
        sort(c.begin(), c.end(), down);
        if ((int)c.size() > walks) c.resize(walks);
        const int widths[4] = {25, 100, 600, 3000};
        const size_t limits[4] = {(size_t)walks, (size_t)max(20, walks / 8), (size_t)max(8, walks / 60), 4};
        for (int q = 0; q < 4; q++) {
          if (c.size() > limits[q]) c.resize(limits[q]);
          for (auto& x : c) {
            Board b;
            readBoard(ends[x.node].s, b);
            const float v = predict(*w, F, ends[x.node].s, b, x.family, widths[q]);
            x.v = q ? max(x.v, v) : v;
          }
          sort(c.begin(), c.end(), down);
          if (q == 1 && nf > 0) {  // other families for the best ones
            vector<Pick> more;
            for (size_t k = 0; k < min<size_t>(6, c.size()); k++) {
              Board b;
              readBoard(ends[c[k].node].s, b);
              for (int side = 0; side < 2; side++) vn.prepare(b.code, side, b.pos, b.up - b.low, tables[side]);
              vector<pair<float, int>> f;
              for (int g = 0; g < (int)F.list.size(); g++)
                if (g != own && h8Fits(b, F.list[g]) && roughLoss(b, F.list[g]) <= mostLoss(b))
                  f.push_back({-vn.eval(tables[ValueNet::sideOf(F.list[g].last)], F.list[g].choice, F.list[g].last), g});
              const size_t n = min<size_t>(nf, f.size());
              partial_sort(f.begin(), f.begin() + n, f.end());
              for (size_t g = 0; g < n; g++) more.push_back({predict(*w, F, ends[c[k].node].s, b, f[g].second, 100), c[k].node, f[g].second});
            }
            c.insert(c.end(), more.begin(), more.end());
            sort(c.begin(), c.end(), down);
          }
        }
        float best = 0;
        for (auto& x : c) {
          Board b;
          readBoard(ends[x.node].s, b);
          predict(*w, F, ends[x.node].s, b, x.family, 3000);
          // the moves up to the board
          vector<int8_t> way;
          vector<vector<int8_t>> pieces;
          for (int k = (int)level.size() - 1, n = x.node; k > 0; k--) pieces.push_back(routes[k][n]), n = level[k][n].par;
          reverse(pieces.begin(), pieces.end());
          vector<Move> m;
          State s = startState(), o;
          bool ok = true;
          for (size_t k = 0; k < pieces.size() && ok; k++)
            for (size_t g = 0; g < pieces[k].size() && ok; g++) {
              ok = step(s, g ? 0 : sits[k].D, pieces[k][g], o);
              m.push_back({o.T - s.T, pieces[k][g]});
              s = o;
            }
          if (!ok) continue;
          vector<Move> tour = m;
          const int T = playExact(*w, F, ends[x.node].s, x.family, tour, 64);
          if (T <= 0) continue;
          best = max(best, (float)T);
          lock_guard<mutex> g(mu);
          results.push_back({-(float)T, x.family, m, row.v});
          if (T > top) {
            top = T;
            writeTour(out + ".best.txt", tour, to_string(T) + " minutes");
            printf("*** %d (line %zu was %.0f, %zu ways) with %s %s\n", T, i, row.v, made, Families::name(F.list[x.family]).c_str(), nm(F.list[x.family].last).c_str());
            fflush(stdout);
          }
        }
        lock_guard<mutex> g(mu);
        if (!doneFile.empty()) ofstream(doneFile, ios::app) << hex << row.key << "\n";
        better += best > row.v + .5;
        sumStates += made;
        if (best > row.v + 15) printf("  line %zu: %.0f -> %.0f (%zu ways)\n", i, row.v, best, made), fflush(stdout);
        if (seconds() - said > 60) {
          said = seconds();
          auto sorted = results;
          sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return get<0>(x) < get<0>(y); });
          ofstream f(out + ".tmp");
          for (auto& x : sorted) f << (int)-get<0>(x) << '\t' << Families::name(F.list[get<1>(x)]) << '\t' << nm(F.list[get<1>(x)].last) << '\t' << movesText(get<2>(x)) << '\n';
          f.close();
          rename((out + ".tmp").c_str(), out.c_str());
          if (ifstream(out + ".STOP").good()) next = rows.size();
          printf("%.1f min: %zu of %zu lines, %d better than before, %.0f ways on average, top %.0f\n", (said - t0) / 60, min<size_t>(next, rows.size()), rows.size(), better, sumStates / max<size_t>(1, next), top);
          fflush(stdout);
        }
      }
    });
  for (auto& x : th) x.join();
  sort(results.begin(), results.end(), [](const auto& x, const auto& y) { return get<0>(x) < get<0>(y); });
  ofstream f(out);
  for (auto& x : results) f << (int)-get<0>(x) << '\t' << Families::name(F.list[get<1>(x)]) << '\t' << nm(F.list[get<1>(x)].last) << '\t' << movesText(get<2>(x)) << '\n';
  printf("done in %.1f min: %d of %zu lines better than before, top %.0f\n", (seconds() - t0) / 60, better, rows.size(), top);
}
