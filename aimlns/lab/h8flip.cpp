// h8flip: what known boards would be worth if h8 stood in the other group, with every dance that would then fit. Build with -DGENERAL.
//   ./build/h8flip LINES THREADS FILES..     the best LINES boards of the files (value, family, last square, moves)
// Prints for every board the best dance with 30 and with 31 squares, as it is and with h8 flipped. The dances over 31 squares that end on g8 have one wait more.
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int most = atoi(argv[1]), threads = atoi(argv[2]);
  vector<pair<float, string>> rows;
  set<string> seen;
  for (int i = 3; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() >= 4 && seen.insert(c[3]).second) rows.push_back({-stof(c[0]), c[3]});
    }
  }
  sort(rows.begin(), rows.end());
  if ((int)rows.size() > most) rows.resize(most);
  struct Out { float v[2][2]; int f[2][2], gifts[2][2]; bool ok = false; Board b; };   // [flipped][31 squares]
  vector<Out> out(rows.size());
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&] {
      auto w = make_unique<AnyWalk>();
      w->net = &wn;
      for (size_t i; (i = next++) < rows.size();) {
        State s;
        Board b;
        if (!replay(parseMoves(rows[i].second), s) || !readBoard(s, b)) continue;
        Out& o = out[i];
        o.ok = true, o.b = b;
        static const bool quick = getenv("QUICK") != nullptr;   // only h8 flipped and 31 squares
        for (int flipped = quick; flipped < 2; flipped++) {
          State u = s;
          if (flipped) u.z[63] = s.z[63] == b.low ? b.up : b.low;
          Board x;
          for (int m = 0; m < 2; m++) o.v[flipped][m] = -1e9, o.f[flipped][m] = -1;
          if (quick) o.v[0][0] = o.v[0][1] = -1e9, o.f[0][0] = o.f[0][1] = -1;
          if (!readBoard(u, x)) continue;
          vector<pair<float, int>> c[2];
          for (int k = 0; k < (int)F.list.size(); k++) {
            const auto& f = F.list[k];
            if (!h8Fits(x, f) || roughLoss(x, f) > mostLoss(x) || (quick && f.m < 31)) continue;
            c[f.m == 31].push_back({-predict(*w, F, u, x, k, 25), k});
          }
          for (int m = 0; m < 2; m++) {
            const int widths[] = {200, 1500}, keep[] = {30, 6};
            for (int q = 0; q < 2 && !c[m].empty(); q++) {
              sort(c[m].begin(), c[m].end());
              if ((int)c[m].size() > keep[q]) c[m].resize(keep[q]);
              for (auto& y : c[m]) y.first = min(y.first, -predict(*w, F, u, x, y.second, widths[q]));
            }
            sort(c[m].begin(), c[m].end());
            if (!c[m].empty()) {
              o.v[flipped][m] = -c[m][0].first, o.f[flipped][m] = c[m][0].second;
              predict(*w, F, u, x, c[m][0].second, 1500), o.gifts[flipped][m] = w->gifts();
            }
          }
        }
      }
    });
  for (auto& x : th) x.join();
  float top[2][2] = {{-1e9f, -1e9f}, {-1e9f, -1e9f}};
  for (size_t i = 0; i < rows.size(); i++) {
    if (!out[i].ok) continue;
    const auto& o = out[i];
    printf("%5.0f  %d/%d h8 %s g8 %d left |", -rows[i].first, o.b.up, o.b.low, o.b.h8low ? "low" : "up ", o.b.visits[62]);
    for (int fl = 0; fl < 2; fl++)
      for (int m = 0; m < 2; m++) {
        const int k = o.f[fl][m];
        printf(" %s%d: %6.0f %s %s %d |", fl ? "flipped " : "", 30 + m, o.v[fl][m], k < 0 ? "-" : Families::name(F.list[k]).c_str(), k < 0 ? "-" : nm(F.list[k].last).c_str(), k < 0 ? 0 : o.gifts[fl][m]);
        top[fl][m] = max(top[fl][m], o.v[fl][m]);
      }
    printf("\n");
  }
  if (getenv("OUT")) {   // the lines with h8 flipped and 31 squares, to begin a run of boards with BOARD_FLIPH8=1 --least-squares 31
    ofstream f(getenv("OUT"));
    for (size_t i = 0; i < rows.size(); i++)
      if (out[i].ok && out[i].v[1][1] > 9000) f << (int)out[i].v[1][1] << '\t' << Families::name(F.list[out[i].f[1][1]]) << '\t' << nm(F.list[out[i].f[1][1]].last) << '\t' << rows[i].second << '\n';
  }
  printf("best: 30 squares %.0f, 31 squares %.0f; h8 flipped: 30 squares %.0f, 31 squares %.0f\n", top[0][0], top[0][1], top[1][0], top[1][1]);
}
