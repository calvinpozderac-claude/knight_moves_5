// hopwhy: one family with breaks on the boards of one tour: which ways to pass it has, and what the walk search says. Build with -DGENERAL.
//   ./build/hopwhy TOUR.txt SQUARES:LAST FLIP(hex) BREAKS JUMP [width]
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance(); Families F; F.build(); AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  const string x = argv[2]; const u64 sq = strtoull(x.c_str(), nullptr, 16), flip = strtoull(argv[3], nullptr, 16); const int last = (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a', breaks = atoi(argv[4]), at = atoi(argv[5]), width = argc > 6 ? atoi(argv[6]) : 1000;
  F.addBreaks({{sq, last, breaks}}, 2); int n = 0; for (auto& f : F.list) if (f.breaks == breaks) n++; const int k = F.find(sq, last, flip, breaks); printf("%d families with %d breaks; this one is number %d\n", n, breaks, k); if (k < 0) return 0;
  const auto& f = F.list[k]; printf("%d paths, %zu ways to pass\n", f.n, f.passes.size()); for (int i = 0; i < min(12, f.n); i++) { const auto& p = F.paths[f.from + i]; for (int j = 0; j < p.m; j++) printf("%s%s", nm(p.p[j]).c_str(), p.isCut(j) ? " | " : " "); printf("\n"); }
  for (auto& p : f.passes) { for (int j = 0; j < breaks; j++) printf(" %s%s", nm(p.q[j]).c_str(), p.up[j] ? "+" : "-"); { int c = 0; for (u64 w : p.paths) c += PC(w); printf(" (%d paths)", c); } } printf("\n");
  ifstream file(argv[1]); string row; while (getline(file, row)) if (!row.empty() && row[0] != '#') break;
  auto all = parseMoves(row); State s = startState(), t; vector<Move> m; for (auto& y : all) { const int g = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); if (!step(s, y.w / g, y.q, t)) return printf("illegal\n"), 1; s = t; m.push_back(y); if ((int)m.size() == at) break; }
  Board b; if (!readBoard(s, b)) return printf("no board\n"), 1; const Families::Family::Pass* way[4]; const int w = waysToPass(F, s.z, b.visits, b.up, b.low, b.out, f, way, 4); printf("board: minute %d, %s, %d ways fit, rough loss %.0f\n", s.T, b.h8low ? "h8 low" : "h8 up", w, roughLoss(b, f));
  for (int i = 0; i < 64; i++) printf("%s%d%c%s", nm(i).c_str(), b.visits[i], b.code[i] / 4 == 0 ? 'U' : b.code[i] / 4 == 1 ? 'L' : b.code[i] / 4 == 2 ? 'm' : 'x', i % 8 == 7 ? "\n" : " ");
  auto z = make_unique<AnyWalk>(); z->net = &wn; const float v = predict(*z, F, s, b, k, width); vector<Move> y = m; const int T = v > 0 ? playExact(*z, F, s, k, y, 128) : -1; printf("predicted %.0f, played %d; exchanges %d, walk %.0f, loss %.0f, playable %d, starts on %s\n", v, T, z->exchanges, z->part[z->at].best, z->part[z->at].loss, (int)z->part[z->at].playable, nm(z->part[z->at].first).c_str()); if (T > 0) { for (auto& q : y) printf("(%d, %s), ", q.w, nm(q.q).c_str()); printf("\n"); }
}
