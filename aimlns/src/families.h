// All dance paths, and what a dance along a path is worth.
//
// In the dance the knight goes back and forth along a path of single steps. The path uses one square of every pair of
// opposite squares (30 or 31 of the 31 pairs; a1 and h8 stay out) and ends one or two steps from h8. Neighbours on the
// path stand in different groups, so the board colour of a square decides in which group it must start the dance.
// Paths with the same squares and the same last square form a family: for them the walk (walk.h) has the same task.
//
// A path may have up to four breaks (addBreaks): between two of its squares, which then have the same board colour, the
// knight passes over a square that the dance does not use, with a single step and a knight move. That costs a visit but
// no minutes. From one break to the next the squares stand in the other group than their colour says, always counted
// from the end of the path. That changes the task of the walk.
#pragma once
#include "dance.h"

struct Families {
  struct Path {
    uint8_t p[31];
    int8_t m;                          // number of squares
    int8_t cut[4] = {-1, -1, -1, -1};  // breaks come after these squares
    bool isCut(int i) const { return i == cut[0] || i == cut[1] || i == cut[2] || i == cut[3]; }
  };
  struct Family {
    u64 squares;
    int8_t m, last;
    int8_t end;          // jump type from the last square to h8: 1 or 2 (3 with knightEnds)
    int from, n, few;    // its paths in `paths`; the first `few` are a varied sample, enough to judge a position
    bool lastUp;         // the last square starts the dance in the upper group
    uint8_t choice[32];  // for each pair k: 0 if the dance uses square k, 1 for its opposite, 2 for neither; +3 if that
                         // square is flipped
    u64 flip = 0;        // squares in the other group than their colour says
    int8_t breaks = 0;
    // ways to pass the breaks: a square for each one, and whether it must start the dance in the upper group
    struct Pass {
      int8_t q[4] = {-1, -1, -1, -1};
      bool up[4] = {};
      u64 paths[2] = {};  // the paths of the family that can be passed this way
    };
    vector<Pass> passes;
    float bonus;  // ideal minutes against a path of 30 squares that ends two steps from h8 (for sorting only)
  };
  vector<Path> paths;
  vector<Family> list;
  // Shorter paths, for tests: FAMILY_LEAST=29 or 28 in the environment adds paths of so many squares. The pairs they leave out besides a1/h8 can swap the groups
  // without a visit of the dance. FAMILY_FREE=d5,d4: every such path must leave out one of these squares and its opposite.
  static inline const int least = getenv("FAMILY_LEAST") ? atoi(getenv("FAMILY_LEAST")) : 30;
  static u32 freePairs() {
    u32 r = 0;
    const string t = getenv("FAMILY_FREE") ? getenv("FAMILY_FREE") : "";
    for (size_t i = 0; i + 1 < t.size(); i += 3) r |= 1u << orb((t[i + 1] - '1') * 8 + t[i] - 'a');
    return r;
  }
  // Paths may also end a knight move away from h8, on f7 or g6 (option --knight-ends). Then h8 may stand in either
  // group: in the other one the last wait has 2 levels, in the same one it has none.
  bool knightEnds = false;
  static constexpr float SAME_GROUP = 36;  // what it costs if h8 stands in the group of the last square
  static float endLoss(int end) { return end == 1 ? -17 : end == 2 ? 0 : 18; }

  void build() {
    for (int last = 1; last < 63; last++)
      if (jumpType[last][63] == 1 || jumpType[last][63] == 2 || (knightEnds && jumpType[last][63] == 3)) {
        stack[0] = last;
        extend(last, 1u | 1u << orb(last), 1);
      }
    map<pair<u64, int>, vector<int>> groups;
    for (int i = 0; i < (int)paths.size(); i++) {
      u64 h = 0;
      for (int k = 0; k < paths[i].m; k++) h |= 1ULL << paths[i].p[k];
      groups[{h, paths[i].p[paths[i].m - 1]}].push_back(i);
    }
    vector<Path> sorted;
    sorted.reserve(paths.size());
    for (auto& g : groups) {
      Family f;
      f.squares = g.first.first;
      f.last = g.first.second;
      f.from = sorted.size();
      f.n = g.second.size();
      f.m = paths[g.second[0]].m;
      f.end = jumpType[(int)f.last][63];
      f.lastUp = f.m % 2 == 1;  // the first square is always in the upper group
      for (int k = 0; k < 32; k++) f.choice[k] = f.squares >> k & 1 ? 0 : f.squares >> (63 - k) & 1 ? 1 : 2;
      f.bonus = (f.m == 31 ? 83 : f.m < 30 ? -204 * (30 - f.m) : 0) - (f.end == 3 || f.m < 31 ? endLoss(f.end) : 0);
      // varied sample first: at most 25 paths for each first square
      u32 h = 12345;
      auto& id = g.second;
      for (size_t i = id.size(); i > 1; i--) {
        h = h * 1664525u + 1013904223u;
        swap(id[i - 1], id[(h >> 8) % i]);
      }
      int count[64] = {0};
      vector<int> rest;
      for (int i : id) {
        if (count[paths[i].p[0]]++ < 25)
          sorted.push_back(paths[i]);
        else
          rest.push_back(i);
      }
      f.few = sorted.size() - f.from;
      for (int i : rest) sorted.push_back(paths[i]);
      list.push_back(f);
    }
    paths.swap(sorted);
    for (int k = 0; k < (int)list.size(); k++) index[{list[k].squares, list[k].last, 0, 0}] = k;
  }
  int find(u64 squares, int last, u64 flip = 0, int breaks = 0) const {
    auto it = index.find({squares, last, flip, breaks});
    return it == index.end() ? -1 : it->second;
  }
  // a family as text: dance squares in hex, then the flipped squares, after one of these signs for 1 to 4 breaks
  static constexpr const char* SIGNS = "/+*#";
  static string name(const Family& f) {
    char t[40];
    if (f.breaks)
      snprintf(t, sizeof t, "%llx%c%llx", (unsigned long long)f.squares, SIGNS[f.breaks - 1],
               (unsigned long long)f.flip);
    else
      snprintf(t, sizeof t, "%llx", (unsigned long long)f.squares);
    return t;
  }
  int find(const string& name, const string& last) const {
    if (last.size() != 2) return -1;
    const size_t k = name.find_first_of(SIGNS);
    const bool none = k == string::npos;
    return find(strtoull(name.c_str(), nullptr, 16), (last[1] - '1') * 8 + last[0] - 'a',
                none ? 0 : strtoull(name.c_str() + k + 1, nullptr, 16),
                none ? 0 : (int)(strchr(SIGNS, name[k]) - SIGNS) + 1);
  }

  // All families whose paths go over `squares`, end at `last` and have so many breaks. To be handed to `add`.
  struct Broken {
    u64 squares;
    int last, breaks;
    map<u64, vector<Path>> paths;  // by flipped squares
  };
  static Broken findBreaks(u64 squares, int last, int breaks) {
    Broken r{squares, last, breaks, {}};
    const int m = PC(squares);
    if (!(squares >> last & 1) || m > 31) return r;
    unordered_map<u64, int> count;  // paths kept with the same flipped squares and the same first square
    u64 linked[64] = {};            // squares of the same colour that a single step and a knight move connect
    for (int b = 0; b < 63; b++)
      for (int c = 0; c < 63; c++)
        if (b != c && (squares >> b & squares >> c & 1) && (passing(b, c) & ~squares)) linked[b] |= 1ULL << c;
    int way[32];
    long nodes = 0;
    // backwards from the last square; done: breaks so far, flip: flipped squares so far
    const int most = breaks == 1 ? 12 : breaks == 2 ? 4 : 2;
    auto go = [&](auto& self, int q, u64 used, int length, int done, u64 flip) -> void {
      if (++nodes > 300000000) return;
      if (used == squares) {
        if (done < breaks) return;
        const u64 first = way[m - 1];
        if (count[flip ^ (first + 1) * 0x9E3779B97F4A7C15ULL]++ >= most) return;
        Path x;
        x.m = m;
        for (int i = 0; i < m; i++) x.p[i] = way[m - 1 - i];
        int k = 0;
        for (int i = 0; i + 1 < m; i++)
          if (jumpType[x.p[i]][x.p[i + 1]] != 1) x.cut[k++] = i;
        r.paths[flip].push_back(x);
        return;
      }
      const u64 open = squares & ~used;
      int parts = 0;  // the open squares must hang together, up to the breaks that are still to come
      for (u64 rest = open; rest;) {
        u64 seen = rest & -rest;
        for (u64 last = 0; last != seen;) {
          last = seen;
          for (u64 t = seen; t; t &= t - 1) seen |= STEP1[__builtin_ctzll(t)] & open;
        }
        rest &= ~seen;
        if (++parts > breaks - done + 1) return;
      }
      for (u64 t = STEP1[q] & open; t; t &= t - 1) {
        const int n = __builtin_ctzll(t);
        way[length] = n;
        self(self, n, used | 1ULL << n, length + 1, done, done % 2 ? flip | 1ULL << n : flip);
      }
      if (done < breaks)
        for (u64 t = linked[q] & open; t; t &= t - 1) {
          const int n = __builtin_ctzll(t);
          way[length] = n;
          self(self, n, used | 1ULL << n, length + 1, done + 1, done % 2 ? flip : flip | 1ULL << n);
        }
    };
    way[0] = last;
    go(go, last, 1ULL << last, 1, 0, 0);
    return r;
  }
  int add(const Broken& r) {  // returns how many families are new
    int added = 0;
    const int m = PC(r.squares);
    for (auto& g : r.paths) {
      if (index.count({r.squares, r.last, g.first, r.breaks})) continue;
      Family f;
      f.squares = r.squares;
      f.flip = g.first;
      f.breaks = r.breaks;
      f.last = r.last;
      f.m = m;
      f.end = jumpType[r.last][63];
      f.lastUp = m % 2 == 1;
      f.from = paths.size();
      for (int k = 0; k < 32; k++) {
        const int q = f.squares >> k & 1 ? k : f.squares >> (63 - k) & 1 ? 63 - k : -1;
        f.choice[k] = q < 0 ? 2 : (q != k) + 3 * (int)(f.flip >> q & 1);
      }
      f.bonus = (m == 31 ? 83 : 0) - (f.end == 3 || m < 31 ? endLoss(f.end) : 0);
      map<array<int8_t, 8>, int> known;
      for (auto& x : g.second) {
        const int number = paths.size() - f.from;
        if (number >= 128) break;
        // squares for every break: still in play, and in the group of the neighbour that a knight move leads to
        vector<pair<int, bool>> way[4];
        bool possible = true;
        for (int k = 0; k < r.breaks; k++) {
          const int i = x.cut[k], b = x.p[i], c = x.p[i + 1];
          u64 gone = f.squares | 1ULL | 1ULL << 63;
          for (int j = 0; j <= i; j++) gone |= 1ULL << (63 - x.p[j]);
          for (u64 t = passing(b, c) & ~gone; t; t &= t - 1) {
            const int q = __builtin_ctzll(t);
            way[k].push_back({q, (jumpType[q][b] == 3) == (i % 2 == 0)});  // the i-th square starts above if i is even
          }
          possible &= !way[k].empty();
        }
        if (!possible) continue;
        paths.push_back(x);
        Family::Pass y;
        auto combine = [&](auto& self, int k) -> void {
          if (k < r.breaks) {
            for (auto& w : way[k]) {
              y.q[k] = w.first, y.up[k] = w.second;
              self(self, k + 1);
            }
            return;
          }
          array<int8_t, 8> key;
          for (int i = 0; i < 4; i++) key[i] = y.q[i], key[i + 4] = y.up[i];
          auto it = known.find(key);
          if (it == known.end()) {
            if (f.passes.size() >= 60) return;
            it = known.insert({key, (int)f.passes.size()}).first;
            f.passes.push_back(y);
          }
          f.passes[it->second].paths[number / 64] |= 1ULL << number % 64;
        };
        combine(combine, 0);
      }
      f.n = f.few = paths.size() - f.from;
      if (!f.n) continue;
      index[{f.squares, f.last, f.flip, f.breaks}] = list.size();
      list.push_back(f);
      added++;
    }
    return added;
  }
  // adds the families with breaks for sets of squares, given as (squares, last square, number of breaks)
  int addBreaks(const vector<tuple<u64, int, int>>& sets, int threads) {
    vector<Broken> work(sets.size());
    atomic<size_t> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        for (size_t i; (i = next++) < sets.size();)
          work[i] = findBreaks(get<0>(sets[i]), get<1>(sets[i]), get<2>(sets[i]));
      });
    for (auto& t : th) t.join();
    int added = 0;
    for (auto& x : work) added += add(x), x.paths.clear();
    return added;
  }
  // The dances of the lines in niches.tsv files: for (squares, last square) the best value, and whether a line uses
  // breaks
  static map<pair<u64, int>, pair<float, bool>> dancesOf(const vector<string>& files) {
    map<pair<u64, int>, pair<float, bool>> r;
    for (auto& file : files) {
      ifstream f(file);
      for (string row; getline(f, row);) {
        stringstream ss(row);
        vector<string> c;
        for (string x; getline(ss, x, '\t');) c.push_back(x);
        if (c.size() != 4 || row[0] == '#' || c[2].size() != 2) continue;
        auto& x = r[{strtoull(c[1].c_str(), nullptr, 16), (c[2][1] - '1') * 8 + c[2][0] - 'a'}];
        x.first = max(x.first, stof(c[0]));
        x.second |= c[1].find_first_of(SIGNS) != string::npos;
      }
    }
    return r;
  }
  // squares from which a single step leads to one of b and c and a knight move to the other
  static u64 passing(int b, int c) { return ((STEP1[b] & KNIGHT[c]) | (KNIGHT[b] & STEP1[c])) & ~(1ULL << 63); }

  // Minutes lost by a dance along a path against an ideal dance over 30 pairs. n[q]: visits left on q, 0 if q is out of
  // play; `out`: points out of play. If an edge of the path is used x times (1, 3 or 5), a square between two edges is
  // visited (x + x') / 2 times, so one missing visit usually costs a second one somewhere else.
  // lossR[i], lossC[i]: the same with one visit less on the i-th square (R), and with that square's opposite out of
  // play from the start as well (C).
  static constexpr float IDEAL = 8730;
  static float pathLoss(const Path& x, const int8_t* n, u64 out, int end, float* lossR = nullptr,
                        float* lossC = nullptr) {
    const float NO = -1e6;
    const int m = x.m;
    float f[33][3], b[33][3];  // best value before / after a square, by the use of the edge there (1, 3, 5)
    auto pass = [&](const float* a, float* o, int visits, float w) {
      if (visits >= 3) {
        float p = a[0] + w, q = a[0] + 2 * w, r = a[0] + 3 * w;
        o[0] = max(p, max(a[1] + 2 * w, a[2] + 3 * w));
        o[1] = max(q, a[1] + 3 * w);
        o[2] = r;
      } else if (visits == 2) {
        o[0] = max(a[0] + w, a[1] + 2 * w);
        o[1] = a[0] + 2 * w;
        o[2] = NO;
      } else {
        o[0] = visits == 1 ? a[0] + w : a[0] - 100;
        o[1] = o[2] = NO;
      }
    };
    f[0][0] = 0;
    f[0][1] = f[0][2] = NO;
    float extra = endLoss(end);
    int8_t ix[64];
    memset(ix, -1, sizeof ix);
    for (int i = 0; i < m; i++) {
      ix[x.p[i]] = i;
      pass(f[i], f[i + 1], n[x.p[i]], 126 - 2 * i);
      if (x.isCut(i)) f[i + 1][1] = f[i + 1][2] = NO;  // a break is passed only once
    }
    // a point out of play makes every sit smaller until its pair would have been used up anyway
    for (u64 t = out; t; t &= t - 1) {
      int q = __builtin_ctzll(t);
      extra += ix[63 - q] >= 0 ? 6 * ix[63 - q] : ix[q] >= 0 ? 6 * ix[q] : 176;
    }
    if (lossR) {
      b[m][0] = 0;
      b[m][1] = b[m][2] = NO;
      for (int i = m - 1; i >= 0; i--) {
        pass(b[i + 1], b[i], n[x.p[i]], 126 - 2 * i);
        if (i > 0 && x.isCut(i - 1)) b[i][1] = b[i][2] = NO;
      }
      for (int i = 0; i < m; i++) {
        int k = n[x.p[i]] - 1;
        if (k < 0) {
          lossR[i] = lossC[i] = 1e5;
          continue;
        }
        float o[3];
        pass(f[i], o, k, 126 - 2 * i);
        lossR[i] = IDEAL + extra - max(o[0] + b[i + 1][0], max(o[1] + b[i + 1][1], o[2] + b[i + 1][2]));
        lossC[i] = lossR[i] + 6 * i + 8;
      }
    }
    return IDEAL + extra - f[m][0];
  }

  // Like pathLoss, but the dance may also begin further along the path: at[k] if it begins on square number 2k (0, 2, 4, 6). The squares before that are left
  // out, with the visits they still have. A square without visits left can only be left out.
  static void suffixLoss(const Path& x, const int8_t* n, u64 out, int end, float* at) {
    const float NO = -1e6;
    const int m = x.m;
    float b[33][3], extra = endLoss(end);
    int8_t ix[64];
    memset(ix, -1, sizeof ix);
    b[m][0] = 0, b[m][1] = b[m][2] = NO;
    for (int i = m - 1; i >= 0; i--) {
      ix[x.p[i]] = i;
      const int v = n[x.p[i]];
      const float w = 126 - 2 * i, *a = b[i + 1];
      float* o = b[i];
      if (v >= 3) o[0] = max(a[0] + w, max(a[1] + 2 * w, a[2] + 3 * w)), o[1] = max(a[0] + 2 * w, a[1] + 3 * w), o[2] = a[0] + 3 * w;
      else if (v == 2) o[0] = max(a[0] + w, a[1] + 2 * w), o[1] = a[0] + 2 * w, o[2] = NO;
      else o[0] = v == 1 ? a[0] + w : NO, o[1] = o[2] = NO;
      if (i > 0 && x.isCut(i - 1)) o[1] = o[2] = NO;
    }
    for (u64 t = out; t; t &= t - 1) {
      const int q = __builtin_ctzll(t);
      extra += ix[63 - q] >= 0 ? 6 * ix[63 - q] : ix[q] >= 0 ? 6 * ix[q] : 176;
    }
    for (int k = 0; k < 4; k++) at[k] = b[2 * k][0] > -1e5 && (x.cut[0] < 0 || 2 * k <= x.cut[0]) ? IDEAL + extra - b[2 * k][0] : 1e6f;
  }

  // how often each edge of the path is used in the best dance (1, 3 or 5); false if a square has no visit left. The dance begins on square number `start`.
  static bool pattern(const Path& x, const int8_t* n, int* edge, int start = 0) {
    float f[33][3];
    int8_t from[33][3];
    const int m = x.m;
    f[start][0] = 0;
    f[start][1] = f[start][2] = -1e6;
    for (int i = start; i < m; i++) {
      int k = n[x.p[i]];
      if (k <= 0) return false;
      for (int o = 0; o < 3; o++) {
        f[i + 1][o] = -1e6;
        from[i + 1][o] = 0;
        for (int a = 0; a + o + 1 <= k && a < 3; a++) {
          float v = f[i][a] + (a + o + 1) * (126 - 2 * i);
          if (v > f[i + 1][o]) {
            f[i + 1][o] = v;
            from[i + 1][o] = a;
          }
        }
      }
      if (x.isCut(i)) f[i + 1][1] = f[i + 1][2] = -1e6;
    }
    if (f[m][0] < 0) return false;
    for (int i = m, o = 0; i > start; i--) {
      if (i < m) edge[i - 1] = 2 * o + 1;
      o = from[i][o];
    }
    return true;
  }

  // board colour of the dance squares that start the dance in the lower group
  static int lowerColour(const Family& f) { return (f.last % 8 + f.last / 8 + (f.lastUp ? 1 : 0)) & 1; }

 private:
  map<tuple<u64, int, u64, int>, int> index;
  int stack[32];
  // paths are built backwards from h8; gives up when the pairs that are left cannot all be reached any more
  void extend(int q, u32 used, int length) {
    static const u32 mustFree = freePairs();
    if (length >= least && (length >= 30 || !mustFree || (mustFree & ~used))) {
      Path x;
      for (int i = 0; i < length; i++) x.p[i] = stack[length - 1 - i];
      x.m = length;
      paths.push_back(x);
    }
    if (length >= 31) return;
    int k = orb(q);
    u32 open = ~used, seen = QN[k] & open;
    for (u32 cur = seen; cur;) {
      u32 next = 0;
      for (u32 t = cur; t; t &= t - 1) next |= QN[__builtin_ctz(t)];
      cur = next & open & ~seen;
      seen |= cur;
    }
    if (length + __builtin_popcount(seen) < least) return;
    int ends = 0;
    for (u32 t = seen; t; t &= t - 1) ends += max(0, 2 - __builtin_popcount(QN[__builtin_ctz(t)] & (open | 1u << k)));
    if (ends > 3 + 2 * (30 - least)) return;
    for (u64 t = STEP1[q] & ~ENDS; t; t &= t - 1) {
      int next = __builtin_ctzll(t);
      if (used >> orb(next) & 1) continue;
      stack[length] = next;
      extend(next, used | 1u << orb(next), length + 1);
    }
  }
};
