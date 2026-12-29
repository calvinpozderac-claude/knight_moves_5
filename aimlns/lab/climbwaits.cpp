// climbwaits: all waits on the way of known climbs. A climb passes 22 squares before f8; on each of them it could wait as long as all later jumps stay possible (or become possible: a
// jump to another level needs an exact difference). For every sequence of squares of the given climbs this tries all lengths.
//   ./build/climbwaits OUT CLIMBS,CLIMBS.. THREADS [longest wait before a jump inside the group, levels, 12] [most minutes 260] [least minutes 0] [dance squares, hex]
// OUT: rows of moves, one for every different position (heights and visits) after the climb.
#include "../src/board.h"
int main(int argc, char** argv) {
  initTables();
  const int threads = atoi(argv[3]), longest = argc > 4 ? atoi(argv[4]) : 12, most = argc > 5 ? atoi(argv[5]) : 260, least = argc > 6 ? atoi(argv[6]) : 0;
  const u64 dance = argc > 7 ? strtoull(argv[7], nullptr, 16) : 0x3f3f3f0f0f030300ULL, closed = dance & ~(1ULL << 61);
  set<vector<int8_t>> paths;
  stringstream ss(argv[2]);
  unordered_set<u64> given;
  long rows = 0;
  for (string fn; getline(ss, fn, ',');) {
    ifstream f(fn);
    for (string l; getline(f, l);) {
      if (l[0] != '(') continue;
      const auto m = parseMoves(l);
      State s;
      if (m.empty() || !replay(m, s)) continue;
      vector<int8_t> p;
      bool ok = true;
      for (auto& x : m) p.push_back(x.q), ok = ok && !(closed >> x.q & 1);
      if (!ok || m.back().q != 61) continue;
      paths.insert(p), given.insert(hashState(s)), rows++;
    }
  }
  vector<vector<int8_t>> list(paths.begin(), paths.end());
  sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
  printf("%ld climbs with %zu sequences of squares, %zu positions\n", rows, list.size(), given.size());
  mutex mu;
  unordered_map<u64, pair<int, string>> found;
  atomic<int> next{0};
  atomic<long> nodes{0};
  auto work = [&](int) {
    for (int n; (n = next++) < (int)list.size();) {
      const auto& p = list[n];
      const int N = p.size();
      unordered_map<u64, pair<int, string>> mine;
      vector<Move> m;
      long mineNodes = 0;
      auto go = [&](auto& self, const State& s, int i) -> void {
        mineNodes++;
        if (i == N) {
          if (s.z[61] != s.z[63] || s.T < least) return;
          State e = s;
          e.in = 0, e.ex = e.pd = 0;
          mine.emplace(hashState(e), make_pair(s.T, movesText(m)));
          return;
        }
        const int q = p[i], at = s.pos, A = s.z[at];
        const u64 g = atLevel(s.z, A) & ~(1ULL << (63 - at));
        const int size = PC(g), k = jumpType[at][q] == 1 ? 2 : jumpType[at][q] == 2 ? 1 : 0;
        auto put = [&](int D) {
          if (D < 0 || s.T + D * size > most) return;
          if (D && at == 0 && i == 0) return;   // the first square is left at once
          State o;
          if (!step(s, D, q, o)) return;
          if (o.z[63] < o.z[61] - 40) return;
          m.push_back({D * size, q});
          self(self, o, i + 1);
          m.pop_back();
        };
        if (g >> q & 1) { if (k == 0) for (int D = 0; D <= longest; D++) put(D); }
        else {
          // q does not sink, but it may be the opposite of the knight, which rises: then the difference grows twice as fast
          const int rise = q == 63 - at ? 2 : 1;
          for (int sign : {1, -1}) { const int d = A + sign * k - s.z[q]; if (d % rise == 0) put(d / rise); if (!k) break; }
        }
      };
      go(go, startState(), 0);
      nodes += mineNodes;
      lock_guard<mutex> g(mu);
      for (auto& x : mine) found.insert(x);
      if (n % 100 == 0) printf("%d sequences, %zu positions, %ld nodes\n", n, found.size(), (long)nodes), fflush(stdout);
    }
  };
  vector<thread> th;
  for (int i = 0; i < threads; i++) th.emplace_back(work, i);
  for (auto& t : th) t.join();
  map<int, int> hist;
  int known = 0;
  ofstream f(argv[1]);
  for (auto& x : found) f << x.second.second << "\n", hist[x.second.first / 20 * 20]++, known += given.count(x.first);
  printf("%zu positions (%d of them known), by minutes:", found.size(), known);
  for (auto& x : hist) printf(" %d: %d", x.first, x.second);
  printf("\n");
}
