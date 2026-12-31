// The walk with any number of exchanges. Same task as walk.h: from a position where all points stand on two levels to the first sit of the dance.
//
// Rules of the walk, counted from the upper group (level 0); the lower group stands 1 or 2 below it ("offset"):
//   wait of the lower group (offset 1): it sinks 1 level. The knight's opposite must have stood there; it stays behind between the groups.
//   wait of the upper group (offset 2): it sinks 1 level and picks that square up. The knight's opposite must stand in the lower group; it rises into
//       the upper one. So every wait moves the opposite square from the lower to the upper group, and the two kinds alternate.
//   exchange (offset 1): the upper group sinks 3 levels and is then 2 below the other one, or 2 levels and is then 1 below it. The opposite O of the
//       knight's square P is left behind above the new upper group: 1 level if it stood in the group that sinks, 2 if it stood in the other one
//       (only possible with 2 levels).
//   exchange (offset 2, nothing between the groups): 4 or 3 levels. O can be fetched only after 4 levels and if it stood in the group that sinks.
//       After an exchange that leaves no stray the knight may go straight to a dance square of the other group for the next exchange. So a few waits of
//       the dance can be made in the middle of the walk, a2 a3 a2 a3 for example; an even number of them does not turn the groups over.
//   piece of the dance (offset 1 or 2, nothing between the groups): the knight goes back and forth between two neighbouring dance squares A (upper group)
//       and B (lower group), one to three times each, and then walks on. Their opposites are given up. The groups keep their places. Meant for the first pair
//       of a path; the final dance may then begin on the third square of the path, or later.
//   The dance may also begin at offset 2, if nothing stands between the groups. Its first wait then has 4 levels instead of 3.
//   fetch: a wait on O brings O and P both into the upper group. That needs heights of the pair that add up to 0 or less: offset 2 with O 1 or 2
//       above, offset 1 with O 1 above. Every wait of the upper group lifts O by one more level.
// Between two waits the knight makes up to three jumps without a wait, more only to squares that must get one.
//
// Two squares left behind on one level (`extra`, 2026-12-30; the general search had found both kinds, see METHODS.md; WALK_SINGLE=1 in the environment switches them off):
//   leave (offset 2, before an exchange): the upper group sinks 1 level although the knight's opposite O stands there too. O stays behind 1 level above it. At once an exchange must follow, by 2
//       levels, on a square A whose opposite stands in the lower group: that one rises to the level of O. A wait on either of them brings both down.
//   joining (offset 1, a square is left behind 1 level above the upper group): a wait of the lower group whose opposite stands in the UPPER group lifts that one to the same level.
//
// The walk may also begin before all points are gathered: `above` is a set of points that stand together 1 or 2 levels above the upper group (`high`). A
// wait on one of them brings the whole set down; the opposite square, which must stand in the lower group, rises like in any other wait.
//
// Points may also still stand below the lower group (`deep`, at most 12, each with its own depth). They need no visit: the groups sink towards them and take
// them along. As long as the opposite of a square is such a point, a wait on that square is always possible: the point only rises by a level.
//
// Gifts (WALK_GIFT=30 in the environment): every square off the dance that has been used may be visited once more than there are visits, for so many minutes.
// Such a walk is not legal. But a search that may buy visits sees how much is missing for a walk with more waits, and can make it less.
//
// `more` exchanges are still to come. A dance square ends in the right group or not; that needs a wait on its opposite if its present group, turned over
// `more` times, is the wrong one. One wait is always enough while an exchange is still to come.
#pragma once
#include "families.h"
#include "walknet2.h"
#include "toll.h"

struct Walk2 {
  struct Pos {
    u64 v0, v1;  // visits left
    u64 y;       // squares of the group that was the lower one at the start; the square between the groups and a stray count where they go next
    u64 lost;    // squares given up at an exchange: out of play
    float value, score;  // value: minutes so far, with average sizes of the groups, minus the visits taken from the dance
    int parent, act;
    int8_t pos, offset, more, waited;
    int8_t mids, midAt;       // squares between the groups; one the knight could otherwise use (or -1)
    int8_t stray, strayAt;    // square left behind by an exchange: levels above the upper group (0: none), square
    int8_t up;                // the upper group is the one of `y`
    static constexpr int DEEP = 12;
    int8_t depth[DEEP];       // of the points below the lower group, 0: joined a group (see deepAt)
    int8_t high;              // levels of the set `above` over the upper group; 0: gathered; -1: it stands between the groups
    int8_t gifts;             // visits bought
    u64 did, late;            // open groups (see `openGroups`): squares opposite which nothing is open any more; squares where the wait after the exchange settled it
    u64 extra;                // more squares left behind on the level of `strayAt`; the wait there fetches them too
    int8_t fresh;             // 1: the square left behind waits for the exchange that must follow (LEAVE)
    int8_t after;             // waits since a pair of the dance was played early (families.h, addPairs), and one more; 0: not yet
  };
  static inline float gift = getenv("WALK_GIFT") ? atof(getenv("WALK_GIFT")) : 0;  // price of a visit that is not there, see above
  static inline int mostGifts = getenv("WALK_GIFTS") ? atoi(getenv("WALK_GIFTS")) : 4;
  u64 bonus = 0;    // squares whose last visit is one of those
  const float (*viewStep)[4] = nullptr;    // what the network is told about these prices, if that should be something else
  const float (*visitStep)[4] = nullptr;   // instead of visitPrice: minutes for the next visit, by the number of visits left
  float priceFor(int q, int visits) const { return visitStep ? visitStep[q][visits] : visitPrice[q]; }
  const float* visitPrice = nullptr;   // minutes for every visit of a square, to get walks that spare certain squares (plans/join.cpp); then `best` is less these prices
  // Open groups (plans/patterns.cpp): in which group a dance square stands at the start may be left open. A wait lifts the opposite point from the lower group to the upper one, so with one
  // exchange a square that must end low needs no wait opposite it if it starts up, and one before the exchange if it starts low; one that must end up needs none (or two) if it starts low,
  // and one after the exchange if it starts up. `openOpposite`: squares off the dance whose opposite is open; the caller lets those opposites start where no wait is needed. The wait
  // that settles the other start costs waitPrice (what that start costs the way more).
  bool openGroups = false;
  struct Losses2 { float cost0[64]; };
  u64 openOpposite = 0, opt1 = 0, opt2 = 0;   // opt1: their opposites must end low, opt2: up
  const float* waitPrice = nullptr;
  const float* entryPrice = nullptr;          // the walk may begin on any square with a price below 1e8
  // Dance squares on which the groups may be exchanged start in both groups, one start for each case. startLow: minutes for a dance square that starts in the lower group.
  u64 doubled = 0;
  const float* startLow = nullptr;
  u64 optional(const Pos& s) const { return (s.more & 1 ? opt1 : opt2) & ~s.did; }
  // first groups of the open squares after such a walk: those of them that start in the lower group
  bool priced = false;             // then the network's rows for these prices are in
  vector<float> mixedRows;         // here
  void addRow(float* a, int r) const { addTo(a, (priced ? mixedRows.data() : net->rows.data()) + (size_t)r * WalkNet2::D1, WalkNet2::D1); }
  void subRow(float* a, int r) const { subFrom(a, (priced ? mixedRows.data() : net->rows.data()) + (size_t)r * WalkNet2::D1, WalkNet2::D1); }
  int gifts = 0;    // bought by the best walk
  static inline int waitsAfter = getenv("WALK_AFTER") ? atoi(getenv("WALK_AFTER")) : 0;   // so many waits must follow an early pair; without that it is often just the beginning of the dance
  enum { WAIT = 0, EXCHANGE = 1, END = 2, FETCH = 3, PIECE = 4, LEAVE = 5 };
  static inline bool doubles = !getenv("WALK_SINGLE");
  static inline int exchangeWays = getenv("WALK_EXWAYS") ? atoi(getenv("WALK_EXWAYS")) : 3;   // so many ways to the square of an exchange
  struct Act {
    int8_t n, kind, q[5];  // jumps without a wait, then the act
    int8_t at, levels, exit, b = 0, times = 0, last = 0;  // PIECE: `at` and `b`, `times` each, first and last wait of `levels` and `last` levels; EXCHANGE: on `at` (one jump further if it is a dance square), then to `exit`; FETCH: on `at`; END: the first dance square
  };
  struct Path { int8_t n, q[5]; float cost; };

  double best;   // minutes of the walk minus the losses of the dance, or -1e9
  struct End { double value; int level, index, act, family = -1; };   // family: one of `alsoEnds`, -1: that of setup()
  vector<End>* allEnds = nullptr;  // if set, it gets every complete walk that is not more than `within` minutes below the best so far
  float within = 20;
  // Other endings for the same walks: families without hops whose dance squares have to stand in the same groups. One search serves them all; an ending over g8 or h7 needs a visit there that is
  // still left at the end, and that square in the group of the last one. To be set before setup(). With prices the visit is paid in the value of the ending.
  vector<int> alsoEnds;
  // Limits for groups of squares: the whole walk with its dance may visit them at most so often together. To be set before setup().
  struct Cap { u64 squares; int most, floor = 0; };   // floor: visits that must be left on them
  vector<Cap> caps;
  Toll* toll = nullptr;   // prices of groups of squares (plans/patterns.cpp): what the walk will probably pay counts in the score, not in the value
  int nowLevel = 0;
  vector<int> carried;   // children that stay because of `seeds`, in the order of their places in the next beam
  bool within_(u64 v0, u64 v1, int via = -1) const { for (auto& c : caps) if (PC(v0 & c.squares) + 2 * PC(v1 & c.squares) - (via >= 0 && c.squares >> via & 1) < c.floor) return false; return true; }
  bool playable = false;  // false: `best` leaves dance squares in the wrong group (WRONG minutes off for each), so it only says how good the board may be
  int first;     // square of the first sit, set by steps()
  float loss;    // smallest loss of a dance if the walk cost no dance visit
  int jumps = BoardLimits::read("WALK_JUMPS", 3), paths = BoardLimits::read("WALK_PATHS", 3), longest = max(5, jumps);
  float noise = 0;  // random part of the score
  // Positions kept with the same groups. Measured on 240 boards that no network had selected (lab/walkvar.cpp): with 2 to 5, as in walk.h, width 300 missed
  // 31 minutes on average and width 3,000 still 17; with this many it is 13 and 2.5.
  int alike = 0;  // 0: alikeFor(width)
  static int alikeFor(int width) { return 8 + width / 60; }
  static inline bool chains = !getenv("WALK_NOCHAINS");  // exchanges and the start of the dance at offset 2
  static inline int pieces = getenv("WALK_PIECES") ? atoi(getenv("WALK_PIECES")) : 1;  // 0: no pieces of the dance in the walk
  static inline float pieceLoss = getenv("WALK_PIECELOSS") ? atof(getenv("WALK_PIECELOSS")) : 45;  // most minutes a piece may lose against the dance
  static inline int mostLost = getenv("WALK_LOST") ? atoi(getenv("WALK_LOST")) : 3;  // squares that may be given up in one walk
  static inline u64 swapOn = getenv("WALK_SWAPON") ? strtoull(getenv("WALK_SWAPON"), nullptr, 16) : ~0ULL;  // squares on which an exchange may be made
  const WalkNet2* net = nullptr;

  struct Also { int family; const Families::Family* f; float loss; };
  vector<Also> also;
  unordered_map<u64, Losses2> alsoCache;   // for all other endings; it outlives setup()
  Losses2& lossesOf(Also& a, u64 v0, u64 v1, u64 lost) {
    const u64 x = v0 & H & play, y = v1 & H & play, key = mixKey(x, y, mixKey(lost, 77 + ((u64)a.family << 8), out0));
    auto it = alsoCache.find(key);
    if (it != alsoCache.end()) return it->second;
    if (alsoCache.size() > 60000) alsoCache.clear();
    Losses2& c = alsoCache[key];
    fill(c.cost0, c.cost0 + 64, 1e9f);
    int8_t n[64];
    for (int i = 0; i < 64; i++) n[i] = (x >> i & 1) + 2 * (y >> i & 1);
    for (int i = a.f->from; i < a.f->from + a.f->few; i++) {
      const auto& p = all->paths[i];
      float at[4];
      Families::suffixLoss(p, n, out0 | lost, a.f->end, at);
      for (int j = 0; j < 4; j++) c.cost0[p.p[2 * j]] = min(c.cost0[p.p[2 * j]], at[j]);
    }
    return c;
  }
  // vis: visits left without the current stay; out: points out of play; keep: squares where a visit must be left for the dance, or null
  bool setup(const Families& F, int family, const int16_t* z, int up, int low, int pos, const int* vis, u64 out, float maxLoss, const Families::Family::Pass* keep = nullptr, u64 set = 0) {
    fam = &F.list[family], all = &F, pass = keep;
    priced = visitPrice || visitStep;
    if (priced && net) {
      float with[64];
      if (openGroups) for (int i = 0; i < 64; i++) with[i] = (visitStep ? 0 : visitPrice[i]) + (openOpposite >> i & 1 && waitPrice ? waitPrice[i] : 0);
      net->mixed(visitPrice, ~fam->squares & ~(1ULL << 63), mixedRows, openGroups ? with : nullptr, viewStep ? viewStep : visitStep);
    }
    ready = false, bonus = 0;
    if (z[pos] != up && z[pos] != low) return false;
    H = fam->squares, p0 = pos, offset0 = up - low, start = 0, play = between = 0;
    memset(&s0, 0, sizeof s0);
    s0.parent = s0.act = s0.midAt = s0.strayAt = -1;
    above = set, deepCount = 0;
    memset(deepOf, -1, sizeof deepOf);
    if (above) s0.high = z[__builtin_ctzll(above)] - up;
    for (int i = 0; i < 64; i++) {
      if (z[i] > up && !(above >> i & 1)) continue;
      play |= 1ULL << i;
      if (z[i] < low) {
        if (deepCount == Pos::DEEP || low - z[i] > 100 || i == 63) return false;
        deepAt[deepCount] = i, deepOf[i] = deepCount, s0.depth[deepCount++] = low - z[i];
      }
      if (z[i] <= low) s0.y |= 1ULL << i;
      if (offset0 == 2 && z[i] == low + 1) between |= 1ULL << i;
      if (i == fam->via && vis[i] < 1) return false;  // the last step of the tour needs it
      int v = max(0, min(3, vis[i] - (keep ? (int)count(keep->q, keep->q + 4, i) : 0) - (i == fam->via)));
      if (gift > 0 && v < 3 && i > 0 && i < 63 && !(H >> i & 1)) v++, bonus |= 1ULL << i;
      if (v & 1) s0.v0 |= 1ULL << i;
      if (v & 2) s0.v1 |= 1ULL << i;
    }
    out0 = out;
    const int low1 = Families::lowerColour(*fam);
    topNow = 0;
    if (fam->free) for (int O = 1; O < 63; O++) if ((H >> O & 1) && (((O % 8 + O / 8) & 1) != low1) != (fam->flip >> O & 1)) topNow |= 1ULL << (63 - O);
    const Losses& L = losses(s0.v0, s0.v1, 0);
    loss = L.loss;
    if (loss > maxLoss) return false;
    limited = top = 0;  // bit P: the opposite of P must end in a certain group / in the upper one
    for (int O = 1; O < 64; O++) {
      if (!(play >> O & 1)) continue;
      const int want = O == 63 ? (fam->end == 3 ? -1 : !fam->lastUp) : H >> O & 1 ? (((O % 8 + O / 8) & 1) != low1) != (fam->flip >> O & 1) : O == fam->via ? (int)fam->lastUp : -1;
      if (want >= 0) limited |= 1ULL << (63 - O);
      if (want == 1) top |= 1ULL << (63 - O);
    }
    opt1 = openGroups ? openOpposite & limited & ~top : 0, opt2 = openGroups ? openOpposite & limited & top : 0;
    if (toll) for (int c = 0; c < toll->n; c++) {
      const u64 A = toll->squares[c];
      toll->all[c] = PC(s0.v0 & A & ~H) + 2 * PC(s0.v1 & A & ~H);
      int aside = 0;   // visits of the dance itself
      if (keep) for (int k = 0; k < 4; k++) aside += keep->q[k] >= 0 && A >> keep->q[k] & 1;
      if (fam->via > 0) aside += A >> fam->via & 1;
      if (H >> 62 & 1) aside += A >> 62 & 1 && vis[62] > 0;
      toll->aside[c] = aside;
    }
    for (auto& c : caps) {
      int aside = 0;   // visits of the dance itself: for hops and the last step
      if (keep) for (int k = 0; k < 4; k++) aside += keep->q[k] >= 0 && c.squares >> keep->q[k] & 1;
      if (fam->via > 0) aside += c.squares >> fam->via & 1;
      if (H >> 62 & 1) aside += c.squares >> 62 & 1 && vis[62] > 0;   // g8 as a square of the dance
      c.floor = PC(s0.v0 & c.squares & ~H) + 2 * PC(s0.v1 & c.squares & ~H) - (c.most - aside);
      if (c.squares & H) c.squares &= ~H;
      if (c.most < aside) return false;
    }
    also.clear();
    for (int k : alsoEnds) {
      const auto& f = F.list[k];
      if (f.squares != H || f.breaks || f.lastUp != fam->lastUp || Families::lowerColour(f) != low1 || k == family) continue;
      if (f.via > 0 && f.via != fam->via && (!(play >> f.via & 1) || !((s0.v0 | s0.v1) >> f.via & 1))) continue;   // with the same square as the first family its visit is put aside already
      also.push_back({k, &f, 0});
      int8_t n[64];
      for (int i = 0; i < 64; i++) n[i] = play >> i & 1 && H >> i & 1 ? (int)(s0.v0 >> i & 1) + 2 * (int)(s0.v1 >> i & 1) : 0;
      float least = 1e9;
      for (int i = f.from; i < f.from + f.few; i++) { float at[4]; Families::suffixLoss(F.paths[i], n, out0, f.end, at); least = min(least, at[0]); }
      also.back().loss = least;
    }
    half = (PC(play) - 1) / 2.f, sizes[1] = PC(s0.y) - 1 - deepCount / 2, sizes[0] = PC(play) - PC(s0.y) - 1;
    enter = play & (s0.v0 | s0.v1) & ~H & ~(1ULL << 63);
    lone = rev64(~play);
    starts = 0, pairCount = 0;
    if (fam->free) starts = H & rev64(top) & play;
    else {
      int8_t n[64];
      for (int i = 0; i < 64; i++) n[i] = play >> i & 1 ? (int)(s0.v0 >> i & 1) + 2 * (int)(s0.v1 >> i & 1) : 0;
      u64 known[64] = {};
      for (int i = fam->from; i < fam->from + fam->few; i++) {
        const int k = i - fam->from;
        if (pass && !(pass->paths[k / 64] >> k % 64 & 1)) continue;
        const auto& x = F.paths[i];
        float at[4];
        Families::suffixLoss(x, n, out0, fam->end, at);
        if (at[0] > loss + 250) continue;
        for (int j = 0; j < 7; j += 2) if (j == 0 || x.cut[0] < 0 || j <= x.cut[0]) starts |= 1ULL << x.p[j];
        if (at[0] < loss + 80 && x.cut[0] != 0 && !(known[x.p[0]] >> x.p[1] & 1) && pairCount + 2 <= 32) {
          known[x.p[0]] |= 1ULL << x.p[1], known[x.p[1]] |= 1ULL << x.p[0];
          pairs[pairCount][0] = x.p[0], pairs[pairCount++][1] = x.p[1], pairs[pairCount][0] = x.p[1], pairs[pairCount++][1] = x.p[0];
        }
      }
    }
    for (auto& a : also) {
      int8_t n[64];
      for (int i = 0; i < 64; i++) n[i] = play >> i & 1 ? (int)(s0.v0 >> i & 1) + 2 * (int)(s0.v1 >> i & 1) : 0;
      for (int i = a.f->from; i < a.f->from + a.f->few; i++) { float at[4]; Families::suffixLoss(F.paths[i], n, out0, a.f->end, at); if (at[0] <= a.loss + 250) for (int j = 0; j < 7; j += 2) starts |= 1ULL << F.paths[i].p[j]; }
    }
    if (fam->pairA >= 0) pairCount = 1, pairs[0][0] = fam->pairA, pairs[0][1] = fam->pairB;   // this pair, and it must be played before the walk ends
    cheapest = 1e9;
    for (u64 t = H & play & ~(fam->pairA >= 0 ? 1ULL << fam->pairA | 1ULL << fam->pairB : 0); t; t &= t - 1) cheapest = min(cheapest, lossWithout(s0, __builtin_ctzll(t)) - loss);
    s0.pos = pos, s0.offset = offset0;
    s0.mids = PC(between);
    return ready = true;
  }
  // Another opinion on a position: what it can still reach at most (walkbound.h). guideShare: its part of the score, the rest is the network's
  struct Guide { virtual float total(const Pos& s) const = 0; virtual ~Guide() {} };
  const Guide* guide = nullptr;
  float guideShare = 1;
  bool guideAdds = false;   // true: the network has learned with the guide: its output comes on top of guideShare parts of the guide and the rest of what is known (lessons: walktrain2.h)
  // Known good walks that stay in the beam to their end, whatever the network thinks of them, as (levels to wait, next square), the last square being the first one of the dance. So the search
  // also looks at everything that differs from one of them in a few jumps. To be set before run(); what cannot be followed any more is dropped.
  struct Seed { int start = 0; vector<pair<int, int>> steps; int k = 0, at = -1; bool waited = false; };
  vector<Seed> seeds;
  long seedSteps = 0, seedsLost = 0;
  // the child of `s` (one of next[from..]) that makes the next act of a seed, or -1
  int followSeed(const Pos& s, Seed& x, int from) {
    const auto& st = x.steps;
    int j = x.k;
    while (j < (int)st.size() && !(st[j].first > 0 && (j > x.k || !x.waited))) j++;
    if (j >= (int)st.size()) return -1;   // the walk is over
    auto square = [&](int i) { return i ? st[i - 1].second : x.start; };
    u64 v0 = s.v0, v1 = s.v1;
    for (int i = x.k + 1; i <= j; i++) useVisit(v0, v1, square(i));
    u64 x0 = v0, x1 = v1;
    useVisit(x0, x1, square(j + 1));
    int hit = -1;
    for (int i = from; i < (int)next.size(); i++) {
      const Pos& n = next[i];
      if ((n.waited && n.pos == square(j) && n.v0 == v0 && n.v1 == v1 && st[j].first == 1) || (!n.waited && n.pos == square(j + 1) && n.v0 == x0 && n.v1 == x1 && acts[n.act].levels == st[j].first))
        if (hit < 0 || n.score > next[hit].score) hit = i;
    }
    if (hit < 0) { seedsLost++; return -1; }
    x.waited = next[hit].waited, x.k = x.waited ? j : j + 1, seedSteps++;
    return hit;
  }
  // best walk with exactly `exchanges` exchanges
  double run(int width, u64 seed, int exchanges) {
    best = -1e9, bestAct = -1;
    if (!ready) return best;
    return search(starts_(exchanges), width, seed);
  }
  vector<Pos> starts_(int exchanges) const {
    vector<Pos> cur{s0};
    cur[0].more = exchanges;
    if (!entryPrice) return cur;
    cur.clear();   // one start for every square, and for both groups of every doubled dance square
    for (int q = 1; q < 63; q++) if (entryPrice[q] < 1e8f && !(H >> q & 1) && play >> q & 1)
      for (u64 set = doubled;; set = (set - 1) & doubled) {
        Pos s = s0;
        s.more = exchanges, s.pos = q, s.value = -entryPrice[q], s.y = (s.y & ~doubled) | set;
        if (startLow) for (u64 t = s.y & H; t; t &= t - 1) if (const int o = __builtin_ctzll(t); !(rev64(opt1 | opt2) >> o & 1)) s.value += startLow[o];
        cur.push_back(s);
        if (!set) break;
      }
    return cur;
  }
  double search(vector<Pos> cur, int width, u64 seed) {
    best = -1e9, bestAct = -1, faulty = -1e9;
    const int perWaits = alike ? alike : alikeFor(width);
    levels.clear(), acts.clear();
    levels.push_back(cur);
    noiseState = seed * 0x9E3779B97F4A7C15ULL + 88172645463325252ULL;
    int lastEnd = 0;
    size_t tableSize = 1;
    while (tableSize < (size_t)width * 4) tableSize <<= 1;
    for (auto& x : seeds) { x.k = 0, x.waited = false, x.at = -1; for (int i = 0; i < (int)cur.size() && x.at < 0; i++) if (cur[i].pos == x.start) x.at = i; }
    for (int level = 0; level < 48 && !cur.empty(); level++) {
      next.clear();
      const size_t ends = allEnds ? allEnds->size() : 0;
      carried.clear();
      for (int i = 0; i < (int)cur.size(); i++) {
        const int from = next.size(), usual = paths;
        for (auto& x : seeds) if (x.at == i) paths = 8;   // the way of a seed to its next wait is often not one of the cheapest three
        expand(cur[i], i, level);
        paths = usual;
        for (auto& x : seeds) if (x.at == i) { const int hit = followSeed(cur[i], x, from); x.at = -1 - (hit < 0 ? 0 : hit + 1); }   // -1: gone; otherwise the number of the child, to be turned into its place below
      }
      if (priced && allEnds && best > -1e8) {   // with prices a walk does not get better by getting longer and longer
        if (allEnds->size() > ends) lastEnd = level;
        if (level > lastEnd + 4) break;
      }
      order.clear();
      for (int i = 0; i < (int)next.size(); i++) order.push_back({-next[i].score, i});
      const size_t look = min(order.size(), (size_t)width * 12);
      size_t sorted = 0;  // the best ones are put in order piece by piece, as far as they are needed
      auto sortMore = [&] {
        const size_t to = min(look, max(sorted * 2, (size_t)width * 2));
        if (to < order.size()) nth_element(order.begin() + sorted, order.begin() + to, order.end());
        sort(order.begin() + sorted, order.begin() + to);
        sorted = to;
      };
      if (!order.empty()) sortMore();
      if (sink && !next.empty())
        for (int k = 0; k < sinkCount; k++) sink->push_back(next[k % 2 ? rng(noiseState) % next.size() : order[rng(noiseState) % sorted].second]);
      vector<Pos> kept;
      table.assign(tableSize, 0), counts.assign(tableSize, {0, 0});
      // positions with bought visits may not crowd out the others
      static constexpr float share[] = {.45f, .3f, .2f, .15f, .1f, .1f, .1f, .1f};
      int bought[8] = {};
      for (auto& x : seeds) if (x.at < -1) {
        const int child = -2 - x.at;
        x.at = -1;
        for (size_t c = 0; c < carried.size() && x.at < 0; c++) if (carried[c] == child) x.at = c;
        if (x.at >= 0) continue;
        const Pos& s = next[child];
        const u64 groups = (groupKey(s) ^ (u64)s.gifts * 0xD1B54A32D192ED03ULL) | 1, h = mixKey(s.v0, s.v1, groups ^ (u64)(s.pos + 64 * s.waited + 128 * (s.midAt + 1)) * 0xA0761D6478BD642FULL) | 1;
        size_t p = h & (tableSize - 1);
        while (table[p] && table[p] != h) p = (p + 1) & (tableSize - 1);
        if (table[p]) { for (size_t c = 0; c < kept.size(); c++) if (kept[c].v0 == s.v0 && kept[c].v1 == s.v1 && kept[c].pos == s.pos && kept[c].waited == s.waited && kept[c].y == s.y) { x.at = c; break; } continue; }
        table[p] = h, x.at = kept.size(), carried.push_back(child), kept.push_back(s);
      }
      for (size_t k = 0; k < look && (int)kept.size() < width; k++) {
        if (k >= sorted) sortMore();
        const Pos& s = next[order[k].second];
        if (bonus && bought[min<int>(7, s.gifts)] >= share[min<int>(7, s.gifts)] * width) continue;
        const u64 groups = (groupKey(s) ^ (u64)s.gifts * 0xD1B54A32D192ED03ULL) | 1;
        size_t g = groups >> 7 & (tableSize - 1);
        while (counts[g].first && counts[g].first != groups) g = (g + 1) & (tableSize - 1);
        if (counts[g].second >= perWaits) continue;
        const u64 h = mixKey(s.v0, s.v1, groups ^ (u64)(s.pos + 64 * s.waited + 128 * (s.midAt + 1)) * 0xA0761D6478BD642FULL) | 1;
        size_t p = h & (tableSize - 1);
        while (table[p] && table[p] != h) p = (p + 1) & (tableSize - 1);
        if (table[p]) continue;
        counts[g].first = groups, counts[g].second++;
        table[p] = h;
        kept.push_back(s);
        bought[min<int>(7, s.gifts)]++;
      }
      cur.swap(kept);
      levels.push_back(cur);
    }
    playable = best > -1e8;
    if (!playable && faulty > -1e8) best = faulty, bestLevel = faultyLevel, bestIndex = faultyIndex, bestAct = faultyAct;
    return best;
  }
  static u64 groupKey(const Pos& s) {
    u64 h = s.y * 0x165667B19E3779F9ULL ^ (u64)(s.offset + 4 * s.more + 16 * s.stray + 64 * (s.strayAt + 1) + 8192 * s.mids + (1 << 24) * (s.high + 1)) * 0xD6E8FEB86659FD93ULL ^ s.lost * 0x9FB21C651E98DF25ULL;
    u64 a, b = 0;
    memcpy(&a, s.depth, 8), memcpy(&b, s.depth + 8, Pos::DEEP - 8);
    h ^= (a * 0x9E3779B97F4A7C15ULL ^ b) * 0xA0761D6478BD642FULL;
    if (s.extra | s.fresh) h ^= (s.extra + (u64)s.fresh * 0x5851F42D4C957F2DULL) * 0x8CB92BA72F3D8DD7ULL;
    if (s.did) h ^= s.did * 0xB492B66FBE98F273ULL ^ (s.late >> 7 | s.late << 57) * 0x9AE16A3B2F90404FULL;
    return h ^ h >> 31;
  }
  void choose(const End& e) { bestLevel = e.level, bestIndex = e.index, bestAct = e.act; }  // for steps()
  // the best walk as (levels to wait, next square); the last square is the first one of the dance
  // how often one of `allEnds` enters every square before the dance
  void visitsOf(const End& e, int* visits) const {
    const Pos& s = levels[e.level][e.index];
    for (int q = 0; q < 64; q++) visits[q] = (int)(s0.v0 >> q & 1) + 2 * (int)(s0.v1 >> q & 1) - (int)(s.v0 >> q & 1) - 2 * (int)(s.v1 >> q & 1);
    const Act& a = acts[e.act];
    for (int k = 0; k < a.n; k++) visits[a.q[k]]++;
  }
  vector<pair<int, int>> steps() {
    vector<Act> list{acts[bestAct]};
    first = acts[bestAct].at;
    for (int l = bestLevel, i = bestIndex; l >= 0 && i >= 0; l--) {
      const Pos& s = levels[l][i];
      if (s.act >= 0) list.push_back(acts[s.act]);
      i = s.parent;
    }
    reverse(list.begin(), list.end());
    vector<pair<int, int>> r;
    int wait = 0;
    auto jump = [&](int q) { r.push_back({wait, q}), wait = 0; };
    int at = started = startOf(bestLevel, bestIndex);
    for (auto& a : list) {
      for (int k = 0; k < a.n; k++) jump(at = a.q[k]);
      if (a.kind == WAIT) wait++;
      else if (a.kind == END) jump(a.at);
      else if (a.kind == PIECE) {
        jump(a.at);
        for (int k = 0; k < a.times; k++) wait = k ? 4 : a.levels, jump(a.b), wait = k + 1 < a.times ? 4 : a.last, jump(at = k + 1 < a.times ? a.at : a.exit);
      } else {
        if (a.at != at) jump(a.at);
        wait = a.levels;
        jump(at = a.exit);
      }
    }
    return r;
  }

  int started = 0;   // square on which the walk of steps() begins
  const Families::Family::Pass* passes() const { return pass; }
  const Pos& origin(int level, int index) const { int i = index; for (int l = level; l > 0; l--) i = levels[l][i].parent; return levels[0][i]; }
  int startOf(int level, int index) const { return origin(level, index).pos; }
  u64 firstLow(const End& e) const {
    const Pos& s = levels[e.level][e.index];
    const u64 open = rev64(opt1 | opt2);
    return (rev64((opt1 & s.did) | (opt2 & ~s.late)) & open) | (origin(e.level, e.index).y & H & ~open);
  }
  const Pos& last(const End& e) const { return levels[e.level][e.index]; }
  struct Losses { float loss, cost0[64]; };
  // what the dance loses with these visits left; lost: squares out of play
  const Losses& losses(u64 v0, u64 v1, u64 lost) {
    // One table for each family (with its way to pass and the points out of play). Until 2026-12-30 there was only one table, cleared at every change of the family: the linear programs ask for
    // two or three families in turn, and most of the time of a narrow search went into filling it again.
    if (cacheOf != fam || cachePass != pass || cacheOut != out0 || !cacheNow) {
      cacheOf = fam, cachePass = pass, cacheOut = out0;
      if (caches.size() > 40) caches.clear();
      cacheNow = &caches[{fam, pass, out0}];
    }
    auto& cache = *cacheNow;
    if (cache.size() > 20000) cache.clear();
    const u64 a = v0 & H & play, b = v1 & H & play;
    const u64 key = mixKey(a, b, mixKey(lost, 77));
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    Losses& c = cache[key];
    fill(c.cost0, c.cost0 + 64, 1e9f);
    if (fam->free) {  // the waits alternate between the groups, and squares with visits missing come last
      const u64 above = H & rev64(topNow);
      const int up = PC(a & above) + 2 * PC(b & above), low = PC(a & ~above) + 2 * PC(b & ~above), waits = fam->lastUp ? min(2 * up - 1, 2 * low + 1) : 2 * min(up, low);
      float gain = 0;
      for (int k = 0; k < waits; k++) gain += 126 - 2 * (k / 3);
      float extra = Families::endLoss(fam->end);
      for (u64 t = (out0 | lost) & ~1ULL; t; t &= t - 1) extra += 60;
      c.loss = Families::IDEAL + extra - gain;
      for (u64 t = above & (a | b); t; t &= t - 1) c.cost0[__builtin_ctzll(t)] = c.loss;
      return c;
    }
    int8_t n[64];
    for (int i = 0; i < 64; i++) n[i] = (a >> i & 1) + 2 * (b >> i & 1);
    const u64 out = out0 | lost;
    for (int i = fam->from; i < fam->from + fam->few; i++) {
      const int k = i - fam->from;
      if (pass && !(pass->paths[k / 64] >> k % 64 & 1)) continue;
      const auto& x = all->paths[i];
      float at[4];
      Families::suffixLoss(x, n, out, fam->end, at);
      for (int j = 0; j < 4; j++) c.cost0[x.p[2 * j]] = min(c.cost0[x.p[2 * j]], at[j]);
    }
    c.loss = *min_element(c.cost0, c.cost0 + 64);
    return c;
  }
  void forget() { cacheOf = nullptr, cacheNow = nullptr, caches.clear(), alsoCache.clear(); }  // before the paths of a family change
  float lossWithout(const Pos& s, int m) {  // one visit less on dance square m
    if (!((s.v0 | s.v1) >> m & 1)) return 1e9;
    u64 a = s.v0, b = s.v1;
    useVisit(a, b, m);
    return losses(a, b, s.lost).loss;
  }

 private:
  friend struct Lab2;
  friend struct WalkBound;   // walkbound.h
  static constexpr float WRONG = 260;
  static constexpr float PAIR = 357;  // what a pair brings that must be played early: taken off then and given back at the end, so that positions before and after it can be compared
  const Families::Family* fam = nullptr;
  const Families* all = nullptr;
  const Families::Family::Pass* pass = nullptr;
  u64 above = 0;
  u64 H, play, between, enter, lone, limited, top, starts, out0 = 0, topNow = 0;
  int8_t pairs[32][2];  // first squares of good paths, for pieces of the dance
  int pairCount = 0;
  int p0, offset0, start;
  float cheapest;  // the smallest loss for one dance visit
  float half, sizes[2];  // average minutes of a wait; squares that sink with the first upper group / the other one, without the opposite
  static int moreRow(int more) { return more < 4 ? more : 2 + (more & 1); }  // the network knows up to 3 exchanges
  static float ahead(int more) { return 3.f * (more & 1); }  // a wait makes the group larger that sinks at the next exchange
  Pos s0;
  int deepCount = 0;
  int8_t deepAt[Pos::DEEP], deepOf[64];  // squares below the lower group at the start; number of a square in that list, or -1
  bool ready = false;
  u64 deepNow(const Pos& s) const { u64 r = 0; for (int k = 0; k < deepCount; k++) if (s.depth[k]) r |= 1ULL << deepAt[k]; return r; }
  map<tuple<const Families::Family*, const Families::Family::Pass*, u64>, unordered_map<u64, Losses>> caches;
  unordered_map<u64, Losses>* cacheNow = nullptr;
  const Families::Family* cacheOf = nullptr;
  const Families::Family::Pass* cachePass = nullptr;
  u64 cacheOut = 0;
  vector<Pos> next;
  vector<vector<Pos>> levels;
  vector<Act> acts;
  vector<pair<float, int>> order;
  vector<u64> table;
  vector<pair<u64, int>> counts;
  struct Ways { int n; Path p[8]; } ways[64];
  int bestLevel = 0, bestIndex = 0, bestAct = -1;
 public:
  int bestFamily = -1;   // of `alsoEnds`, or -1
 private:
  double faulty = -1e9;  // the best walk that leaves dance squares in the wrong group; it counts only if there is no other
  int faultyLevel = 0, faultyIndex = 0, faultyAct = -1;
  u64 noiseState = 1;
  vector<Pos>* sink = nullptr;
  int sinkCount = 2;
  Pos parent;
  alignas(64) float parentSum[WalkNet2::D1], turnedSum[WalkNet2::D1];  // sums of the rows of all squares; the second one after an exchange
  bool turnedKnown = false;

  u64 inPlay(const Pos& s) const { return play & ~s.lost; }
  u64 upper(const Pos& s) const { return (s.up ? s.y : ~s.y) & inPlay(s); }
  // bit P: the opposite of P ends in the wrong group if P gets no more wait
  u64 wrong(const Pos& s, u64 oppUp) const { return limited & ~loneNow(s) & ~rev64(H & ~(s.v0 | s.v1)) & ((s.more & 1 ? ~oppUp : oppUp) ^ top); }
  u64 loneNow(const Pos& s) const { return lone | rev64(s.lost); }

  int rowOf(const Pos& s, int q, u64 up, u64 oppUp, u64 alone) const {
    const u64 b = 1ULL << q;
    const int t = (up & b ? 7 : 0) + (alone & b ? 6 : limited & b ? (top & b ? 2 : 0) + ((oppUp & b) != 0) : 4 + ((oppUp & b) != 0));
    const int visits = (int)(s.v0 >> q & 1) + 2 * (int)(s.v1 >> q & 1);
    if (openGroups && optional(s) & b) return WalkNet2::row(q, (up & b ? 7 : 0) + (s.more & 1 ? 4 : 5), visits, moreRow(s.more));   // a wait here is possible but not needed
    return WalkNet2::row(q, t, max(0, visits - (int)(bonus >> q & 1)), moreRow(s.more));  // the network counts only visits that are there
  }
  int placeOf(const Pos& s) const { return WalkNet2::place(s.pos, s.offset, s.waited, s.mids > 0, moreRow(s.more)); }
  template <class E> void rows(const Pos& s, E&& use) const {
    const u64 up = upper(s), oppUp = rev64(up), alone = loneNow(s) | rev64(deepNow(s));
    for (u64 t = enter; t; t &= t - 1) use(rowOf(s, __builtin_ctzll(t), up, oppUp, alone));
    use(placeOf(s));
    if (s.stray) use(WalkNet2::stray(s.strayAt, min<int>(2, s.stray)));
    for (u64 t = s.extra; t; t &= t - 1) use(WalkNet2::stray(__builtin_ctzll(t), min<int>(2, s.stray)));
    if (s.high > 0) use(WalkNet2::stray(63, min<int>(2, s.high)));
  }
  // what the score adds to the network: the exchanges still to come and the way to a stray
  float known(const Pos& s) const {
    float r = s.stray || s.high > 0 ? -15 : 0;
    for (int k = 0; k < s.more; k++) r += 3 * sizes[(s.up + k) & 1] + 3 - 195 - min(150.f, cheapest);
    return r;
  }
  template <class E> void squareRows(const Pos& s, E&& use) const {
    const u64 up = upper(s), oppUp = rev64(up), alone = loneNow(s) | rev64(deepNow(s));
    for (u64 t = enter; t; t &= t - 1) use(rowOf(s, __builtin_ctzll(t), up, oppUp, alone));
  }
  float learned(const Pos& s) {
    alignas(64) float a[WalkNet2::D1];
    Pos from = parent;
    if (s.more != parent.more) {
      from.more--, from.up = !from.up;
      if (!turnedKnown) {
        memcpy(turnedSum, net->b1, sizeof turnedSum);
        squareRows(from, [&](int r) { addRow(turnedSum, r); });
        turnedKnown = true;
      }
      memcpy(a, turnedSum, sizeof a);
    } else memcpy(a, parentSum, sizeof a);
    const u64 dy = s.y ^ parent.y, up = upper(s), oppUp = rev64(up), alone = loneNow(s) | rev64(deepNow(s)), up1 = upper(from), oppUp1 = rev64(up1), alone1 = loneNow(from) | rev64(deepNow(from));
    for (u64 d = ((s.v0 ^ parent.v0) | (s.v1 ^ parent.v1) | dy | rev64(dy) | (alone ^ alone1) | (s.did ^ parent.did)) & enter; d; d &= d - 1) {
      const int q = __builtin_ctzll(d), r0 = rowOf(from, q, up1, oppUp1, alone1), r1 = rowOf(s, q, up, oppUp, alone);
      if (r0 != r1) subRow(a, r0), addRow(a, r1);
    }
    addRow(a, placeOf(s));
    if (s.stray) addRow(a, WalkNet2::stray(s.strayAt, min<int>(2, s.stray)));
    for (u64 t = s.extra; t; t &= t - 1) addRow(a, WalkNet2::stray(__builtin_ctzll(t), min<int>(2, s.stray)));
    if (s.high > 0) addRow(a, WalkNet2::stray(63, min<int>(2, s.high)));
    return s.value + known(s) + net->out(a);
  }
  void push(Pos& t, const Act& a, int from) {
    if (t.gifts > mostGifts || (!caps.empty() && !within_(t.v0, t.v1))) return;
    t.parent = from, t.act = acts.size();
    t.score = guide && !guideAdds && guideShare >= 1 ? 0 : learned(t);
    if (guide) {
      const float g = guide->total(t);
      if (g < -1e5f) return;
      if (guideAdds) t.score += guideShare * (g - t.value - known(t));
      else t.score = guideShare >= 1 ? g : guideShare * g + (1 - guideShare) * t.score;
    }
    if (toll) t.score -= toll->at(nowLevel, t.v0 & ~H, t.v1 & ~H);
    if (noise > 0) rng(noiseState), t.score += noise * (float)((noiseState >> 40) * (1.0 / (1 << 24)));
    acts.push_back(a), next.push_back(t);
  }
  static int left(const Pos& s, int q) { return (int)(s.v0 >> q & 1) + 2 * (int)(s.v1 >> q & 1); }

  void expand(const Pos s, int index, int level) {
    parent = s, nowLevel = level + 1;
    float tollStep[64];
    if (toll) toll->steps(level + 1, s.v0 & ~H, s.v1 & ~H, -1, tollStep);
    memcpy(parentSum, net->b1, sizeof parentSum);
    squareRows(s, [&](int r) { addRow(parentSum, r); });
    turnedKnown = false;
    float lossHere = -1, lossAt[64];  // of the dance as it is, and with one visit less on a dance square; found when needed
    u64 lossKnown = 0;
    auto extraLoss = [&](int m) {
      if (lossHere < 0) lossHere = losses(s.v0, s.v1, s.lost).loss;
      if (!(lossKnown >> m & 1)) lossKnown |= 1ULL << m, lossAt[m] = lossWithout(s, m);
      return lossAt[m] - lossHere;
    };
    const u64 deep = deepNow(s), deepOpp = rev64(deep), in = inPlay(s) & ~deep, up = upper(s) & ~deep, lo = in & ~up, oppUp = rev64(up), alone = loneNow(s), here1 = 1ULL << s.pos;
    const u64 strayBit = s.stray ? 1ULL << s.strayAt | s.extra : 0, pair = s.stray ? 1ULL << (63 - s.strayAt) : 0, pairs2 = rev64(s.extra);
    const int d = s.offset, more = s.more;
    // where the knight can stand: visits left, not between the groups, not the stray
    u64 open = (s.v0 | s.v1) & enter & in & ~strayBit;
    if (s.midAt >= 0) open &= ~(1ULL << s.midAt);
    if (s.act < 0) open &= ~between;
    if (s.high) open &= ~above;
    open &= ~deep;
    const u64 miss = wrong(s, oppUp), needed = more ? miss : miss & ~oppUp;
    // useful waits
    u64 ok = (d == 2 ? up : lo) & (enter | here1) & ~pair & ~pairs2;
    {
      const u64 oppLow = rev64(lo & ~strayBit), twice = limited & ~alone & (more & 1 ? top : ~top);  // needs one more wait later
      const u64 again = ((s.v1 & ~here1) | ((s.v0 | s.v1) & here1 & (s.waited ? s.v1 : ~0ULL)));
      u64 one = 0;  // opposite just one level below: a wait of the lower group moves it up like any other
      if (deep && d == 1) for (int k = 0; k < deepCount; k++) if (s.depth[k] == 1) one |= 1ULL << (63 - deepAt[k]);
      ok &= alone | ((oppLow | one) & (~twice | (more ? again : 0))) | (deepOpp & ~one & (~limited | ~miss | again)) | (openGroups ? optional(s) : 0);  // below: no change of groups
    }
    u64 joins = 0;   // waits that lift a square of the upper group to the one left behind
    if (doubles && d == 1 && s.stray == 1 && !s.fresh && !deep && !s.high) joins = lo & (enter | here1) & ~pair & ~pairs2 & ~ok & rev64(up & ~strayBit) & ~alone & ~(openGroups ? optional(s) : 0), ok |= joins;
    u64 fetch = 0;  // squares from which the knight can step on the stray
    if (s.stray) {
      const u64 one = STEP1[s.strayAt], two = STEP2[s.strayAt];
      if (d == 2 && s.stray == 2) fetch = one & up, ok = 0;  // one more wait would lift it out of reach
      if (d == 2 && s.stray == 1) fetch = two & up;
      if (d == 1 && s.stray == 1) fetch = (two & up) | (one & lo);
      if (d == 1 && s.stray > 2) return;
      fetch &= enter | here1;
    }
    if (s.fresh) ok = joins = fetch = 0;
    // the set above: squares of it that the knight could wait on, and from where it gets there
    u64 downOn = 0, downFrom = 0;
    if (s.high > 0) {
      const u64 oppLow = rev64(lo & ~strayBit), twice = limited & ~alone & (more & 1 ? top : ~top);
      downOn = above & enter & (s.v0 | s.v1) & (alone | (oppLow & (~twice | (more ? s.v1 : 0))));
      for (u64 t = downOn; t; t &= t - 1) {
        const int q = __builtin_ctzll(t);
        if (s.high == 2) downFrom |= d == 2 ? STEP1[q] & up : 0;  // with the groups 1 apart the opposite square would end up too high
        else downFrom |= (STEP2[q] & up) | (d == 1 ? STEP1[q] & lo : 0);
      }
      downFrom &= (enter | here1) & ~above;
      if (s.high == 2 && d == 2) ok = 0;
      if (s.high > 2) return;
    }
    const bool still = !s.stray && (d == 1 || chains) && !s.mids && !s.high;
    const bool onDance = H >> s.pos & 1 && s.act >= 0;  // came here for an exchange; the visit is still to be paid
    const float mean = half - (PC(deep) + PC(s.lost)) / 2.f;
    u64 swaps = 0, ends = 0;  // squares for an exchange (or from which a dance square for it is one jump away) / for the start of the dance
    u64 swapHere = 0, swapNext = 0;
    // open groups: dance squares that were assumed to start low, but may just as well have started up (nothing has settled it yet)
    const u64 canUp = openGroups && more & 1 ? rev64(opt2 & ~s.did) & H & lo : 0;
    if (still && more) {
      swapHere = up & enter & (alone | rev64((s.v0 | s.v1) & in));
      for (u64 t = H & (up | canUp) & (s.v0 | s.v1); t; t &= t - 1) { const int m = __builtin_ctzll(t); swapNext |= (KNIGHT[m] & up) | ((d == 1 ? STEP2[m] : STEP1[m]) & lo); }
      swaps = (swapHere | swapNext) & (enter | here1);
    }
    if (still && !more && !deep && (fam->pairA < 0 || s.after > waitsAfter))
      for (u64 t = starts & up; t; t &= t - 1) { const int f = __builtin_ctzll(t); ends |= (KNIGHT[f] & up) | ((d == 1 ? STEP2[f] : STEP1[f]) & lo); }
    ends &= enter | here1;
    // pieces of the dance: from where the knight gets to the first square of a pair
    u64 pieceFrom = 0;
    if (pieces && still && !deep && !onDance)
      for (int k = 0; k < pairCount; k++) {
        const int A = pairs[k][0], B = pairs[k][1];
        if ((up >> A & 1) && (lo >> B & 1) && left(s, A) && left(s, B)) pieceFrom |= (KNIGHT[A] & up) | ((d == 1 ? STEP2[A] : STEP1[A]) & lo);
      }
    pieceFrom &= enter | here1;
    // Squares left behind on one level, see the head. leaveOn: here the upper group sinks although the opposite stands there too; leaveNext: from here a dance square for it is one jump away.
    // twoOn, twoNext: the same for the exchange that has to follow
    u64 leaveOn = 0, leaveNext = 0, twoOn = 0, twoNext = 0, leaveDance = 0, twoDance = 0;
    if (doubles && more && !deep && !s.high && !onDance) {
      auto endsUp = [&](u64 squares) { return squares & (~limited | (more & 1 ? top : ~top)); };   // of squares off the dance: the dance square of the pair may end in the group that is the upper one after the exchange
      if (d == 2 && !s.stray) {
        const u64 opp = up | canUp;   // open groups: an opposite that was thought to start low may have started up
        leaveOn = endsUp(up & enter & rev64(opp) & ~alone);
        for (u64 t = H & (up | canUp) & (s.v0 | s.v1) & rev64(up & ~H & endsUp(~0ULL)); t; t &= t - 1) { const int m = __builtin_ctzll(t); if (alone >> m & 1) continue; leaveDance |= 1ULL << m, leaveNext |= (KNIGHT[m] & up) | (STEP1[m] & lo); }
        leaveNext &= enter | here1;
      }
      if (s.fresh) {
        const u64 low = lo & ~strayBit;
        twoOn = up & enter & ~strayBit & ~pair & (alone | (endsUp(~0ULL) & rev64(low)));
        for (u64 t = H & up & (s.v0 | s.v1) & ~strayBit & ~pair & (alone | rev64(low)); t; t &= t - 1) { const int m = __builtin_ctzll(t); twoDance |= 1ULL << m, twoNext |= (KNIGHT[m] & up) | (STEP2[m] & lo); }
        twoNext &= enter | here1;
      }
    }
    const u64 goals = ok | fetch | swaps | ends | downFrom | pieceFrom | leaveOn | leaveNext | twoOn | twoNext;
    const u64 one = s.v0 & ~s.v1, buys = one & bonus, last = (one & ~bonus) | (s.v1 & ~s.v0 & bonus), need = needed & last, other = last & ~need;  // buys: the next visit is one that is not there
    u64 found = 0;
    auto go = [&](int at) { const u64 mine = up >> at & 1 ? up : lo; return (KNIGHT[at] & mine) | ((d == 1 ? STEP2[at] : STEP1[at]) & ~mine & in); };
    auto arrive = [&](const Path& p, int at) {
      const u64 b = 1ULL << at;
      if (!(found & b)) found |= b, ways[at].n = 0;
      Ways& list = ways[at];
      int k = list.n;
      if (k == paths) {
        if (p.cost >= list.p[k - 1].cost) return;
        k--;
      } else list.n++;
      for (; k > 0 && list.p[k - 1].cost > p.cost; k--) list.p[k] = list.p[k - 1];
      list.p[k] = p;
    };
    auto walkOn = [&](auto& self, const Path& p, int at, u64 av, int deepest) -> void {
      const bool leaf = p.n + 1 == deepest;
      for (u64 to = go(at) & av & (leaf ? goals : ~0ULL); to; to &= to - 1) {
        const int Q = __builtin_ctzll(to);
        const u64 b = to & -to;
        Path r = p;
        r.q[r.n++] = Q;
        r.cost += (need & b ? 4.5f : other & b ? 6.7f : buys & b ? 5 + .5f * gift : 1) + (priced ? priceFor(Q, left(s, Q)) : 0) + (toll ? tollStep[Q] : 0);
        if (goals & b) arrive(r, Q);
        if (!leaf) self(self, r, Q, one & b ? av & ~b : av, deepest);
      }
    };
    const Path here{0, {}, 0};
    if (!onDance) {
    if ((!s.waited ? goals : ends | fetch | swapNext | downFrom | pieceFrom | leaveNext | twoNext) & here1) arrive(here, s.pos);
    walkOn(walkOn, here, s.pos, open, jumps);
    for (int length = jumps + 1; length <= longest; length++) {
      const u64 missing = needed & ok & ~found;
      if (!missing) break;
      u64 via[8];
      via[length] = missing;
      for (int k = length - 1; k > 0; k--) { via[k] = 0; for (u64 t = via[k + 1]; t; t &= t - 1) via[k] |= go(__builtin_ctzll(t)); }
      auto far = [&](auto& self, const Path& p, int at, u64 av) -> void {
        const int n = p.n + 1;
        for (u64 to = go(at) & av & via[n]; to; to &= to - 1) {
          const int Q = __builtin_ctzll(to);
          const u64 b = to & -to;
          Path r = p;
          r.q[r.n++] = Q;
          r.cost += (need & b ? 4.5f : other & b ? 6.7f : buys & b ? 5 + .5f * gift : 1) + (priced ? priceFor(Q, left(s, Q)) : 0) + (toll ? tollStep[Q] : 0);
          if (n == length) arrive(r, Q);
          else self(self, r, Q, one & b ? av & ~b : av);
        }
      };
      far(far, here, s.pos, open);
    }
    }
    auto pay = [&](Pos& u, int q) {  // uses a visit, and pays for it if it is one that is not there
      if (bonus >> q & 1 && !(u.v1 >> q & 1) && (u.v0 >> q & 1)) u.value -= gift, u.gifts++;
      if (priced) u.value -= priceFor(q, left(u, q));
      useVisit(u.v0, u.v1, q);
    };
    auto follow = [&](Pos& u, const Path& p) { for (int k = 0; k < p.n; k++) pay(u, p.q[k]); };
    auto act = [](const Path& p, int kind, int at, int levels, int exit) { Act a{p.n, (int8_t)kind, {}, (int8_t)at, (int8_t)levels, (int8_t)exit}; memcpy(a.q, p.q, sizeof a.q); return a; };
    for (u64 t = found & ends; t; t &= t - 1) {
      const int at = __builtin_ctzll(t);
      Pos done = s;
      if (gift > 0 || priced || !caps.empty()) follow(done, ways[at].p[0]);
      if (!caps.empty() && !within_(done.v0, done.v1)) continue;
      const float tollEnd = toll ? toll->end(done.v0 & ~H, done.v1 & ~H) : 0;   // now it is known what the groups of squares cost
      const float base = done.value - tollEnd - WRONG * PC(miss) + (d == 2 ? PC(up) - 1 : 0) + (fam->pairA >= 0 ? PAIR : 0);  // at offset 2 the first wait has a level more
      const bool wrongOnes = miss != 0;
      const float slack = allEnds && !wrongOnes ? within : 0;
      if (base <= (wrongOnes ? faulty : best) - slack || (wrongOnes && best > -1e8)) continue;
      const Losses& L = losses(s.v0, s.v1, s.lost);
      if (!also.empty() && !wrongOnes) {
        Pos left2 = s;
        if (!(gift > 0 || priced || !caps.empty())) follow(left2, ways[at].p[0]); else left2 = done;
        const u64 low = in & ~up;
        for (auto& a : also) {
          const int via = a.f->via;
          float cost = 0;
          if (via > 0 && via != fam->via) {   // still a visit there, and in the group of the last square of the dance
            if (!((left2.v0 | left2.v1) >> via & 1) || !((a.f->lastUp ? up : low) >> via & 1)) continue;
            if (priced) cost = priceFor(via, left(left2, via));
            if (toll) cost += toll->end(left2.v0 & ~H, left2.v1 & ~H, via) - tollEnd;
            if (!caps.empty() && !within_(left2.v0, left2.v1, via)) continue;
          }
          Losses2& M = lossesOf(a, s.v0, s.v1, s.lost);
          for (u64 k = starts & up & (up >> at & 1 ? KNIGHT[at] : d == 1 ? STEP2[at] : STEP1[at]); k; k &= k - 1) {
            const int f = __builtin_ctzll(k);
            if (M.cost0[f] > 1e5) continue;
            const float x = base + L.loss - loss - M.cost0[f] - cost;
            if (x <= best - slack) continue;
            if (allEnds) allEnds->push_back({x, level, index, (int)acts.size(), a.family});
            if (x > best) best = x, bestLevel = level, bestIndex = index, bestAct = acts.size(), gifts = done.gifts, bestFamily = a.family;
            acts.push_back(act(ways[at].p[0], END, f, 0, 0));
          }
        }
      }
      for (u64 k = starts & up & (up >> at & 1 ? KNIGHT[at] : d == 1 ? STEP2[at] : STEP1[at]); k; k &= k - 1) {
        const int f = __builtin_ctzll(k);
        const float x = base + L.loss - loss - L.cost0[f];  // value has already paid for the visits used since the start
        if (L.cost0[f] > 1e5) continue;
        if (wrongOnes) {
          if (x <= faulty) continue;
          faulty = x, faultyLevel = level, faultyIndex = index, faultyAct = acts.size(), gifts = done.gifts;
        } else {
          if (x <= best - slack) continue;
          if (allEnds) allEnds->push_back({x, level, index, (int)acts.size()});
          if (x > best) best = x, bestLevel = level, bestIndex = index, bestAct = acts.size(), gifts = done.gifts, bestFamily = -1;
        }
        acts.push_back(act(ways[at].p[0], END, f, 0, 0));
      }
    }
    for (u64 t = found & ok; t; t &= t - 1) {
      const int Q = __builtin_ctzll(t), O = 63 - Q;
      const bool alive = !(alone >> Q & 1);
      for (int k = 0; k < ways[Q].n; k++) {
        const Path& p = ways[Q].p[k];
        if (p.n == 0 && s.waited) continue;
        Pos u = s;
        follow(u, p);
        u.value += mean + ahead(more);
        const bool below = deep >> O & 1;
        const bool settles = openGroups && alive && optional(s) >> Q & 1 && up >> O & 1;   // the opposite started in the other group than was assumed; so it stands low now and rises where it was thought to be
        const bool joining = joins >> Q & 1;
        if (alive && !below && !settles && !joining) u.y ^= 1ULL << O;
        if (joining) u.extra |= 1ULL << O;
        if (openGroups && (opt1 | opt2) >> Q & 1) {
          u.did |= 1ULL << Q;
          if (settles) { if (waitPrice) u.value -= waitPrice[Q]; if (opt2 >> Q & 1) u.late |= 1ULL << Q; }
        }
        u.pos = Q, u.waited = 1, u.offset = 3 - d;
        if (u.after && u.after < 100) u.after++;
        bool between = alive && !below && !joining;
        if (deep) {
          for (int k = 0; k < deepCount; k++) {
            if (!u.depth[k]) continue;
            const int left2 = u.depth[k] - (d == 1) - (deepAt[k] == O);
            u.depth[k] = max(0, left2);
            if (left2 >= 0) u.y = s.up ? u.y & ~(1ULL << deepAt[k]) : u.y | 1ULL << deepAt[k];  // it joins the lower group, now or later
            if (left2 < 0) between = true, u.y ^= 1ULL << O;                                     // it was 1 below: now between the groups
          }
        }
        if (d == 2) {
          u.mids = 0, u.midAt = -1;
          if (s.stray) u.stray = s.stray + 1;
          if (s.high) u.high = s.high + 1;  // from between the groups (-1) it joins the upper one (0)
        } else u.mids = between, u.midAt = between && (enter >> O & 1) ? O : -1;
        push(u, act(p, WAIT, Q, 1, 0), index);
      }
    }
    for (u64 t = found & fetch; t; t &= t - 1) {
      const int at = __builtin_ctzll(t), O = s.strayAt, P = 63 - O;
      for (int k = 0; k < ways[at].n; k++) {
        const Path& p = ways[at].p[k];
        Pos b = s;
        follow(b, p);
        if (!left(b, O)) continue;
        pay(b, O);
        const u64 to = (b.v0 | b.v1) & enter & in & ~pair & ~strayBit & (s.midAt >= 0 ? ~(1ULL << s.midAt) : ~0ULL);
        for (int down = s.stray; down <= (d == 2 && s.stray == 1 && !s.extra ? 2 : s.stray); down++) {
          u64 e = down > s.stray ? STEP2[O] : (KNIGHT[O] & up) | ((d == 2 ? STEP1[O] : STEP2[O]) & lo);
          for (e &= to; e; e &= e - 1) {
            const int Q = __builtin_ctzll(e);
            Pos u = b;
            pay(u, Q);
            u.value += down * (1 + PC(s.extra));
            u.y = s.up ? u.y | strayBit | pair : u.y & ~(strayBit | pair);
            u.pos = Q, u.waited = 0, u.stray = 0, u.strayAt = -1, u.extra = 0;
            if (d == 2 && s.stray == 1) {  // one of the two stands between the groups
              u.mids++;
              const int m = down == 1 ? P : O;
              if (enter >> m & 1) u.midAt = m;
            }
            push(u, act(p, FETCH, O, down, Q), index);
          }
        }
      }
    }
    for (u64 t = found & downFrom; t; t &= t - 1) {
      const int at = __builtin_ctzll(t);
      const u64 reach = s.high == 2 ? STEP1[at] : up >> at & 1 ? STEP2[at] : STEP1[at];
      const Path& p = ways[at].p[0];
      Pos b = s;
      follow(b, p);
      for (u64 k = downOn & reach; k; k &= k - 1) {
        const int q = __builtin_ctzll(k), O = 63 - q;
        const bool alive = !(alone >> q & 1);
        Pos c = b;
        pay(c, q);
        for (int down = s.high; down <= (d == 2 && s.high == 1 ? 2 : s.high); down++) {
          const u64 stand = (c.v0 | c.v1) & enter & in & (s.midAt >= 0 ? ~(1ULL << s.midAt) : ~0ULL) & ~(alive ? 1ULL << O : 0);
          u64 e = down > s.high ? STEP2[q] & ~above : (KNIGHT[q] & up) | ((d == 2 ? STEP1[q] : STEP2[q]) & lo);
          for (e &= stand; e; e &= e - 1) {
            const int Q = __builtin_ctzll(e);
            Pos u = c;
            pay(u, Q);
            u.value += down * PC(above) + ahead(more);
            if (alive) u.y ^= 1ULL << O;
            u.pos = Q, u.waited = 0, u.high = down > s.high ? -1 : 0;
            if (d == 2 && s.high == 1) {
              if (down == 1 && alive) { u.mids++; if (enter >> O & 1) u.midAt = O; }
              if (down == 2) u.mids += PC(above);
            }
            push(u, act(p, FETCH, q, down, Q), index);
          }
        }
      }
    }
    if (found & pieceFrom)
      for (int k = 0; k < pairCount; k++) {
        const int A = pairs[k][0], B = pairs[k][1], OA = 63 - A, OB = 63 - B;
        if (!(up >> A & 1) || !(lo >> B & 1)) continue;
        const int most = min(left(s, A), left(s, B));
        if (most < 1) continue;
        // the two nearest squares from which A is one jump away
        const u64 from = found & ((KNIGHT[A] & up) | ((d == 1 ? STEP2[A] : STEP1[A]) & lo)) & (enter | here1);
        if (!from) continue;
        int near[2] = {-1, -1};
        for (u64 t = from; t; t &= t - 1) {
          const int q = __builtin_ctzll(t);
          if (near[0] < 0 || ways[q].p[0].cost < ways[near[0]].p[0].cost) near[1] = near[0], near[0] = q;
          else if (near[1] < 0 || ways[q].p[0].cost < ways[near[1]].p[0].cost) near[1] = q;
        }
        if (lossHere < 0) lossHere = losses(s.v0, s.v1, s.lost).loss;
        const u64 both = ((alone >> A & 1) ? 0 : 1ULL << OA) | ((alone >> B & 1) ? 0 : 1ULL << OB);
        if (OA == 63 || OB == 63 || PC(s.lost | both) > 6) continue;
        const int upA = PC(up) - (int)(up >> OA & 1), loB = PC(lo & ~(1ULL << OA)) - (int)(lo >> OB & 1), up2 = PC(up & ~both), lo2 = PC(lo & ~both);
        for (int times = 1; times <= most; times++) {
          u64 v0 = s.v0, v1 = s.v1;
          for (int j = 0; j < times; j++) useVisit(v0, v1, A), useVisit(v0, v1, B);
          const float cost = losses(v0, v1, s.lost | both).loss - lossHere;
          for (int last = 4; last >= 3; last--) {
            const float minutes = (d + 2) * upA + 4 * (times - 1) * up2 + (times == 1 ? last * loB : 4 * loB + 4 * (times - 2) * lo2 + last * lo2);
            if (minutes - cost < -pieceLoss) continue;
            const int d2 = last - 2;
            for (int n = 0; n < 2 && near[n] >= 0; n++) {
              const Path& p = ways[near[n]].p[0];
              Pos c = s;
              follow(c, p);
              for (int j = 0; j < times; j++) useVisit(c.v0, c.v1, A), useVisit(c.v0, c.v1, B);
              c.v0 &= ~both, c.v1 &= ~both, c.lost |= both;
              c.value += minutes - cost - (fam->pairA >= 0 ? PAIR : 0), c.offset = d2, c.waited = 0, c.mids = 0, c.midAt = -1, c.after = 1;
              u64 e = ((KNIGHT[B] & lo) | ((d2 == 2 ? STEP1[B] : STEP2[B]) & up)) & enter & (c.v0 | c.v1) & ~both;
              for (; e; e &= e - 1) {
                Pos u = c;
                u.pos = __builtin_ctzll(e);
                pay(u, u.pos);
                Act x = act(p, PIECE, A, d + 2, u.pos);
                x.b = B, x.times = times, x.last = last;
                push(u, x, index);
              }
            }
          }
        }
      }
    if (leaveOn | leaveNext | twoOn | twoNext) {
      // the knight stands on A; its opposite O stays 1 level above the group that sinks 1 level
      auto leave = [&](int A, const Pos& c, float cost, const Path& p) {
        const int O = 63 - A;
        for (u64 e = ((KNIGHT[A] & up & ~(1ULL << O)) | (STEP2[A] & lo)) & enter & (c.v0 | c.v1); e; e &= e - 1) {
          const int Q = __builtin_ctzll(e);
          Pos u = c;
          pay(u, Q);
          u.value += mean - 1 - cost;
          u.pos = Q, u.waited = 0, u.offset = 1, u.mids = 0, u.midAt = -1, u.stray = 1, u.strayAt = O, u.extra = 0, u.fresh = 1;
          push(u, act(p, LEAVE, A, 1, Q), index);
        }
      };
      // open groups: the dance square of this pair has started in the upper group after all
      auto wasUp = [&](Pos& c, int danceSquare) { const int q = 63 - danceSquare; c.y ^= 1ULL << danceSquare, c.did |= 1ULL << q, c.late |= 1ULL << q; if (waitPrice) c.value -= waitPrice[q]; };
      const u64 endsUp2 = ~limited | (more & 1 ? top : ~top);
      // the exchange by 2 levels with a square left behind 1 level above: the opposite of A rises to it
      auto exchange2 = [&](int A, const Pos& c, float cost, const Path& p) {
        const int O2 = 63 - A;
        const bool alive = !(alone >> A & 1);
        const u64 lower = up & ~strayBit, higher = lo & ~strayBit & ~(alive ? 1ULL << O2 : 0);
        for (int main = 0; main < (alive ? 2 : 1); main++) {   // which of the two will be visited to fetch both
          const int at2 = main ? O2 : s.strayAt, other = main ? s.strayAt : O2;
          if (!left(c, at2) || at2 == 63 || (alive && other == 63)) continue;
          if (main && H >> A & 1 && !(endsUp2 >> O2 & 1)) continue;   // the fetch would bring this dance square into the wrong group for good
          float lose = cost;
          if (H >> at2 & 1) { lose += extraLoss(at2); if (lose > 200) continue; }
          for (u64 e = ((KNIGHT[A] & lower) | (STEP2[A] & higher)) & enter & (c.v0 | c.v1); e; e &= e - 1) {
            const int Q = __builtin_ctzll(e);
            Pos u = c;
            pay(u, Q);
            u.value += 3 * sizes[(int)s.up] + 3 - (PC(up) - 1) - lose;
            u.pos = Q, u.waited = 0, u.offset = 1, u.more = more - 1, u.up = !s.up, u.stray = 2, u.strayAt = at2, u.extra = alive ? 1ULL << other : 0, u.fresh = 0;
            push(u, act(p, EXCHANGE, A, 2, Q), index);
          }
        }
      };
      for (u64 t = found & (leaveOn | twoOn); t; t &= t - 1) {
        const int at = __builtin_ctzll(t);
        for (int k = ways[at].p[0].n == 0 && s.waited, n = min<int>(ways[at].n, k + exchangeWays); k < n; k++) {   // no second wait on the same square
          Pos b = s;
          follow(b, ways[at].p[k]);
          if (leaveOn >> at & 1) { if (canUp >> (63 - at) & 1 && !(up >> (63 - at) & 1)) wasUp(b, 63 - at); leave(at, b, 0, ways[at].p[k]); }
          else exchange2(at, b, 0, ways[at].p[k]);
        }
      }
      for (u64 t = found & (leaveNext | twoNext); t; t &= t - 1) {
        const int at = __builtin_ctzll(t);
        for (int way = 0; way < min<int>(ways[at].n, exchangeWays); way++) {
        const Path& p = ways[at].p[way];
        Pos b = s;
        follow(b, p);
        for (u64 k = (leaveDance | twoDance) & (b.v0 | b.v1) & (up >> at & 1 ? KNIGHT[at] : d == 1 ? STEP2[at] : STEP1[at]); k; k &= k - 1) {
          const int m = __builtin_ctzll(k);
          const float cost = extraLoss(m);
          if (cost > 200) continue;
          Pos c = b;
          useVisit(c.v0, c.v1, m);
          if (leaveDance >> m & 1) { if (canUp >> m & 1 && !(up >> m & 1)) wasUp(c, m); leave(m, c, cost, p); }
          else exchange2(m, c, cost, p);
        }
        }
      }
    }
    if (!swaps && !onDance) return;
    // after the exchange: status of every opposite, and whether it can still end right
    for (u64 t = onDance ? here1 : found & swaps; t; t &= t - 1) {
      const int at = __builtin_ctzll(t);
      auto sinkOn = [&](int A, const Pos& c, float cost, const Path& p, int where = -1) {  // the upper group sinks while the knight stands on A; where: 1 / 0: its opposite is up / low, whatever `up` says
        const int O = 63 - A;
        if ((deep >> O & 1) || !(swapOn >> A & 1)) return;
        const bool alive = !(alone >> A & 1), above = alive && (where < 0 ? up >> O & 1 : where);
        const u64 lower = up & ~(above ? 1ULL << O : 0), higher = lo;  // the groups afterwards
        // Can the dance square of this pair still end in the right group? After the fetch it stands in the upper group; given up, it stays in the lower one.
        const int P2 = H >> A & 1 ? O : A;
        const bool pairLimited = limited >> P2 & 1, wantTop = top >> P2 & 1, turned = (more - 1) & 1;
        const bool okFetched = !pairLimited || wantTop != turned || (more > 1 && left(c, P2) > (P2 == O ? 1 : 0)), okGiven = !pairLimited || wantTop == turned;
        for (int levels = d + 2; levels >= d + 1; levels--) {
          const int d2 = levels - d;
          for (int mode = 0; mode < 2; mode++) {  // 0: the opposite is fetched later, or is out of play already; 1: it is given up
            if (alive && !mode && ((d == 1 ? !above && levels == 3 : !above || levels == 3) || !left(c, O) || O == 63 || !okFetched)) continue;
            if (mode && (!alive || !(H >> A & 1) || O == 63 || PC(s.lost) >= mostLost || !okGiven)) continue;
            float lose = cost;
            if (alive && !mode && (H >> O & 1)) {  // the visit that will fetch it is paid now
              lose += extraLoss(O);
              if (lose > 200) continue;
            }
            if (mode) {
              u64 v0 = c.v0, v1 = c.v1;
              lose += losses(v0, v1, s.lost | 1ULL << O).loss - losses(v0, v1, s.lost).loss;
              if (lose > 330) continue;
            }
            const u64 beside = (d2 == 2 ? STEP1[A] : STEP2[A]) & higher & (c.v0 | c.v1);
            u64 e = (((KNIGHT[A] & lower) & (c.v0 | c.v1)) | beside) & enter;
            if (chains && more > 1 && (mode || !alive) && !deep) e |= beside & H;
            if (alive) e &= ~(1ULL << O);
            for (; e; e &= e - 1) {
              const int Q = __builtin_ctzll(e);
              Pos u = c;
              if (!(H >> Q & 1)) pay(u, Q);
              u.value += 3 * sizes[(int)s.up] + 3 + (levels - 3) * (PC(up) - above) - lose;
              u.pos = Q, u.waited = 0, u.offset = d2, u.more = more - 1, u.up = !s.up;
              if (deep)
                for (int k = 0; k < deepCount; k++) {
                  if (!u.depth[k]) continue;
                  const int left2 = u.depth[k] - d2;  // counted from the group that has just sunk past the other one
                  u.depth[k] = max(0, left2);
                  const u64 bit = 1ULL << deepAt[k];
                  if (left2 >= 0) u.y = u.up ? u.y & ~bit : u.y | bit;
                  else { u.y = u.up ? u.y | bit : u.y & ~bit, u.mids++; if (enter & bit) u.midAt = deepAt[k]; }
                }
              u.extra = 0;
              if (alive && !mode) u.stray = d == 1 && above ? 1 : 2, u.strayAt = O;
              if (mode) u.lost |= 1ULL << O;
              push(u, act(p, EXCHANGE, A, levels, Q), index);
            }
          }
        }
      };
      if (onDance) {
        const float cost = extraLoss(at);
        if (cost > 200) return;
        Pos c = s;
        useVisit(c.v0, c.v1, at);
        sinkOn(at, c, cost, here);
        return;
      }
      // Several ways to the square, since they use other squares (until 2026-12-30 only the cheapest). After a wait the knight has to leave the square and come back.
      if (swapHere >> at & 1) for (int k = ways[at].p[0].n == 0 && s.waited, n = min<int>(ways[at].n, k + exchangeWays); k < n; k++) {
        const Path* here2 = &ways[at].p[k];
        Pos b = s;
        follow(b, *here2);
        sinkOn(at, b, 0, *here2);
        if (openGroups && more & 1 && (opt1 | opt2) >> at & 1 && !(b.did >> at & 1)) {   // the opposite dance square may have started in the other group
          const bool was = up >> (63 - at) & 1;
          b.y ^= 1ULL << (63 - at), b.did |= 1ULL << at;
          if (opt2 >> at & 1) b.late |= 1ULL << at;
          if (waitPrice) b.value -= waitPrice[at];
          sinkOn(at, b, 0, *here2, !was);
        }
      }
      if (swapNext >> at & 1) for (int k = 0; k < min<int>(ways[at].n, exchangeWays); k++) {
        const Path& p = ways[at].p[k];
        Pos b = s;
        follow(b, p);
        for (u64 m2 = H & (up | canUp) & (b.v0 | b.v1) & ((up >> at & 1) ? KNIGHT[at] : d == 1 ? STEP2[at] : STEP1[at]); m2; m2 &= m2 - 1) {
          const int m = __builtin_ctzll(m2);
          const float cost = extraLoss(m);
          if (cost > 200) continue;
          Pos c = b;
          useVisit(c.v0, c.v1, m);
          if (canUp >> m & 1) {   // it started up after all
            const int q = 63 - m;
            c.y ^= 1ULL << m, c.did |= 1ULL << q, c.late |= 1ULL << q;
            if (waitPrice) c.value -= waitPrice[q];
          }
          sinkOn(m, c, cost, p);
        }
      }
    }
  }
};
