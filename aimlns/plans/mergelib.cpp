// The cheapest ways to a given board over all plans, for given prices of visits and of the groups of the dance squares: a
// beam search over the merge, from the end of the climb on. A library for Python (lib.beam), used by merges.py.
//
// A board says on which level every point outside the dance ends. So a position is dead as soon as two groups with
// different ends meet, or if a group sinks below its end. Positions with equally many groups left compete with each other.
#include "../src/board.h"

#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>

struct Goal {
  u64 dance, rest, spares;  // dance squares; all other points; those whose opposite is outside the dance too
  int end[64];              // final level of every point outside the dance
  int low, up;
  float price[64], label[64][2], entry[64];
  float step[64][4];        // price of arriving on a square that has so many visits left; without `stepped` it is `price` for all of them
  float view[64][4];        // what the network is told instead, if it should see other prices (`stepped` only)
  bool stepped = false;
  float perWait, alone;     // guesses: cost of a group that still has to sink, and of a dance square that stands alone
  float mend = 1e9f;        // and of a dance square that is on its way to the wrong group, while its opposite still has to sink: a wait there can lift it
};
static float mendCost = 1e9f;     // set by merge_options
static int takenVisits[64], sameShape = 4;
static int openWaits = 0;         // so many levels may be waited before a jump inside the group even if no group stands there: a later jump needs this length
struct Judged {
  bool ok, done;
  int groups;  // that still have to sink
  float h;     // what is still to come, at least roughly
};

// z: levels after a wait. can: squares with visits left (or 0: not known), to see earlier that a dance square can no longer get into the group that `label` demands
static Judged judge(const Goal& G, const int16_t* z, u64 can = 0) {
  const Judged dead{false, false, 0, 0};
  int8_t at[96];  // where the points on a level end, 127: none there
  memset(at, 127, sizeof at);
  int highest = -100, groups = 0;
  for (u64 t = G.rest & ~G.spares; t; t &= t - 1) {
    const int q = __builtin_ctzll(t), x = z[q] + 24, e = G.end[q];
    if (x < 0 || x >= 96 || z[q] < e) return dead;
    if (at[x] == 127) {
      at[x] = e;
      if (z[q] != e) groups++, highest = max<int>(highest, z[q]);
    } else if (at[x] != e) return dead;  // two groups that would have to part again
  }
  if (can) {
    int top[2] = {-100, -100};   // highest level of the points that still have to sink to the lower / the upper group
    for (u64 t = G.rest; t; t &= t - 1) { const int q = __builtin_ctzll(t); if (z[q] != G.end[q]) { int& m = top[G.end[q] != G.low]; m = max<int>(m, z[q]); } }
    for (u64 t = G.dance; t; t &= t - 1) {
      const int s = __builtin_ctzll(t), y = z[s], o = 63 - s;
      const bool mustLow = G.label[s][0] >= 1000, mustUp = G.label[s][1] >= 1000;
      if (!mustLow && !mustUp) continue;
      const int e = y >= -24 && y + 24 < 96 ? at[y + 24] : 127;
      const bool lift = can >> o & 1 && z[o] > G.end[o];   // a wait on the opposite square is still possible
      if (e != 127 && e != (mustLow ? G.low : G.up)) {     // it sinks with the wrong group
        if (!lift || (mustLow && top[0] <= G.low)) return dead;
      } else if (e == 127) {                               // it stands alone and waits for a group
        if (mustLow ? y > G.low && top[0] < y && !(lift && top[1] >= y && top[0] > G.low) : y > G.up ? top[1] < y && !(lift && top[0] >= y) : y < G.up && !lift) return dead;
      }
    }
  }
  for (u64 t = G.rest & G.spares; t; t &= t - 1) {  // a wait on their opposite can lift these
    const int q = __builtin_ctzll(t), x = z[q] + 24, e = G.end[q];
    if (x < 0 || x >= 96) return dead;
    if (at[x] == 127) {
      at[x] = e;
      if (z[q] != e) groups++, highest = max<int>(highest, z[q]);
    } else if (at[x] != e) groups++;
    if (z[q] < e) groups++;
  }
  float h = G.perWait * groups;
  for (u64 t = G.dance; t; t &= t - 1) {
    const int s = __builtin_ctzll(t), y = z[s];
    if (y < G.low) return dead;
    const int e = y + 24 < 96 ? at[y + 24] : 127;
    if (e != 127 || y <= G.up) {
      const int g = e != 127 ? e == G.low : y == G.low, o = 63 - s;
      const float here = G.label[s][g], other = G.label[s][1 - g] + G.mend;
      h += here > other && (G.rest >> o & 1) && z[o] > G.end[o] ? other : here;
    }
    else {
      if (y > highest) return dead;  // nobody can fetch it any more
      h += min(G.label[s][0], G.label[s][1]) + G.alone;
    }
  }
  return {true, groups == 0, groups, h};
}

// How many of the groups that still have to sink can the knight reach at the present levels, and how many are there?
static pair<int, int> reach(const Goal& G, const State& s) {
  const u64 can = (s.b0 | s.b1) & ~G.dance & ~(1ULL << 63);
  u64 seen = 1ULL << s.pos, front = seen;
  while (front) {
    u64 next = 0;
    for (u64 t = front; t; t &= t - 1) {
      const int p = __builtin_ctzll(t), A = s.z[p];
      next |= (STEP1[p] & (atLevel(s.z, A + 2) | atLevel(s.z, A - 2))) | (STEP2[p] & (atLevel(s.z, A + 1) | atLevel(s.z, A - 1))) | (KNIGHT[p] & atLevel(s.z, A));
    }
    front = next & can & ~seen;
    seen |= front;
  }
  u64 levels = 0, met = 0, steps = 0;
  for (u64 t = G.rest & ~(1ULL << 63); t; t &= t - 1) {
    const int q = __builtin_ctzll(t);
    if (s.z[q] == G.end[q] || s.z[q] < -20) continue;
    levels |= 1ULL << (s.z[q] + 20);
    if (seen >> q & 1 && q && !(G.spares >> q & 1)) met |= 1ULL << (s.z[q] + 20);
  }
  if (!levels) return {0, 0};
  // No point ever rises again (but for those opposite to the knight), so a gap of more than two levels in the ladder up to
  // a group that still has to sink can never be closed.
  for (u64 t = can; t; t &= t - 1) {
    const int x = s.z[__builtin_ctzll(t)] + 20;
    if (x >= 0 && x < 64) steps |= 1ULL << x;
  }
  for (int at = s.z[s.pos] + 20, top = 63 - __builtin_clzll(levels); at < top;) {
    if (at + 2 <= 63 && steps >> (at + 2) & 1) at += 2;
    else if (steps >> (at + 1) & 1) at += 1;
    else return {0, 99};
  }
  return {PC(met), PC(levels)};
}

#include "linebeam.h"
static LineNet lineNet;   // see merge_net

extern "C" {
// mend: see Goal. taken: visits that are not there for the merge (or null). same: how many positions with the same levels and square a layer may keep
void merge_options(float mend, const int* taken, int same, int open) {
  mendCost = mend, sameShape = same, openWaits = open;
  for (int q = 0; q < 64; q++) takenVisits[q] = taken ? taken[q] : 0;
}
void merge_ready() {
  static bool done = false;
  if (!done) initTables();
  done = true;
}
// starts: lines of moves, one per row. far: guess for the cost of a group that the knight cannot reach now. limit: lines may
// cost so much. Returns how many different lines to the board it found, cheapest first: visits of every square, dance
// squares in the lower group, levels gained by opposites, last square, cost, and the moves as text, with " +" and the
// levels of the last wait at the end.
int merge_beam(unsigned long long dance, const char* starts, const int* ends, int low, int up, const float* price, const float* label, const float* entry, float perWait, float alone, float far,
               int width, int jumps, float limit, float noise, unsigned long long seed, signed char* visits, unsigned long long* lower, int* gain, int* end, float* costs, char* lines, int lineSize,
               int most) {
  Goal G;
  G.dance = dance, G.rest = ~dance, G.spares = 0;
  G.low = low, G.up = up, G.perWait = perWait, G.alone = alone, G.mend = mendCost;
  for (int q = 0; q < 64; q++) {
    G.end[q] = ends[q], G.price[q] = price[q], G.entry[q] = entry[q];
    G.label[q][0] = label[2 * q], G.label[q][1] = label[2 * q + 1];
    if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
  }
  u64 r = seed * 0x9E3779B97F4A7C15ULL + 12345;
  for (int i = 0; i < 5; i++) rng(r);
  struct Back {
    int parent;
    int16_t w;
    int8_t q;
  };
  struct Child {
    float f;
    int8_t layer;  // groups left: positions compete only with others that have as many
    int parent;
    int16_t D;
    int8_t q;
  };
  struct Found {
    float cost;
    int level, index, w, gain, end;
    u64 low, b0, b1;
  };
  const auto better = [](const Child& x, const Child& y) { return x.f < y.f; };
  vector<vector<Back>> hist(1);
  vector<State> cur, next;  // State::sc is the cost so far: visits, minus the levels that opposites have gained
  vector<string> prefix;
  const State s0 = startState();
  int first = 0;
  for (int i = 0; i < 64; i++) first += s0.z[i];
  stringstream ss(starts);
  for (string l; getline(ss, l);) {
    State s;
    const auto m = parseMoves(l);
    if (m.empty() || !replay(m, s)) continue;
    bool room = true;
    for (int q = 0; q < 63 && room; q++) {
      room = visitsLeft(s, q) - takenVisits[q] >= (q == s.pos);
      for (int i = 0; i < takenVisits[q] && room; i++) useVisit(s.b0, s.b1, q);
    }
    if (!room) continue;
    s.sc = first - s.T;
    for (int q = 0; q < 64; q++) s.sc -= s.z[q];
    for (auto& x : m) s.sc += G.price[x.q];
    cur.push_back(s);
    prefix.push_back(l);
    hist[0].push_back({(int)prefix.size() - 1, 0, 0});
  }
  // wide beams on several threads: MERGE_THREADS in the environment, for more than 50,000 positions
  static const int allThreads = getenv("MERGE_THREADS") ? max(1, atoi(getenv("MERGE_THREADS"))) : 1;
  const int threads = width > 50000 ? allThreads : 1;
  const auto parallel = [&](auto&& work) {
    if (threads == 1) return work(0);
    vector<thread> th;
    for (int k = 0; k < threads; k++) th.emplace_back([&, k] { work(k); });
    for (auto& x : th) x.join();
  };
  vector<unordered_map<u64, Found>> founds(threads);
  vector<vector<Child>> parts(threads);
  vector<u64> dice(threads);
  for (int k = 0; k < threads; k++) dice[k] = r + 0x9E3779B97F4A7C15ULL * k;
  vector<Child> v;
  for (int j = 0; j < jumps && !cur.empty(); j++) {
    v.clear();
    const int tooMany = max(3, 15 - (int)(.45 * j)) + 3;  // positions with more groups than this are too late (without the 3 the best known ways stand exactly on this limit, see linebeam.h)
    parallel([&](int mine) {
    auto& v = parts[mine];
    auto& found = founds[mine];
    u64& r = dice[mine];
    v.clear();
    for (int i = mine; i < (int)cur.size(); i += threads) {
      const State& s = cur[i];
      const int p = s.pos, A = s.z[p], O = 63 - p;
      const u64 m = atLevel(s.z, A) & ~(1ULL << O);
      const int n = PC(m);
      const bool same = s.z[O] == A;
      const u64 with = m & G.rest & (m & G.rest & ~G.spares ? ~G.spares : ~0ULL);
      int deepest = with && p ? 60 : 0, goal = -100;  // how far the group may sink, and where it ends
      for (u64 t = with; t; t &= t - 1) {
        const int q = __builtin_ctzll(t);
        deepest = min(deepest, A - G.end[q]), goal = max(goal, G.end[q]);
      }
      Judged known[64];
      bool have[64] = {};
      alignas(64) int16_t z[64];
      auto after = [&](int D) -> const Judged& {  // the position after a wait of D levels
        if (have[D]) return known[D];
        have[D] = true;
        memcpy(z, s.z, sizeof z);
        if (D) {
          for (u64 t = m; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
          if (!same) z[O] += D;
        }
        known[D] = judge(G, z);
        if (!D || !known[D].ok || !known[D].done) return known[D];
        known[D].ok = false;  // the board: the walk begins here
        float cost = s.sc + G.entry[p] - (same ? 0 : D);
        u64 lowSet = 0;
        int sum = 0;
        for (u64 t = G.dance; t; t &= t - 1) {
          const int q = __builtin_ctzll(t);
          if (z[q] == G.low) lowSet |= 1ULL << q;
          cost += G.label[q][z[q] == G.low];
        }
        if (G.dance >> p & 1 || G.entry[p] >= 1e8f || cost > limit) return known[D];
        for (int q = 0; q < 64; q++) sum += z[q];
        const Found x{cost, j, i, D, s.T + n * D - first + sum, p, lowSet, s.b0, s.b1};
        u64 h = (lowSet * 0x9E3779B97F4A7C15ULL) ^ (u64)(p * 1000 + x.gain) * 0xC2B2AE3D27D4EB4FULL;
        h = (h ^ s.b0) * 0xBF58476D1CE4E5B9ULL;
        h = (h ^ h >> 31 ^ s.b1) * 0x94D049BB133111EBULL;
        const auto it = found.find(h);
        if (it == found.end()) {
          if ((int)found.size() < most * 4) found[h] = x;
        } else if (cost < it->second.cost) it->second = x;
        return known[D];
      };
      if (goal > -100 && A > goal && A - goal <= deepest) after(A - goal);
      const u64 left = s.b0 | s.b1;
      for (int q : neighbours[p]) {
        if (q == 63 || !(left >> q & 1) || G.dance >> q & 1) continue;
        const int k = jumpType[p][q] == 1 ? 2 : jumpType[p][q] == 2 ? 1 : 0;
        auto put = [&](int D) {
          if (D < 0 || D > deepest) return;
          const Judged& x = after(D);
          if (!x.ok || x.groups > tooMany) return;
          float f = s.sc + G.price[q] + x.h - (D && !same ? D : 0);
          if (noise > 0) f += noise * (float)((rng(r) >> 40) * (1.0 / (1 << 24)));
          v.push_back({f, (int8_t)min(x.groups, 19), i, (int16_t)D, (int8_t)q});
        };
        if (s.z[q] == A) {
          if (k) continue;
          put(0);
          // any length is possible before a jump inside the group: to other points on the way, or to the end
          for (int D = 1; D <= deepest; D++)
            if (D <= openWaits || A - D == goal || atLevel(s.z, A - D)) put(D);
        } else {
          put(A + k - s.z[q]);
          if (k) put(A - k - s.z[q]);
        }
      }
    }
    });
    for (auto& x : parts) v.insert(v.end(), x.begin(), x.end());
    if (v.empty()) break;
    {
      vector<Child> part[20], all;
      int used = 0;
      for (auto& x : v) part[(int)x.layer].push_back(x);
      for (auto& l : part) used += !l.empty();
      const size_t each = width * 4 / max(1, used);
      for (auto& l : part) {
        if (l.size() > each) {
          nth_element(l.begin(), l.begin() + each - 1, l.end(), better);
          l.resize(each);
        }
        all.insert(all.end(), l.begin(), l.end());
      }
      v.swap(all);
    }
    // the knight must be able to get to the groups that are left: a second look at the best ones
    vector<State> look(v.size());
    vector<char> alive(v.size(), 0);
    parallel([&](int mine) {
      for (size_t i = mine; i < v.size(); i += threads) {
        State& o = look[i];
        auto& x = v[i];
        if (!step(cur[x.parent], x.D, x.q, o)) continue;
        o.in = 0, o.ex = o.pd = 0;
        const auto w = reach(G, o);
        // Until 2026-12-28 every position was dropped here in which the knight can get to none of the groups that still have to sink. That forgot the knight's own group, which may sink
        // first (after every climb to f8 it does): a fifth of the known ways was lost.
        if (w.second == 99) continue;   // a gap in the ladder up to a group that still has to sink
        x.f += (w.second - w.first) * (w.second <= 3 ? far : far / 4);
        alive[i] = 1;
      }
    });
    size_t n2 = 0;
    for (size_t i = 0; i < v.size(); i++)
      if (alive[i]) { if (n2 < i) v[n2] = v[i], look[n2] = look[i]; n2++; }
    v.resize(n2);
    vector<int> order(n2);
    for (size_t i = 0; i < n2; i++) order[i] = i;
    sort(order.begin(), order.end(), [&](int a, int b) { return v[a].f < v[b].f; });
    int room[20], used = 0;
    bool there[20] = {};
    for (auto& x : v) there[(int)x.layer] = true;
    for (bool b : there) used += b;
    for (int& x : room) x = width / max(1, used);
    next.clear();
    hist.push_back({});
    // Positions with the same levels and the same square: one that has no more visits left on any square than another one there is of no use. Of the others up to
    // sameShape are kept, the cheapest first (they come in that order).
    struct Same { int count = 0, last = -1; };
    unordered_map<u64, Same> shape;
    vector<int> before;   // the one before with the same levels and square
    shape.reserve(width * 2), before.reserve(width);
    const u64 useful = G.rest & ~(1ULL << 63);
    for (int i : order) {
      if ((int)next.size() >= width) break;
      const Child& x = v[i];
      if (room[(int)x.layer] <= 0) continue;
      State& o = look[i];
      const State& s = cur[x.parent];
      Same& c = shape[hashHeights(o.z) ^ ZP[o.pos]];
      if (c.count >= sameShape) continue;
      bool worse = false;
      for (int k = c.last; k >= 0 && !worse; k = before[k]) {
        const State& a = next[k];
        worse = !(~((a.b1 & ~o.b1) | (~(a.b1 ^ o.b1) & (a.b0 | ~o.b0))) & useful);
      }
      if (worse) continue;
      before.push_back(c.last), c.last = next.size(), c.count++;
      o.sc = s.sc + G.price[x.q] - (x.D && s.z[63 - s.pos] != s.z[s.pos] ? x.D : 0);
      hist.back().push_back({x.parent, (int16_t)(o.T - s.T), x.q});
      next.push_back(o);
      room[(int)x.layer]--;
    }
    swap(cur, next);
  }
  unordered_map<u64, Found> found;
  for (auto& f : founds)
    for (auto& x : f) {
      const auto it = found.find(x.first);
      if (it == found.end()) found.insert(x);
      else if (x.second.cost < it->second.cost) it->second = x.second;
    }
  vector<pair<float, u64>> order;
  for (auto& x : found) order.push_back({x.second.cost, x.first});
  sort(order.begin(), order.end());
  int made = 0;
  for (auto& x : order) {
    if (made >= most) break;
    const Found& f = found[x.second];
    vector<Move> m;
    int i = f.index;
    for (int l = f.level; l > 0; l--) {
      m.push_back({hist[l][i].w, hist[l][i].q});
      i = hist[l][i].parent;
    }
    reverse(m.begin(), m.end());
    const string t = prefix[hist[0][i].parent] + (m.empty() ? "" : ", ") + movesText(m) + " +" + to_string(f.w);
    if ((int)t.size() >= lineSize) continue;
    State s;
    s.b0 = f.b0, s.b1 = f.b1;
    for (int q = 0; q < 64; q++) visits[64 * made + q] = 3 - visitsLeft(s, q) - (q < 63 ? takenVisits[q] : 0);
    visits[64 * made + f.end]++;  // the square it stands on is counted only when it leaves
    visits[64 * made]--;          // the start is no jump
    lower[made] = f.low, gain[made] = f.gain, end[made] = f.end, costs[made] = f.cost;
    strcpy(lines + (size_t)lineSize * made, t.c_str());
    made++;
  }
  return made;
}
}
