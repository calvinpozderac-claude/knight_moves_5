// climbways: all ways to play the plans of known climbs. A plan is the squares and lengths of the waits; the jumps between two waits do not change the board, so every path between them
// that uses no visit too often is possible. The programs knew only the paths that a beam happened to keep (99 for the plan of most tours that lack a single visit).
//   ./build/climbways OUT EXTRA MOST CLIMBS,CLIMBS.. [dance squares, hex: not to be used, but for f8] [threads] [only plans of at least so many climbs]
// EXTRA: so many jumps more than the shortest climb of the plan (0, 2, 4). MOST: climbs per plan at most (random ones if there are more).
// OUT: rows of moves. A climb is left out if another one with the same plan uses no square more often.
#include "../src/board.h"
struct Used { u64 a = 0, b = 0, c = 0; bool operator==(const Used& o) const { return a == o.a && b == o.b && c == o.c; } };   // squares with at least 1, 2, 3 visits
struct Hash { size_t operator()(const Used& u) const { return mixKey(u.a, u.b, u.c * 0x9E3779B97F4A7C15ULL); } };
static bool visit(Used& u, int q) { const u64 m = 1ULL << q; if (u.c & m) return false; u.c |= u.b & m, u.b |= u.a & m, u.a |= m; return true; }
static bool merge(Used& u, const Used& v) {   // adds the visits of a path (each square at most once)
  if (u.c & v.a) return false;
  u.c |= u.b & v.a, u.b |= u.a & v.a, u.a |= v.a;
  return true;
}
static void unvisit(Used& u, int q) { const u64 m = 1ULL << q; if (u.c & m) u.c &= ~m; else if (u.b & m) u.b &= ~m; else u.a &= ~m; }
static int total(const Used& u) { return PC(u.a) + PC(u.b) + PC(u.c); }
int main(int argc, char** argv) {
  initTables();
  const string out = argv[1];
  const int extra = atoi(argv[2]);
  const size_t most = atol(argv[3]);
  const u64 dance = argc > 5 ? strtoull(argv[5], nullptr, 16) : 0x3f3f3f0f0f030300ULL;
  const int threads = argc > 6 ? atoi(argv[6]) : 8, least = argc > 7 ? atoi(argv[7]) : 1;
  const u64 closed = (dance & ~(1ULL << 61)) | 1ULL << 63;
  struct Plan { vector<pair<int, int>> waits; int known = 0, jumps = 99; vector<Used> have; };   // (square, minutes), the last one is where the climb ends
  map<vector<pair<int, int>>, Plan> plans;
  stringstream ss(argv[4]);
  for (string fn; getline(ss, fn, ',');) {
    ifstream f(fn);
    for (string l; getline(f, l);) {
      if (l[0] != '(') continue;
      const auto m = parseMoves(l);
      State s;
      if (m.empty() || !replay(m, s)) continue;
      vector<pair<int, int>> k;
      Used u;
      visit(u, 0);
      int p = 0;
      bool ok = true;
      for (auto& x : m) { if (x.w) k.push_back({p, x.w}); p = x.q, ok = ok && !(closed >> p & 1) && visit(u, p); }
      if (!ok) continue;
      k.push_back({p, 0});
      Plan& y = plans[k];
      y.waits = k, y.known++, y.jumps = min(y.jumps, (int)m.size()), y.have.push_back(u);
    }
  }
  vector<Plan*> list;
  for (auto& x : plans) if (x.second.known >= least) list.push_back(&x.second);
  sort(list.begin(), list.end(), [](Plan* a, Plan* b) { return a->known > b->known; });
  printf("%zu plans\n", list.size());
  mutex mu;
  ofstream f(out);
  atomic<int> next{0};
  long all = 0;
  auto work = [&](int id) {
    u64 r = 77 + id * 1001;
    for (int i = 0; i < 9; i++) rng(r);
    for (int n; (n = next++) < (int)list.size();) {
      const Plan& x = *list[n];
      // the surface of every leg, and all its simple paths
      struct Way { Used v; vector<int8_t> q; };
      vector<vector<Way>> legs;
      State s = startState();
      int p = 0, shortest = 0;
      bool fine = true;
      vector<int> least2;
      for (size_t i = 0; i < x.waits.size() && fine; i++) {
        const int to = x.waits[i].first;
        if (!(i == 0 && to == 0)) {
          // distances to `to` on this surface
          int dist[64];
          fill(dist, dist + 64, 99), dist[to] = 0;
          auto can = [&](int a, int b) { return jumpType[a][b] && abs(s.z[a] - s.z[b]) == (jumpType[a][b] == 1 ? 2 : jumpType[a][b] == 2 ? 1 : 0); };
          vector<int> q{to};
          for (size_t h = 0; h < q.size(); h++) for (int b : neighbours[q[h]]) if (dist[b] > 90 && can(q[h], b) && (b == p || !(closed >> b & 1))) dist[b] = dist[q[h]] + 1, q.push_back(b);
          if (dist[p] > 40) { fine = false; break; }
          const int longest = dist[p] + extra;
          vector<Way> ways;
          vector<int8_t> at;
          u64 on = 1ULL << p;
          auto go = [&](auto& self, int a, int left) -> void {
            for (int b : neighbours[a]) {
              if (!can(a, b) || closed >> b & 1 || on >> b & 1 || dist[b] > left - 1) continue;
              at.push_back(b), on |= 1ULL << b;
              if (b == to) { Way w; w.q = at; for (int8_t c : at) w.v.a |= 1ULL << c; ways.push_back(w); }
              else self(self, b, left - 1);
              at.pop_back(), on &= ~(1ULL << b);
            }
          };
          if (p == to) { fine = false; break; }
          go(go, p, longest);
          shortest += dist[p], least2.push_back(dist[p]);
          legs.push_back(ways);
        }
        p = to;
        // the wait
        if (x.waits[i].second) {
          const int A = s.z[p];
          const u64 m = atLevel(s.z, A), g = m & ~(1ULL << (63 - p));
          const int D = x.waits[i].second / PC(g);
          if (x.waits[i].second % PC(g)) { fine = false; break; }
          for (u64 t = g; t; t &= t - 1) s.z[__builtin_ctzll(t)] -= D;
          if (!(m >> (63 - p) & 1)) s.z[63 - p] += D;
        }
      }
      if (!fine) continue;
      // all combinations, by the number of jumps; per combination one way is enough
      struct Node { Used u; int parent; int way; };
      vector<vector<Node>> layer(1);
      { Node a; visit(a.u, 0), a.parent = a.way = -1; layer[0].push_back(a); }
      vector<int> ahead(legs.size() + 1, 0);
      for (int i = legs.size() - 1; i >= 0; i--) ahead[i] = ahead[i + 1] + least2[i];
      bool cut = false;
      for (size_t i = 0; i < legs.size(); i++) {
        unordered_map<Used, int, Hash> seen;
        vector<Node> to;
        for (int k = 0; k < (int)layer[i].size(); k++)
          for (int w = 0; w < (int)legs[i].size(); w++) {
            Node a;
            a.u = layer[i][k].u;
            if (!merge(a.u, legs[i][w].v)) continue;
            if (total(a.u) - 1 + ahead[i + 1] > shortest + extra) continue;
            if (!seen.emplace(a.u, (int)to.size()).second) continue;
            a.parent = k, a.way = w;
            to.push_back(a);
          }
        const size_t room = max<size_t>(most * 4, 400000);
        if (to.size() > room) { cut = true; for (size_t k = 0; k < room; k++) swap(to[k], to[k + rng(r) % (to.size() - k)]); to.resize(room); }
        layer.push_back(to);
      }
      auto& last = layer.back();
      unordered_set<Used, Hash> there;
      for (auto& a : last) there.insert(a.u);
      vector<int> good;
      for (int k = 0; k < (int)last.size(); k++) {
        // is there one with two visits less?
        bool worse = false;
        if (total(last[k].u) - 1 > shortest)
          for (u64 t = last[k].u.a; t && !worse; t &= t - 1) {
            Used v = last[k].u;
            unvisit(v, __builtin_ctzll(t));
            for (u64 t2 = v.a & ~((t & -t) - 1); t2 && !worse; t2 &= t2 - 1) { Used y = v; unvisit(y, __builtin_ctzll(t2)); worse = there.count(y); }
          }
        if (!worse) good.push_back(k);
      }
      const size_t found = good.size();
      if (good.size() > most) { for (size_t k = 0; k < most; k++) swap(good[k], good[k + rng(r) % (good.size() - k)]); good.resize(most); }
      int had = 0;
      for (auto& u : x.have) had += there.count(u);
      lock_guard<mutex> g(mu);
      for (int k : good) {
        vector<vector<int8_t>> parts;
        for (int i = legs.size(), at = k; i > 0; i--) parts.push_back(legs[i - 1][layer[i][at].way].q), at = layer[i][at].parent;
        reverse(parts.begin(), parts.end());
        string t;
        size_t w = 0;
        int minutes = 0, at = 0;
        if (x.waits[0].first == 0 && x.waits.size() > 1) minutes = x.waits[0].second, w = 1;
        for (auto& part : parts) {
          for (int8_t q : part) t += (t.empty() ? "(" : ", (") + to_string(minutes) + ", " + nm(q) + ")", minutes = 0, at = q;
          minutes = x.waits[w++].second;
        }
        (void)at;
        f << t << "\n";
      }
      all += good.size();
      string t;
      for (auto& y : x.waits) t += " " + nm(y.first) + "+" + to_string(y.second);
      if (n < 60 || found > 2000) printf("%6zu climbs of %d-%d jumps (known: %d, of them %d found)%s:%s\n", found, shortest, shortest + extra, x.known, had, cut ? " (more, cut)" : "", t.c_str()), fflush(stdout);
    }
  };
  vector<thread> th;
  for (int i = 0; i < threads; i++) th.emplace_back(work, i);
  for (auto& t : th) t.join();
  printf("%ld climbs\n", all);
}
