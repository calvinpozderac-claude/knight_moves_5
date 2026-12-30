// The beam over the ways to a board (mergelib.cpp) with a learned order instead of three guesses. Included by mergelib.cpp and linelab.cpp.
//
// The network sees every square with its height above the lower group of the board, the visits left there, what a visit costs, and the group in which the square must end, the
// knight's square, and the square on which the way must end. Its output is what the rest of the way will cost, in tens of minutes times `scale` (the average price of a visit
// divided by 1.5); only positions after equally many jumps are compared.
// linelab.cpp trains it on known ways: every position on them should be ranked ahead of its rivals.
#pragma once
#include "../src/simd.h"
#include "../src/toll.h"

#ifndef LINENET_D1
#define LINENET_D1 48
#define LINENET_D2 16
#endif
struct LineNet {
  static const int D1 = LINENET_D1, D2 = LINENET_D2, HEIGHTS = 25, SLOTS = 8, CLASSES = 6, SQUARES = 64 * HEIGHTS * SLOTS * CLASSES, STEPS = 6, ROWS = SQUARES + 64 + 65 + 64 * STEPS;
  vector<float> rows = vector<float>((size_t)ROWS * D1);
  float b1[D1] = {}, w2[D2][D1] = {}, b2[D2] = {}, w3[D2] = {}, b3 = 0;
  alignas(64) float byColumn[D1][D2];
  bool ready = false;
  vector<float> later;   // like WalkNet2::later: [second, third visit still left][class][square, height, slot]
  bool loadLater(const string& fn) {
    ifstream f(fn + ".more", ios::binary);
    int32_t head[4];
    if (!f.read((char*)head, sizeof head) || head[0] != 0x4D4F5245 || head[1] != D1 || head[2] != 64 * HEIGHTS * SLOTS || head[3] != CLASSES) return false;
    later.resize((size_t)2 * CLASSES * 64 * HEIGHTS * SLOTS * D1);
    if (!f.read((char*)later.data(), later.size() * 4)) later.clear();
    return !later.empty();
  }
  void finish() { for (int j = 0; j < D2; j++) for (int i = 0; i < D1; i++) byColumn[i][j] = w2[j][i]; ready = true; }
  // slot: a dance square: see danceSlot; another square: visits left, + 4 if it must end in the upper group
  // There is a set of rows for each price in KNOT; `mixed` makes the rows for given prices (those of the two next knots in the right proportion), and `row` is a number among those.
  static const int BASE = 64 * HEIGHTS * SLOTS, MIXED = BASE + 64 + 65 + 64 * STEPS;
  // Slot of a dance square, by how much more it costs if it ends up in the upper group than in the lower one: 0 must go down, 1 up, 5 and 6 should, 3 and 4 rather should, 2 all the same
  static int danceSlot(float more) { return more >= 100 ? 0 : more <= -100 ? 1 : more >= 30 ? 5 : more <= -30 ? 6 : more >= 8 ? 3 : more <= -8 ? 4 : 2; }
  // what it costs to arrive on a square rather than on the best one, in STEPS classes
  static int entryClass(float more) { return more < 5 ? 0 : more < 15 ? 1 : more < 35 ? 2 : more < 70 ? 3 : more < 140 ? 4 : 5; }
  static int entryRow(int q, int c) { return BASE + 64 + 65 + q * STEPS + c; }
  static constexpr float KNOT[CLASSES] = {0, 8, 18, 30, 45, 62};
  static int row(int q, int y, int slot) { return (q * HEIGHTS + max(0, min(HEIGHTS - 1, y))) * SLOTS + slot; }
  void mixed(const float (*step)[4], u64 squares, vector<float>& to) const {   // squares: those that have a price; step: for the next visit, by the number of visits left
    to.resize((size_t)MIXED * D1);
    memcpy(&to[(size_t)BASE * D1], &rows[(size_t)SQUARES * D1], (size_t)(MIXED - BASE) * D1 * sizeof(float));
    for (int q = 0; q < 64; q++) {
      int at[4];
      float part[4];
      for (int v = 0; v < 4; v++) {
        const float p = squares >> q & 1 ? step[q][v] : 0;
        int k = 0;
        while (k < CLASSES - 2 && p >= KNOT[k + 1]) k++;
        at[v] = k, part[v] = max(0.f, min(1.f, (p - KNOT[k]) / (KNOT[k + 1] - KNOT[k])));
      }
      for (int r = q * HEIGHTS * SLOTS; r < (q + 1) * HEIGHTS * SLOTS; r++) {
        const int k = at[r & 3];
        const float b = part[r & 3], a = 1 - b;
        const float *x = &rows[(size_t)(r * CLASSES + k) * D1], *y = x + D1;
        float* z = &to[(size_t)r * D1];
        for (int i = 0; i < D1; i++) z[i] = a * x[i] + b * y[i];
        if (!later.empty()) for (int nth = 0, v = r & 3; nth + 2 <= v; nth++) {   // the visits after the next one
          const int w = v - 1 - nth;
          const float b2 = part[w], a2 = 1 - b2;
          const float *x2 = &later[(size_t)((nth * CLASSES + at[w]) * BASE + r) * D1], *y2 = x2 + (size_t)BASE * D1;
          for (int i = 0; i < D1; i++) z[i] += a2 * x2[i] + b2 * y2[i];
        }
      }
    }
  }
  static void sub(float* a, const vector<float>& from, int r) {
    const float* x = &from[(size_t)r * D1];
    for (int k = 0; k < D1; k += 16) _mm512_storeu_ps(a + k, _mm512_sub_ps(_mm512_loadu_ps(a + k), _mm512_loadu_ps(x + k)));
  }
  static void add(float* a, const vector<float>& from, int r) {
    const float* x = &from[(size_t)r * D1];
    for (int k = 0; k < D1; k += 16) _mm512_storeu_ps(a + k, _mm512_add_ps(_mm512_loadu_ps(a + k), _mm512_loadu_ps(x + k)));
  }
  float out(const float* a) const {
    return lastLayers<D1, D2>(a, &byColumn[0][0], b2, w3, b3);
  }
  bool load(const string& fn) {
    ifstream f(fn, ios::binary);
    int32_t head[4];
    const int before = 64 * HEIGHTS * SLOTS, fixed = SQUARES + 64 + 65;   // networks without prices; networks that know only fixed groups and arrival squares
    if (!f.read((char*)head, sizeof head) || head[0] != 0x4C494E45 || head[1] > D1 || head[2] > D2 || (head[3] != ROWS && head[3] != fixed && head[3] != before + 64 + 65)) return false;
    auto get = [&](void* x, size_t n) { return (bool)f.read((char*)x, n); };
    bool ok = true;
    const int A = head[1], B = head[2];
    if (head[3] == ROWS || head[3] == fixed) for (int r = 0; r < head[3] && ok; r++) ok = get(&rows[(size_t)r * D1], A * 4);
    else if (A != D1) return false;
    else {
      vector<float> old((size_t)head[3] * D1);
      ok = get(old.data(), old.size() * 4);
      for (int r = 0; r < before; r++) for (int c = 0; c < CLASSES; c++) memcpy(&rows[(size_t)(r * CLASSES + c) * D1], &old[(size_t)r * D1], D1 * 4);
      memcpy(&rows[(size_t)SQUARES * D1], &old[(size_t)before * D1], (size_t)129 * D1 * 4);
    }
    if (head[3] == fixed)   // a first guess for the dance squares that only should go somewhere
      for (int q = 0; q < 64; q++) for (int y = 0; y < HEIGHTS; y++) for (int c = 0; c < CLASSES; c++) for (int s = 3; s < 7; s++)
        memcpy(&rows[(size_t)(((q * HEIGHTS + y) * SLOTS + s) * CLASSES + c) * D1], &rows[(size_t)(((q * HEIGHTS + y) * SLOTS + (s & 1 ? 0 : 1)) * CLASSES + c) * D1], D1 * 4);
    fill(b1, b1 + D1, -1.f), fill(&w2[0][0], &w2[0][0] + D1 * D2, 0.f), fill(b2, b2 + D2, 0.f), fill(w3, w3 + D2, 0.f);
    ok = ok && get(b1, A * 4);
    for (int j = 0; j < B; j++) ok = ok && get(w2[j], A * 4);
    ok = ok && get(b2, B * 4) && get(w3, B * 4) && get(&b3, 4);
    if (ok) finish(), loadLater(fn);
    return ok;
  }
  bool save(const string& fn) const {
    ofstream f(fn, ios::binary);
    const int32_t head[4] = {0x4C494E45, D1, D2, ROWS};
    auto put = [&](const void* x, size_t n) { f.write((const char*)x, n); };
    put(head, sizeof head), put(rows.data(), rows.size() * 4), put(b1, sizeof b1), put(w2, sizeof w2), put(b2, sizeof b2), put(w3, sizeof w3), put(&b3, 4);
    return f.good();
  }
};

struct LineBeam {
  struct Back { int parent; int16_t w; int8_t q; };
  struct Child { float f; int parent; int16_t D; int8_t q; int sum = -1; };   // sum: where the sum of the network's rows for the position (without the knight) is kept
  struct Found { float cost; int level, index, w, gain, end; u64 low, b0, b1; int T, away; };   // away: height of the loose points
  struct Lesson {   // the good position first
    vector<array<int32_t, 66>> row; vector<float> known, weight; array<float, 64> price; array<int8_t, 64> entry;
    float step[64][4]; bool stepped = false;
    void write(ostream& f) const {   // for plans/train_sides.py
      const int32_t head[2] = {(int32_t)row.size(), stepped ? 5 : 3};
      f.write((const char*)head, 8);
      if (stepped) f.write((const char*)step, sizeof step); else f.write((const char*)price.data(), 256);
      f.write((const char*)entry.data(), 64);
      for (size_t i = 0; i < row.size(); i++) {
        uint16_t r[66];
        for (int k = 0; k < 66; k++) r[k] = row[i][k];
        f.write((const char*)r, sizeof r), f.write((const char*)&known[i], 4), f.write((const char*)&weight[i], 4);
      }
    }
  };
  Goal G;
  // Limits for groups of squares: after a visit at least `floor` visits must be left on the squares together (as many as the limit leaves unused).
  struct Cap { u64 squares; int floor; };
  vector<Cap> caps;
  const Toll* toll = nullptr;   // prices of groups of squares; they are not part of the costs that are added up, but decide with
  static int leftOn(u64 b0, u64 b1, u64 squares) { return PC(b0 & squares) + 2 * PC(b1 & squares); }
  const LineNet* net = nullptr;
  int8_t target[64];
  vector<float> table;   // of the network, for the prices of this problem
  int entryAt = 64;
  int same = getenv("LINE_SAME") ? atoi(getenv("LINE_SAME")) : 40, open = 6, layer = 0;   // same: positions with the same heights and the same square of the knight that may be kept
  // How many different levels of points that still have to sink a position may have after so many jumps. Until 2026-12-29 there was a tighter limit (0 more), taken over from the first
  // version of the beam: most of the best known ways stand exactly on it, and some of them are beyond it.
  static inline const int moreLevels = getenv("LINE_LEVELS") ? atoi(getenv("LINE_LEVELS")) : 3;
  // Visits that the later part of the tour needs. With `gift` they may be used all the same: every visit too many costs so much, at most `mostGifts` of them (State::ex counts
  // them). Without it the starts must have them taken off already.
  int taken[64] = {};
  // Points off the dance that may stay behind (not in G.rest): the network sees them as points that have arrived. How high they stay counts, because a point that sinks with a group
  // makes every wait of that group a minute longer.
  u64 loose = 0;
  bool someone = false;   // true: somebody else will bring the loose points to their places, and their heights do not count (for a bound over all places)
  int looseHeight(const int16_t* z) const { if (someone) return 0; int r = 0; for (u64 t = loose; t; t &= t - 1) r += z[__builtin_ctzll(t)]; return r; }
  int rowAt(int q, int z, u64 b0, u64 b1) const { return loose >> q & 1 ? LineNet::row(q, G.up - G.low, 4 + (slot(q, b0, b1) & 3)) : LineNet::row(q, z - G.low, slot(q, b0, b1)); }
  float gift = 0;
  int mostGifts = 0;
  float scale = 1;     // of what the network says; it was trained with 1.5 minutes per visit
  bool sharp = true;   // false: the guesses of mergelib.cpp decide, for the first lessons
  vector<float> sums, sumsNow;     // of the positions of this layer, D1 numbers each / of those that come after them
  vector<vector<Back>> hist;
  vector<State> cur, next, look;
  vector<Child> v;
  unordered_map<u64, Found> found;
  // Known good ways that stay in the beam to their end, whatever the network thinks of them: all positions after the climb, the first one among the starts. So the beam also looks at
  // everything that differs from one of them in a few jumps. To be set before run().
  vector<vector<State>> seeds;

  void begin() {
    for (int q = 0; q < 64; q++) target[q] = !(G.dance >> q & 1) ? (G.end[q] == G.up ? 4 : 0) : LineNet::danceSlot(G.label[q][0] - G.label[q][1]);
    if (!G.stepped) for (int q = 0; q < 64; q++) for (int v = 0; v < 4; v++) G.step[q][v] = G.view[q][v] = G.price[q];
    if (net) net->mixed(G.view, ~G.dance & ~(1ULL << 63) & ~1ULL, table);
    // the best square to arrive on, and what the others cost more
    float least = 1e9f;
    entryAt = 64;
    for (int q = 0; q < 64; q++) if (G.entry[q] < least) least = G.entry[q], entryAt = q;
    for (int q = 0; q < 64; q++) entryStep[q] = G.dance >> q & 1 || !q || q == 63 ? -1 : LineNet::entryClass(G.entry[q] - least);
    if (net) {
      memcpy(constant, net->b1, sizeof net->b1);
      LineNet::add(constant, table, LineNet::BASE + 64 + entryAt);
      for (int q = 0; q < 64; q++) if (entryStep[q] >= 0) LineNet::add(constant, table, LineNet::entryRow(q, entryStep[q]));
    }
  }
  int8_t entryStep[64];
  float constant[LineNet::D1];   // of the network's first layer: what is the same for all positions of this problem
  int slot(int q, u64 b0, u64 b1) const { return target[q] + (G.dance >> q & 1 ? 0 : max(0, (int)(b0 >> q & 1) + 2 * (int)(b1 >> q & 1) - (gift > 0 ? taken[q] : 0))); }
  bool over(const State& s, int q) const { return gift > 0 && visitsLeft(s, q) <= taken[q]; }   // is one more visit of q one too many?
  // rows of the position after a wait (heights z, visits b0, b1) with the knight on q
  void rowsOf(const int16_t* z, u64 b0, u64 b1, int q, array<int32_t, 66>& r) const {
    for (int i = 0; i < 64; i++) r[i] = rowAt(i, z[i], b0, b1);
    r[64] = LineNet::BASE + q, r[65] = LineNet::BASE + 64 + entryAt;
  }
  // starts: positions after the climbs, `sc` is what their visits cost less what their waits have gained. aim: a known way to follow, for lessons (or null). Returns the
  // number of different ways found; lost: the jump after which the known way was no longer in the beam (-1: never)
  int run(const vector<State>& starts, int width, int jumps, float limit, u64 r, float noise, size_t most, const vector<State>* aim = nullptr, vector<Lesson>* lessons = nullptr, int* lost = nullptr) {
    begin();
    const State s0 = startState();
    int first = 0;
    for (int i = 0; i < 64; i++) first += s0.z[i];
    cur = starts, found.clear(), hist.assign(1, {});
    float tooDear = 1e30f;
    for (int i = 0; i < (int)cur.size(); i++) hist[0].push_back({i, 0, 0});
    if (lost) *lost = -1;
    const bool ranked = net && sharp;
    if (ranked) {
      sumsNow.resize(cur.size() * LineNet::D1);
      for (size_t i = 0; i < cur.size(); i++) {
        float* a = &sumsNow[i * LineNet::D1];
        memcpy(a, constant, sizeof constant);
        for (int q = 0; q < 64; q++) LineNet::add(a, table, rowAt(q, cur[i].z[q], cur[i].b0, cur[i].b1));
      }
    }
    int at = -1;   // the known way in the beam
    if (aim) {
      for (int i = 0; i < (int)cur.size() && at < 0; i++) if (alike(cur[i], (*aim)[0])) at = i;
      if (at < 0) return 0;
    }
    bool gone = false;
    vector<int> seedAt(seeds.size(), -1);   // where the seeds are in `cur`
    vector<Child> seedNext(seeds.size());
    vector<vector<int>> seedsOf;
    if (!seeds.empty()) {
      unordered_map<u64, int> where;
      auto keyOf = [](const State& s) { return mixKey(hashHeights(s.z) ^ ZP[s.pos], s.b0, s.b1); };
      for (int i = 0; i < (int)cur.size(); i++) where.emplace(keyOf(cur[i]), i);
      for (size_t k = 0; k < seeds.size(); k++) if (seeds[k].size() > 1) if (const auto it = where.find(keyOf(seeds[k][0])); it != where.end() && alike(cur[it->second], seeds[k][0])) seedAt[k] = it->second;
    }
    for (int j = 0; j < jumps && !cur.empty(); j++) {
      if (!seeds.empty()) {
        seedsOf.assign(cur.size(), {});
        for (size_t k = 0; k < seeds.size(); k++) { seedNext[k].parent = -1; if (seedAt[k] >= 0) seedsOf[seedAt[k]].push_back(k); }
      }
      v.clear(), sums.clear();
      const int tooMany = max(3, 15 - (int)(.45 * j)) + moreLevels;
      int good = -1;
      for (int i = 0; i < (int)cur.size(); i++) {
        const State& s = cur[i];
        const int p = s.pos, A = s.z[p], O = 63 - p;
        const u64 m = atLevel(s.z, A) & ~(1ULL << O);
        const int n = PC(m);
        const bool level = s.z[O] == A;
        const u64 with = m & G.rest & (m & G.rest & ~G.spares ? ~G.spares : ~0ULL);
        int deepest = with && p ? 60 : 0, goal = -100;
        for (u64 t = with; t; t &= t - 1) { const int q = __builtin_ctzll(t); deepest = min(deepest, A - G.end[q]), goal = max(goal, G.end[q]); }
        deepest = min(deepest, 62);
        Judged known[64];
        bool have[64] = {};
        int summed[64];
        memset(summed, -1, sizeof summed);
        alignas(64) int16_t z[64];
        u64 b0 = s.b0, b1 = s.b1;
        useVisit(b0, b1, p);
        // the sum after a wait of D levels: from that of the position itself, with the rows of the squares that change
        auto sumOf = [&](int D) -> int {
          if (summed[D] >= 0) return summed[D];
          const int at2 = summed[D] = sums.size() / LineNet::D1;
          sums.resize(sums.size() + LineNet::D1);
          float* a = &sums[(size_t)at2 * LineNet::D1];
          const u64 changed = D ? m | 1ULL << p | (level ? 0 : 1ULL << O) : 1ULL << p;
          if (2 * PC(changed) < 64) {
            memcpy(a, &sumsNow[(size_t)i * LineNet::D1], LineNet::D1 * sizeof(float));
            for (u64 t = changed; t; t &= t - 1) {
              const int q = __builtin_ctzll(t), now = m >> q & 1 ? s.z[q] - D : q == O && !level ? s.z[q] + D : s.z[q];
              const int r0 = rowAt(q, s.z[q], s.b0, s.b1), r1 = rowAt(q, now, b0, b1);
              if (r0 != r1) LineNet::sub(a, table, r0), LineNet::add(a, table, r1);
            }
          } else {
            memcpy(a, constant, sizeof constant);
            for (int q = 0; q < 64; q++) LineNet::add(a, table, rowAt(q, m >> q & 1 ? s.z[q] - D : q == O && !level && D ? s.z[q] + D : s.z[q], b0, b1));
          }
          return at2;
        };
        const auto level_ = [&](int D) {
          memcpy(z, s.z, sizeof z);
          if (D) {
            for (u64 t = m; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
            if (!level) z[O] += D;
          }
        };
        auto after = [&](int D) -> const Judged& {
          if (have[D]) return known[D];
          have[D] = true;
          level_(D);
          static const bool plainJudge = getenv("LINE_PLAINJUDGE") != nullptr;
          known[D] = judge(G, z, plainJudge ? 0 : (b0 | b1) & ~G.dance & ~(1ULL << 63));
          if (!D || !known[D].ok || !known[D].done) return known[D];
          known[D].ok = false;   // the board
          float cost = s.sc + G.entry[p] - (level ? 0 : D) + (loose ? looseHeight(z) : 0);
          u64 lowSet = 0;
          int sum = 0;
          for (u64 t = G.dance; t; t &= t - 1) { const int q = __builtin_ctzll(t); if (z[q] == G.low) lowSet |= 1ULL << q; cost += G.label[q][z[q] == G.low]; }
          if (G.dance >> p & 1 || G.entry[p] >= 1e8f || cost > limit) return known[D];
          for (int q = 0; q < 64; q++) sum += z[q];
          const Found x{cost, j, i, D, s.T + n * D - first + sum, p, lowSet, s.b0, s.b1, s.T + n * D, loose ? looseHeight(z) : 0};
          u64 h = (lowSet * 0x9E3779B97F4A7C15ULL) ^ (u64)(p * 1000 + x.gain) * 0xC2B2AE3D27D4EB4FULL;
          h = (h ^ s.b0) * 0xBF58476D1CE4E5B9ULL, h = (h ^ h >> 31 ^ s.b1) * 0x94D049BB133111EBULL;
          const auto it = found.find(h);
          // When there are too many, the most expensive ones go. (Until 2026-12-30 the first ones stayed and all later ones were lost. For a board with given groups the list was full of ways to
          // other boards before the right ones came: for a third of the boards of known tours the search said that there is no way at all.)
          if (it != found.end()) { if (cost < it->second.cost) it->second = x; }
          else if (cost < tooDear) {
            found[h] = x;
            if (found.size() >= most * 8) {
              vector<float> c;
              c.reserve(found.size());
              for (auto& y : found) c.push_back(y.second.cost);
              nth_element(c.begin(), c.begin() + most * 4, c.end());
              tooDear = c[most * 4];
              for (auto y = found.begin(); y != found.end();) if (y->second.cost >= tooDear) y = found.erase(y); else ++y;
            }
          }
          return known[D];
        };
        if (goal > -100 && A > goal && A - goal <= deepest) after(A - goal);
        u64 left = s.b0 | s.b1;
        for (auto& c : caps) if (leftOn(s.b0, s.b1, c.squares) - (int)(c.squares >> p & 1) <= c.floor) left &= ~c.squares;   // the present stay is not taken off yet
        float tollNow = 0, tollStep[64];
        if (toll) tollNow = toll->steps(j + 1, s.b0, s.b1, p, tollStep);
        for (int q : neighbours[p]) {
          if (q == 63 || !(left >> q & 1) || G.dance >> q & 1) continue;
          const bool extra = over(s, q);
          if (extra && s.ex >= mostGifts) continue;
          const int k = jumpType[p][q] == 1 ? 2 : jumpType[p][q] == 2 ? 1 : 0;
          auto put = [&](int D) {
            if (D < 0 || D > deepest) return;
            const Judged& x = after(D);
            if (!x.ok || x.groups > tooMany) return;
            float f = s.sc + G.step[q][visitsLeft(s, q)] + (extra ? gift : 0) - (D && !level ? D : 0) + (toll ? tollNow + tollStep[q] : 0);
            if (loose && !someone) f += looseHeight(s.z) - (D ? D * PC(m & loose) : 0) + (D && !level && loose >> O & 1 ? D : 0);
            int sumAt = -1;
            if (ranked) {
              sumAt = sumOf(D);
              float y[LineNet::D1];
              memcpy(y, &sums[(size_t)sumAt * LineNet::D1], sizeof y);
              LineNet::add(y, table, LineNet::BASE + q);
              f += 10 * scale * net->out(y);
            } else f += x.h + G.perWait * 0;
            if (noise > 0) f += noise * (float)((rng(r) >> 40) * (1.0 / (1 << 24)));
            v.push_back({f, i, (int16_t)D, (int8_t)q, sumAt});
          };
          if (s.z[q] == A) {
            if (k) continue;
            put(0);
            for (int D = 1; D <= deepest; D++) if (D <= open || A - D == goal || atLevel(s.z, A - D)) put(D);
          } else {
            put(A + k - s.z[q]);
            if (k) put(A - k - s.z[q]);
          }
        }
        if (aim && i == at && !gone && j + 1 < (int)aim->size())
          for (int c = v.size() - 1; c >= 0 && v[c].parent == i; c--)
            if (State o; v[c].q == (*aim)[j + 1].pos && step(s, v[c].D, v[c].q, o) && alike(o, (*aim)[j + 1])) { good = c; break; }
        if (!seeds.empty()) for (int k : seedsOf[i]) if (j + 1 < (int)seeds[k].size())
          for (int c = v.size() - 1; c >= 0 && v[c].parent == i; c--)
            if (State o; v[c].q == seeds[k][j + 1].pos && step(s, v[c].D, v[c].q, o) && alike(o, seeds[k][j + 1])) { seedNext[k] = v[c]; break; }
      }
      if (v.empty()) break;
      const Child own = good >= 0 ? v[good] : Child();
      if (aim && j + 1 < (int)aim->size() && !gone && good < 0) { gone = true; if (lost && *lost < 0) *lost = 1000 + j; if (lessons) return found.size(); }
      layer = j;
      if (lessons && good >= 0) teach(*lessons, own, width, r);
      const auto better = [](const Child& a, const Child& b) { return a.f < b.f; };
      const size_t enough = min(v.size(), (size_t)width * 4);
      if (enough < v.size()) nth_element(v.begin(), v.begin() + enough, v.end(), better), v.resize(enough);
      sort(v.begin(), v.end(), better);
      next.clear(), hist.push_back({});
      struct Same { int count = 0, last = -1; };
      unordered_map<u64, Same> shape;
      vector<int> before;
      shape.reserve(width * 2), before.reserve(width);
      const u64 useful = G.rest & ~(1ULL << 63);
      int now = -1;
      vector<int> from;
      from.reserve(width + 1);
      auto keep = [&](const Child& x, bool must) {
        const State& s = cur[x.parent];
        State o;
        if (!step(s, x.D, x.q, o)) return;
        const bool extra = over(s, x.q);
        o.in = 0, o.pd = 0, o.ex = s.ex + extra;
        Same& c = shape[hashHeights(o.z) ^ ZP[o.pos]];
        if (!must) {
          if (c.count >= same) return;
          for (int k = c.last; k >= 0; k = before[k]) {
            const State& a = next[k];
            if (!(~((a.b1 & ~o.b1) | (~(a.b1 ^ o.b1) & (a.b0 | ~o.b0))) & useful)) return;
          }
          // (Until 2026-12-28 a position was dropped here if the knight could not get to any group that still has to sink. That looked only at the present levels and forgot the
          // group in which the knight stands, if that consists of dance squares and h8: the position after every climb. A fifth of the known ways was lost.)
          if (reach(G, o).second == 99) return;   // a gap in the ladder up to a group that still has to sink
        }
        before.push_back(c.last), c.last = next.size(), c.count++;
        o.sc = s.sc + G.step[x.q][visitsLeft(s, x.q)] + (extra ? gift : 0) - (x.D && s.z[63 - s.pos] != s.z[s.pos] ? x.D : 0);
        hist.back().push_back({x.parent, (int16_t)(o.T - s.T), x.q});
        next.push_back(o), from.push_back(x.sum);
      };
      if (lessons && good >= 0) keep(own, true), now = 0;
      const auto equal = [](const Child& a, const Child& b) { return a.parent == b.parent && a.q == b.q && a.D == b.D; };
      vector<Child> carried;
      if (!seeds.empty()) for (size_t k = 0; k < seeds.size(); k++) {
        seedAt[k] = -1;
        const Child& x = seedNext[k];
        if (x.parent < 0) continue;
        if (now == 0 && equal(x, own)) { seedAt[k] = 0; continue; }
        for (size_t c = 0; c < carried.size() && seedAt[k] < 0; c++) if (equal(x, carried[c])) seedAt[k] = (int)c + (now == 0);
        if (seedAt[k] >= 0) continue;
        const int before2 = next.size();
        keep(x, true);
        if ((int)next.size() > before2) carried.push_back(x), seedAt[k] = before2;
      }
      for (auto& x : v) {
        if ((int)next.size() >= width) break;
        if (now == 0 && equal(x, own)) continue;
        bool there = false;
        for (auto& y : carried) if (equal(x, y)) { there = true; break; }
        if (!there) keep(x, false);
      }
      if (aim && !lessons && !gone && j + 1 < (int)aim->size()) {
        for (int i = 0; i < (int)next.size() && now < 0; i++) if (alike(next[i], (*aim)[j + 1])) now = i;
        if (now < 0) { gone = true; if (lost) *lost = j; }
      }
      at = now;
      if (ranked) {
        sumsNow.resize(next.size() * LineNet::D1);
        for (size_t i = 0; i < next.size(); i++) memcpy(&sumsNow[i * LineNet::D1], &sums[(size_t)from[i] * LineNet::D1], LineNet::D1 * sizeof(float));
      }
      swap(cur, next);
    }
    return found.size();
  }
  static bool alike(const State& a, const State& b) { return a.pos == b.pos && a.b0 == b.b0 && a.b1 == b.b1 && !memcmp(a.z, b.z, sizeof a.z); }
  void teach(vector<Lesson>& to, const Child& own, int width, u64& r) {
    if (v.size() < 6) return;
    vector<pair<float, int>> order(v.size());
    for (size_t i = 0; i < v.size(); i++) order[i] = {v[i].f, (int)i};
    sort(order.begin(), order.end());
    Lesson l;
    auto put = [&](const Child& x, float weight) {
      const State& s = cur[x.parent];
      State o;
      if (!step(s, x.D, x.q, o)) return;
      array<int32_t, 66> row;
      rowsOf(o.z, o.b0, o.b1, x.q, row);
      l.row.push_back(row), l.weight.push_back(weight);
      l.known.push_back((s.sc + (toll ? toll->at(layer + 1, o.b0, o.b1, x.q) : 0) + G.step[x.q][visitsLeft(s, x.q)] - (x.D && s.z[63 - s.pos] != s.z[s.pos] ? x.D : 0) + (loose ? looseHeight(o.z) : 0)) / (10 * scale));
    };
    put(own, 0);
    const int n = order.size(), a = min(n, 2 * width), b = min(n, 10 * width) - a, c = n - a - b;
    auto some = [&](int from, int size, int count) {
      for (int k = 0; k < count && size > 0; k++) {
        const Child& x = v[order[from + rng(r) % size].second];
        if (x.parent == own.parent && x.q == own.q && x.D == own.D) continue;
        put(x, size / (float)count);
      }
    };
    some(0, a, 12), some(a, b, 8), some(a + b, c, 4);
    for (int q = 0; q < 64; q++) l.price[q] = q && q < 63 && !(G.dance >> q & 1) ? G.price[q] : 0;
    l.stepped = G.stepped;
    for (int q = 0; q < 64; q++) for (int v = 0; v < 4; v++) l.step[q][v] = q && q < 63 && !(G.dance >> q & 1) ? G.view[q][v] : 0;
    for (int q = 0; q < 64; q++) l.entry[q] = entryStep[q];
    to.push_back(move(l));
  }
  // a way as text, with the levels of its last wait
  string text(const Found& f, const vector<string>& prefix) const {
    vector<Move> m;
    int i = f.index;
    for (int l = f.level; l > 0; l--) m.push_back({hist[l][i].w, hist[l][i].q}), i = hist[l][i].parent;
    reverse(m.begin(), m.end());
    return prefix[hist[0][i].parent] + (m.empty() ? "" : ", ") + movesText(m) + " +" + to_string(f.w);
  }
};
