// The same waits, other ways between them. The heights of a board depend only on the waits (square and depth). Between two waits the
// knight can often go over other squares, which leaves other visits for the walk, and one visit in the right place can be worth 60 or
// 130 minutes. The beams keep few positions with the same heights, so they miss most of these variants. This takes a line, keeps its
// waits and tries the other ways.
#pragma once
#include "boardvalue.h"
#include "valuenet.h"

struct Reroute {
  int extra = 1;     // a way may have so many jumps more than before
  int keep = 3000;   // variants kept from one wait to the next
  int walks = 300;   // boards with a walk search
  int ways = 0;      // boards found by the last call
  float value = 0;   // length of the best tour played, 0: none
  vector<Move> moves, tour;  // up to the board; the whole tour

  // lines with the same waits have the same key
  static u64 keyOf(const vector<Move>& m, int family) {
    State s = startState(), t;
    u64 h = 1469598103934665603ULL ^ (u64)(family + 1) * 0x9E3779B97F4A7C15ULL;
    for (auto& x : m) {
      const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
      if (x.w) h = (h ^ (u64)(s.pos * 64 + x.w / n)) * 1099511628211ULL;
      if (!step(s, x.w / n, x.q, t)) return 0;
      s = t;
    }
    return h ^ m.size();
  }
  // w must have its network; minutes below `least` are not of interest
  void run(const Families& F, AnyWalk& w, const ValueNet& vn, const vector<Move>& line, int family, float least, u64& r) {
    value = 0, ways = 0;
    struct Sit { int q, D, len; };
    vector<Sit> sits{{0, 0, 0}};
    {
      State s = startState(), o;
      for (auto& x : line) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = x.w / n;
        if (D) sits.push_back({s.pos, D, 0});
        sits.back().len++;
        if (!step(s, D, x.q, o)) return;
        s = o;
      }
    }
    level.assign(1, {{startState(), -1, 0, {}}});
    for (size_t k = 0; k < sits.size(); k++) {
      const bool end = k + 1 == sits.size();
      const int goal = end ? -1 : sits[k + 1].q, longest = sits[k].len + (end ? 0 : extra);
      vector<Node> nx;
      met.clear();
      int8_t path[24];
      for (int n = 0; n < (int)level[k].size(); n++) {
        auto go = [&](auto& self, const State& s, int at, int D) -> void {
          for (int q : neighbours[s.pos]) {
            State o;
            if (q == 63 || !step(s, D, q, o)) continue;
            path[at] = q;
            if (end ? at + 1 == sits[k].len : q == goal)
              if (met.insert(mixKey(o.b0, o.b1, ZP[o.pos] ^ (o.in ? 5 : 0))).second) {
                Node x{o, n, (int8_t)(at + 1), {}};
                memcpy(x.path, path, at + 1);
                nx.push_back(x);
              }
            if (at + 1 < longest && at < 14) self(self, o, at + 1, 0);
          }
        };
        go(go, level[k][n].s, 0, sits[k].D);
      }
      if (nx.empty()) return;
      if ((int)nx.size() > keep) {  // a random part, the short ones first
        vector<pair<u64, int>> o(nx.size());
        for (size_t q = 0; q < nx.size(); q++) o[q] = {(u64)(nx[q].s.jj / 2) << 56 | rng(r) >> 8, (int)q};
        nth_element(o.begin(), o.begin() + keep, o.end());
        vector<Node> a;
        a.reserve(keep);
        for (int q = 0; q < keep; q++) a.push_back(nx[o[q].second]);
        nx.swap(a);
      }
      level.push_back(move(nx));
    }
    const auto& ends = level.back();
    const auto& f = F.list[family];
    vector<pair<float, int>> c;
    Board b;
    for (int n = 0; n < (int)ends.size(); n++) {
      if (ends[n].s.in || !readBoard(ends[n].s, b) || !h8Fits(b, f) || roughLoss(b, f) > mostLoss(b)) continue;
      float sum[ValueNet::D1];
      vn.firstLayer(b.code, f.squares, f.flip, f.last, b.pos, b.up - b.low, sum);
      c.push_back({-(DANCE + b.minute + vn.rest(sum)), n});
    }
    ways = c.size();
    const int widths[4] = {25, 100, 600, 3000}, limits[4] = {walks, max(12, walks / 8), max(5, walks / 60), 2};
    for (int q = 0; q < 4 && !c.empty(); q++) {
      sort(c.begin(), c.end());
      if ((int)c.size() > limits[q]) c.resize(limits[q]);
      for (auto& x : c) {
        readBoard(ends[x.second].s, b);
        const float v = -predict(w, F, ends[x.second].s, b, family, widths[q]);
        x.first = q ? min(x.first, v) : v;
      }
      sort(c.begin(), c.end());
      if (q == 1 && -c[0].first < least - 25) return;
    }
    for (auto& x : c) {
      readBoard(ends[x.second].s, b);
      predict(w, F, ends[x.second].s, b, family, 3000);
      vector<const Node*> pieces;
      for (int k = (int)level.size() - 1, n = x.second; k > 0; k--) pieces.push_back(&level[k][n]), n = level[k][n].par;
      vector<Move> m;
      State s = startState(), o;
      bool ok = true;
      for (size_t k = 0; k < pieces.size() && ok; k++) {
        const Node& p = *pieces[pieces.size() - 1 - k];
        for (int g = 0; g < p.n && ok; g++) {
          ok = step(s, g ? 0 : sits[k].D, p.path[g], o);
          m.push_back({o.T - s.T, p.path[g]});
          s = o;
        }
      }
      if (!ok) continue;
      vector<Move> all = m;
#ifdef GENERAL
      int bought;
      const float T = playBought(w, F, ends[x.second].s, family, all, 32, bought);
#else
      const int T = playExact(w, F, ends[x.second].s, family, all, 32);
#endif
      if (T > value) value = T, moves = m, tour = all;
    }
  }

 private:
  struct Node {
    State s;
    int par;
    int8_t n, path[15];  // squares since the wait before
  };
  vector<vector<Node>> level;
  unordered_set<u64> met;
};
