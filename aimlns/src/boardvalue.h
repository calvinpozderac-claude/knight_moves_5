// What a position with all points on two levels is worth: the minutes of the whole tour, from the best walk (walk.h)
// and the best dance along a path of one family (families.h). playExact plays both with the real rules.
#pragma once
#include "walk.h"

struct Board {
  int visits[64];    // left, without the current stay
  uint8_t code[64];  // group (0 upper, 1 lower, 2 between them, 3 out of play) * 4 + visits
  int up, low, minute, pos;
  bool h8low;  // h8 stands in the lower group (it will be the upper one when the dance starts)
  u64 out, hash;
  int missing[64];  // visits the dance would miss on this square
};

// all points on two levels, at most 2 apart, with a few exceptions between or above them
static bool twoLevels(const int16_t* z, int& up, int& low) {
  low = *min_element(z, z + 64);
  int n0 = PC(atLevel(z, low)), n1 = PC(atLevel(z, low + 1)), n2 = PC(atLevel(z, low + 2));
  const int g = BoardLimits::group;
  if (n2 >= g && n1 <= BoardLimits::mids)
    up = low + 2;
  else if (n2 == 0 && n1 >= g)
    up = low + 1;
  else
    return false;
  return n0 >= g && n0 + n1 + n2 >= 50;  // the others are out of play
}

// An experiment (BOARD_FLIPH8 in the environment): what would boards be worth if h8 stood in the other group? Then no tour is legal.
static const bool flipH8 = getenv("BOARD_FLIPH8") != nullptr;

static bool readBoard(const State& s, Board& b) {
  if (s.in || !twoLevels(s.z, b.up, b.low) || s.z[63] > b.up) return false;
  if (s.z[s.pos] != b.up && s.z[s.pos] != b.low) return false;
  b.minute = s.T;
  b.pos = s.pos;
  b.h8low = (s.z[63] == b.low) != flipH8;
  b.out = 0;
  for (int i = 0; i < 64; i++) {
    int v = visitsLeft(s, i), g = s.z[i] > b.up ? 3 : s.z[i] == b.low ? 1 : s.z[i] == b.up ? 0 : 2;
    if (i == s.pos) v = max(0, v - 1);
    b.visits[i] = v;
    b.code[i] = g * 4 + v;
    b.missing[i] = g == 3 ? 3 : 3 - v;
    if (g == 3 && i > 0) b.out |= 1ULL << i;
  }
  b.hash = mixKey(s.b0, s.b1, hashShape(s) ^ ZP[s.pos]);
  return true;
}

// quick tests that rule out most families for a board
static inline bool h8Fits(const Board& b, const Families::Family& f) {
  // one exchange, or any odd number, suits lastUp != h8low; an even number the opposite. The general walk (walk2.h) can do both: WALK_ONLY fixes the
  // number of exchanges, WALK_STRICT forbids the families that need the other parity, WALK_EXCHANGES is the largest number allowed.
  static const int only = getenv("WALK_ONLY") ? atoi(getenv("WALK_ONLY")) : 0, most = getenv("WALK_EXCHANGES") ? atoi(getenv("WALK_EXCHANGES")) : 1;
  static const bool strict = getenv("WALK_STRICT") != nullptr;
  if (f.end == 3 || b.visits[0] > 0) return true;
  if (only) return !strict || (f.lastUp != b.h8low) == (only & 1);
  return f.lastUp != b.h8low || most >= 2;
}
// a family is out of the question if it loses more than this; early sits of the dance explain a loss
static inline float mostLoss(const Board& b) { return 450 + 240 * PC(b.out); }
static inline float roughLoss(const Board& b, const Families::Family& f) {
  if (f.via > 0 && (b.visits[f.via] < 1 || b.code[f.via] >> 2 == 3)) return 1e5;
  float r = 100 * PC(b.out & ~f.squares & ~rev64(f.squares));
  for (u64 t = f.squares; t; t &= t - 1) r += 80 * b.missing[__builtin_ctzll(t)];
  return r;
}

// Ways to pass the breaks of a dance path that a board allows: visits left and in the right group. At most `most`, those first whose paths lose least with
// the visits that are left on the dance squares; a little credit for squares with visits to spare.
static int waysToPass(const Families& F, const int16_t* z, const int* visits, int up, int low, u64 out, const Families::Family& f,
                      const Families::Family::Pass** way, int most) {
  auto fits = [&](int q, bool above) {  // the groups swap roles during the walk
    return visits[q] > (q == f.via) && z[q] <= up && (z[q] == low) == above;
  };
  float loss[64 * Families::Family::PASS_WORDS];
  bool known = false;
  int n = 0;
  float value[8];
  for (auto& x : f.passes) {
    int least = 3, v = 0;  // visits left on the squares after this
    for (int k = 0; k < x.count; k++) {
      if (!fits(x.q[k], x.up[k])) {
        least = -1;
        break;
      }
      const int rest = visits[x.q[k]] - count(x.q, x.q + x.count, x.q[k]);
      least = min(least, rest), v += rest;
    }
    if (least < 0) continue;
    if (!known) {
      known = true;
      int8_t left[64];
      for (int q = 0; q < 64; q++) left[q] = z[q] > up ? 0 : visits[q];
      for (int i = 0; i < f.n; i++) loss[i] = Families::pathLoss(F.paths[f.from + i], left, out, f.end);
    }
    float lose = 1e9;
    for (int i = 0; i < f.n; i++) if (x.paths[i / 64] >> i % 64 & 1) lose = min(lose, loss[i]);
    const float worth = 2 * v + 8 * least - lose;
    int k = n < most ? n++ : value[n - 1] < worth ? n - 1 : n;
    if (k == n) continue;
    for (; k > 0 && value[k - 1] < worth; k--) value[k] = value[k - 1], way[k] = way[k - 1];
    value[k] = worth, way[k] = &x;
  }
  return n;
}

// predicted minutes of the whole tour (right to within 5 to 10 minutes if all dance squares can be put right), or -1e9
static const float DANCE = 8620;  // an ideal dance, set so that the prediction fits tours that were played
static float predict(Walk& w, const Families& F, const State& s, const Board& b, int family, int width) {
  const auto& f = F.list[family];
  if (!h8Fits(b, f)) return -1e9;
  auto run = [&](const Families::Family::Pass* keep) {
    return w.setup(F, family, s.z, b.up, b.low, s.pos, b.visits, b.out, 700 + 380 * PC(b.out), keep) ? w.run(width, 1)
                                                                                                     : -1e9;
  };
  if (!f.breaks) {
    if (run(nullptr) < -1e8) return -1e9;
  } else {
    const Families::Family::Pass* way[4];
    const int n = waysToPass(F, s.z, b.visits, b.up, b.low, b.out, f, way, width < 60 ? 1 : 3);
    int at = 0;
    double best = -1e9;
    for (int i = 0; i < n; i++) {
      const double v = run(way[i]);
      if (v > best) best = v, at = i;
    }
    if (best < -1e8) return -1e9;
    if (at != n - 1) run(way[at]);
  }
  // a dance square of the lower group whose opposite stands there too costs 4 minutes
  int same = 0;
  const int colour = Families::lowerColour(f);
  for (u64 t = f.squares; t; t &= t - 1) {
    int q = __builtin_ctzll(t);
    same += (((q % 8 + q / 8) & 1) == colour) != (f.flip >> q & 1) && s.z[63 - q] == b.up;
  }
  const float ending = f.end == 3 && f.lastUp == b.h8low ? Families::SAME_GROUP : 0;
  return DANCE + b.minute + w.best - 4 * (same - 7) - ending;
}

// Plays the walk that `predict` found, then the dance along the best paths of the family. Returns the minutes of the
// longest tour or -1. `moves`: moves up to the board; becomes the whole tour.
template <class W>
static int playExact(W& w, const Families& F, const State& board, int family, vector<Move>& moves, int tries = 16) {
  if (w.best < -1e8) return -1;
  State s = board, t;
  vector<Move> walk;
  for (auto& x : w.steps()) {
    if (!step(s, x.first, x.second, t)) return -1;
    walk.push_back({t.T - s.T, x.second});
    s = t;
  }
  const auto& f = F.list[family];
  int8_t left[64];
  u64 out = 0;
  for (int i = 0; i < 64; i++) {
    bool gone = s.z[i] > s.z[s.pos] + 1;
    left[i] = gone ? 0 : visitsLeft(s, i);
    if (gone && i > 0 && i < 63) out |= 1ULL << i;
  }
  vector<pair<float, int>> order;  // paths, times 4, plus half the number of squares left out at the beginning
  for (int i = f.from; i < f.from + f.n; i++) {
    const auto& x = F.paths[i];
    if (x.p[0] != w.first && x.p[2] != w.first && x.p[4] != w.first && x.p[6] != w.first) continue;
    float at[4];
    Families::suffixLoss(x, left, out, f.end, at);
    for (int k = 0; k < 4; k++) if (x.p[2 * k] == w.first && at[k] < 1e5) order.push_back({at[k], 4 * i + k});
  }
  size_t n = min(order.size(), (size_t)(f.breaks ? 128 : tries));  // not every path can be passed at its breaks
  partial_sort(order.begin(), order.begin() + n, order.end());
  int best = -1;
  vector<Move> dance;
  for (size_t k = 0; k < n; k++) {
    const auto& x = F.paths[order[k].second / 4];
    const int start = 2 * (order[k].second % 4);
    int edge[33], spurs[2] = {};
    if (!Families::pattern(x, left, edge, start, spurs)) continue;
    State u = s;
    vector<Move> m;
    auto go = [&](int to) {  // wait as long as the jump allows
      int depth = u.z[u.pos] - u.z[to] + (jumpType[u.pos][to] == 1 ? 2 : jumpType[u.pos][to] == 2 ? 1 : 0);
      if (depth < 0 || depth > 8 || !step(u, depth, to, t)) return false;
      m.push_back({t.T - u.T, to});
      u = t;
      return true;
    };
    auto pass = [&](int to) {  // at a break: a hop over squares with visits left
      const int from = u.pos, depth = u.z[from] - u.z[to] + 2;
      if (depth < 0 || depth > 8) return false;
      for (auto& h : Families::hops(from, to)) {
        if (h.squares & f.squares) continue;
        State v = u;
        bool legal = true;
        for (int j = 0; j <= h.n && legal; j++) {
          const int q = j < h.n ? h.q[j] : to;
          State o;
          legal = (j == h.n || visitsLeft(v, q) > (q == f.via)) && step(v, j ? 0 : depth, q, o);
          v = o;
        }
        if (!legal) continue;
        m.push_back({v.T - u.T, h.q[0]});
        for (int j = 1; j <= h.n; j++) m.push_back({0, j < h.n ? h.q[j] : to});
        u = v;
        return true;
      }
      return false;
    };
    bool ok = true;
    auto spur = [&](int i) {  // to the leaves of square number i and back
      for (int k = 0; k < 2; k++)
        if (x.leaf[k] >= 0 && x.at[k] == i)
          for (int j = 0; j < spurs[k] && ok; j++) ok = go(x.leaf[k]) && go(x.p[i]);
    };
    spur(start);
    for (int i = start; i + 1 < x.m && ok; i++) {
      ok = x.isCut(i) ? pass(x.p[i + 1]) : go(x.p[i + 1]);
      for (int j = 0; j < (edge[i] - 1) / 2 && ok; j++) ok = go(x.p[i]) && go(x.p[i + 1]);
      if (ok) spur(i + 1);
    }
    auto over = [&]() {  // the last wait, then over g8 or h7
      const int depth = u.z[u.pos] - u.z[63] + 2;
      State v;
      if (depth < 0 || depth > 8 || visitsLeft(u, f.via) <= 0 || !step(u, depth, f.via, v) || !step(v, 0, 63, t)) return false;
      m.push_back({v.T - u.T, f.via}), m.push_back({0, 63});
      u = t;
      return true;
    };
    if (ok && (f.via > 0 ? over() : go(63)) && u.T > best) {
      best = u.T;
      dance = m;
    }
  }
  if (best > 0) {
    moves.insert(moves.end(), walk.begin(), walk.end());
    moves.insert(moves.end(), dance.begin(), dance.end());
  }
  return best;
}

// The walk search that boards.cpp and reroute.h use: that of walk.h, or with -DGENERAL the one of walk2.h (any number of exchanges).
#ifdef GENERAL
#include "boardvalue2.h"
#else
using AnyWalk = Walk;
using AnyNet = WalkNet;
static const char* const WALKNET = "/walknet.bin";
#endif
