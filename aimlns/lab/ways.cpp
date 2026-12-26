// ways: all routes of climbs with the same waits. Reads lines, cuts them after N moves and writes every variant that leaves other visits.
//   ./build/ways OUT.txt N EXTRA MOST FILES...      EXTRA: moves a stretch between two waits may be longer; MOST: variants per line
#include "../src/groups.h"
struct Node { State s; int par; int8_t n, path[15]; };
int main(int argc, char** argv) {
  initTables();
  const int cut = atoi(argv[2]), extra = atoi(argv[3]);
  const size_t most = atol(argv[4]);
  ofstream out(argv[1]);
  unordered_set<u64> known, written;
  u64 r = 4711;
  size_t lines = 0, total = 0;
  for (int a = 5; a < argc; a++) {
    ifstream f(argv[a]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      auto m = parseMoves(row);
      if ((int)m.size() < cut) continue;
      m.resize(cut);
      struct Sit { int q, D, len; };
      vector<Sit> sits{{0, 0, 0}};
      State s = startState(), o;
      u64 key = 1469598103934665603ULL;
      for (auto& x : m) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = x.w / n;
        if (D) sits.push_back({s.pos, D, 0}), key = (key ^ (u64)(s.pos * 64 + D)) * 1099511628211ULL;
        sits.back().len++;
        step(s, D, x.q, o);
        s = o;
      }
      const int at = s.pos;
      if (!known.insert(key ^ at).second) continue;
      lines++;
      vector<vector<Node>> level(1);
      level[0].push_back({startState(), -1, 0, {}});
      for (size_t k = 0; k < sits.size() && !level.back().empty(); k++) {
        const bool end = k + 1 == sits.size();
        const int goal = end ? at : sits[k + 1].q, longest = min(14, sits[k].len + extra);
        vector<Node> nx;
        unordered_set<u64> met;
        int8_t path[16];
        for (int n = 0; n < (int)level[k].size(); n++) {
          auto go = [&](auto& self, const State& s, int p, int D) -> void {
            for (int q : neighbours[s.pos]) {
              State o;
              if (q == 63 || !step(s, D, q, o)) continue;
              path[p] = q;
              if (q == goal && met.insert(o.b0 * 0x9E3779B97F4A7C15ULL ^ (o.b1 + 77) * 0xC2B2AE3D27D4EB4FULL).second) {
                Node x{o, n, (int8_t)(p + 1), {}};
                memcpy(x.path, path, p + 1);
                nx.push_back(x);
              }
              if (p + 1 < longest) self(self, o, p + 1, 0);
            }
          };
          go(go, level[k][n].s, 0, sits[k].D);
        }
        if (nx.size() > most) {
          for (size_t i = 0; i < most; i++) swap(nx[i], nx[i + rng(r) % (nx.size() - i)]);
          nx.resize(most);
        }
        level.push_back(move(nx));
      }
      for (int e = 0; e < (int)level.back().size(); e++) {
        const State& z = level.back()[e].s;
        if (z.in || !written.insert(hashState(z)).second) continue;
        vector<const Node*> p;
        for (int k = (int)level.size() - 1, n = e; k > 0; k--) p.push_back(&level[k][n]), n = level[k][n].par;
        reverse(p.begin(), p.end());
        vector<Move> w;
        State s = startState(), o;
        for (size_t k = 0; k < p.size(); k++)
          for (int g = 0; g < p[k]->n; g++) step(s, g ? 0 : sits[k].D, p[k]->path[g], o), w.push_back({o.T - s.T, p[k]->path[g]}), s = o;
        out << movesText(w) << "\n";
        total++;
      }
    }
  }
  printf("%zu climbs with different waits, %zu routes\n", lines, total);
}
