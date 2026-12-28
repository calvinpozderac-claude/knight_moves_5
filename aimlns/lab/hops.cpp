// hops: what a tour's own board is worth for dances with breaks (hops over squares that the dance leaves out). Build with -DGENERAL.
//   ./build/hops TOURS.txt SQUARES:LAST[,SQUARES:LAST..] [most breaks 2] [width 300] [threads 4] [first jump 40] [last jump 70]
// For every tour: the two-level boards on its way, and for each the best families (breaks, flipped squares), predicted and played.
#include "../src/boardvalue.h"
int main(int argc, char** argv) {
  initTables(), initDance(); Families F; F.build();
  const int most = argc > 3 ? atoi(argv[3]) : 2, width = argc > 4 ? atoi(argv[4]) : 300, threads = argc > 5 ? atoi(argv[5]) : 4, from = argc > 6 ? atoi(argv[6]) : 40, to = argc > 7 ? atoi(argv[7]) : 70;
  AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return printf("no network\n"), 1;
  vector<tuple<u64, int, int>> sets; vector<pair<u64, int>> keys; stringstream names(argv[2]);
  for (string x; getline(names, x, ',');) { const u64 sq = strtoull(x.c_str(), nullptr, 16); const int last = (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a'; keys.push_back({sq, last}); for (int k = 1; k <= most; k++) sets.push_back({sq, last, k}); }
  printf("%d families with breaks\n", F.addBreaks(sets, threads));
  vector<int> fams; for (int k = 0; k < (int)F.list.size(); k++) for (auto& [sq, last] : keys) if (F.list[k].squares == sq && F.list[k].last == last) fams.push_back(k);
  printf("%zu families to try\n", fams.size());
  ifstream f(argv[1]); int number = 0;
  for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; number++; auto all = parseMoves(row); State s = startState(), t; vector<Move> m;
    for (auto& x : all) { const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); if (x.w % n || !step(s, x.w / n, x.q, t)) { printf("illegal at %zu\n", m.size()); break; } s = t; m.push_back(x); if ((int)m.size() < from) continue; if ((int)m.size() > to) break;
      Board b; if (!readBoard(s, b)) { printf("tour %d jump %zu: no board\n", number, m.size()); continue; }
      vector<tuple<float, int, int>> r(fams.size()); atomic<size_t> next{0}; vector<thread> th;
      for (int i = 0; i < threads; i++) th.emplace_back([&] { auto w = make_unique<AnyWalk>(); w->net = &wn; for (size_t k; (k = next++) < fams.size();) { const float v = roughLoss(b, F.list[fams[k]]) > mostLoss(b) + 300 ? -1e9f : predict(*w, F, s, b, fams[k], width); int T = -1; if (v > 9500) { vector<Move> y = m; T = playExact(*w, F, s, fams[k], y, 128); } r[k] = {-v, fams[k], T}; } });
      for (auto& x : th) x.join(); sort(r.begin(), r.end()); int bestT = 0; for (auto& [v, k, T] : r) bestT = max(bestT, T);
      printf("tour %d jump %zu, minute %d, %s: best played %d |", number, m.size(), s.T, b.h8low ? "h8 low" : "h8 up", bestT); for (int k = 0; k < min<int>(5, r.size()); k++) printf(" %.0f/%d %s", -get<0>(r[k]), get<2>(r[k]), Families::name(F.list[get<1>(r[k])]).c_str()); printf("\n"); fflush(stdout); } }
}
