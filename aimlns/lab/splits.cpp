// splits: every way to send whole starting heights to one of the two groups, with every dance family. Minutes, visits and the knight's
// square come from given boards (templates).
//   ./build/splits FILE.tsv TEMPLATE(1..) NET.bin [threads 16] [walks 300000] [out.tsv]
#include "../src/boardvalue.h"
#include "../src/valuenet.h"
template <class F> static void par(int threads, size_t n, size_t grain, F&& f) {
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&, t] { for (size_t a; (a = next.fetch_add(grain)) < n;) f(t, a, min(n, a + grain)); });
  for (auto& x : th) x.join();
}
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  WalkNet wn;
  ValueNet vn;
  if (!wn.load("data/walknet.bin") || !vn.load(argv[3])) return 1;
  const int want = atoi(argv[2]), threads = argc > 4 ? atoi(argv[4]) : 16;
  const size_t walks = argc > 5 ? atol(argv[5]) : 300000;
  ifstream f(argv[1]);
  int n = 0;
  State s;
  Board b;
  string row, text;
  while (getline(f, row)) {
    if (row.empty() || row[0] == '#') continue;
    if (!replay(parseMoves(row), s)) continue;
    if (!readBoard(s, b)) {  // a whole tour: take its first board
      State u = startState(), o;
      for (auto& m : parseMoves(row)) {
        const int k = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
        if (!step(u, m.w / k, m.q, o)) break;
        u = o;
        if (u.jj > 35 && readBoard(u, b)) break;
      }
      s = u;
    }
    if (readBoard(s, b) && ++n >= want) break;
  }
  const State z0 = startState();
  int nu = 0;
  for (int q = 0; q < 64; q++) nu += s.z[q] != b.low;
  printf("template %d: minute %d after %d jumps, knight on %s, %d points in the upper group\n", want, s.T, s.jj, nm(s.pos).c_str(), nu);
  auto build = [&](int split, State& u, Board& x) {  // bit h: height h goes to the upper group; bit 15: h8
    u = s;
    int up = 0;
    for (int q = 0; q < 64; q++) {
      if (q == s.pos || s.z[q] > b.up) continue;  // the knight's square and points out of play stay
      const bool upper = split >> min<int>(15, z0.z[q]) & 1;
      u.z[q] = upper ? b.low + 2 : b.low;
      up += upper;
    }
    if (b.up - b.low == 1 && u.z[s.pos] != b.low) u.z[s.pos] = b.low + 2;
    u.T = s.T - 2 * (up - nu);
    return readBoard(u, x);
  };
  struct Item { float v; int split, family; };
  vector<vector<Item>> part(threads);
  par(threads, 65536, 16, [&](int t, size_t a, size_t e) {
    ValueNet::Table tables[2];
    for (size_t k = a; k < e; k++) {
      State u;
      Board x;
      if (!build(k, u, x)) continue;
      for (int side = 0; side < 2; side++) vn.prepare(x.code, side, x.pos, x.up - x.low, tables[side]);
      Item best[6];
      for (auto& y : best) y = {-1e9f, 0, 0};
      for (int i = 0; i < (int)F.list.size(); i++) {
        const auto& g = F.list[i];
        if (!h8Fits(x, g) || roughLoss(x, g) > mostLoss(x)) continue;
        const float v = DANCE + x.minute + vn.eval(tables[ValueNet::sideOf(g.last)], g.choice, g.last);
        if (v <= best[5].v) continue;
        int j = 5;
        for (; j > 0 && best[j - 1].v < v; j--) best[j] = best[j - 1];
        best[j] = {v, (int)k, i};
      }
      for (auto& y : best) if (y.v > 0) part[t].push_back(y);
    }
  });
  vector<Item> all;
  for (auto& x : part) all.insert(all.end(), x.begin(), x.end());
  auto better = [](const Item& x, const Item& y) { return x.v > y.v; };
  vector<unique_ptr<Walk>> w(threads);
  for (auto& x : w) x = make_unique<Walk>(), x->net = &wn;
  const int widths[3] = {50, 300, 1500};
  const size_t limits[3] = {walks, walks / 12, walks / 100};
  for (int r = 0; r < 3; r++) {
    sort(all.begin(), all.end(), better);
    if (all.size() > limits[r]) all.resize(limits[r]);
    par(threads, all.size(), 8, [&](int t, size_t a, size_t e) {
      for (size_t i = a; i < e; i++) {
        State u;
        Board x;
        build(all[i].split, u, x);
        const float v = predict(*w[t], F, u, x, all[i].family, widths[r]);
        all[i].v = r ? max(all[i].v, v) : v;
      }
    });
  }
  sort(all.begin(), all.end(), better);
  ofstream out(argc > 6 ? argv[6] : "/dev/null");
  set<int> shown;
  int lines = 0;
  for (auto& x : all) {
    out << (int)x.v << '\t' << x.split << '\t' << Families::name(F.list[x.family]) << '\t' << nm(F.list[x.family].last) << '\n';
    if (lines >= 25 || !shown.insert(x.split).second) continue;
    lines++;
    printf("  %.0f  upper heights:", x.v);
    for (int h = 0; h < 16; h++) if (x.split >> h & 1) printf(" %s", h == 15 ? "h8" : to_string(h).c_str());
    printf("   dance %s %s\n", Families::name(F.list[x.family]).c_str(), nm(F.list[x.family].last).c_str());
  }
}
