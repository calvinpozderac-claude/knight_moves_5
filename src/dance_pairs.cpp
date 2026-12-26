// dance_pairs MERGES.txt N [W] [threads]: what two more visits (any two squares, or twice the same) would be worth to the dance after merge N
#include "dance.h"
#include <atomic>
#include <mutex>
#include <thread>
using rule::Mv; using std::string; using std::vector;
int main(int argc, char** argv) {
  init_board(); rule::rinit(); dnc::init(); int N = std::stoi(argv[2]); size_t W = argc > 3 ? std::stoul(argv[3]) : 600; int TH = argc > 4 ? std::stoi(argv[4]) : 4; std::ifstream in(argv[1]); string l; int i = 0; S s; bool ok = false;
  while (getline(in, l)) { if (l.find('(') == string::npos || l[0] == '#') continue; if (i++ == N) { auto X = rule::parse(l); s = start_state(); for (auto& m : X) apply_move(s, m.d, m.q); ok = true; break; } } if (!ok) return 1;
  auto best = [&](const S& q) { std::mt19937_64 rg(5); int b = 0; for (int h : {4}) { auto r = dnc::finish(q, W, h, 2, rg); b = std::max(b, r.T); } return b; };
  int b0 = best(s); auto nm = [](int q) { return string(1, 'a' + q % 8) + char('1' + q / 8); }; vector<int> one(64, 0); struct Q { int a, b, v; }; vector<Q> J; for (int q = 0; q < 63; q++) if (s.vis[q] > 0) { S t = s; t.vis[q]--; one[q] = best(t) - b0; }
  for (int a = 0; a < 63; a++) for (int b = a; b < 63; b++) { S t = s; if (t.vis[a] == 0) continue; t.vis[a]--; if (t.vis[b] == 0) continue; J.push_back({a, b, 0}); }
  std::atomic<int> nx{0}; vector<std::thread> tv; for (int k = 0; k < TH; k++) tv.emplace_back([&] { for (;;) { int j = nx++; if (j >= (int)J.size()) break; S t = s; t.vis[J[j].a]--; t.vis[J[j].b]--; J[j].v = best(t) - b0; } }); for (auto& t : tv) t.join();
  std::sort(J.begin(), J.end(), [](const Q& x, const Q& y) { return x.v > y.v; }); printf("now %d; %zu pairs\n", b0, J.size()); for (int k = 0; k < 40 && k < (int)J.size(); k++) printf("%s+%s %+d (singles %+d %+d)%s", nm(J[k].a).c_str(), nm(J[k].b).c_str(), J[k].v, one[J[k].a], one[J[k].b], k % 4 == 3 ? "\n" : "   ");
  std::sort(J.begin(), J.end(), [&](const Q& x, const Q& y) { return x.v - one[x.a] - one[x.b] > y.v - one[y.a] - one[y.b]; }); printf("most over the sum of singles:\n"); for (int k = 0; k < 24 && k < (int)J.size(); k++) printf("%s+%s %+d (singles %+d %+d)%s", nm(J[k].a).c_str(), nm(J[k].b).c_str(), J[k].v, one[J[k].a], one[J[k].b], k % 4 == 3 ? "\n" : "   "); printf("\n");
}
