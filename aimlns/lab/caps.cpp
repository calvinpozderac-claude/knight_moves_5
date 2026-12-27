// caps: the ceiling (see ideal.cpp) of the best and of the most efficient boards of every dance family.
//   ./build/caps OUT.tsv PER_FAMILY STEPS THREADS LEAST FILES...
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string("data") + WALKNET)) return 1;
  const int per = atoi(argv[2]), steps = atoi(argv[3]), threads = atoi(argv[4]);
  const float least = atof(argv[5]);
  vector<string> files(argv + 6, argv + argc);
  {
    vector<tuple<float, u64, int>> order;
    for (auto& x : Families::dancesOf(files)) if (x.second.second && x.second.first > least + 100) order.push_back({-x.second.first, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    for (int i = 0; i < min<int>(14, order.size()); i++) for (int k = 1; k <= 2; k++) sets.push_back({get<1>(order[i]), get<2>(order[i]), k});
    printf("%d families with breaks\n", F.addBreaks(sets, threads));
    fflush(stdout);
  }
  struct Row { float v; int family; vector<Move> m; State s; float merit, cap = 0; int changed = 0; };
  map<int, vector<Row>> rows;
  set<pair<u64, int>> seen;
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || stof(c[0]) < least) continue;
      const int k = F.find(c[1], c[2]);
      if (k < 0) continue;
      Row r{stof(c[0]), k, parseMoves(c[3]), {}, 0};
      Board b;
      if (!replay(r.m, r.s) || !readBoard(r.s, b) || !seen.insert({hashHeights(r.s.z) ^ r.s.b0 * 0x9E3779B97F4A7C15ULL ^ r.s.b1 * 31, k}).second) continue;
      int used = 0;
      for (u64 t = F.list[k].squares; t; t &= t - 1) used += b.missing[__builtin_ctzll(t)];
      r.merit = r.s.T - 19.5f * ((int)r.m.size() - 47) - 80 * used - 170 * PC(b.out);
      rows[k].push_back(r);
    }
  }
  vector<Row> jobs;
  for (auto& [k, v] : rows) {
    sort(v.begin(), v.end(), [](const Row& x, const Row& y) { return x.v > y.v; });
    for (int i = 0; i < min<int>(per, v.size()); i++) jobs.push_back(v[i]);
    if ((int)v.size() <= per) continue;
    sort(v.begin() + per, v.end(), [](const Row& x, const Row& y) { return x.merit > y.merit; });
    for (int i = per; i < min<int>(2 * per, v.size()); i++) jobs.push_back(v[i]);
  }
  printf("%zu families, %zu boards\n", rows.size(), jobs.size());
  fflush(stdout);
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&, t] {
      auto w = make_unique<AnyWalk>();
      w->net = &wn;
      u64 r = 99 + t * 7919;
      for (int i = 0; i < 5; i++) rng(r);
      for (size_t i; (i = next++) < jobs.size();) {
        Row& j = jobs[i];
        Board b;
        readBoard(j.s, b);
        vector<int> free;
        for (int q = 1; q < 63; q++) if (q != j.s.pos && j.s.z[q] <= b.up) free.push_back(q);
        auto value = [&](u64 ch, int wd) {
          State u = j.s;
          for (u64 m = ch; m; m &= m - 1) { int q = __builtin_ctzll(m); u.z[q] = j.s.z[q] == b.low ? b.up : b.low; }
          Board x;
          return readBoard(u, x) ? predict(*w, F, u, x, j.family, wd) : -1e9f;
        };
        for (int run = 0; run < 3; run++) {
          u64 cur = 0, bestAt = 0;
          float v = value(0, 100), best = v;
          for (int k = 0; k < steps; k++) {
            const float T = 40 * pow(0.05f, k / (float)steps);
            u64 ch = cur;
            for (int m = 1 + rng(r) % 3; m > 0; m--) ch ^= 1ULL << free[rng(r) % free.size()];
            const float y = value(ch, 60);
            if (y >= v || (rng(r) >> 11) * 0x1.0p-53 < exp((y - v) / T)) cur = ch, v = y;
            if (v > best) best = v, bestAt = cur;
          }
          const float y = value(bestAt, 1000);
          if (y > j.cap) j.cap = y, j.changed = PC(bestAt);
        }
      }
    });
  for (auto& x : th) x.join();
  ofstream f(argv[1]);
  map<int, pair<Row*, Row*>> top;  // family: highest ceiling, highest value
  for (auto& j : jobs) {
    f << (int)j.cap << '\t' << (int)j.v << '\t' << j.s.T << '\t' << j.m.size() << '\t' << (int)j.merit << '\t' << Families::name(F.list[j.family]) << '\t' << nm(F.list[j.family].last) << '\t' << movesText(j.m) << '\n';
    auto& t = top[j.family];
    if (!t.first || t.first->cap < j.cap) t.first = &j;
    if (!t.second || t.second->v < j.v) t.second = &j;
  }
  vector<pair<float, int>> o;
  for (auto& [k, t] : top) o.push_back({-t.first->cap, k});
  sort(o.begin(), o.end());
  for (size_t i = 0; i < min<size_t>(45, o.size()); i++) {
    auto& t = top[o[i].second];
    printf("%31s %s  ceiling %.0f (minute %d at jump %zu, now %.0f, %d squares away) | best tour %.0f with ceiling %.0f\n", Families::name(F.list[o[i].second]).c_str(), nm(F.list[o[i].second].last).c_str(), t.first->cap, t.first->s.T, t.first->m.size(), t.first->v, t.first->changed, t.second->v, t.second->cap);
  }
}
