// The walk: from a position where all points stand on two levels to the first sit of the dance.
//
// Groups. Label 0 is the group that is the upper one at the start, label 1 the lower one. Two kinds of waits lose
// nothing: the upper group sinks one level when it is 2 above the other (then it is 1 above), or the lower group sinks
// one level when it is 1 below (then 2 below). So the two kinds alternate. A wait on P lifts the opposite point O by
// one level. If O was in the lower group it is now in the upper one, otherwise it leaves the play; so a wait needs O in
// the lower group. Once during the walk the groups swap roles: the upper group sinks 3 levels ("exchange").
// With `wide` (2026-12-26) the exchange may also end only 1 below the other group (2 levels), so that the second part
// needs one wait of the upper group less. If no square stands between the groups, the exchange may start 2 above the other
// one (4 levels) and the dance too (first sit 4 levels).
//
// So the walk is a path on a fixed graph, and what matters is where its waits happen. Every dance square must end in
// the right group. That decides for its opposite square whether a wait is needed before the exchange, after it, in both
// parts, or not at all; squares of pairs that the dance does not use are free. A family of 30 squares leaves out one
// pair, the free pair. The knight can stand on both of its squares, and a wait on one changes the group of the other.
//
// The search is a beam over waits: between two waits the knight takes a short path without waiting. Positions are
// ranked by a small network (walknet.h), or by the hand-made score below if there is no network. With the network,
// width 30 (1 ms) finds the best known walk for about half of the boards and width 1,000 (20 ms) for 8 in 10.
#pragma once
#include "families.h"
#include "walknet.h"

// How thorough the search is. lab/rewalk.cpp can be built with larger numbers to look at good boards again.
#ifndef WALK_PATHS
#define WALK_PATHS 3  // paths kept for every target square
#endif
#ifndef WALK_WAYS
#define WALK_WAYS 6  // ways kept for the repair after an exchange
#endif
#ifndef WALK_JUMPS
#define WALK_JUMPS 3  // jumps between two waits; longer ones only to squares that must get a wait
#endif

struct Walk {
  struct Pos {
    u64 v0, v1;  // visits left, two bits
    u64 w0, w1;  // waits done before / after the exchange
    float value, score;
    int parent, act;
    int8_t pos, offset, swapped, waited, gone,
        kind;  // waited: the wait on pos is done; gone: square lost by the exchange
    int8_t mid;  // a square stands between the groups; only the next wait of the upper group can fetch it
    int8_t stray, strayAt;  // a square left behind by a delayed exchange: levels above the upper group (0: none), square
  };
  // weights of the hand-made score, tuned on 180 positions
  struct Weights {
    float early = 13;                                // the exchange, if still to come, counts this x 15 minutes less
    float upper0 = 21, lower0 = 18.7f;               // a visit left on a square of label 0 / 1, before the exchange
    float upper1 = 16, lower1 = 13.6f;               // the same after it
    float hard = 49.5f, dead = 390;                  // needed wait on a square with few / without free neighbours
    float needed = 16.1f;                            // every needed wait that is still missing
    float noise = 0;                                 // random part
    float unbalanced = 275, unbalancedMild = 6.63f;  // needed waits of one kind that cannot be / must be paired
    float later = 30.6f;                             // like `hard`, for waits needed after the exchange
    float mobility = 12.8f;                          // free neighbours of the knight's square, up to 4
    float single = 12.7f;                            // squares with only one visit left
    float lastVisit = 3.51f, anyLast = 5.66f;        // path costs (see dfs): last visit of a needed / other square
    int perWaits = 20;                               // positions kept with the same set of waits done
    int paths = 2, longest = 5;                      // paths kept per target, jumps between two waits
  };
  static Weights plain() {  // simpler score that finds some walks the tuned one misses
    Weights w;
    w.early = 5, w.upper0 = w.lower0 = w.upper1 = w.lower1 = 15, w.hard = 30, w.dead = 200, w.needed = 6, w.noise = 6;
    w.unbalanced = w.unbalancedMild = w.later = w.mobility = w.single = 0, w.lastVisit = 3, w.anyLast = .3f;
    w.perWaits = 1 << 30;
    return w;
  }
  Weights weights;

  double best;  // minutes of the walk minus the losses of the dance, or -1e9
  int first;    // square of the first sit, set by steps()
  float bonus = 0;  // see --relax in boards.cpp
  // The square left behind by an exchange may be fetched later: after one wait of each group it stands 2 above the upper
  // group, and a wait of 2 levels there brings both squares of its pair into that group. Saves jumps without a wait.
  static inline bool delayed = getenv("WALK_IMMEDIATE") == nullptr;  // on: a third of 2,400 boards gained
  static inline bool wide = getenv("WALK_WIDE") != nullptr;  // off: it helped 11 of 2,400 boards, none near the top
  static inline bool shorter = getenv("WALK_LONG") == nullptr;  // exchanges of 2 levels (SHORT)
  float loss;   // smallest loss of a dance if the walk itself cost no dance visit

  // position to start from; vis: visits left without the current stay, out: points out of play, keep: squares where a
  // visit must be left for the dance, or null
  bool setup(const Families& F, int family, const int16_t* z, int up, int low, int pos, const int* vis, u64 out,
             float maxLoss, const Families::Family::Pass* keep = nullptr) {
    const auto& f = F.list[family];
    ready = false;
    if (z[pos] != up && z[pos] != low) return false;
    H = f.squares;
    p0 = pos;
    offset = up - low;
    between = 0;
    int8_t left[64];
    for (int i = 0; i < 64; i++) {
      label[i] = z[i] > up ? -1 : z[i] == low ? 1 : 0;
      visits[i] = vis[i] - (keep ? count(keep->q, keep->q + 4, i) : 0);
      left[i] = label[i] < 0 ? 0 : vis[i];
      if (offset == 2 && z[i] == low + 1) between |= 1ULL << i;
    }
    if (!danceLosses(F, family, left, out, maxLoss, keep)) return false;

    int inPlay = 0, n0 = 0;
    for (int i = 0; i < 64; i++) inPlay += label[i] >= 0, n0 += label[i] == 0;
    gain[0] = (inPlay - 1) / 2.0f + 3;  // average minutes of a wait; 3 more because the exchange will be longer
    gain[1] = (inPlay - 1) / 2.0f;
    swapGain = 3.0f * (n0 - 1);
    upper0 = n0 - 1;

    walk = A = lone = need0 = both = free0 = need1 = free1 = 0;
    fixedLoss = 0;
    for (int i = 0; i < 63; i++)
      if (label[i] >= 0 && (i == p0 || (visits[i] > 0 && !(H >> i & 1)))) {
        walk |= 1ULL << i;
        if (label[i] == 0) A |= 1ULL << i;
        if (label[63 - i] < 0) lone |= 1ULL << i;
      }
    enter = walk & ~H;
    const int low1 = Families::lowerColour(f);
    for (int O = 1; O < 64; O++) {
      if (label[O] < 0) continue;
      u64 b = 1ULL << (63 - O);
      // label the point must have at the end: 1 = upper group at the start of the dance, -1 = no matter
      int want = O == 63 ? (f.end == 3 ? -1 : !f.lastUp) : H >> O & 1 ? (((O % 8 + O / 8) & 1) != low1) != (f.flip >> O & 1) : -1;
      if (!(walk & ~lone & b)) {
        if (want >= 0 && label[O] != want) fixedLoss += WRONG;
      } else if (want < 0) {
        if (label[O] == 1) free0 |= b;
        free1 |= b;
      } else if (label[O] == 1) {
        (want == 0 ? need0 : both) |= b;
      } else if (want == 1)
        need1 |= b;
    }
    for (int q = 0; q < 64; q++) {
      u64 b = 1ULL << q;
      type[q] = -1;
      if (enter & b)
        type[q] = label[q] * 7 + (lone & b    ? 5
                                  : need0 & b ? 0
                                  : both & b  ? 1
                                  : need1 & b ? 2
                                  : free0 & b ? 3
                                  : free1 & b ? 4
                                              : 6);
    }
    findExchanges(out);
    twin[0] = twin[1] = -1;
    for (u64 t = enter & rev64(enter) & LOW; t; t &= t - 1) twin[0] = __builtin_ctzll(t), twin[1] = 63 - twin[0];
    for (auto& x : endAt) x.clear();
    for (auto& x : endFlipped) x.clear();
    for (auto& x : endAt2) x.clear();
    for (auto& x : endFlipped2) x.clear();
    for (int s = 0; s < 64; s++) {
      if (current->cost0[s] > loss + 250 || label[s] < 0) continue;
      if (!((walk & ~lone) >> (63 - s) & 1) && label[s] != 1) continue;
      for (int P : neighbours[s])
        if (walk >> P & 1) {
          if (jumpType[P][s] == (label[P] == 1 ? 3 : 2))
            endAt[P].push_back(s);
          else if ((P == twin[0] || P == twin[1]) && jumpType[P][s] == (label[P] == 1 ? 2 : 3))
            endFlipped[P == twin[1]].push_back(s);
          if (!wide) continue;
          if (jumpType[P][s] == (label[P] == 1 ? 3 : 1))
            endAt2[P].push_back(s);
          else if ((P == twin[0] || P == twin[1]) && jumpType[P][s] == (label[P] == 1 ? 1 : 3))
            endFlipped2[P == twin[1]].push_back(s);
        }
    }
    canSwap[0] = canSwap[1] = canEnd[0] = canEnd[1] = 0;
    for (int q = 0; q < 64; q++) {
      for (auto& x : exchanges[q]) canSwap[x.from - 1] |= 1ULL << q;
      if (!endAt[q].empty()) canEnd[0] |= 1ULL << q;
      if (!endAt2[q].empty()) canEnd[1] |= 1ULL << q;
    }
    for (int c = 0; c < (twin[0] < 0 ? 1 : 4); c++) {
      groupA[c] = A ^ flippedSquares(c);
      for (u64 t = walk; t; t &= t - 1) {
        const int q = __builtin_ctzll(t);
        const u64 same = groupA[c] >> q & 1 ? groupA[c] : walk & ~groupA[c];
        reach[c][0][q] = ((KNIGHT[q] & same) | (STEP2[q] & ~same)) & enter;
        reach[c][1][q] = ((KNIGHT[q] & same) | (STEP1[q] & ~same)) & enter;
      }
    }
    return ready = true;
  }

  double run(int width, u64 seed) {
    best = -1e9;
    bestAct = -1;
    if (!ready) return best;
    vector<Pos> cur(1);
    Pos& s0 = cur[0];
    memset(&s0, 0, sizeof s0);
    for (int i = 0; i < 64; i++) {
      int k = max(0, min(3, visits[i]));
      if (k & 1) s0.v0 |= 1ULL << i;
      if (k & 2) s0.v1 |= 1ULL << i;
    }
    s0.pos = p0;
    s0.offset = offset;
    s0.parent = s0.act = s0.gone = -1;
    s0.mid = between != 0;
    s0.strayAt = -1;
    prepare();
    return search(cur, width, seed);
  }
  void prepare() {
    float bestSwap = -1e9;
    for (auto& e : exchanges)
      for (auto& x : e)
        if (x.from == 1 && x.to == 2) bestSwap = max(bestSwap, x.gain - (x.kind == REPAIR || x.kind == REVERSE ? repairLoss(x.m)
                                           : x.kind == SIT                       ? current->minC[x.m]
                                                                                 : 0));
    swapAhead = bestSwap < -1e8 ? 0 : bestSwap - weights.early * 15;
  }
  double search(vector<Pos> cur, int width, u64 seed) {
    best = -1e9;
    bestAct = -1;
    // with the network, variety matters more than width: few positions with the same waits, more paths per target
    const int perWaits = net ? (width < 100 ? 2 : width < 400 ? 3 : 5) : weights.perWaits;
    levels.clear();
    acts.clear();
    levels.push_back(cur);
    noiseState = seed * 0x9E3779B97F4A7C15ULL + 88172645463325252ULL;
    size_t tableSize = 1;
    while (tableSize < (size_t)width * 8) tableSize <<= 1;

    for (int level = 0; level < 40 && !cur.empty(); level++) {
      next.clear();
      for (int i = 0; i < (int)cur.size(); i++) expand(cur[i], i, level);
      // an exchange is not a wait of its own: such positions compete with those that made one more wait instead
      order.clear();
      for (int i = 0; i < (int)next.size(); i++) order.push_back({-next[i].score, i});
      const bool limited = perWaits < 1000;
      size_t look = min(order.size(), (size_t)width * (limited ? 12 : 4));
      partial_sort(order.begin(), order.begin() + look, order.end());
      if (sink && !next.empty())
        for (int k = 0; k < sinkCount; k++) {
          size_t i =
              k % 2 ? rng(noiseState) % next.size() : order[rng(noiseState) % min(look, (size_t)width * 2)].second;
          sink->push_back(next[i]);
        }
      vector<Pos> kept;
      table.assign(tableSize, 0);
      sameWaits.clear();
      for (size_t k = 0; k < look && (int)kept.size() < width; k++) {
        const Pos& s = next[order[k].second];
        u64 waits = (s.w0 * 0x165667B19E3779F9ULL) ^ ((s.w1 + 5) * 0xD6E8FEB86659FD93ULL);
        u64 rest = (u64)(s.pos + 64 * s.offset + 256 * s.swapped + 512 * s.waited + 1024 * (s.gone + 1)) + ((u64)(s.stray + 4 * (s.strayAt + 1)) << 24);
        u64 h = (s.v0 * 0x9E3779B97F4A7C15ULL) ^ ((s.v1 + 77) * 0xC2B2AE3D27D4EB4FULL) ^ waits ^
                rest * 0xA0761D6478BD642FULL;
        h ^= h >> 29;
        h |= 1;
        size_t p = h & (tableSize - 1);
        while (table[p] && table[p] != h) p = (p + 1) & (tableSize - 1);
        if (table[p]) continue;
        if (limited && sameWaits[waits ^ (u64)(s.offset + 4 * s.swapped + 8 * (s.gone + 1) + 1024 * s.stray)]++ >= perWaits) continue;
        table[p] = h;
        kept.push_back(s);
      }
      cur.swap(kept);
      levels.push_back(cur);
    }
    return best;
  }

  // the best walk as (levels to wait, next square); the last square is the first one of the dance
  vector<pair<int, int>> steps() {
    vector<Act> list{acts[bestAct]};
    first = acts[bestAct].x;
    for (int l = bestLevel, i = bestIndex; l >= 0 && i >= 0; l--) {
      const Pos& s = levels[l][i];
      if (s.act >= 0) list.push_back(acts[s.act]);
      i = s.parent;
    }
    reverse(list.begin(), list.end());
    vector<pair<int, int>> r;
    int wait = 0;
    auto jump = [&](int q) {
      r.push_back({wait, q});
      wait = 0;
    };
    for (auto& a : list) {
      for (int k = 0; k < a.n; k++) jump(a.q[k]);
      if (a.kind == WAIT)
        wait++;
      else if (a.kind == END)
        jump(a.x);
      else if (a.kind == FETCH) {
        jump(a.x / 256);
        wait = a.x % 4;
        jump(a.x / 4 % 64);
      } else {
        const Exchange& x = exchanges[a.x / LIST][a.x % LIST];
        if (x.kind == SIT || x.kind == REVERSE || x.kind == LATER_REVERSE || x.kind == SHORT_REVERSE) jump(x.m);
        wait = x.from + x.to;
        if (x.kind == REPAIR || x.kind == REVERSE) {
          for (int k = 0; k < x.n; k++) jump(x.path[k]);
          jump(x.kind == REPAIR ? x.m : 63 - x.m);
          wait = x.rest;
        }
        jump(x.exit);
      }
    }
    return r;
  }

  const WalkNet* net = nullptr;  // learned score; without it the weights above are used
  bool reversed = true;          // also exchanges of the kind REVERSE

 private:
  friend struct Lab;
  vector<Pos>* sink = nullptr;  // collects positions for training
  int sinkCount = 2;
  static constexpr float WRONG = 260;  // dance square in the wrong group
  // Exchange on square P. REPAIR: the opposite m was in the upper group and now stands one level too high; the knight
  // goes there and waits. SIT: the knight first jumps to dance square m and sinks the group there, which uses one visit
  // of the dance early and takes the opposite of m out of play. LONE: the opposite of P is out of play already.
  enum { WAIT = 0, EXCHANGE = 1, END = 2, FETCH = 3 };
  // REVERSE: like REPAIR with the parts of the pair exchanged. The knight sinks the group on dance square m and then
  // goes to the opposite of m, which stood in the upper group too.
  // LATER, LATER_REVERSE: the same two, but the square left behind is fetched later (act FETCH, x = (square * 64 + exit) * 4 + levels)
  // SHORT, SHORT_REVERSE: like those, but the exchange has only 2 levels and the second part begins with a wait of the
  // lower group. The square left behind is 1 above the new upper group, or 2 if it stood in the lower group before.
  // When can it be fetched? Its pair needs heights that add up to 0 or less, counted from the upper group: with the
  // groups 2 apart at 1 or 2 above, with the groups 1 apart at 1 above. Every wait of the upper group adds 1.
  enum { REPAIR = 1, SIT = 2, LONE = 3, REVERSE = 4, LATER = 5, LATER_REVERSE = 6, SHORT = 7, SHORT_REVERSE = 8 };
  struct Exchange {
    int kind, m, exit, n;
    int8_t path[5];
    float gain;
    int8_t rest = 0;  // last wait of a repair
    int8_t from = 1, to = 2;  // how far the group stands above the other one before, and below it after the exchange
    u64 squares = 0;  // path and exit
  };
  static constexpr int LIST = 4096;  // most exchanges listed for a square
  struct Act {  // path without waits, then: a wait, an exchange (x = square * LIST + number) or the dance (x = square)
    int8_t n, kind, q[5];
    int x;
  };
  struct Path {
    int8_t n, q[5];
    float cost;
  };

  u64 H, walk, enter, between, A, lone;  // dance squares; squares to stand on / to go to; standing between the groups
                                         // at first; label 0; opposite out of play
  u64 need0, both, free0, need1, free1;  // where waits are needed or allowed, before (0) and after (1) the exchange
  int label[64], visits[64], p0, offset;
  float gain[2], swapGain, swapAhead, fixedLoss;
  // losses of the dance for every first square: as it is (cost0), with one more visit gone (R), or a visit and the
  // opposite square (C); minR, minC: the smallest extra loss
  struct Losses {
    int family = -1;
    const Families::Family::Pass* keep;
    u64 l0, l1, out;
    float loss, cost0[64], costR[64][64], costC[64][64], minR[64], minC[64];
  };
  vector<Losses> cache;  // the last few cases
  size_t nextCached = 0;
  const Losses* current = nullptr;
  int twin[2] = {-1, -1};  // the free pair, if the knight can go to both squares
  u64 groupA[4];           // label 0 after changes of the free pair: bit 0 for its first square, bit 1 for the second
  vector<int> endAt[64], endFlipped[2];
  vector<int> endAt2[64], endFlipped2[2];  // the same for a dance that starts 2 above the other group
  vector<Exchange> exchanges[64];
  bool ready = false;
  vector<Pos> next;
  vector<vector<Pos>> levels;
  vector<Act> acts;
  vector<pair<float, int>> order;
  vector<u64> table;
  unordered_map<u64, int> sameWaits;
  struct Ways {
    int n;
    Path p[WALK_PATHS];
  } ways[64];
  u64 reach[4][2][64], canSwap[2] = {}, canEnd[2] = {};  // squares one jump away without a wait at offset 1 / 2
  float upper0 = 0;  // squares that sink with the upper group at the start
  int bestLevel = 0, bestIndex = 0, bestAct = -1;
  u64 noiseState = 1;
  int8_t type[64];
  alignas(64) float parentSum[WalkNet::D1];
  Pos parent;

  static int left(const Pos& s, int q) { return (s.v0 >> q & 1) + 2 * (s.v1 >> q & 1); }
  // which squares of the free pair have changed their group: a wait before the exchange brings the opposite to label 0,
  // one after it to label 1
  int flips(const Pos& s) const {
    if (twin[0] < 0) return 0;
    int c = 0;
    for (int i = 0; i < 2; i++) {
      const int o = twin[1 - i], now = s.w1 >> o & 1 ? 1 : s.w0 >> o & 1 ? 0 : label[twin[i]];
      c |= (now != label[twin[i]]) << i;
    }
    return c;
  }
  u64 flippedSquares(int c) const { return (c & 1 ? 1ULL << twin[0] : 0) | (c & 2 ? 1ULL << twin[1] : 0); }
  float repairLoss(int m) const { return H >> m & 1 ? current->minR[m] : 0; }
  u64 around(int q, u64 step) const {  // squares one jump away without a wait; step: single steps, double steps or both
    u64 same = label[q] == 0 ? A : walk & ~A;
    return (KNIGHT[q] & same) | (step & walk & ~same);
  }

  bool danceLosses(const Families& F, int family, const int8_t* left, u64 out, float maxLoss,
                   const Families::Family::Pass* keep) {
    const u64 squares = F.list[family].squares;
    u64 l0 = 0, l1 = 0;
    for (u64 t = squares; t; t &= t - 1) {
      const int q = __builtin_ctzll(t);
      l0 |= (u64)(left[q] & 1) << q;
      l1 |= (u64)(left[q] >> 1 & 1) << q;
    }
    for (auto& c : cache)
      if (c.family == family && c.keep == keep && c.l0 == l0 && c.l1 == l1 && c.out == out) {
        current = &c;
        loss = c.loss;
        return loss <= maxLoss;
      }
    if (cache.empty()) cache.reserve(32);
    if (cache.size() < 32) cache.emplace_back();
    Losses& c = cache[nextCached];
    nextCached = (nextCached + 1) % 32;
    c.family = family;
    c.keep = keep;
    c.l0 = l0, c.l1 = l1, c.out = out;
    computeLosses(F, F.list[family], left, out, c);
    current = &c;
    loss = c.loss;
    return loss <= maxLoss;
  }
  static void computeLosses(const Families& F, const Families::Family& f, const int8_t* left, u64 out, Losses& L) {
    auto &cost0 = L.cost0, &minR = L.minR, &minC = L.minC;
    auto &costR = L.costR, &costC = L.costC;
    const u64 inPlay = f.squares & ~out;
    fill(cost0, cost0 + 64, 1e9f);
    for (u64 t = inPlay; t; t &= t - 1) {
      int m = __builtin_ctzll(t);
      minR[m] = minC[m] = 1e9f;
      for (int s = 0; s < 64; s++) costR[s][m] = costC[s][m] = 1e9f;
    }
    float r[32], c[32];
    for (int i = f.from; i < f.from + f.few; i++) {
      const int k = i - f.from;
      if (L.keep && !(L.keep->paths[k / 64] >> k % 64 & 1)) continue;
      const auto& x = F.paths[i];
      int s = x.p[0];
      cost0[s] = min(cost0[s], Families::pathLoss(x, left, out, f.end, r, c));
      for (int k = 0; k < x.m; k++) {
        int m = x.p[k];
        if (out >> m & 1) continue;
        costR[s][m] = min(costR[s][m], r[k]);
        costC[s][m] = min(costC[s][m], c[k]);
      }
    }
    const float loss = L.loss = *min_element(cost0, cost0 + 64);
    for (u64 t = inPlay; t; t &= t - 1) {
      int m = __builtin_ctzll(t);
      for (int s = 0; s < 64; s++) {
        minR[m] = min(minR[m], costR[s][m] - loss);
        minC[m] = min(minC[m], costC[s][m] - loss);
      }
    }
  }

  // Does a jump without a wait lead from p to q when the groups are d apart?
  static bool fits(int p, int q, bool sameGroup, int d) { return jumpType[p][q] == (sameGroup ? 3 : d == 2 ? 1 : 2); }
  // Short ways without waits after an exchange, from square p of the group that has sunk to the square O that stands
  // `high` levels above the new upper group; the groups are d apart.
  vector<vector<int>> waysBetween(int p, int O, int d = 2, int high = 1) const {
    vector<vector<int>> open{{p}}, ways;
    for (int depth = 0; depth < 4 && ways.size() < WALK_WAYS; depth++) {
      vector<vector<int>> more;
      for (auto& way : open) {
        const int at = way.back(), group = way.size() == 1 ? 0 : label[at];
        const int up = group == 1 ? high : high + d;  // levels from here to O
        if (up <= 2 && jumpType[at][O] == (up == 1 ? 2 : 1)) ways.push_back(way);
        if (depth == 3) continue;
        for (int Q : neighbours[at])
          if ((enter >> Q & 1) && visits[Q] > 0 && Q != O && fits(at, Q, group == label[Q], d) &&
              find(way.begin(), way.end(), Q) == way.end()) {
            more.push_back(way);
            more.back().push_back(Q);
          }
      }
      open.swap(more);
    }
    if (ways.size() > WALK_WAYS) ways.resize(WALK_WAYS);
    return ways;
  }
  void findExchanges(u64 out) {
    for (auto& x : exchanges) x.clear();
    auto add = [&](int P, Exchange x) {
      x.gain = swapGain + (x.from + x.to - 3) * upper0 + (x.rest ? 2 : 3);
      x.squares = 1ULL << x.exit;
      for (int i = 0; i < x.n; i++) x.squares |= 1ULL << x.path[i];
      if ((int)exchanges[P].size() < (wide ? LIST : 1000)) exchanges[P].push_back(x);
    };
    static const int KINDS[3][2] = {{1, 2}, {2, 2}, {1, 1}};  // start above / end below the other group
    for (int kind3 = 0; kind3 < (wide ? 3 : 1); kind3++) {
      const int8_t from = KINDS[kind3][0], to = KINDS[kind3][1];
      // all ways to bring back the square O, which stands `from` levels above the new upper group; every one is handed to `use`
      auto repairs = [&](int kind, int start, int m, int O, auto use) {
        for (auto& way : waysBetween(start, O, to, from))
          for (int Q : neighbours[O]) {
            if (!(enter >> Q & 1) || visits[Q] <= 0 || Q == 63 - O) continue;
            const int type = jumpType[O][Q];
            // Afterwards O is level with the upper group, or one below it: that one level is the upper group's next wait.
            // From 2 above, 2 levels bring both squares into the upper group; the same for 1 level if the groups are 1 apart.
            const bool level = fits(O, Q, label[Q] == 1, to);
            const int rest = kind3 ? (level ? from : 0) : level ? 1 : type == 2 ? 2 : 0;
            if (!rest) continue;
            Exchange x{kind, m, Q, (int)way.size() - 1, {}, 0};
            for (int i = 0; i < x.n; i++) x.path[i] = way[i + 1];
            x.rest = rest, x.from = from, x.to = to;
            use(x);
          }
      };
      auto plain = [&](int kind, int m, int exit) {
        Exchange x{kind, m, exit, 0, {}, 0};
        x.from = from, x.to = to;
        return x;
      };
      for (u64 t = walk & A; t; t &= t - 1) {
        const int P = __builtin_ctzll(t), O = 63 - P;
        if (lone >> P & 1) {
          for (int Q : neighbours[P])
            if ((walk >> Q & 1) && fits(P, Q, label[Q] == 0, to)) add(P, plain(LONE, 0, Q));
        } else if (label[O] >= 0 && visits[O] > 0 && !(H >> P & 1) && O != 63) {
          repairs(REPAIR, P, O, O, [&](const Exchange& x) { add(P, x); });
          if (delayed && !kind3)
            for (int Q : neighbours[P])
              if ((enter >> Q & 1) && visits[Q] > 0 && Q != O && fits(P, Q, label[Q] == 0, to)) add(P, plain(LATER, O, Q));
          if (delayed && shorter && !kind3)
            for (int Q : neighbours[P])
              if ((enter >> Q & 1) && visits[Q] > 0 && Q != O && fits(P, Q, label[Q] == 0, 1)) {
                Exchange x{SHORT, O, Q, 0, {}, 0};
                x.to = 1;
                add(P, x);
              }
        }
      }
      for (u64 t = H & ~out; t; t &= t - 1) {
        const int m = __builtin_ctzll(t), O = 63 - m;
        if (visits[m] <= 0 || label[m] < 0 || label[O] < 0) continue;
        auto before =
            [&](const Exchange& x) {  // squares from which the knight comes to m, which stands in the upper group
              for (int P : neighbours[m])
                if ((walk >> P & 1) && P != O && fits(P, m, label[P] == 0, from)) add(P, x);
            };
        if (current->minC[m] <= 200 && (label[m] == 0 || ((walk & ~lone) >> O & 1)))
          for (int Q : neighbours[m])
            if ((enter >> Q & 1) && Q != O && visits[Q] > 0 && fits(m, Q, label[Q] == 0, to)) before(plain(SIT, m, Q));
        if (delayed && shorter && !kind3 && current->minR[m] <= 200 && ((walk & ~H) >> O & 1) && O && visits[O] > 0)
          for (int Q : neighbours[m])
            if ((enter >> Q & 1) && visits[Q] > 0 && Q != O && fits(m, Q, label[Q] == 0, 1)) {
              Exchange x{SHORT_REVERSE, m, Q, 0, {}, 0};
              x.to = 1;
              before(x);
            }
        if (reversed && current->minR[m] <= 200 && ((walk & ~H) >> O & 1) && O && label[O] == 0 && visits[O] > 0)
        {
          repairs(REVERSE, m, m, O, before);
          if (delayed && !kind3)
            for (int Q : neighbours[m])
              if ((enter >> Q & 1) && visits[Q] > 0 && Q != O && fits(m, Q, label[Q] == 0, to)) before(plain(LATER_REVERSE, m, Q));
        }
      }
    }
  }

  // squares that still need a wait in the present part of the walk
  u64 needed(const Pos& s) const {
    if (!s.swapped) return need0 & ~s.w0;
    return (need1 | (s.w0 & both)) & ~s.w1 & ~(s.gone >= 0 ? 1ULL << s.gone : 0);
  }

  float scoreOf(const Pos& s) const {
    const Weights& w = weights;
    const u64 B = walk & ~A, gone = s.gone >= 0 ? 1ULL << s.gone : 0, two = s.v1 & enter & ~gone;
    const u64 open = (s.v0 | s.v1) & enter & ~gone, one = s.v0 & enter & ~gone;
    float r = s.value + (s.swapped ? w.upper1 : w.upper0) * (PC(one & A) + 2 * PC(two & A)) +
              (s.swapped ? w.lower1 : w.lower0) * (PC(one & B) + 2 * PC(two & B));
    if (!s.swapped) r += swapAhead;
    const u64 m = needed(s), later = s.swapped ? 0 : need1 | (s.w0 & both);
    auto neighboursOf = [&](int q) { return PC(open & around(q, STEP1[q] | STEP2[q])); };
    for (u64 t = m; t; t &= t - 1) {
      int q = __builtin_ctzll(t);
      bool here = q == s.pos;
      if (!(open >> q & 1) && !(here && !s.waited)) {
        r -= WRONG;
        continue;
      }
      int n = neighboursOf(q) + here;
      r -= n ? w.hard / n : w.dead;
    }
    r -= WRONG * PC(later & ~open);
    if (w.later > 0)
      for (u64 t = later & open; t; t &= t - 1) {
        int n = neighboursOf(__builtin_ctzll(t));
        r -= n ? w.later / n : w.dead;
      }
    if (w.unbalanced > 0) {  // the two kinds of waits alternate
      const u64 upper = s.swapped ? B : A;
      int d = PC(m & upper) - PC(m & ~upper) - (s.offset == 2);
      if (d > 0 || d < -1) {
        u64 spare = s.swapped ? free1 & ~s.w1 & open : (free0 | both) & ~s.w0 & open;
        int lack = d > 0 ? d : -d - 1, have = PC(spare & (d > 0 ? ~upper : upper)) + PC(lone & open);
        r -= w.unbalancedMild * lack + w.unbalanced * max(0, lack - have);
      }
    }
    if (w.mobility > 0) r += w.mobility * min(4, neighboursOf(s.pos));
    return r - w.single * PC(open & ~two) - w.needed * PC(m);
  }

  int rowOf(const Pos& s, int q) const {
    int t = type[q];
    if (q == twin[0] || q == twin[1])
      if (flips(s) >> (q == twin[1]) & 1) t = (t + 7) % 14;
    return WalkNet::row(q, t, left(s, q), s.w0 >> q & 1, s.w1 >> q & 1, s.swapped);
  }
  void sumOf(const Pos& s, float* a) const {
    memcpy(a, net->b1, sizeof net->b1);
    u64 gone = s.gone >= 0 ? 1ULL << s.gone : 0;
    for (u64 t = enter & ~gone; t; t &= t - 1) net->add(a, rowOf(s, __builtin_ctzll(t)));
    net->add(a, WalkNet::place(s.pos, s.offset, s.swapped, s.waited));
    if (s.stray) net->add(a, WalkNet::stray(s.strayAt, s.stray));
  }
  // what the score adds to the network: the exchange still to come, or the detour to a square left behind
  float known(const Pos& s) const { return (s.swapped ? 0 : swapAhead) - (s.stray ? 15 : 0); }
  float learned(const Pos& s) {  // `parent` is the position it comes from, parentSum its sum
    alignas(64) float a[WalkNet::D1];
    if (s.swapped != parent.swapped)
      sumOf(s, a);
    else {
      memcpy(a, parentSum, sizeof a);
      u64 d = ((s.v0 ^ parent.v0) | (s.v1 ^ parent.v1) | (s.w0 ^ parent.w0) | (s.w1 ^ parent.w1)) & enter;
      if (twin[0] >= 0 && (d & (1ULL << twin[0] | 1ULL << twin[1]))) d |= 1ULL << twin[0] | 1ULL << twin[1];
      if (s.gone >= 0) d &= ~(1ULL << s.gone);
      for (; d; d &= d - 1) {
        int q = __builtin_ctzll(d);
        net->sub(a, rowOf(parent, q));
        net->add(a, rowOf(s, q));
      }
      net->sub(a, WalkNet::place(parent.pos, parent.offset, parent.swapped, parent.waited));
      net->add(a, WalkNet::place(s.pos, s.offset, s.swapped, s.waited));
      if (s.stray != parent.stray) {
        if (parent.stray) net->sub(a, WalkNet::stray(parent.strayAt, parent.stray));
        if (s.stray) net->add(a, WalkNet::stray(s.strayAt, s.stray));
      }
    }
    return s.value + known(s) + net->out(a);
  }

  void push(Pos& t, const Act& a, int parent) {
    t.parent = parent;
    t.act = acts.size();
    t.score = net ? learned(t) : scoreOf(t);
    if (weights.noise > 0) {
      rng(noiseState);
      t.score += weights.noise * (float)((noiseState >> 40) * (1.0 / (1 << 24)));
    }
    acts.push_back(a);
    next.push_back(t);
  }

  void tryEnd(const Pos& s, const Path& p, int at, int index, int level, const vector<int>& firsts) {
    // from 2 above the other group the first sit of the dance is a level longer
    const u64 gone = s.gone >= 0 ? 1ULL << s.gone : 0;
    u64 missing = (need1 | (s.w0 & both)) & ~s.w1 & ~gone;
    double value = s.value - WRONG * (PC(missing) + PC(need0 & ~s.w0)) - fixedLoss + (s.offset == 2 ? gain[1] : 0);
    if (value <= best) return;
    for (int f : firsts) {
      const int P = 63 - f, m = 63 - s.gone;
      double x = value - current->cost0[f];
      if (s.kind == REPAIR && (H >> m & 1)) x = value + current->minR[m] - current->costR[f][m];
      if (s.kind == SIT) x = value + current->minC[m] - current->costC[f][m];
      if (x <= best || (s.kind == SIT && m == f)) continue;
      int g = label[f];  // is f in the upper group by now?
      if ((walk & ~lone) >> P & 1) {
        if (s.w0 >> P & 1) g = 0;
        if ((s.w1 >> P & 1) || (s.gone == P && s.kind == REPAIR)) g = 1;
      }
      if (g != 1) continue;
      best = x;
      bestLevel = level;
      bestIndex = index;
      bestAct = acts.size();
      Act a{p.n, END, {}, f};
      memcpy(a.q, p.q, sizeof a.q);
      acts.push_back(a);
    }
  }

  void expand(const Pos s, int index, int level) {
    const Weights& w = weights;
    if (net) {
      parent = s;
      sumOf(s, parentSum);
    }
    const int c = flips(s);
    const u64 flipped = flippedSquares(c), label0 = groupA[c];
    const u64 gone = s.gone >= 0 ? 1ULL << s.gone : 0, upper = s.swapped ? walk & ~label0 : label0;
    // squares where a wait is useful now
    u64 ok;
    if (!s.swapped)
      ok = ((need0 | free0 | both) & ~s.w0) | lone;
    else {
      ok = ((need1 | (s.w0 & both) | free1) & ~s.w1) | lone;
      for (u64 t = ok & free1 & ~(s.w0 & free0); t; t &= t - 1)  // the opposite must be in the lower group
        if (label[63 - __builtin_ctzll(t)] == 1) ok &= ~(t & -t);
    }
    ok &= (s.offset == 2 ? upper : walk & ~upper) & ~gone;
    u64 fetch = 0;  // squares next to the one left behind
    if (s.stray) {
      const u64 one = STEP1[s.strayAt], two = STEP2[s.strayAt];
      if (s.offset == 2 && s.stray == 2) fetch = one & upper, ok = 0;  // one more wait would lift it out of reach
      if (s.offset == 2 && s.stray == 1 && s.mid) fetch = two & upper;  // without a wait since: see REPAIR
      if (s.offset == 1 && s.stray == 1) fetch = (two & upper) | (one & walk & ~upper);
      fetch &= ~gone;
    }
    if (!s.swapped)
      ok &= ~both | s.v1 | (s.waited ? 0 : (1ULL << s.pos) & s.v0);  // such a square needs another visit later
    // where the knight can go without waiting, all short paths, the cheapest ones for every square of interest
    const u64* go = reach[c][s.offset - 1];
    const u64 open = (s.v0 | s.v1) & ~gone & (s.act < 0 ? ~between : ~0ULL), last = s.v0 & ~s.v1;
    const u64 need = (needed(s) | (s.swapped ? 0 : need1)) & last, other = last & ~need;
    const bool stop = !s.stray && (s.offset == 1 || (wide && !s.mid));  // the groups may swap, or the dance begin
    u64 swaps = !s.swapped && stop ? canSwap[s.offset - 1] & ~flipped : 0, ends = s.swapped && stop ? canEnd[s.offset - 1] : 0;
    const auto &endsAt = s.offset == 2 ? endAt2 : endAt;
    const auto &endsFlipped = s.offset == 2 ? endFlipped2 : endFlipped;
    if (ends && c) {
      ends &= ~flipped;
      for (int i = 0; i < 2; i++)
        if ((c >> i & 1) && !endsFlipped[i].empty()) ends |= 1ULL << twin[i];
    }
    const u64 goals = ok | swaps | ends | fetch;
    const int most = net ? WALK_PATHS : min(WALK_PATHS, w.paths);
    u64 found = 0;
    auto arrive = [&](const Path& p, int at) {
      const u64 b = 1ULL << at;
      if (!(found & b)) {
        found |= b;
        ways[at].n = 0;
      }
      Ways& list = ways[at];
      int k = list.n;
      if (k == most) {
        if (p.cost >= list.p[k - 1].cost) return;
        k--;
      } else
        list.n++;
      for (; k > 0 && list.p[k - 1].cost > p.cost; k--) list.p[k] = list.p[k - 1];
      list.p[k] = p;
    };
    auto walkOn = [&](auto& self, const Path& p, int at, u64 av, int deepest) -> void {
      const bool leaf = p.n + 1 == deepest;
      for (u64 to = go[at] & av & (leaf ? goals : ~0ULL); to; to &= to - 1) {
        const int Q = __builtin_ctzll(to);
        const u64 b = to & -to;
        Path r = p;
        r.q[r.n++] = Q;
        r.cost += need & b ? 1 + w.lastVisit : other & b ? 1 + w.anyLast : 1;
        if (goals & b) arrive(r, Q);
        if (!leaf) self(self, r, Q, last & b ? av & ~b : av, deepest);
      }
    };
    const Path here{0, {}, 0};
    if (!s.waited && (ok | ends) >> s.pos & 1) arrive(here, s.pos);
    walkOn(walkOn, here, s.pos, open, WALK_JUMPS);
    // longer paths only to squares that must still get a wait and were not reached; `via` leaves out hopeless detours
    for (int length = WALK_JUMPS + 1; length <= w.longest; length++) {
      const u64 missing = needed(s) & ok & ~found;
      if (!missing) break;
      u64 via[8];
      via[length] = missing;
      for (int k = length - 1; k > 0; k--) {
        via[k] = 0;
        for (u64 t = via[k + 1]; t; t &= t - 1) via[k] |= go[__builtin_ctzll(t)];
      }
      auto far = [&](auto& self, const Path& p, int at, u64 av) -> void {
        const int n = p.n + 1;
        for (u64 to = go[at] & av & via[n]; to; to &= to - 1) {
          const int Q = __builtin_ctzll(to);
          const u64 b = to & -to;
          Path r = p;
          r.q[r.n++] = Q;
          r.cost += need & b ? 1 + w.lastVisit : other & b ? 1 + w.anyLast : 1;
          if (n == length)
            arrive(r, Q);
          else
            self(self, r, Q, last & b ? av & ~b : av);
        }
      };
      far(far, here, s.pos, open);
    }
    for (u64 t = found & ends; t; t &= t - 1) {
      const int at = __builtin_ctzll(t);
      tryEnd(s, ways[at].p[0], at, index, level, flipped >> at & 1 ? endsFlipped[at == twin[1]] : endsAt[at]);
    }
    auto follow = [](Pos& u, const Path& p) {
      for (int k = 0; k < p.n; k++) useVisit(u.v0, u.v1, p.q[k]);
    };
    for (u64 t = found & ok; t; t &= t - 1) {
      int Q = __builtin_ctzll(t);
      for (int k = 0; k < ways[Q].n; k++) {
        const Path& p = ways[Q].p[k];
        Pos u = s;
        follow(u, p);
        (u.swapped ? u.w1 : u.w0) |= 1ULL << Q;
        u.value += gain[u.swapped];
        u.pos = Q;
        u.offset = 3 - s.offset;
        u.waited = 1;
        u.mid = s.offset == 1 && !(lone >> Q & 1);
        if (s.stray && s.offset == 2) u.stray = s.stray + 1;
        Act a{p.n, WAIT, {}, 0};
        memcpy(a.q, p.q, sizeof a.q);
        push(u, a, index);
      }
    }
    for (u64 t = found & fetch; t; t &= t - 1) {
      const int at = __builtin_ctzll(t), O = s.strayAt;
      for (int k = 0; k < ways[at].n; k++) {
        const Path& p = ways[at].p[k];
        Pos b = s;
        follow(b, p);
        if (!left(b, O)) continue;
        useVisit(b.v0, b.v1, O);
        const u64 lower = walk & ~upper, open2 = enter & (b.v0 | b.v1) & ~gone & ~(1ULL << (63 - O));
        // levels to wait there; with 2 levels from 1 above, the square itself ends up between the groups
        for (int down = s.stray; down <= (s.offset == 2 && s.stray == 1 ? 2 : s.stray); down++) {
          u64 e = down > s.stray ? STEP2[O] : (KNIGHT[O] & upper) | ((s.offset == 2 ? STEP1[O] : STEP2[O]) & lower);
          for (e &= open2; e; e &= e - 1) {
            Pos u = b;
            const int Q = __builtin_ctzll(e);
            useVisit(u.v0, u.v1, Q);
            u.value += down;
            u.pos = Q, u.waited = 0, u.stray = 0, u.strayAt = -1;
            if (s.offset == 2 && s.stray == 1) u.mid = 1;
            Act a{p.n, FETCH, {}, (O * 64 + Q) * 4 + down};
            memcpy(a.q, p.q, sizeof a.q);
            push(u, a, index);
          }
        }
      }
    }
    for (u64 t = found & swaps; t; t &= t - 1) {
      int P = __builtin_ctzll(t);
      const Path& way = ways[P].p[ways[P].p[0].n == 0 && ways[P].n > 1 ? 1 : 0];  // not without a jump
      if (way.n == 0) continue;
      Pos b = s;
      follow(b, way);
      for (int k = 0; k < (int)exchanges[P].size(); k++) {
        const Exchange& x = exchanges[P][k];
        if (x.from != s.offset) continue;
        Pos u = b;
        const bool waited = s.w0 >> P & 1;
        if (x.squares & flipped) continue;
        if (x.kind == REPAIR) {
          if (label[x.m] != 0 && !waited) continue;
          if (!((need1 | free1) >> P & 1) && !((both >> P & 1) && waited)) continue;
          bool legal = true;
          for (int i = 0; i < x.n && legal; i++) {
            legal = left(u, x.path[i]) > 0;
            if (legal) useVisit(u.v0, u.v1, x.path[i]);
          }
          if (!legal || !left(u, x.m)) continue;
          useVisit(u.v0, u.v1, x.m);
          u.gone = P;
          u.value -= repairLoss(x.m);
        } else if (x.kind == LATER) {
          if (label[x.m] != 0 && !waited) continue;
          if (!((need1 | free1) >> P & 1) && !((both >> P & 1) && waited)) continue;
          if (!left(u, x.m)) continue;
          u.gone = P, u.stray = 1, u.strayAt = x.m;
          u.value -= repairLoss(x.m);
        } else if (x.kind == SHORT) {
          const bool above = label[x.m] == 0 || waited;  // the opposite stands in the group that sinks
          if (above ? !((need1 | free1) >> P & 1) && !((both >> P & 1) && waited) : !((both | free0 | free1) >> P & 1)) continue;
          if (!left(u, x.m)) continue;
          u.gone = P, u.stray = above ? 1 : 2, u.strayAt = x.m;
          u.value -= repairLoss(x.m);
        } else if (x.kind == LATER_REVERSE || x.kind == SHORT_REVERSE) {
          const int O = 63 - x.m;
          if ((label[x.m] != 0 && !(s.w0 >> O & 1)) || !left(u, x.m) || !left(u, O)) continue;
          if (!((need1 | free1) >> O & 1) && !((both >> O & 1) && (s.w0 >> O & 1))) continue;
          useVisit(u.v0, u.v1, x.m);
          u.gone = O, u.stray = x.kind == SHORT_REVERSE && label[O] == 1 ? 2 : 1, u.strayAt = O;
          u.value -= repairLoss(x.m);
        } else if (x.kind == SIT) {
          int opp = 63 - x.m;
          if ((label[x.m] != 0 && !(s.w0 >> opp & 1)) || !left(u, x.m)) continue;
          useVisit(u.v0, u.v1, x.m);
          u.gone = opp;
          u.value -= current->minC[x.m] + ((both | need1) >> opp & 1 ? WRONG : 0);
        }
        if (x.kind == REVERSE) {
          const int O = 63 - x.m;
          if ((label[x.m] != 0 && !(s.w0 >> O & 1)) || !left(u, x.m) || !left(u, O)) continue;
          if (!((need1 | free1) >> O & 1) && !((both >> O & 1) && (s.w0 >> O & 1))) continue;
          useVisit(u.v0, u.v1, x.m);
          bool legal = true;
          for (int i = 0; i < x.n && legal; i++) {
            legal = left(u, x.path[i]) > 0;
            if (legal) useVisit(u.v0, u.v1, x.path[i]);
          }
          if (!legal || !left(u, O)) continue;
          useVisit(u.v0, u.v1, O);
          u.gone = O;
          u.value -= repairLoss(x.m);
        }
        if (!left(u, x.exit) || x.exit == u.gone) continue;
        useVisit(u.v0, u.v1, x.exit);
        u.value += x.gain + (x.from + x.to - 3) * PC(s.w0);
        u.pos = x.exit;
        u.swapped = 1;
        u.offset = x.to;
        u.mid = x.from == 1 && x.to == 2 && x.rest;
        u.waited = 0;
        u.kind = x.kind == LONE || x.kind == SIT ? x.kind : REPAIR;
        Act a{way.n, EXCHANGE, {}, P * LIST + k};
        memcpy(a.q, way.q, sizeof a.q);
        push(u, a, index);
      }
    }
  }
};
