// dance_prices MERGES.txt N [W]: what one more (or one fewer) visit on each square would be worth to the dance after merge N
#include "dance.h"
using rule::Mv; using std::string; using std::vector;
int main(int argc, char** argv) {
  init_board(); rule::rinit(); dnc::init(); int N = std::stoi(argv[2]); size_t W = argc > 3 ? std::stoul(argv[3]) : 1500; std::ifstream in(argv[1]); string l; int i = 0; S s; bool ok = false;
  while (getline(in, l)) { if (l.find('(') == string::npos || l[0] == '#') continue; if (i++ == N) { auto X = rule::parse(l); s = start_state(); for (auto& m : X) apply_move(s, m.d, m.q); ok = true; break; } } if (!ok) return 1;
  auto best = [&](const S& q) { std::mt19937_64 rg(5); int b = 0; for (int h : {4, 6}) { auto r = dnc::finish(q, W, h, 3, rg); b = std::max(b, r.T); } return b; };
  int b0 = best(s); printf("now %d\n", b0); auto nm = [](int q) { return string(1, 'a' + q % 8) + char('1' + q / 8); };
  printf("one more: "); for (int q = 0; q < 63; q++) if (s.vis[q] > 0) { S t = s; t.vis[q]--; int b = best(t); if (b != b0) printf("%s(%d used) %+d  ", nm(q).c_str(), s.vis[q], b - b0); }
  printf("\none fewer: "); for (int q = 0; q < 63; q++) if (s.vis[q] < 3) { S t = s; t.vis[q]++; int b = best(t); if (b != b0) printf("%s(%d used) %+d  ", nm(q).c_str(), s.vis[q], b - b0); } printf("\n");
}
