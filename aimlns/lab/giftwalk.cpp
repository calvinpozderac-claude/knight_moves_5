// giftwalk: the best walk from boards when visits may be bought (WALK_GIFT=30), for several widths. Build with -DGENERAL.
//   ./build/giftwalk FILE.tsv [lines 20] [widths 100,500,3000]        FILE: value, dance squares, last square, moves up to the board
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const int most = argc > 2 ? atoi(argv[2]) : 20;
  vector<int> widths;
  { stringstream ss(argc > 3 ? argv[3] : "100,500,3000"); for (string x; getline(ss, x, ',');) widths.push_back(stoi(x)); }
  ifstream f(argv[1]);
  auto w = make_unique<AnyWalk>();
  w->net = &wn;
  int n = 0;
  for (string row; getline(f, row) && n < most;) {
    vector<string> c;
    stringstream ss(row);
    for (string x; getline(ss, x, '\t');) c.push_back(x);
    if (c.size() < 4 || c[1].find_first_of(Families::SIGNS) != string::npos) continue;
    const auto m = parseMoves(c[3]);
    State s;
    Board b;
    const int k = F.find(c[1], c[2]);
    // the first point at which all points stand on two levels
    State at = startState(), t;
    bool found = false;
    for (size_t i = 0; i < m.size(); i++) {
      const int size = PC(atLevel(at.z, at.z[at.pos]) & ~(1ULL << (63 - at.pos)));
      if (!step(at, m[i].w / size, m[i].q, t)) break;
      at = t;
      if (i > 40 && readBoard(at, b) && !b.out) { found = true; s = at; if (i + 1 == m.size()) break; break; }
    }
    if (!found && (!replay(m, s) || !readBoard(s, b))) { printf("%s: no board\n", c[0].c_str()); continue; }
    if (k < 0) continue;
    n++;
    printf("%s %s %s board at %d/%d minute %d:", c[0].c_str(), c[1].c_str(), c[2].c_str(), b.up, b.low, b.minute);
    for (int width : widths) {
      const double t0 = seconds();
      const float v = predict(*w, F, s, b, k, width);
      State more = s;
      for (int q = 1; q < 63; q++)
        if (!(F.list[k].squares >> q & 1)) {
          const int x = min(3, visitsLeft(s, q) + (Walk2::gift > 0));
          more.b0 = (more.b0 & ~(1ULL << q)) | (u64)(x & 1) << q, more.b1 = (more.b1 & ~(1ULL << q)) | (u64)(x >> 1) << q;
        }
      vector<Move> moves;
      const int T = playExact(*w, F, more, k, moves);
      printf(" | %d: %.0f, %d bought, %d minutes, %.0f ms", width, v, w->gifts(), T, 1000 * (seconds() - t0));
    }
    printf("\n");
    fflush(stdout);
  }
}
