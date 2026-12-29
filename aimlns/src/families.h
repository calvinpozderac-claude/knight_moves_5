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
    // Up to two squares that hang on the path: the knight goes there from square number at[] once or twice and comes back each time. That suits squares with one
    // or two visits left: in a row of squares two of them must stand at the right distance, or a third visit is lost.
    int8_t leaf[2] = {-1, -1}, at[2] = {-1, -1};
    int leavesBefore(int i) const { return (leaf[0] >= 0 && at[0] < i) + (leaf[1] >= 0 && at[1] < i); }
    bool isCut(int i) const { return i == cut[0] || i == cut[1] || i == cut[2] || i == cut[3]; }
  };
  struct Family {
    u64 squares;
    int8_t m, last;
    int8_t end;          // jump type from the last square to h8: 1 or 2 (3 with knightEnds, 4: over `via`)
    // After the last wait the knight may also pass over g8 or h7, with a knight move inside its group and then a single step to h8. That needs a visit there,
    // but the last wait has 4 levels, 18 minutes more than from f8. The pair of that square is left out of the dance. `last` is then a code of the same colour:
    // e7 and f6 stand for themselves, a1 for h6 (all over g8), g5 for itself, c3 for f8 and e3 for f6 (over h7).
    int8_t via = -1;
    bool free = false;  // no paths: a dance that could go over its squares in any order (a bound for dances with hops, lab/freedance.cpp)
    int from, n, few;    // its paths in `paths`; the first `few` are a varied sample, enough to judge a position
    bool lastUp;         // the last square starts the dance in the upper group
    uint8_t choice[32];  // for each pair k: 0 if the dance uses square k, 1 for its opposite, 2 for neither; +3 if that
                         // square is flipped
    u64 flip = 0;        // squares in the other group than their colour says
    int8_t pairA = -1, pairB = -1;  // two neighbouring squares that must be played early, during the walk (see addPairs); pairA waits first
    int8_t breaks = 0;
    static constexpr int PASS_WORDS = 3;  // a family with breaks keeps up to 64 times as many paths
    // ways to pass the breaks: a square for each one, and whether it must start the dance in the upper group
    struct Pass {
      int8_t q[4] = {-1, -1, -1, -1};
      bool up[4] = {};
      int8_t count = 0;    // so many squares; a longer hop needs three of them
      u64 paths[PASS_WORDS] = {};  // the paths of the family that can be passed this way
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
  static float endLoss(int end) { return end == 1 ? -17 : end == 2 ? 0 : end == 4 ? -18 : 18; }
  struct Over { int last, via, code; };
  static const vector<Over>& overs() { static const vector<Over> v{{52, 62, 52}, {45, 62, 45}, {47, 62, 0}, {38, 55, 38}, {61, 55, 18}, {45, 55, 20}}; return v; }
  static const Over* overOf(int code) { for (auto& o : overs()) if (o.code == code) return &o; return nullptr; }
#ifdef GENERAL
  bool viaEnds = !getenv("FAMILY_NOVIA");
#else
  bool viaEnds = false;  // walk.h does not know them
#endif

  void build() {
    for (int last = 1; last < 63; last++)
      if (jumpType[last][63] == 1 || jumpType[last][63] == 2 || (knightEnds && jumpType[last][63] == 3)) {
        stack[0] = last;
        extend(last, 1u | 1u << orb(last), 1);
      }
    map<pair<u64, int>, vector<int>> groups;
    size_t done = 0;
    auto group = [&](int code) {
      for (; done < paths.size(); done++) {
        const auto& x = paths[done];
        u64 h = 0;
        for (int k = 0; k < x.m; k++) h |= 1ULL << x.p[k];
        groups[{h, code < 0 ? x.p[x.m - 1] : code}].push_back(done);
      }
    };
    group(-1);
    if (viaEnds)
      for (auto& o : overs()) {
        stack[0] = o.last;
        extend(o.last, 1u | 1u << orb(o.last) | 1u << orb(o.via), 1);
        group(o.code);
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
      if (const Over* o = f.end ? nullptr : overOf(f.last)) f.end = 4, f.via = o->via;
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
      if (f.via > 0 && f.m == 30) {
        const size_t old = sorted.size();
        leafPaths(f.squares, overOf(f.last)->last, sorted);
        if (sorted.size() > old) f.n += sorted.size() - old, f.few = f.n;
      }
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
    if (f.pairA >= 0)
      snprintf(t, sizeof t, "%llx~%s%s", (unsigned long long)f.squares, nm(f.pairA).c_str(), nm(f.pairB).c_str());
    else if (f.breaks)
      snprintf(t, sizeof t, "%llx%c%llx", (unsigned long long)f.squares, SIGNS[f.breaks - 1],
               (unsigned long long)f.flip);
    else
      snprintf(t, sizeof t, "%llx", (unsigned long long)f.squares);
    return t;
  }
  int find(const string& name, const string& last) const {
    if (last.size() != 2) return -1;
    if (const size_t p = name.find('~'); p != string::npos) {
      if (name.size() < p + 5) return -1;
      const auto at = [&](size_t i) { return (name[i + 1] - '1') * 8 + name[i] - 'a'; };
      const int A = at(p + 1), B = at(p + 3), l = (last[1] - '1') * 8 + last[0] - 'a';
      for (u64 flip : {(u64)0, 1ULL << A | 1ULL << B})
        if (const auto it = index.find({strtoull(name.c_str(), nullptr, 16), l, flip, 100 + 64 * A + B}); it != index.end()) return it->second;
      return -1;
    }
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
  // All of them, if there are not too many: up to 3,000 for every pattern of flipped squares, picked at random. Those that cannot be passed are left out: at
  // every break there must be a square that the dance leaves out and that is still in play. (Until 2026-12-27 only the first 2 to 12 paths of the search were
  // kept for each pattern and first square. Those had their breaks late in the dance, and most good dances with breaks were never seen.)
  static u64 goneAt(const Path& x, u64 squares, int i) {   // what a hop after square number i cannot use: dance squares, and points that are lost by then
    u64 gone = squares | 1ULL | 1ULL << 63;
    for (int j = 0; j <= i; j++) gone |= 1ULL << (63 - x.p[j]);
    for (int k = 0; k < 2; k++) if (x.leaf[k] >= 0 && x.at[k] <= i) gone |= 1ULL << (63 - x.leaf[k]);
    return gone;
  }
  static u64 passSquares(const Path& x, u64 squares, int i) { return passing(x.p[i], x.p[i + 1]) & ~goneAt(x, squares, i); }
  static Broken findBreaks(u64 squares, int last, int breaks) {
    Broken r{squares, last, breaks, {}};
    const int m = PC(squares);
    const Over* over = jumpType[last][63] ? nullptr : overOf(last);
    if (over) last = over->last;
    if (!(squares >> last & 1) || m > 31 || (over && ((squares >> over->via | squares >> (63 - over->via)) & 1))) return r;
    unordered_map<u64, long> seen;  // paths met with the same flipped squares
    u64 dice = squares * 0x9E3779B97F4A7C15ULL ^ (u64)last << 32 ^ breaks | 1;
    u64 linked[64] = {};            // squares of the same colour that a single step and a knight move connect
    for (int b = 0; b < 63; b++)
      for (int c = 0; c < 63; c++)
        if (b != c && (squares >> b & squares >> c & 1))
          for (auto& h : hops(b, c)) if (!(h.squares & squares)) { linked[b] |= 1ULL << c; break; }
    int way[32];
    long nodes = 0;
    auto keep = [&](const Path& x, u64 flip) {
      auto& list = r.paths[flip];
      const long n = seen[flip]++;
      const long most = longHops ? 400 : 3000;
      if (n < most) {
        list.push_back(x);
      } else {
        dice ^= dice << 13, dice ^= dice >> 7, dice ^= dice << 17;
        if (const long at = dice % (n + 1); at < most) list[at] = x;
      }
    };
    // all paths through the squares `todo`; the other two dance squares, if there are any, hang on the path as leaves
    auto cover = [&](u64 todo, int leafA, int leafB, long limit) {
      nodes = 0;
      int8_t few[64];
      for (int q = 0; q < 64; q++) few[q] = (squares >> q & 1 ? 3 : 0) - (q == leafA || q == leafB);
      float least = 1e6;
      // backwards from the last square; done: breaks so far, flip: flipped squares so far
      auto go = [&](auto& self, int q, u64 used, int length, int done, u64 flip) -> void {
        if (++nodes > limit) return;
        if (used == todo) {
          if (done < breaks) return;
          Path x;
          x.m = length;
          for (int i = 0; i < length; i++) x.p[i] = way[length - 1 - i];
          int k = 0;
          for (int i = 0; i + 1 < length; i++)
            if (jumpType[x.p[i]][x.p[i + 1]] != 1) x.cut[k++] = i;
          auto passable = [&](const Path& y) {
            for (int j = 0; j < breaks; j++) if (!canHop(y, squares, y.cut[j])) return false;
            return true;
          };
          if (leafA < 0) {
            if (passable(x)) keep(x, flip);
            return;
          }
          for (int i = 0; i < length; i++)
            if (STEP1[leafA] >> x.p[i] & 1)
              for (int j = 0; j < length; j++)
                if (STEP1[leafB] >> x.p[j] & 1) {
                  Path y = x;
                  y.leaf[0] = leafA, y.at[0] = i, y.leaf[1] = leafB, y.at[1] = j;
                  if (!passable(y)) continue;
                  const float loss = pathLoss(y, few, 0, 4);
                  least = min(least, loss);
                  if (loss > least + 30) continue;
                  keep(y, flip | (flip >> x.p[i] & 1) << leafA | (flip >> x.p[j] & 1) << leafB);
                }
          return;
        }
        const u64 open = todo & ~used;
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
    };
    cover(squares, -1, -1, longHops ? 400000000 : 100000000);
    static constexpr int F8 = 61;
    if (over && m == 30 && last != F8 && (squares >> F8 & 1))  // see leafPaths
      for (u64 t = squares & ~(1ULL << F8 | 1ULL << last); t; t &= t - 1) {
        const int s = __builtin_ctzll(t);
        if (!breaks && ((s % 8 + s / 8) & 1) == ((F8 % 8 + F8 / 8) & 1)) continue;
        cover(squares & ~(1ULL << F8 | 1ULL << s), F8, s, 3000000);
      }
    for (auto& [flip, list] : r.paths) choose(list, squares, breaks, over ? 4 : jumpType[last][63]);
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
      if (const Over* o = f.end ? nullptr : overOf(r.last)) f.end = 4, f.via = o->via;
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
        if (number >= 64 * Family::PASS_WORDS) break;
        // hops for every break: over squares that are still in play, each in the group that the knight is in at that moment
        vector<const Hop*> way[4];
        bool possible = true;
        for (int k = 0; k < r.breaks; k++) {
          const int i = x.cut[k];
          const u64 gone = goneAt(x, f.squares, i);
          for (auto& h : hops(x.p[i], x.p[i + 1])) if (!(h.squares & gone) && (h.n == 1 || way[k].empty() || (way[k][0]->n == 3 && way[k].size() < 6))) way[k].push_back(&h);
          possible &= !way[k].empty();
        }
        if (!possible) continue;
        paths.push_back(x);
        Family::Pass y;
        auto combine = [&](auto& self, int k) -> void {
          if (k < r.breaks) {
            for (auto* h : way[k]) {
              if (y.count + h->n > 4) continue;
              const bool above = x.cut[k] % 2 == 0;  // the i-th square of the path starts above if i is even
              for (int j = 0; j < h->n; j++) y.q[y.count] = h->q[j], y.up[y.count++] = (j < h->step) == above;
              self(self, k + 1);
              for (int j = 0; j < h->n; j++) y.q[--y.count] = -1, y.up[(int)y.count] = false;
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
  // Of all paths with the same flipped squares: those that lose least when the last square and any other square miss a visit (the climb and the exchange of the
  // groups each take one), for every way to pass and every first square.
  static void choose(vector<Path>& list, u64 squares, int breaks, int end) {
    const size_t most = 64 * Family::PASS_WORDS;
    if (list.size() <= most) return;
    map<vector<u64>, vector<int>> byWay;
    for (int i = 0; i < (int)list.size(); i++) {
      vector<u64> k;
      for (int j = 0; j < breaks; j++) k.push_back(passSquares(list[i], squares, list[i].cut[j]));
      byWay[k].push_back(i);
    }
    vector<vector<int>> wanted;  // one row for every way to pass, most important paths first
    const int last = end == 4 && (squares >> 61 & 1) ? 61 : list[0].p[list[0].m - 1];  // the climb has used f8
    for (auto& [k, ids] : byWay) {
      vector<int> row;
      vector<char> taken(list.size(), 0);
      auto best = [&](int missing, int perFirst, float within) {
        int8_t n[64];
        for (int q = 0; q < 64; q++) n[q] = squares >> q & 1 ? 3 : 0;
        n[last]--;
        if (missing >= 0) n[missing]--;
        vector<pair<float, int>> r;
        for (int i : ids) r.push_back({pathLoss(list[i], n, 0, end), i});
        sort(r.begin(), r.end());
        int count[64] = {};
        for (auto& [loss, i] : r) {
          if (loss > r[0].first + within) break;
          if (count[list[i].p[0]]++ >= perFirst) continue;
          if (!taken[i]) taken[i] = 1, row.push_back(i);
        }
      };
      best(-1, 1, 60);
      for (int round = 1; round <= 2; round++)
        for (u64 t = squares; t; t &= t - 1) best(__builtin_ctzll(t), round, 15.f * round * round);
      wanted.push_back(row);
    }
    vector<char> in(list.size(), 0);
    vector<Path> some;
    for (size_t at = 0; some.size() < most; at++) {
      bool any = false;
      for (auto& row : wanted)
        if (at < row.size()) {
          any = true;
          if (some.size() < most && !in[row[at]]) in[row[at]] = 1, some.push_back(list[row[at]]);
        }
      if (!any) break;
    }
    list.swap(some);
  }
  // What the board network and the samples are told about the squares of a family (see Sample): all of them, or those without a pair that is played early
  static u64 toldSquares(const Family& f) { return f.pairA >= 0 && !f.flip ? f.squares & ~(1ULL << f.pairA | 1ULL << f.pairB) : f.squares; }
  int findPair(u64 squares, int last, int A, int B, bool turned) const {
    auto it = index.find({squares, last, turned ? 1ULL << A | 1ULL << B : 0, 100 + 64 * A + B});
    return it == index.end() ? -1 : it->second;
  }
  // Dances in which two neighbouring squares are played early, somewhere in the walk (walk2.h): the rest of the dance is a path over the other 28 squares. One family for
  // each pair and each of the two ways in which it can stand in the groups. sets: (dance squares, last square)
  int addPairs(const vector<pair<u64, int>>& sets, int threads) {
    struct Job { u64 squares; int last, a, b; vector<Path> paths; };
    vector<Job> work;
    for (auto& [squares, last] : sets)
      for (u64 t = squares; t; t &= t - 1) {
        const int a = __builtin_ctzll(t);
        for (u64 k = STEP1[a] & squares; k; k &= k - 1) if (const int b = __builtin_ctzll(k); b > a) work.push_back({squares, last, a, b, {}});
      }
    atomic<size_t> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        for (size_t i; (i = next++) < work.size();) {
          auto& j = work[i];
          const u64 rest = j.squares & ~(1ULL << j.a | 1ULL << j.b);
          Broken r = findBreaks(rest, j.last, 0);
          for (auto& x : r.paths) j.paths.insert(j.paths.end(), x.second.begin(), x.second.end());
          if (!j.paths.empty()) choose(j.paths, rest, 0, jumpType[j.last][63] ? jumpType[j.last][63] : 4);
        }
      });
    for (auto& t : th) t.join();
    int added = 0;
    for (auto& j : work) {
      if (j.paths.empty()) continue;
      const int from = paths.size();
      paths.insert(paths.end(), j.paths.begin(), j.paths.end());
      for (int turned = 0; turned < 2; turned++) {
        Family f;
        f.squares = j.squares, f.last = j.last, f.m = 28, f.end = jumpType[j.last][63], f.lastUp = false, f.bonus = 0;
        if (const Over* o = f.end ? nullptr : overOf(f.last)) f.end = 4, f.via = o->via;
        const int low = lowerColour(f), upper = ((j.a % 8 + j.a / 8) & 1) != low ? j.a : j.b, other = j.a + j.b - upper;
        f.pairA = turned ? other : upper, f.pairB = turned ? upper : other;
        f.flip = turned ? 1ULL << j.a | 1ULL << j.b : 0;
        for (int k = 0; k < 32; k++) {
          f.choice[k] = f.squares >> k & 1 ? 0 : f.squares >> (63 - k) & 1 ? 1 : 2;
          if (f.choice[k] < 2 && f.flip >> (f.choice[k] ? 63 - k : k) & 1) f.choice[k] += 3;
          if (!turned && (k == orb(j.a) || k == orb(j.b))) f.choice[k] = 2;   // for the board network such a pair is no part of the dance; without that it could not tell the pairs apart
        }
        f.from = from, f.n = f.few = j.paths.size();
        index[{f.squares, f.last, f.flip, 100 + 64 * f.pairA + f.pairB}] = list.size();
        list.push_back(f), added++;
      }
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
  // A hop from b to c: over one square, or over three (one single step and three knight moves in any order). Both ways b and c have the same colour. Before the
  // step the knight is in the group of b, after it in that of c.
  struct Hop {
    u64 squares;
    int8_t n, q[3], step;  // the jump number `step` is the single step
  };
  static inline bool longHops = getenv("FAMILY_LONGHOPS") != nullptr;
  static const vector<Hop>& hops(int b, int c) {
    static const vector<vector<Hop>> all = [] {
      vector<vector<Hop>> r(64 * 64);
      for (int b = 1; b < 63; b++)
        for (int c = 1; c < 63; c++) {
          if (b == c || ((b % 8 + b / 8 + c % 8 + c / 8) & 1)) continue;
          auto& list = r[b * 64 + c];
          for (u64 t = passing(b, c) & ~ENDS; t; t &= t - 1) {
            const int q = __builtin_ctzll(t);
            list.push_back({1ULL << q, 1, {(int8_t)q, -1, -1}, (int8_t)(jumpType[b][q] == 1 ? 0 : 1)});
          }
          if (!longHops) continue;
          const size_t first = list.size();
          for (int s = 0; s < 4; s++)
            for (u64 x = (s == 0 ? STEP1[b] : KNIGHT[b]) & ~ENDS & ~(1ULL << c); x; x &= x - 1) {
              const int p = __builtin_ctzll(x);
              for (u64 y = (s == 1 ? STEP1[p] : KNIGHT[p]) & ~ENDS & ~(1ULL << b | 1ULL << c | 1ULL << p); y; y &= y - 1) {
                const int q = __builtin_ctzll(y);
                for (u64 z = (s == 2 ? STEP1[q] : KNIGHT[q]) & (s == 3 ? STEP1[c] : KNIGHT[c]) & ~ENDS & ~(1ULL << b | 1ULL << c | 1ULL << p | 1ULL << q); z; z &= z - 1) {
                  const int o = __builtin_ctzll(z);
                  list.push_back({1ULL << p | 1ULL << q | 1ULL << o, 3, {(int8_t)p, (int8_t)q, (int8_t)o}, (int8_t)s});
                }
              }
            }
          sort(list.begin() + first, list.end(), [](const Hop& a, const Hop& b) { return a.squares * 0x9E3779B97F4A7C15ULL + a.step < b.squares * 0x9E3779B97F4A7C15ULL + b.step; });
        }
      return r;
    }();
    return all[b * 64 + c];
  }
  static bool canHop(const Path& x, u64 squares, int i) {  // at the break after square number i
    const u64 gone = goneAt(x, squares, i);
    for (auto& h : hops(x.p[i], x.p[i + 1])) if (!(h.squares & gone)) return true;
    return false;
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
    if (x.leaf[0] >= 0) {
      float at[4];
      suffixLoss(x, n, out, end, at);
      return at[0];
    }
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
    const bool leaves = x.leaf[0] >= 0;
    for (int i = m - 1; i >= 0; i--) {
      const int before = leaves ? x.leavesBefore(i) : 0;
      ix[x.p[i]] = i + before;
      const int v = n[x.p[i]];
      const float w = 126 - 2 * (i + before), *a = b[i + 1];
      float* o = b[i];
      if (leaves && (x.at[0] == i || (x.leaf[1] >= 0 && x.at[1] == i))) {
        o[0] = o[1] = o[2] = NO;
        int best = 0;   // visits of the leaves together, at most two each
        for (int k = 0; k < 2; k++) if (x.leaf[k] >= 0 && x.at[k] == i) ix[x.leaf[k]] = i + before + 1, best += min<int>(2, n[x.leaf[k]]);
        for (int in = 0; in < 3; in++)
          for (int go = 0; go < 3; go++)
            for (int k = 0; k <= best && in + go + 1 + k <= v; k++) o[in] = max(o[in], a[go] + (in + go + 1 + k) * w + k * (w - 2));
      } else if (v >= 3) o[0] = max(a[0] + w, max(a[1] + 2 * w, a[2] + 3 * w)), o[1] = max(a[0] + 2 * w, a[1] + 3 * w), o[2] = a[0] + 3 * w;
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
  // spurs[k]: visits of leaf k.
  static bool pattern(const Path& x, const int8_t* n, int* edge, int start = 0, int* spurs = nullptr) {
    if (x.leaf[0] >= 0) {
      float f[33][3];
      int8_t from[33][3], used[33][3] = {};
      fill(f[start], f[start] + 3, -1e6f), f[start][0] = 0;
      for (int i = start; i < x.m; i++) {
        const int before = x.leavesBefore(i), v = n[x.p[i]];
        if (v <= 0) return false;
        const float w = 126 - 2 * (i + before);
        int most = 0;
        for (int k = 0; k < 2; k++) if (x.leaf[k] >= 0 && x.at[k] == i) most += min<int>(2, n[x.leaf[k]]);
        for (int o = 0; o < 3; o++) {
          f[i + 1][o] = -1e6, from[i + 1][o] = 0;
          for (int a = 0; a < 3; a++)
            for (int k = 0; k <= most && a + o + 1 + k <= v; k++)
              if (const float y = f[i][a] + (a + o + 1 + k) * w + k * (w - 2); y > f[i + 1][o]) f[i + 1][o] = y, from[i + 1][o] = a, used[i + 1][o] = k;
        }
        if (x.isCut(i)) f[i + 1][1] = f[i + 1][2] = -1e6;
      }
      if (f[x.m][0] < 0) return false;
      spurs[0] = spurs[1] = 0;
      for (int i = x.m, o = 0; i > start; i--) {
        if (i < x.m) edge[i - 1] = 2 * o + 1;
        int k = used[i][o];
        for (int j = 0; j < 2 && k; j++) if (x.leaf[j] >= 0 && x.at[j] == i - 1) spurs[j] = min(k, min<int>(2, n[x.leaf[j]])), k -= spurs[j];
        o = from[i][o];
      }
      return true;
    }
    if (spurs) spurs[0] = spurs[1] = 0;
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

  // Paths through 28 of 30 squares that end at `last`, with f8 (which the climb has used once) and one more square as leaves: for each such square the best
  // ones with different first squares.
  static void leafPaths(u64 squares, int last, vector<Path>& to) {
    static constexpr int F8 = 61;
    if (last == F8 || !(squares >> F8 & 1)) return;
    int8_t n[64];
    for (u64 t = squares & ~(1ULL << F8 | 1ULL << last); t; t &= t - 1) {
      const int s = __builtin_ctzll(t);
      if (((s % 8 + s / 8) & 1) == ((F8 % 8 + F8 / 8) & 1)) continue;  // then the two colours would have different numbers of waits
      const u64 rest = squares & ~(1ULL << F8 | 1ULL << s);
      vector<pair<float, Path>> found;
      int way[32];
      long nodes = 0;
      for (int q = 0; q < 64; q++) n[q] = squares >> q & 1 ? 3 : 0;
      n[F8]--, n[s]--;
      auto go = [&](auto& self, int q, u64 used, int length) -> void {
        if (++nodes > 60000) return;
        if (used == rest) {
          Path x;
          x.m = length;
          for (int i = 0; i < length; i++) x.p[i] = way[length - 1 - i];
          for (int i = 0; i < length; i++)
            if (STEP1[F8] >> x.p[i] & 1)
              for (int j = 0; j < length; j++)
                if (STEP1[s] >> x.p[j] & 1) {
                  Path y = x;
                  y.leaf[0] = F8, y.at[0] = i, y.leaf[1] = s, y.at[1] = j;
                  const float loss = pathLoss(y, n, 0, 4);
                  if (loss < 1e5) found.push_back({loss, y});
                }
          return;
        }
        const u64 open = rest & ~used;
        u64 seen = STEP1[q] & open;
        for (u64 before = 0; before != seen;) {
          before = seen;
          for (u64 t = seen; t; t &= t - 1) seen |= STEP1[__builtin_ctzll(t)] & open;
        }
        if (seen != open) return;
        int ends = 0;
        for (u64 t = open; t; t &= t - 1) ends += PC(STEP1[__builtin_ctzll(t)] & (open | 1ULL << q)) < 2;
        if (ends > 1) return;
        for (u64 t = STEP1[q] & open; t; t &= t - 1) {
          const int k = __builtin_ctzll(t);
          way[length] = k;
          self(self, k, used | 1ULL << k, length + 1);
        }
      };
      way[0] = last;
      go(go, last, 1ULL << last, 1);
      sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
      int count[64] = {}, kept = 0;
      for (auto& [loss, y] : found) {
        if (loss > found[0].first + 30 || kept >= 14) break;
        if (count[y.p[0]]++ >= 1) continue;
        to.push_back(y), kept++;
      }
    }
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
