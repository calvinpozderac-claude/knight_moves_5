// profile: lines with the same heights over time, but other squares. A line is reduced to its waits as (level of the knight, depth). The
// search plays the same waits again and is free to choose which square of the group the knight stands on and how it gets there. The minutes
// stay about the same; other opposite squares are lifted, so one or two squares end in another group, and other visits are used.
//
//   ./build/profile OUT.tsv --net NET.bin [--min 10000] [--merit 740] [--most 300] [--extra 1] [--keep 4000] [--eval 60000] [--walks 1500]
//        [--breaks 0] [--threads 24] [--noise 25] [--rounds 1] [--far 3] [--same 40] [--groupings 60] FILES...
#include "../src/boardvalue.h"
#include "../src/lookahead.h"
#include "../src/valuenet.h"
struct Row { float v; int family; vector<Move> m; float merit; };
struct Node { State s; int par; int8_t n, diff, path[15]; float v; };  // diff: waits on other squares than in the line so far
int main(int argc, char** argv) {
  string out, netFile;
  vector<string> files;
  float least = 10000, merit = -1e9, noise = 25;
  int most = 300, far = 3, same = 40, groupings = 60, extra = 1, keep = 4000, evals = 60000, walks = 1500, breaks = 0, threads = 24, rounds = 1;
  for (int i = 1; i < argc; i++) {
    string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a.compare(0, 2, "--")) { (out.empty() ? out : files.emplace_back()) = a; continue; }
    i++;
    if (a == "--net") netFile = v;
    else if (a == "--min") least = stof(v);
    else if (a == "--merit") merit = stof(v);
    else if (a == "--most") most = stoi(v);
    else if (a == "--far") far = stoi(v);
    else if (a == "--same") same = stoi(v);
    else if (a == "--groupings") groupings = stoi(v);
    else if (a == "--extra") extra = stoi(v);
    else if (a == "--keep") keep = stoi(v);
    else if (a == "--eval") evals = stoi(v);
    else if (a == "--walks") walks = stoi(v);
    else if (a == "--breaks") breaks = stoi(v);
    else if (a == "--threads") threads = stoi(v);
    else if (a == "--noise") noise = stof(v);
    else if (a == "--rounds") rounds = stoi(v);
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
  WalkNet wn;
  ValueNet vn;
  if (!wn.load("data/walknet.bin") || !vn.load(netFile)) return fprintf(stderr, "a network is missing\n"), 1;
  vector<Row> rows;
  set<string> known;
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || stof(c[0]) < least) continue;
      const int k = F.find(c[1], c[2]);
      Row r{stof(c[0]), k, parseMoves(c[3]), 0};
      State s = startState(), t;
      Board b;
      string key = c[1];
      bool ok = k >= 0;
      for (auto& x : r.m) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        if (x.w) key += " " + to_string(s.z[s.pos]) + "," + to_string(x.w / n);
        if (!ok || !step(s, x.w / n, x.q, t)) { ok = false; break; }
        s = t;
      }
      if (!ok || !readBoard(s, b)) continue;
      r.merit = s.T - 19.5f * ((int)r.m.size() - 47) - 170 * PC(b.out);
      for (u64 y = F.list[k].squares; y; y &= y - 1) r.merit -= 80 * b.missing[__builtin_ctzll(y)];
      if (r.merit < merit || !known.insert(key).second) continue;
      rows.push_back(r);
    }
  }
  sort(rows.begin(), rows.end(), [&](const Row& x, const Row& y) { return x.v > y.v; });
  if ((int)rows.size() > most) rows.resize(most);
  printf("%zu different profiles, from %.0f to %.0f\n", rows.size(), rows.empty() ? 0 : rows[0].v, rows.empty() ? 0 : rows.back().v);
  fflush(stdout);
  atomic<size_t> next{0};
  const size_t jobs = rows.size() * rounds;
  mutex mu;
  vector<tuple<float, int, vector<Move>>> results;
  float top = 0;
  int better = 0;
  const double t0 = seconds();
  double said = t0;
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&, t] {
      auto w = make_unique<Walk>();
      w->net = &wn;
      LookAhead look;
      for (size_t i; (i = next++) < jobs;) {
        const Row& row = rows[i % rows.size()];
        u64 r = 7777 + i * 104729;
        for (int k = 0; k < 5; k++) rng(r);
        const auto& f = F.list[row.family];
        look.set(vn, f);
        struct Sit { int z, D, len, q; };
        vector<Sit> sits{{0, 0, 0, 0}};
        {
          State s = startState(), o;
          for (auto& x : row.m) {
            const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = x.w / n;
            if (D) sits.push_back({s.z[s.pos], D, 0, s.pos});
            sits.back().len++;
            step(s, D, x.q, o);
            s = o;
          }
        }
        vector<vector<Node>> level(1);
        {
          Node a{};
          a.s = startState(), a.par = -1, a.diff = 0;
          u64 b0 = a.s.b0, b1 = a.s.b1;
          useVisit(b0, b1, a.s.pos);
          a.s.up = look.fresh(a.s.z, b0, b1);
          level[0].push_back(a);
        }
        bool dead = false;
        for (size_t k = 0; k < sits.size() && !dead; k++) {
          const bool end = k + 1 == sits.size();
          const int longest = min(15, sits[k].len + (end ? 0 : extra));
          vector<Node> nx;
          unordered_set<u64> met;
          int8_t path[16];
          const size_t limit = (size_t)evals * 4;  // about 250 bytes each, twice, per thread
          vector<int> order(level[k].size());
          iota(order.begin(), order.end(), 0);
          for (size_t a = order.size(); a > 1; a--) swap(order[a - 1], order[rng(r) % a]);
          for (int n : order) {
            if (nx.size() >= limit) break;
            auto go = [&](auto& self, const State& s, int at, int D) -> void {
              for (int q : neighbours[s.pos]) {
                State o;
                if (q == 63 || !step(s, D, q, o)) continue;
                path[at] = q;
                const int diff = level[k][n].diff + (!end && q != sits[k + 1].q);
                if (end ? at + 1 == sits[k].len : o.z[q] == sits[k + 1].z && at + 1 >= sits[k].len - 1 && diff <= far)
                  if (met.insert(hashState(o)).second) {
                    Node x;
                    x.s = o, x.par = n, x.n = at + 1, x.v = 0, x.diff = diff;
                    memcpy(x.path, path, at + 1);
                    nx.push_back(x);
                  }
                if (at + 1 < longest) self(self, o, at + 1, 0);
              }
            };
            go(go, level[k][n].s, 0, sits[k].D);
          }
          dead = nx.empty();
          if (dead) break;
          if ((int)nx.size() > keep && !end) {  // every number of changed squares has its own share
            vector<vector<Node>> part(far + 1);
            unordered_map<u64, int> alike;
            for (size_t a = nx.size(); a > 1; a--) swap(nx[a - 1], nx[rng(r) % a]);
            for (auto& x : nx)
              if (alike[hashHeights(x.s.z) ^ ZP[x.s.pos]]++ < same) part[x.diff].push_back(x);
            nx.clear();
            for (auto& y : part) {
              const size_t share = keep, some = evals / (far + 1);
              if (y.size() <= share) { nx.insert(nx.end(), y.begin(), y.end()); continue; }
              if (y.size() > some) {
                for (size_t a = 0; a < some; a++) swap(y[a], y[a + rng(r) % (y.size() - a)]);
                y.resize(some);
              }
              for (auto& x : y) {
              u64 b0 = x.s.b0, b1 = x.s.b1;
              useVisit(b0, b1, x.s.pos);
              int levels;
              LookAhead::Sum sum;
              x.v = x.s.T + look.eval(x.s.z, b0, b1, x.s.up, levels, sum, 2) + look.withKnight(sum, x.s.pos, x.s.up >> x.s.pos & 1) + noise * ((rng(r) >> 40) / (float)(1 << 24));
              }
              if (y.size() > share) {  // half by the look ahead, half at random
                nth_element(y.begin(), y.begin() + share / 2, y.end(), [](const Node& x, const Node& z) { return x.v > z.v; });
                for (size_t a = share / 2; a < share; a++) swap(y[a], y[a + rng(r) % (y.size() - a)]);
                y.resize(share);
              }
              nx.insert(nx.end(), y.begin(), y.end());
            }
          }
          level.push_back(move(nx));
        }
        if (dead) continue;
        const auto& ends = level.back();
        vector<pair<float, int>> c;
        Board b;
        unordered_map<u64, vector<int>> byHeights;
        for (int n = 0; n < (int)ends.size(); n++)
          if (!ends[n].s.in && readBoard(ends[n].s, b) && h8Fits(b, f) && roughLoss(b, f) <= mostLoss(b)) byHeights[hashHeights(ends[n].s.z)].push_back(n);
        size_t made = 0;
        vector<pair<float, const vector<int>*>> group;
        for (auto& [h, list] : byHeights) {
          made += list.size();
          float v = -1e9;
          for (int k = 0; k < 2; k++) {
            const State& u = ends[list[rng(r) % list.size()]].s;
            readBoard(u, b);
            for (int q = 1; q < 63; q++)
              if (!(f.squares >> q & 1) && !(b.out >> q & 1)) b.visits[q] = min(3, b.visits[q] + 1), b.missing[q] = max(0, b.missing[q] - 1);
            v = max(v, predict(*w, F, u, b, row.family, 40));
          }
          group.push_back({-v, &list});
        }
        sort(group.begin(), group.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        if ((int)group.size() > groupings) group.resize(groupings);
        for (auto& [v, list] : group) {
          vector<int> id = *list;
          for (size_t k = id.size(); k > 1; k--) swap(id[k - 1], id[rng(r) % k]);
          const size_t some = max<size_t>(20, walks / group.size());
          if (id.size() > some) id.resize(some);
          for (int n : id) c.push_back({0, n});
        }
        const int widths[4] = {25, 100, 600, 3000}, limits[4] = {1 << 30, max(20, walks / 20), max(8, walks / 200), 4};
        for (int q = 0; q < 4 && !c.empty(); q++) {
          sort(c.begin(), c.end());
          if ((int)c.size() > limits[q]) c.resize(limits[q]);
          for (auto& x : c) {
            readBoard(ends[x.second].s, b);
            const float v = -predict(*w, F, ends[x.second].s, b, row.family, widths[q]);
            x.first = q ? min(x.first, v) : v;
          }
          sort(c.begin(), c.end());
        }
        auto lineOf = [&](int n) {
          vector<const Node*> pieces;
          for (int k = (int)level.size() - 1; k > 0; k--) pieces.push_back(&level[k][n]), n = level[k][n].par;
          vector<Move> m;
          State s = startState(), o;
          for (size_t k = 0; k < pieces.size(); k++) {
            const Node& p = *pieces[pieces.size() - 1 - k];
            for (int g = 0; g < p.n; g++) {
              step(s, g ? 0 : sits[k].D, p.path[g], o);
              m.push_back({o.T - s.T, p.path[g]});
              s = o;
            }
          }
          return m;
        };
        {  // the best groupings, whatever their visits: worth with one more visit everywhere, and as they are
          lock_guard<mutex> g(mu);
          ofstream q(out + ".groupings.tsv", ios::app);
          for (size_t k = 0; k < min<size_t>(12, group.size()); k++) {
            int top = -1;
            float v = -1e9;
            for (int n : *group[k].second) {
              readBoard(ends[n].s, b);
              const float y = predict(*w, F, ends[n].s, b, row.family, 25);
              if (y > v) v = y, top = n;
              if (&n - group[k].second->data() > 400) break;
            }
            if (top >= 0) q << (int)-group[k].first << '\t' << Families::name(f) << '\t' << nm(f.last) << '\t' << movesText(lineOf(top)) << '\t' << (int)v << '\t' << group[k].second->size() << '\n';
          }
        }
        float best = 0;
        for (auto& x : c) {
          readBoard(ends[x.second].s, b);
          predict(*w, F, ends[x.second].s, b, row.family, 3000);
          vector<const Node*> pieces;
          for (int k = (int)level.size() - 1, n = x.second; k > 0; k--) pieces.push_back(&level[k][n]), n = level[k][n].par;
          vector<Move> m;
          State s = startState(), o;
          bool ok = true;
          for (size_t k = 0; k < pieces.size() && ok; k++) {
            const Node& p = *pieces[pieces.size() - 1 - k];
            for (int g = 0; g < p.n && ok; g++) {
              ok = step(s, g ? 0 : sits[k].D, p.path[g], o);
              m.push_back({o.T - s.T, p.path[g]});
              s = o;
            }
          }
          if (!ok) continue;
          vector<Move> tour = m;
          const int T = playExact(*w, F, ends[x.second].s, row.family, tour, 64);
          if (T <= 0) continue;
          best = max(best, (float)T);
          lock_guard<mutex> g(mu);
          results.push_back({-(float)T, row.family, m});
          if (T > top) {
            top = T;
            writeTour(out + ".best.txt", tour, to_string(T) + " minutes");
            printf("*** %d (profile %zu was %.0f, %zu boards in %zu groupings, the best worth %.0f with more visits) with %s\n", T, i % rows.size(), row.v, made, byHeights.size(), group.empty() ? 0 : -group[0].first, Families::name(f).c_str());
            fflush(stdout);
          }
        }
        lock_guard<mutex> g(mu);
        better += best > row.v + .5;
        if (best > row.v + 15) printf("  profile %zu: %.0f -> %.0f (%zu boards)\n", i % rows.size(), row.v, best, made), fflush(stdout);
        if (seconds() - said > 60) {
          said = seconds();
          sort(results.begin(), results.end(), [](const auto& x, const auto& y) { return get<0>(x) < get<0>(y); });
          ofstream g(out);
          for (auto& x : results) g << (int)-get<0>(x) << '\t' << Families::name(F.list[get<1>(x)]) << '\t' << nm(F.list[get<1>(x)].last) << '\t' << movesText(get<2>(x)) << '\n';
          if (ifstream(out + ".STOP").good()) next = jobs;
          printf("%.1f min: %zu of %zu, %d better than before, top %.0f\n", (said - t0) / 60, min<size_t>(next, jobs), jobs, better, top);
          fflush(stdout);
        }
      }
    });
  for (auto& x : th) x.join();
  sort(results.begin(), results.end(), [](const auto& x, const auto& y) { return get<0>(x) < get<0>(y); });
  ofstream g(out);
  for (auto& x : results) g << (int)-get<0>(x) << '\t' << Families::name(F.list[get<1>(x)]) << '\t' << nm(F.list[get<1>(x)].last) << '\t' << movesText(get<2>(x)) << '\n';
  printf("done in %.1f min: %d of %zu better than before, top %.0f\n", (seconds() - t0) / 60, better, jobs, top);
}
