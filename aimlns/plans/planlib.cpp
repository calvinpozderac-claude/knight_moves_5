// The fast part of the plan search (search.py), a library for Python:
//
//   dance_table, dance_finish   exact minutes of the dance from every first square; playing a tour to its end
//   plan_judge                  levels and groups of a plan, the waits each square can take, the shortest way
//   plan_changes                many other plans near a given one, each tested in about 30 microseconds
//   plan_lines                  the cheapest ways through many plans for given prices, about half a millisecond each
//
// A plan is the sequence of waits from a1 up to the board: which group sinks when, and how far (see plan.py).
#include "../src/families.h"

#include <functional>
#include <memory>
#include <random>
#include <unordered_map>
#include <unordered_set>

static Families F;

static const int* startLevels() {
  static int z[64];
  static bool done = false;
  if (!done) {
    State s = startState();
    for (int i = 0; i < 64; i++) z[i] = s.z[i];
    done = true;
  }
  return z;
}

// ---- The dance goes back and forth along a path. The opposite of a square leaves the groups with the first wait on that
// square, so the size of each group is known in every part of the path, and the best number of visits follows from a
// small dynamic program with exact weights.
// up[i]: 1 if point i starts in the upper group, 0 in the lower one, -1 out of play. left: visits left.
// edge[i]: how often the i-th step of the path is made (1, 3 or 5). Returns the minutes from the first wait to h8, or -1.
static int danceOf(const Families::Path& x, const int8_t* up, const int8_t* left, int nUp, int nLow, int need, int* edge, int* spurs = nullptr) {
  const int m = x.m, NO = -1000000;
  // points that sink with the waits on square i: at first, and after the next square has been used as well
  int size[2] = {nLow, nUp}, early[32], late[32], leaves[32][3] = {}, most[32] = {};   // leaves[i][k]: minutes of k visits to the leaves of square i, with the waits after them
  for (int i = 0; i < m; i++) {
    const int group = i & 1 ? 0 : 1, opposite = up[63 - x.p[i]];
    early[i] = size[group] - (opposite == group);
    if (opposite >= 0) size[opposite]--;
    if (i > 0) late[i - 1] = size[1 - group];
    for (int j = 0; j < 2; j++) {
      if (x.leaf[j] < 0 || x.at[j] != i) continue;
      const int b = x.leaf[j], n = min<int>(2, left[b]);
      if (n <= 0) return -1;
      const int other = up[63 - b], first = size[1 - group] - (other == 1 - group);
      if (other >= 0) size[other]--;
      const int done = most[i];
      for (int k = 1; k <= n && done + k <= 2; k++) leaves[i][done + k] = leaves[i][done] + 4 * (first + size[group]) + (k == 2 ? 4 * (size[1 - group] + size[group]) : 0);
      most[i] = min(2, done + n);
    }
  }
  // every step once: the first wait takes 3 levels, all others 4, the last one what the jump to h8 needs
  int base = early[m - 1] * (2 + need), more[32];
  for (int i = 0; i + 1 < m; i++) {
    base += early[i] * (i ? 4 : 3);
    more[i] = 4 * (early[i + 1] + late[i]);  // one more way back and forth on step i
  }
  int f[33][3];
  int8_t from[33][3], used[33][3];
  f[0][0] = 0;
  f[0][1] = f[0][2] = NO;
  for (int i = 0; i < m; i++) {
    const int k = left[x.p[i]];
    if (k <= 0) return -1;
    for (int o = 0; o < 3; o++) {
      f[i + 1][o] = NO;
      from[i + 1][o] = used[i + 1][o] = 0;
      for (int a = 0; a + o + 1 <= k && a < 3; a++)
        for (int l = 0; l <= most[i] && a + o + 1 + l <= k; l++) {
          const int v = f[i][a] + (i + 1 < m && !x.isCut(i) ? o * more[i] : o ? NO : 0) + leaves[i][l];  // a break is passed only once
          if (v > f[i + 1][o]) f[i + 1][o] = v, from[i + 1][o] = a, used[i + 1][o] = l;
        }
    }
  }
  if (f[m][0] < 0) return -1;
  if (spurs) spurs[0] = spurs[1] = 0;
  if (edge)
    for (int i = m, o = 0; i > 0; i--) {
      if (i < m) edge[i - 1] = 2 * o + 1;
      int l = used[i][o];
      if (spurs) for (int j = 0; j < 2 && l; j++) if (x.leaf[j] >= 0 && x.at[j] == i - 1) spurs[j] = min(l, min<int>(2, left[x.leaf[j]])), l -= spurs[j];
      o = from[i][o];
    }
  return base + f[m][0];
}

// ---- plans
static const int LEVELS[4] = {0, 2, 1, 0};  // by jump type: how many levels apart the two squares must be

struct Wait {
  int8_t square, depth;
  int8_t kind;  // 0: any square of the group; 1: this square, because its opposite counts too; 2: this dance square
  int8_t mate;  // kind 2: a point outside the dance that stands on the same level
};
struct WaitPlan {
  int K;
  Wait w[56];
  int level(int t, const int8_t* z) const { return z[(int)(w[t].kind == 2 ? w[t].mate : w[t].square)]; }
};

struct Setting {  // a set of dance squares and the last one
  u64 dance = 0;
  int last = -1, need = 0;
  int8_t up[64];     // group of a dance square at the start of the dance
  bool spare[64];    // squares of a pair that the dance does not use at all
  vector<int> outside;  // all points outside the dance
  vector<pair<int8_t, int8_t>> jumps[64];  // where to, and how many levels apart
  void set(u64 squares, int last_) {
    if (dance == squares && last == last_) return;
    dance = squares, last = last_;
    const auto& f = F.list[F.find(squares, last)];
    need = f.end == 1 || f.end == 4 ? 2 : 1;
    outside.clear();
    for (int q = 0; q < 64; q++) {
      const bool in = dance >> q & 1;
      up[q] = in ? ((q % 8 + q / 8) & 1) != Families::lowerColour(f) : -1;
      spare[q] = q > 0 && q < 63 && !in && !(dance >> (63 - q) & 1);
      if (!in) outside.push_back(q);
      jumps[q].clear();
      if (q < 63)
        for (int r = 0; r < 63; r++)
          if (jumpType[q][r]) jumps[q].push_back({(int8_t)r, (int8_t)LEVELS[(int)jumpType[q][r]]});
    }
    up[63] = !f.lastUp;
  }
  // wait t of a plan: levels of the points outside the dance; returns whether the opposite point goes up
  bool sink(const WaitPlan& P, int t, int8_t* z) const {
    const Wait& w = P.w[t];
    const int a = P.level(t, z);
    bool lifted = true;
    for (int r : outside) {
      if (w.kind && r == 63 - w.square) {
        if (z[r] != a) z[r] += w.depth;
        else lifted = false;
      } else if (z[r] == a) z[r] = a - w.depth;
    }
    return lifted;
  }
};

static u64 mix(u64 h, u64 x) {
  h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  h *= 0xff51afd7ed558ccdULL;
  return h ^ h >> 33;
}

struct Verdict {
  // why a plan does not work: 1 a wait without a possible square, 2 bad entry, 3 not two groups in the end, 4 too many
  // points left above, 5 a dance square ends on a third level, 6 no way for the knight
  int why = 0;
  int low, up, outs, lift, lost, jumps, points;
  int8_t group[64], z[64];  // 0 upper, 1 lower, 2 between them, -1 above
  u64 hash;
};

// two groups of points, one or two levels apart, with at most four between them
static bool twoGroups(const Setting& S, const int8_t* z, int& low, int& up) {
  int count[130] = {}, most = -1;
  low = 127;
  for (int q : S.outside) count[z[q] + 64]++, low = min<int>(low, z[q]);
  for (int u = low + 1; u <= low + 2; u++) {
    const int n = count[low + 64] + count[u + 64] + (u == low + 2 ? count[low + 65] : 0);
    if (count[u + 64] >= 4 && n > most) most = n, up = u;
  }
  return most >= 0 && !(up == low + 2 && count[low + 65] > 4) && z[63] <= up;
}

// Waits of one level at the end may belong to the walk already. The plan without them covers the same tours and more.
static void trim(const Setting& S, WaitPlan& P) {
  static thread_local int8_t level[58][64];
  for (int i = 0; i < 64; i++) level[0][i] = startLevels()[i];
  for (int t = 0; t < P.K; t++) {
    memcpy(level[t + 1], level[t], 64);
    S.sink(P, t, level[t + 1]);
  }
  for (int low, up; P.K > 12; P.K--) {
    const int t = P.K - 1;
    const Wait& w = P.w[t];
    if (w.depth != 1 || w.kind || !twoGroups(S, level[t], low, up) || level[t][(int)w.square] != (up == low + 2 ? up : low)) break;
  }
}

static bool judge(const Setting& S, const WaitPlan& P, Verdict& V, bool way) {
  static thread_local int8_t level[58][64];
  static thread_local u64 can[58];  // squares on which wait t can be
  int8_t from[58], to[58], z[64];
  const int* Z = startLevels();
  const int K = P.K;
  for (int i = 0; i < 64; i++) z[i] = Z[i];
  memcpy(level[0], z, 64);
  V.lift = 0;
  V.hash = mix(S.dance, S.last);
  for (int t = 0; t < K; t++) {
    const Wait& w = P.w[t];
    if (w.depth <= 0 || (S.dance >> w.square & 1) != (w.kind == 2)) return V.why = 2, false;
    from[t] = P.level(t, z);
    to[t] = from[t] - w.depth;
    if (S.sink(P, t, z)) V.lift += w.depth;
    memcpy(level[t + 1], z, 64);
    V.hash = mix(V.hash, (u64)(from[t] + 64) << 24 | (to[t] + 64) << 16 | (w.kind ? w.square + 1 : 0));
  }
  int low;
  if (!twoGroups(S, z, low, V.up)) return V.why = 3, false;
  V.low = low;
  V.outs = 0;
  memset(V.group, 0, 64);
  memcpy(V.z, z, 64);
  for (int q : S.outside) {
    V.group[q] = z[q] == V.up ? 0 : z[q] == low ? 1 : z[q] > V.up ? -1 : 2;
    V.outs += z[q] > V.up;
  }
  V.points = 64 - V.outs;
  if (V.outs > 4) return V.why = 4, false;
  // Every dance square must end in one of the two groups. Which level it has depends on the waits on its opposite; that
  // tells also which waits can happen there.
  for (int t = 0; t < K; t++) can[t] = P.w[t].kind ? 1ULL << P.w[t].square : 0;
  struct Step {
    int8_t x, waits;
    int16_t lost;  // levels that the opposite did not gain
    int8_t without, with;  // the next step without and with a wait on the opposite square
    bool good;
  };
  static thread_local Step st[58][66];
  static thread_local int8_t n[58];
  V.lost = 0;
  for (u64 y = S.dance; y; y &= y - 1) {
    const int s = __builtin_ctzll(y), o = 63 - s;
    int most = 3 - (o == 0);
    for (int t = 0; t < K; t++) most -= P.w[t].kind == 1 && P.w[t].square == o;
    n[0] = 1;
    st[0][0] = {(int8_t)Z[s], 0, 0, -1, -1, false};
    bool any = false;
    for (int t = 0; t < K; t++) {
      Step *now = st[t], *next = st[t + 1];
      int m = 0;
      const int a = from[t], e = to[t];
      auto put = [&](int x, int waits, int lost) {
        for (int i = 0; i < m; i++)
          if (next[i].x == x && next[i].waits == waits) {
            next[i].lost = min<int>(next[i].lost, lost);
            return i;
          }
        if (m >= 64) return -1;
        next[m] = {(int8_t)x, (int8_t)waits, (int16_t)lost, -1, -1, false};
        return m++;
      };
      auto opposite = [&](const Step& c, int waits) { return c.x != a ? put(c.x + a - e, waits, c.lost) : put(c.x, waits, c.lost + a - e); };
      for (int i = 0; i < n[t]; i++) {
        Step& c = now[i];
        c.without = c.with = -1;
        if (P.w[t].kind && P.w[t].square == s) {
          if (c.x == a) c.without = put(e, c.waits, c.lost);
        } else if (P.w[t].kind && P.w[t].square == o) {
          c.without = opposite(c, c.waits);
        } else {
          c.without = put(c.x == a ? e : c.x, c.waits, c.lost);
          if (!P.w[t].kind && level[t][o] == a && c.waits < most) c.with = opposite(c, c.waits + 1), any = true;
        }
      }
      n[t + 1] = m;
    }
    int least = 1000;
    for (int i = 0; i < n[K]; i++) {
      Step& c = st[K][i];
      c.good = c.x >= low && c.x <= V.up;
      if (c.good) least = min<int>(least, c.lost);
    }
    if (least >= 1000) return V.why = 5, false;
    V.lost += least;
    if (any)
      for (int t = K - 1; t >= 0; t--)
        for (int i = 0; i < n[t]; i++) {
          Step& c = st[t][i];
          const bool with = c.with >= 0 && st[t + 1][c.with].good;
          c.good = with || (c.without >= 0 && st[t + 1][c.without].good);
          if (with) can[t] |= 1ULL << o;
        }
  }
  for (int t = 0; t < K; t++)
    if (!can[t]) return V.why = 1, false;
  if (!way) return true;
  // the fewest jumps, without a limit for visits: breadth first from wait to wait
  int far[64], next[64];
  const int NEVER = 1 << 20;
  fill(far, far + 64, NEVER);
  far[0] = 0;
  for (int t = 0; t <= K; t++) {
    int8_t h[64];
    bool open[64];
    for (int q = 0; q < 64; q++) open[q] = !(S.dance >> q & 1) && q != 63, h[q] = level[t][q];
    if (t < K && P.w[t].kind == 2) open[(int)P.w[t].square] = true, h[(int)P.w[t].square] = from[t];
    if (t > 0 && P.w[t - 1].kind == 2) open[(int)P.w[t - 1].square] = true, h[(int)P.w[t - 1].square] = to[t - 1];
    bool changed = true;
    for (int round = 0; round < 12 && changed; round++) {
      changed = false;
      memcpy(next, far, sizeof far);
      for (int q = 0; q < 63; q++)
        if (open[q] && far[q] < NEVER)
          for (auto& j : S.jumps[q])
            if (open[(int)j.first] && abs(h[q] - h[(int)j.first]) == j.second && far[q] + 1 < next[(int)j.first]) next[(int)j.first] = far[q] + 1, changed = true;
      memcpy(far, next, sizeof far);
    }
    if (t < K)
      for (int q = 0; q < 63; q++)
        if (!(can[t] >> q & 1)) far[q] = NEVER;
  }
  V.jumps = NEVER;
  for (int q : S.outside)
    if (q != 63 && V.group[q] >= 0) V.jumps = min(V.jumps, far[q]);
  return V.jumps < NEVER || (V.why = 6, false);
}

// The part of the value that the plan alone decides: a tour lasts (sum of all first levels - sum of all last levels +
// levels gained by opposite points) minutes. The dance counts with its ideal length here.
static int fixedPart(const Setting& S, const Verdict& V) {
  static unordered_map<u64, int> memo;
  int8_t up[64], left[64];
  int nUp = 0, nLow = 0, first = 0;
  u64 h = mix(S.dance, S.last);
  for (int i = 0; i < 64; i++) {
    const bool in = S.dance >> i & 1;
    up[i] = in ? S.up[i] : V.group[i] == 1 ? 1 : V.group[i] < 0 ? -1 : 0;  // the groups swap roles before the dance
    left[i] = in ? 3 : 0;
    nUp += up[i] == 1;
    nLow += up[i] == 0;
    h = mix(h, up[i] + 2);
    first += startLevels()[i];
  }
  auto it = memo.find(h);
  if (it == memo.end()) {
    const auto& f = F.list[F.find(S.dance, S.last)];
    int best = -1;
    for (int i = f.from; i < f.from + min<int>(f.few, 60); i++) best = max(best, danceOf(F.paths[i], up, left, nUp, nLow, S.need, nullptr));
    it = memo.emplace(h, nLow + best).first;
  }
  int above = 0;
  for (int q : S.outside)
    if (V.group[q] < 0) above += V.z[q];
  return first - above - V.points * (V.up - 1) + V.lift - V.lost + it->second;
}

// ---- random changes of a plan
struct Changer {
  const Setting& S;
  mt19937_64 random;
  vector<int> squares;  // that can stand for a group
  int mix = 50;         // percentage of changes that rebuild a part of the plan
  Changer(const Setting& s, u64 seed) : S(s), random(seed) {
    for (int q : S.outside)
      if (q > 0 && q < 63 && !S.spare[q]) squares.push_back(q);
  }
  int below(int n) { return n <= 1 ? 0 : (int)(random() % n); }
  static void take(WaitPlan& P, int t) {
    for (int i = t; i + 1 < P.K; i++) P.w[i] = P.w[i + 1];
    P.K--;
  }
  static void put(WaitPlan& P, int t, Wait w) {
    if (P.K >= 54) return;
    for (int i = P.K; i > t; i--) P.w[i] = P.w[i - 1];
    P.w[t] = w;
    P.K++;
  }
  // Another way through a part of the plan: from the levels before wait `a` to those before wait `b`, by random waits. No
  // point may sink below its level at the end of that part. Dance squares take part with the levels they have without any
  // wait on their opposites, as long as that is a way to the end for them.
  bool rebuild(WaitPlan& P, int fixed) {
    const int K = P.K;
    if (K < fixed + 3) return false;
    const int a = fixed + below(K - fixed - 1), b = min(K, a + 2 + below(8));
    for (int t = a; t < b; t++)
      if (P.w[t].kind) return false;
    int8_t z[64], goal[64], end[64];
    for (int i = 0; i < 64; i++) z[i] = startLevels()[i];
    auto play = [&](int from, int to, int8_t* y) {  // all points, the dance squares as described
      for (int t = from; t < to; t++) {
        const Wait& w = P.w[t];
        const int x = P.level(t, y);
        for (u64 m = S.dance; m; m &= m - 1) {
          const int s = __builtin_ctzll(m);
          if (w.kind && w.square == 63 - s) {
            if (y[s] != x) y[s] += w.depth;
          } else if (y[s] == x) y[s] -= w.depth;
        }
        S.sink(P, t, y);
      }
    };
    play(0, a, z);
    memcpy(goal, z, 64);
    play(a, b, goal);
    memcpy(end, goal, 64);
    play(b, K, end);
    int low = 127, up = -127;
    for (int q : S.outside) low = min<int>(low, end[q]);
    for (int q : S.outside)
      if (end[q] <= low + 2) up = max<int>(up, end[q]);
    vector<int> points(S.outside);
    for (u64 m = S.dance; m; m &= m - 1) {
      const int s = __builtin_ctzll(m);
      if (end[s] >= low && end[s] <= up) points.push_back(s);
    }
    vector<Wait> made;
    const int most = b - a + 1 + below(2);
    while (true) {
      // levels that can still sink: every point there must be above its goal
      int level[64], lowest[64], rep[64], n = 0;
      bool done = true, open[64];
      for (int q : points) {
        done &= z[q] == goal[q];
        int i = 0;
        while (i < n && level[i] != z[q]) i++;
        if (i == n) level[n] = z[q], lowest[n] = -100, open[n] = false, rep[n++] = -1;
        lowest[i] = max<int>(lowest[i], goal[q]);
        open[i] |= z[q] > goal[q];
        if (q > 0 && q < 63 && !(S.dance >> q & 1) && !S.spare[q] && (rep[i] < 0 || below(3) == 0)) rep[i] = q;
      }
      if (done) break;
      if ((int)made.size() >= most) return false;
      vector<int> can;
      for (int i = 0; i < n; i++)
        if (lowest[i] < level[i] && rep[i] >= 0) can.push_back(i);
      if (can.empty()) return false;
      const int i = can[below(can.size())];
      int to = lowest[i];
      const int how = below(10);
      if (how < 6) {  // to other points on the way, if there are some that still have to sink
        vector<int> met;
        for (int k = 0; k < n; k++)
          if (level[k] < level[i] && level[k] >= lowest[i] && (open[k] || level[k] == lowest[i])) met.push_back(level[k]);
        if (!met.empty()) to = met[below(met.size())];
      } else if (how < 8)
        to = lowest[i] + below(level[i] - lowest[i]);
      made.push_back({(int8_t)rep[i], (int8_t)(level[i] - to), 0, 0});
      const int from = level[i];
      for (int q = 0; q < 64; q++)
        if (z[q] == from) z[q] = to;
    }
    if (K - (b - a) + (int)made.size() > 54) return false;
    WaitPlan Q = P;
    Q.K = a;
    for (auto& w : made) Q.w[Q.K++] = w;
    for (int t = b; t < K; t++) Q.w[Q.K++] = P.w[t];
    P = Q;
    return true;
  }
  Wait group(int depth) { return {(int8_t)squares[below(squares.size())], (int8_t)depth, 0, 0}; }
  bool change(WaitPlan& P, int fixed) {  // the first `fixed` waits stay as they are
    const int K = P.K;
    if (K <= fixed + 1) return false;
    const int t = fixed + below(K - fixed), u = fixed + below(K - fixed);
    const int e = (below(2) ? 1 : -1) * (1 + below(3));
    Wait& w = P.w[t];
    if (mix && below(100) < mix) return rebuild(P, fixed);
    switch (below(12)) {
      case 0:  // another depth
        if (w.depth + e <= 0) return false;
        w.depth += e;
        return true;
      case 1:
      case 2:  // levels from one wait to another
        if (u == t || w.depth + e <= 0 || P.w[u].depth - e < 0 || (P.w[u].depth == e && P.w[u].kind)) return false;
        w.depth += e;
        P.w[u].depth -= e;
        if (!P.w[u].depth) take(P, u);
        return true;
      case 3:
      case 4: {  // earlier or later
        const int v = below(3) ? max(fixed, min(K - 1, t + (below(2) ? 1 : -1) * (1 + below(4)))) : u;
        if (v == t) return false;
        const Wait x = w;
        take(P, t);
        put(P, v, x);
        return true;
      }
      case 5:  // one less
        if (w.kind) return false;
        take(P, t);
        return true;
      case 6:  // two in one
        if (u == t || w.kind) return false;
        P.w[u].depth += w.depth;
        take(P, t);
        return true;
      case 7: {  // one in two parts
        if (w.depth < 2 || w.kind) return false;
        Wait x = w;
        w.depth = 1 + below(w.depth - 1);
        x.depth -= w.depth;
        put(P, t + 1 + below(min(8, K - t)), x);
        return true;
      }
      case 8:  // one more
        put(P, t, group(1 + below(4)));
        return true;
      case 9: {  // one more that takes a part of a later one
        const int v = t + below(min(10, K - t));
        if (P.w[v].depth < 2) return false;
        const int d = 1 + below(P.w[v].depth - 1);
        P.w[v].depth -= d;
        put(P, t, group(d));
        return true;
      }
      default: {  // stop with another group that it meets on its way; later waits of one of the two may be left out
        int8_t z[64];
        for (int i = 0; i < 64; i++) z[i] = startLevels()[i];
        for (int k = 0; k < t; k++) S.sink(P, k, z);
        const int a = P.level(t, z);
        vector<int> met;
        for (int q : S.outside)
          if (z[q] < a && z[q] >= a - 12 && a - z[q] != w.depth && !count(met.begin(), met.end(), z[q])) met.push_back(z[q]);
        if (met.empty()) return false;
        const int b = met[below(met.size())], gone = below(3);
        w.depth = a - b;
        if (gone)
          for (int k = P.K - 1; k > t; k--)
            if (!P.w[k].kind && z[(int)P.w[k].square] == (gone == 1 ? a : b)) take(P, k);
        return true;
      }
    }
  }
};

// waits on the opposite of a dance square that bring it into one of the two groups
struct WaitSet {
  int8_t t[3], m, group;
  int16_t at[3], lost;
  u64 waits;
};
struct SetMaker {
  const WaitPlan& P;
  const int *a, *e;
  int low, up, s = 0, o = 0, most = 3;
  bool can[58] = {};
  int8_t now[3] = {};
  vector<WaitSet>* out = nullptr;
  void run(int t, int x, int lost, int m) {    // the square is at level x before wait t, after m waits on its opposite
    for (; t < P.K; t++) {
      const Wait& w = P.w[t];
      if (w.kind && w.square == s) {
        if (x != a[t]) return;
        x = e[t];
      } else if (w.kind && w.square == o) {
        if (x != a[t]) x += w.depth;
        else lost += w.depth;
      } else {
        if (can[t] && m < most) now[m] = t, run(t + 1, x != a[t] ? x + w.depth : x, x != a[t] ? lost : lost + w.depth, m + 1);
        if (x == a[t]) x = e[t];
      }
    }
    if (x < low || x > up) return;
    WaitSet y{};
    y.m = m, y.group = x == low, y.lost = lost;
    for (int k = 0; k < m; k++) y.t[k] = now[k], y.waits |= 1ULL << now[k];
    out->push_back(y);
  }
};

extern "C" {
void ready() {
  static bool done = false;
  if (done) return;
  done = true;
  initTables();
  initDance();
  F.viaEnds = true;
  F.build();
}
int family(unsigned long long squares, int last) { return F.find(squares, last); }
int family_named(const char* name, const char* last) { return F.find(string(name), string(last)); }
int family_count() { return F.list.size(); }
// adds all families over `squares` with so many breaks; returns how many there were before
int family_breaks(unsigned long long squares, int last, int breaks) {
  const int before = F.list.size();
  F.addBreaks({{squares, last, breaks}}, 1);
  return before;
}
void family_name(int id, char* out, int size) { snprintf(out, size, "%s", Families::name(F.list[id]).c_str()); }
unsigned long long family_flip(int id) { return F.list[id].flip; }
// rows of (four squares, four groups) for every way to pass the breaks
int family_passes(int id, signed char* out, int most) {
  const auto& f = F.list[id];
  int n = 0;
  for (auto& y : f.passes) {
    if (n >= most) break;
    for (int k = 0; k < 4; k++) out[8 * n + k] = y.q[k], out[8 * n + 4 + k] = y.up[k];
    n++;
  }
  return n;
}
int family_info(int id, int what) {
  const auto& f = F.list[id];
  return what == 3 ? f.via : what == 0 ? f.lastUp : what == 1 ? Families::lowerColour(f) : f.end == 1 || f.end == 4 ? 2 : 1;
}
// Minutes of the dance for every first square (columns) in several cases (rows). A case is -1 (nothing special), m: one
// visit less on m, whose opposite stands in the upper group, or 64 + m: the same with the opposite out of play.
void dance_table(int id, int pass, const signed char* up0, const signed char* left0, int cases, const int* which, int all, int* out) {
  const auto& f = F.list[id];
  const int need = f.end == 1 || f.end == 4 ? 2 : 1;
  for (int c = 0; c < cases; c++) {
    int8_t up[64], left[64];
    memcpy(up, up0, 64);
    memcpy(left, left0, 64);
    int* row = out + 64 * c;
    fill(row, row + 64, -1);
    if (which[c] >= 0) {
      const int m = which[c] & 63;
      if (left[m] <= 0) continue;
      left[m]--;
      up[63 - m] = which[c] & 64 ? -1 : 1;
    }
    const int nUp = count(up, up + 64, 1), nLow = count(up, up + 64, 0);
    for (int i = f.from; i < f.from + (all ? f.n : f.few); i++) {
      const auto& x = F.paths[i];
      if (pass >= 0 && !(f.passes[pass].paths[(i - f.from) / 64] >> (i - f.from) % 64 & 1)) continue;
      row[x.p[0]] = max(row[x.p[0]], danceOf(x, up, left, nUp, nLow, need, nullptr));
    }
  }
}
// Plays moves "(levels, square), ..." up to the first square of the dance and then the best dance, all with the real
// rules. Returns the minutes and writes the tour to `text`; a negative number if something is not allowed.
int dance_finish(int id, int pass, const char* line, char* text, int size) {
  State s = startState(), t;
  vector<Move> m;
  for (const char* p = strchr(line, '('); p; p = strchr(p + 1, '(')) {
    int d;
    char fl, rk;
    if (sscanf(p, "(%d, %c%c)", &d, &fl, &rk) != 3) break;
    const int q = (rk - '1') * 8 + fl - 'a';
    if (!step(s, d, q, t)) return -1000 - (int)m.size();
    m.push_back({t.T - s.T, q});
    s = t;
  }
  const auto& f = F.list[id];
  const int x = s.z[s.pos], need = f.end == 1 || f.end == 4 ? 2 : 1;
  int8_t up[64], left[64];
  for (int i = 0; i < 64; i++) {
    up[i] = s.z[i] == x ? 1 : s.z[i] == x - 1 ? 0 : -1;
    left[i] = up[i] < 0 ? 0 : visitsLeft(s, i);
  }
  for (u64 y = f.squares; y; y &= y - 1) {
    const int q = __builtin_ctzll(y);
    if (up[q] != ((((q % 8 + q / 8) & 1) != Families::lowerColour(f)) ^ (int)(f.flip >> q & 1))) return -2000 - q;
  }
  const int nUp = count(up, up + 64, 1), nLow = count(up, up + 64, 0);
  // The best dance that can be played. Without a given way over the breaks, every way is tried whose squares have visits left and stand in the right groups.
  if (pass >= 0)
    for (int k = 0; k < f.passes[pass].count; k++) {
      const int q = f.passes[pass].q[k];
      if (up[q] != f.passes[pass].up[k] || !visitsLeft(s, q)) return -2500 - q;
    }
  vector<pair<int, int>> order;
  for (int i = f.from; i < f.from + f.n; i++)
    if (F.paths[i].p[0] == s.pos) {
      const int v = danceOf(F.paths[i], up, left, nUp, nLow, need, nullptr);
      if (v > 0) order.push_back({-v, i});
    }
  if (order.empty()) return -3000;
  sort(order.begin(), order.end());
  int why = -3500;
  const State begin = s;
  const vector<Move> way = m;
  for (size_t o = 0; o < order.size() && o < 3000; o++) {
    const auto& p = F.paths[order[o].second];
    const int number = order[o].second - f.from;
    int edge[33], spurs[2] = {};
    danceOf(p, up, left, nUp, nLow, need, edge, spurs);
    for (int w = f.breaks ? 0 : -1; w < (f.breaks ? (int)f.passes.size() : 0); w++) {
      if (f.breaks && ((pass >= 0 && w != pass) || !(f.passes[w].paths[number / 64] >> number % 64 & 1))) continue;
      if (f.breaks) {
        bool fits = true;
        const auto& y = f.passes[w];
        for (int k = 0; k < y.count; k++) fits &= up[y.q[k]] == y.up[k] && visitsLeft(begin, y.q[k]) >= count(y.q, y.q + y.count, y.q[k]) + (y.q[k] == f.via);
        if (!fits) continue;
      }
      s = begin, m = way;
      auto go = [&](int to) {
        const int depth = s.z[s.pos] - s.z[to] + (jumpType[s.pos][to] == 1 ? 2 : 1);
        if (depth < 0 || depth > 8 || !step(s, depth, to, t)) return false;
        m.push_back({t.T - s.T, to});
        s = t;
        return true;
      };
      auto spur = [&](int i) {  // to the leaves of square number i and back
        for (int k = 0; k < 2; k++)
          if (p.leaf[k] >= 0 && p.at[k] == i)
            for (int j = 0; j < spurs[k]; j++) if (!go(p.leaf[k]) || !go(p.p[i])) return false;
        return true;
      };
      auto play = [&]() {
        int broken = 0;
        if (!spur(0)) return -5500;
        for (int i = 0; i + 1 < p.m; i++) {
          if (p.isCut(i)) {   // a hop over one square
            const int q = f.passes[w].q[broken++], to = p.p[i + 1], depth = s.z[s.pos] - s.z[to] + 2;
            if (depth < 0 || !step(s, depth, q, t)) return -4100 - i;
            m.push_back({t.T - s.T, q});
            s = t;
            if (!step(s, 0, to, t)) return -4200 - i;
            m.push_back({0, to});
            s = t;
            if (!spur(i + 1)) return -5500;
            continue;
          }
          if (!go(p.p[i + 1])) return -4000;
          for (int j = 0; j < (edge[i] - 1) / 2; j++)
            if (!go(p.p[i]) || !go(p.p[i + 1])) return -5000;
          if (!spur(i + 1)) return -5500;
        }
        if (f.via > 0) {  // the last wait, then over g8 or h7
          const int depth = s.z[s.pos] - s.z[63] + 2;
          if (depth < 0 || !step(s, depth, f.via, t)) return -6100;
          m.push_back({t.T - s.T, f.via});
          s = t;
          if (!step(s, 0, 63, t)) return -6200;
          m.push_back({0, 63});
          s = t;
          return s.T;
        }
        return go(63) ? s.T : -6000;
      };
      const int r = play();
      if (r > 0) {
        snprintf(text, size, "%s", movesText(m).c_str());
        return r;
      }
      why = r;
    }
  }
  return why;
}

// how many waits of a plan are left without those that belong to the walk
int plan_trim(unsigned long long squares, int last, int K, const signed char* w) {
  static Setting S;
  S.set(squares, last);
  WaitPlan P;
  P.K = min(K, 54);
  memcpy(P.w, w, 4 * P.K);
  for (int t = 0; t < P.K; t++)
    if (P.w[t].depth <= 0 || (S.dance >> P.w[t].square & 1) != (P.w[t].kind == 2)) return K;
  trim(S, P);
  return P.K;
}
// A plan as K rows of (square, depth, kind, mate). out: why it does not work or 0, fixed part, jumps. Returns its hash.
unsigned long long plan_judge(unsigned long long squares, int last, int K, const signed char* w, int* out) {
  static Setting S;
  S.set(squares, last);
  WaitPlan P;
  P.K = K;
  memcpy(P.w, w, 4 * K);
  Verdict V;
  out[0] = K > 54 ? 2 : judge(S, P, V, true) ? 0 : V.why;
  if (out[0]) return 0;
  out[1] = fixedPart(S, V);
  out[2] = V.jumps;
  return V.hash;
}
// `tries` plans with 1 to `steps` random changes; returns those that work, each once
static int rebuildShare = 50;
void plan_mix(int share) { rebuildShare = share; }
int plan_changes(unsigned long long squares, int last, int K, const signed char* w, int fixed, int steps, long long tries, unsigned long long seed, int most, signed char* plans, int* Ks,
                 int* fixedParts, int* jumps, unsigned long long* hashes) {
  static Setting S;
  S.set(squares, last);
  WaitPlan P0;
  P0.K = K;
  memcpy(P0.w, w, 4 * K);
  Changer C(S, seed);
  C.mix = rebuildShare;
  unordered_set<u64> seen;
  Verdict V;
  if (judge(S, P0, V, false)) seen.insert(V.hash);
  int n = 0;
  for (long long i = 0; i < tries && n < most; i++) {
    WaitPlan P = P0;
    int done = 0;
    for (int k = 1 + C.below(steps); k > 0; k--) done += C.change(P, fixed);
    if (!done) continue;
    trim(S, P);
    if (!judge(S, P, V, false) || !seen.insert(V.hash).second || !judge(S, P, V, true)) continue;
    memcpy(plans + 256 * n, P.w, 4 * P.K);
    Ks[n] = P.K;
    fixedParts[n] = fixedPart(S, V);
    jumps[n] = V.jumps;
    hashes[n++] = V.hash;
  }
  return n;
}
// ---- lines of a plan: the cheapest ways through it for given prices of visits and groups
// The way of the knight is a shortest path from wait to wait. But the group in which a dance square ends depends on all
// waits on its opposite together. So the program chooses for every dance square a set of waits on its opposite, and
// multipliers make both choices agree (Lagrangian relaxation). They also give a bound: no line of the plan is cheaper.
// What is left is settled by branching, with at most `nodes` nodes for a plan. memory: multipliers of the last call, 1782
// (54 waits by 33 squares) for every plan at row place[i], or null.
// price[q]: cost of a visit of q; label[2 * s + g]: cost of dance square s in group g (0 upper, 1 lower) of the board;
// entry[q]: cost of ending there. For every plan the best `each` lines that cost at most `limit`; bounds[i]: the bound of
// plan i, 1e9 if there is no line that cheap. Returns how many lines it made. A line: visits of all squares, dance squares in the lower
// group, levels gained by opposites, last square, cost, and the way as squares (+64 where the knight waits).
int plan_lines(unsigned long long squares, int last, int n, const signed char* plans, const int* Ks, const float* price, const float* label, const float* entry, int each, float limit, int rounds, int nodes,
               signed char* visits, unsigned long long* lower, int* gain, int* end, float* costs, signed char* ways, int* from, float* bounds, int most, float* memory, const int* place) {
  static thread_local Setting S;
  S.set(squares, last);
  const float NO = 1e9;
  const int* Z = startLevels();
  int made = 0;
  struct Table {                               // cheapest ways between the squares while no point sinks
    float cost[64][64];
    int8_t prev[64][64], to[64][8], edges[64];
    u64 open, done = 0;                        // squares in play; those from which the ways are known
  };
  static thread_local unordered_map<u64, unique_ptr<Table>> tables;
  tables.clear();
  static thread_local int8_t level[58][64];
  static thread_local float A[58][33][33];     // cost from square i of the last wait to square j of this one
  static thread_local vector<WaitSet> sets[64];
  struct Line {
    float cost;
    int8_t count[64], way[128];
    u64 lower, hash;
    int lost, end;
  };
  vector<Line> best;
  float pr[64];
  for (int i = 0; i < n && made < most; i++) {
    bounds[i] = NO;
    WaitPlan P;
    P.K = Ks[i];
    if (P.K > 54) continue;
    memcpy(P.w, plans + 256 * i, 4 * P.K);
    const int K = P.K;
    int a[58], e[58], lift = 0;
    for (int q = 0; q < 64; q++) level[0][q] = Z[q];
    for (int t = 0; t < K; t++) {
      memcpy(level[t + 1], level[t], 64);
      a[t] = P.level(t, level[t]), e[t] = a[t] - P.w[t].depth;
      if (S.sink(P, t, level[t + 1])) lift += P.w[t].depth;
    }
    int low, up;
    if (!twoGroups(S, level[K], low, up)) continue;
    // sets of waits for every dance square, and the squares where each wait may be
    u64 may[58] = {};
    bool possible = true;
    for (u64 y = squares; y && possible; y &= y - 1) {
      SetMaker M{P, a, e, low, up};
      M.s = __builtin_ctzll(y), M.o = 63 - M.s, M.most = 3 - (M.o == 0);
      for (int t = 0; t < K; t++) {
        M.can[t] = !P.w[t].kind && level[t][M.o] == a[t] && !S.spare[M.o] && M.o;
        M.most -= P.w[t].kind && P.w[t].square == M.o;
      }
      sets[M.s].clear();
      M.out = &sets[M.s];
      M.run(0, Z[M.s], 0, 0);
      possible = !sets[M.s].empty();
      for (auto& x : sets[M.s])
        for (int k = 0; k < x.m; k++) may[(int)x.t[k]] |= 1ULL << M.o;
    }
    int8_t sit[58][33], pos[58][64];
    int size[58];
    for (int t = 0; t < K && possible; t++) {
      if (P.w[t].kind) may[t] = 1ULL << P.w[t].square;
      size[t] = 0;
      for (u64 y = may[t]; y; y &= y - 1) pos[t][__builtin_ctzll(y)] = size[t], sit[t][size[t]++] = __builtin_ctzll(y);
      possible = size[t] > 0;
    }
    if (!possible) continue;
    for (u64 y = squares; y; y &= y - 1) {
      const int s = __builtin_ctzll(y);
      for (auto& x : sets[s])
        for (int k = 0; k < x.m; k++) x.at[k] = 33 * x.t[k] + pos[(int)x.t[k]][63 - s];
    }
    // the ways between the waits; the same positions come up in many plans
    Table* of[58];
    vector<unique_ptr<Table>> own;
    auto distances = [&](bool shared) {
      for (int t = 0; t < K; t++) {
        int8_t h[64];
        u64 open = ~squares & ~(1ULL << 63);
        memcpy(h, level[t], 64);
        if (t && P.w[t - 1].kind == 2) open |= 1ULL << P.w[t - 1].square, h[(int)P.w[t - 1].square] = e[t - 1];
        if (P.w[t].kind == 2) {
          const int q = P.w[t].square;
          if (!(open >> q & 1)) open |= 1ULL << q, h[q] = a[t];
        }
        u64 key = open;
        for (u64 y = open; y; y &= y - 1) key = mix(key, h[__builtin_ctzll(y)] + 100);
        Table* T;
        if (shared) {
          auto& x = tables[key];
          if (x) { of[t] = x.get(); continue; }
          x.reset(new Table);
          T = x.get();
        } else own.emplace_back(new Table), T = own.back().get();
        of[t] = T;
        T->open = open;
        for (u64 y = open; y; y &= y - 1) {
          const int q = __builtin_ctzll(y);
          T->edges[q] = 0;
          for (auto& j : S.jumps[q])
            if ((open >> j.first & 1) && abs(h[q] - h[(int)j.first]) == j.second && T->edges[q] < 8) T->to[q][(int)T->edges[q]++] = j.first;
        }
      }
      for (int t = 0; t < K; t++)
        for (int x = 0; x < (t ? size[t - 1] : 1); x++) {
          Table* T = of[t];
          const int source = t ? sit[t - 1][x] : 0;
          if (T->done >> source & 1) continue;
          T->done |= 1ULL << source;
          float* c = T->cost[source];
          int8_t* prev = T->prev[source];
          fill(c, c + 64, NO);
          memset(prev, -1, 64);
          u64 reached = 0, left = T->open;
          for (int k = 0; k < T->edges[source]; k++) {
            const int r = T->to[source][k];
            if (pr[r] < c[r]) c[r] = pr[r], prev[r] = source + 64, reached |= 1ULL << r;
          }
          while (u64 z = reached & left) {
            int b = __builtin_ctzll(z);
            for (z &= z - 1; z; z &= z - 1)
              if (c[__builtin_ctzll(z)] < c[b]) b = __builtin_ctzll(z);
            left ^= 1ULL << b;
            for (int k = 0; k < T->edges[b]; k++) {
              const int r = T->to[b][k];
              if (c[b] + pr[r] < c[r]) c[r] = c[b] + pr[r], prev[r] = b, reached |= 1ULL << r;
            }
          }
        }
      for (int t = 0; t < K; t++)
        for (int x = 0; x < (t ? size[t - 1] : 1); x++)
          for (int y = 0; y < size[t]; y++) A[t][x][y] = !t && !sit[0][y] ? 0 : of[t]->cost[t ? sit[t - 1][x] : 0][(int)sit[t][y]];
    };
    for (int q = 0; q < 64; q++) pr[q] = max(0.f, price[q]) + 1e-4f;
    distances(true);
    static thread_local float mu[58 * 33 + 1];       // multipliers: a wait on this square costs so much more, the sets with it less
    static thread_local bool ban[58 * 33 + 1];
    fill(ban, ban + 33 * K, false);
    if (memory) memcpy(mu, memory + 1782 * (size_t)place[i], 4 * 33 * K);
    else fill(mu, mu + 33 * K, 0.f);
    float bound = -NO, extra = 0, blocked = NO, target = NO;
    int8_t at[58];
    int dear[64] = {};
    best.clear();
    // all sets in one table, for speed: costs, and up to three multipliers each (the last one is always 0)
    static thread_local vector<float> base;
    static thread_local vector<int> at1, at2, at3;
    static thread_local vector<u64> masks;
    int from0[65];
    base.clear(), at1.clear(), at2.clear(), at3.clear(), masks.clear();
    for (int s = 0; s < 64; s++) {
      from0[s] = base.size();
      if (squares >> s & 1)
        for (auto& x : sets[s]) {
          base.push_back(label[2 * s + x.group] + x.lost), masks.push_back(x.waits);
          at1.push_back(x.m > 0 ? x.at[0] : 33 * K), at2.push_back(x.m > 1 ? x.at[1] : 33 * K), at3.push_back(x.m > 2 ? x.at[2] : 33 * K);
        }
    }
    from0[64] = base.size();
    // the cheapest way for these multipliers: `at` tells the square of every wait
    auto way = [&]() {
      float c[48], d[48];
      static thread_local int back[58][48];
      for (int y = 0; y < size[0]; y++) c[y] = A[0][0][y] + mu[y] + (ban[y] ? NO : 0);
      for (int t = 1; t < K; t++) {
        const float* m = mu + 33 * t;
        const bool* no = ban + 33 * t;
        const int n = size[t];
        int* bk = back[t];
        for (int y = 0; y < n; y++) d[y] = 2 * NO, bk[y] = 0;
        for (int x = 0; x < size[t - 1]; x++) {
          const float cx = c[x], *a = A[t][x];
          for (int y = 0; y < n; y++) {
            const float v = cx + a[y];
            bk[y] = v < d[y] ? x : bk[y];
            d[y] = v < d[y] ? v : d[y];
          }
        }
        for (int y = 0; y < n; y++) c[y] = d[y] + m[y] + (no[y] ? NO : 0);
      }
      int b = 0;
      for (int y = 1; y < size[K - 1]; y++)
        if (c[y] + entry[(int)sit[K - 1][y]] < c[b] + entry[(int)sit[K - 1][b]]) b = y;
      const float v = c[b] + entry[(int)sit[K - 1][b]];
      for (int t = K - 1; t >= 0; b = back[t--][b]) at[t] = b;
      return v;
    };
    // for every dance square the best set, and the one that the way has; returns the costs of the best ones
    const WaitSet *choice[64], *mine[64], *only[64] = {};
    u64 waits[64], forced[64] = {}, had[64], dirty = ~0ULL;       // dirty: squares whose sets have new costs
    float least[64];
    bool fine;
    fill(had, had + 64, ~0ULL);
    mu[33 * K] = 0, ban[33 * K] = false;
    auto changed = [&](int k) { dirty |= 1ULL << (63 - sit[k / 33][k % 33]); };
    auto compare = [&]() {
      memset(waits, 0, sizeof waits);
      for (int t = 0; t < K; t++)
        if (!P.w[t].kind) waits[(int)sit[t][(int)at[t]]] |= 1ULL << t;
      fine = true;
      const float* b0 = base.data();
      const int *i1 = at1.data(), *i2 = at2.data(), *i3 = at3.data();
      const u64* mask = masks.data();
      float sum = 0;
      for (u64 y = squares; y; y &= y - 1) {
        const int s = __builtin_ctzll(y), a = from0[s], n = from0[s + 1] - a;
        const u64 have = waits[63 - s];
        if (have != had[s]) {
          had[s] = have, mine[s] = nullptr;
          for (int x = a; x < a + n; x++)
            if (mask[x] == have) { mine[s] = &sets[s][x - a]; break; }
        }
        if (!mine[s]) fine = false;
        if (dirty >> s & 1) {                  // costs of the sets, if a multiplier has changed
          float z[1400], v = NO;
          auto w = [&](int k) { return ban[k] ? -NO : mu[k]; };
          for (int x = 0; x < n; x++) z[x] = b0[a + x] - w(i1[a + x]) - w(i2[a + x]) - w(i3[a + x]);
          if (only[s])
            for (int x = 0; x < n; x++) z[x] += &sets[s][x] == only[s] ? 0 : NO;
          if (forced[s])
            for (int x = 0; x < n; x++) z[x] += forced[s] & ~mask[a + x] ? NO : 0;
          for (int x = 0; x < n; x++) v = min(v, z[x]);
          int c = 0;
          while (c < n && z[c] != v) c++;
          choice[s] = c < n ? &sets[s][c] : nullptr, least[s] = v;
        }
        sum += least[s];
      }
      dirty = 0;
      return sum;
    };
    // the way as a line, if it is good enough
    auto record = [&]() {
      const float worst = min((int)best.size() < each ? NO : best.back().cost, limit);
      Line L;
      L.lower = 0, L.lost = 0, L.end = sit[K - 1][(int)at[K - 1]];
      float cost = entry[L.end] - lift;
      for (u64 y = squares; y; y &= y - 1) {
        const int s = __builtin_ctzll(y);
        cost += label[2 * s + mine[s]->group] + mine[s]->lost, L.lost += mine[s]->lost;
        if (mine[s]->group) L.lower |= 1ULL << s;
      }
      float real = cost;
      for (int t = 0; t < K; t++) real += A[t][t ? at[t - 1] : 0][(int)at[t]];
      target = min(target, real - extra);
      if (real - extra > worst + .1f) return;
      int8_t turn[130];
      int len = 0;
      for (int t = K - 1; t >= 0; t--) {
        const int source = t ? sit[t - 1][(int)at[t - 1]] : 0;
        int q = sit[t][(int)at[t]];
        turn[len++] = q + 64;
        if (!t && !q) break;
        while ((q = of[t]->prev[source][q]) < 64) {
          if (q < 0 || len > 120) return;
          turn[len++] = q;
        }
        if (!t) turn[len++] = 0;
      }
      if (len > 127) return;
      memset(L.count, 0, 64), memset(L.way, -1, 128);
      for (int k = 0; k < len; k++) L.way[k] = turn[len - 1 - k], L.count[L.way[k] & 63]++;
      L.count[0]--;
      bool often = false;
      for (int q = 0; q < 63; q++) cost += price[q] * L.count[q], often |= L.count[q] > 3 - (q == 0);
      if (often && cost < blocked) {
        blocked = cost;
        for (int q = 0; q < 63; q++) dear[q] = max(0, L.count[q] - 3 + (q == 0));
      }
      if (often || cost > worst) return;
      L.cost = cost;
      L.hash = mix(mix(L.end, L.lower), L.lost);
      for (int q = 0; q < 63; q++) L.hash = mix(L.hash, L.count[q]);
      for (auto& x : best)
        if (x.hash == L.hash) return;
      if ((int)best.size() == each) best.pop_back();
      best.insert(upper_bound(best.begin(), best.end(), L, [](const Line& x, const Line& y) { return x.cost < y.cost; }), L);
    };
    // a whole line: one dance square after the other keeps its best set, until the way agrees
    auto dive = [&]() {
      for (int k = 0; k < 40; k++) {
        if (way() > NO / 2) break;
        if (compare() > NO / 2) break;
        if (fine) { record(); break; }
        int s = -1, most = -1;
        for (u64 y = squares; y; y &= y - 1) {
          const int z = __builtin_ctzll(y);
          if (mine[z] || only[z]) continue;
          const int m = 8 * __builtin_popcountll(choice[z]->waits & waits[63 - z]) - __builtin_popcountll(choice[z]->waits ^ waits[63 - z]) + 20;
          if (m > most) most = m, s = z;
        }
        if (s < 0) break;
        only[s] = choice[s];
        for (int t = 0; t < K; t++) {
          if (P.w[t].kind) continue;
          const bool in = only[s]->waits >> t & 1;
          for (int y = 0; y < size[t]; y++)
            if ((sit[t][y] == 63 - s) != in && (in || sit[t][y] == 63 - s)) ban[33 * t + y] = true, changed(33 * t + y);
        }
        dirty |= 1ULL << s;
      }
      fill(ban, ban + 33 * K, false), fill(only, only + 64, nullptr), dirty = ~0ULL;
    };
    // One round: way and sets for these multipliers, then the multipliers move. Returns the bound, or NO if there is no way
    int step[58 * 4], steps = 0;
    auto turn = [&](float theta) {
      float value = way();
      if (value > NO / 2) return NO;
      value += compare() - lift - extra;
      if (value > NO / 2) return NO;
      steps = 0;
      for (u64 y = squares; y; y &= y - 1) {
        const int s = __builtin_ctzll(y), o = 63 - s;
        if (choice[s] == mine[s]) continue;
        for (int k = 0; k < choice[s]->m; k++)
          if (!(waits[o] >> choice[s]->t[k] & 1)) step[steps++] = -choice[s]->at[k] - 1;
        for (u64 z = waits[o] & ~choice[s]->waits; z; z &= z - 1) step[steps++] = 33 * __builtin_ctzll(z) + at[__builtin_ctzll(z)];
      }
      if (fine) record();
      if (!steps) return value;
      const float move = theta * max(.5f, (target < NO ? target : value + 25) - value) / steps;
      for (int k = 0; k < steps; k++)
        if (step[k] >= 0) mu[step[k]] += move, changed(step[k]);
        else mu[-step[k] - 1] -= move, changed(-step[k] - 1);
      return value;
    };
    // Branch and bound: a wait on which way and sets do not agree is fixed on its square, or forbidden there
    int budget = 0;
    function<void()> branch = [&]() {
      if (budget-- <= 0) return;
      float here = -NO, theta = .8;
      for (int r = 0; r < 24; r++) {
        const float v = turn(theta), goal = min(limit, (int)best.size() < each ? NO : best.back().cost - .05f);
        if (v > goal) return;                  // also if there is no way
        if (!steps) return;                    // both agree
        if (v > here + .02f) here = v;
        else theta *= .8;
      }
      const int x = step[0] >= 0 ? step[0] : -step[0] - 1, t = x / 33, y = x % 33, s = 63 - sit[t][y];
      vector<float> keep(mu, mu + 33 * K);
      bool was[33];
      memcpy(was, ban + 33 * t, sizeof was);
      for (int side = 0; side < 2; side++) {
        const u64 old = forced[s];
        if (side == 0) {
          for (int k = 0; k < size[t]; k++) ban[33 * t + k] = was[k] || k != y;
          forced[s] |= 1ULL << t;
        } else ban[33 * t + y] = true;
        dirty = ~0ULL;
        branch();
        memcpy(ban + 33 * t, was, sizeof was);
        forced[s] = old;
        copy(keep.begin(), keep.end(), mu);
        dirty = ~0ULL;
      }
    };
    for (int pass = 0; pass < 4; pass++) {
      float theta = 1.2, top = -NO;
      int still = 0;
      blocked = target = NO;
      memset(dear, 0, sizeof dear);
      for (int r = 0; r < rounds; r++) {
        const float value = turn(theta);
        if (value == NO) { bound = NO; break; }
        if (value > bound) bound = value;
        if (value > top + .05f) top = value, still = 0;
        else if (++still >= 6) theta *= .7, still = 0;
        if (bound > limit || !steps || theta < .03f || (target < NO && target - bound < .2f)) break;
        if (r % 40 == 39) dive();
      }
      if (bound > limit || bound == NO) break;
      dive();
      if (nodes) {
        budget = best.empty() || each >= 5 ? nodes : nodes / 8;
        branch();
        if (budget > 0 && best.empty() && blocked == NO) bound = min(NO, limit + .01f);      // proven: there is no line that cheap
      }
      if (blocked > (best.empty() ? NO : best[0].cost) - .3f || blocked == NO) break;
      // too many visits: these squares become dearer
      extra = 0;
      for (int q = 0; q < 63; q++) {
        if (dear[q]) pr[q] += max(3.f, .4f * pr[q]);
        extra += (pr[q] - max(0.f, price[q])) * (3 - (q == 0));
      }
      distances(false);
    }
    bounds[i] = bound;
    if (memory && bound < NO) memcpy(memory + 1782 * (size_t)place[i], mu, 4 * 33 * K);
    for (auto& L : best) {
      if (made >= most) break;
      memcpy(visits + 64 * made, L.count, 64), memcpy(ways + 128 * made, L.way, 128);
      visits[64 * made + 63] = 0;
      lower[made] = L.lower, gain[made] = lift - L.lost, end[made] = L.end, costs[made] = L.cost, from[made++] = i;
    }
  }
  return made;
}
}
