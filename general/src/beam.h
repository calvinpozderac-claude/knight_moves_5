// One beam for the whole tour: all positions after k jumps compete with each other, whatever they look like, and the best `width`
// of them go on. It starts from any position of a line (a known tour, or just the start), and every way to h8 that it meets is a tour.
#pragma once
#include "net.h"

struct Settings {
  int width = 200;
  float noise = 0;       // chance in the scores, in units of 100 minutes
  float alike = .15f;    // largest share of the beam with the same heights
  int free = 20;         // longest wait before a jump inside the group
  u64 seed = 1;
  float strata = 0;      // this share of the beam is divided by minutes: so many places for the best positions of every step of 64 minutes around the leader. The
                         // network is off by more than a better plan brings within a few jumps, so plans that pay later need places of their own
  bool keep = false;     // the positions of the line stay in the beam at every jump, so all ways to leave it are searched at once
  bool leave = false;    // the first move must not be the line's
  int last = MOST;       // stop after so many jumps
  bool plain = false;    // no network: a plain score that only counts minutes and the levels between the knight and h8
  float minutes = .1f, gap = .5f, deep = 0;   // what 100 minutes, one of these levels, and a level that h8 has sunk are worth there
  const vector<u64>* known = nullptr;   // sorted keys of heights that good tours go through, and the jumps at which this run must keep off them
  int offFrom = 0, offTo = 0;
  u64 noDance = 0;       // on these squares no waits of 3 levels and more with 12 points and more: so the tour has to dance on other squares
  bool still = false;    // no wait before the first jump (the position is one after a wait; plans/fitter.h)
  int below = 99, belowUntil = 0;   // before so many jumps the knight must not stand higher than this level (a1 begins at 0, h8 at 17)
  u64 whimSeed = 0;      // 0: other whims in every run
  float whim = 0;        // every run may like or dislike visits of some squares and waits on them, by about so much
  float style = 0;       // the same for kinds of moves: long or short waits of small or large groups, what the opposite point does, steps up or down
  int styleFrom = 0, styleTo = MOST;   // at these jumps
};
struct Row {  // a position as the trainer reads it
  i8 h[64];
  u64 v0, v1;
  int T;
  u8 q, n, pad[2];
};
struct Lesson {  // a position of a good line and others it had to compete with; weight: how many of these each stands for
  static const int N = 32;
  Row row[N];
  float weight[N];
  int left;      // minutes from the good position to the end of its line
  int rank;      // its rank in the beam
};
struct Outcome {  // a position that some beam has met, and the longest tour that came out of it there
  Row row;
  int final, jumps;   // minutes and jumps of that tour
};
static_assert(sizeof(Row) == 88 && sizeof(Lesson) == 88 * 32 + 136 && sizeof(Outcome) == 96);
static inline void copyRow(const Pos& t, Row& r) {
  memcpy(r.h, t.h, 64);
  r.v0 = t.v0, r.v1 = t.v1, r.T = t.T, r.q = t.p, r.n = t.n, r.pad[0] = r.pad[1] = 0;
}

struct Found {
  int T, n, par;  // minutes; the last jump starts from position `par` after n jumps
  Move last;
};

struct Beam {
  struct Cand {
    float sc;
    int par;
    Move m;
    u16 T;
  };
  struct Way {
    int par;  // -1: a position of the line itself
    Move m;
  };
  struct Set {  // of keys, emptied in no time
    vector<u64> k;
    vector<int> count;
    u64 mask = 0, era = 1;
    void reset(size_t n) {
      size_t c = 64;
      while (c < n * 4) c *= 2;
      if (c != k.size()) k.assign(c, 0), count.assign(c, 0), mask = c - 1;
      era = era * 0x9E3779B97F4A7C15ULL | 1;
      fill(k.begin(), k.end(), 0);
    }
    int& at(u64 x) {
      x = x ? x : 1;
      size_t i = x & mask;
      while (k[i] && k[i] != x) i = (i + 1) & mask;
      if (!k[i]) k[i] = x, count[i] = 0;
      return count[i];
    }
  };
  vector<Pos> cur, next;
  vector<Cand> cs;
  vector<vector<Way>> ways = vector<vector<Way>>(MOST + 2);
  vector<Found> found;   // the best tours, best first, one for every number of minutes
  Set same, shape;
  static const int STEPS = 17;
  vector<int> steps[STEPS];
  long scored = 0;
  vector<int> rank;      // of the line's positions among all candidates; -1: not followed there
  int paths = 3;         // ways to h8 per run whose positions become outcomes

  // From states[cut] of a line. lessons: where to put what the network can learn from this line (left: its total minutes).
  // outcomes: some of the positions of the beam that led to a tour.
  void run(const Net& net, const Settings& p, const Line& line, const vector<Pos>& states, int cut, vector<Lesson>* lessons = nullptr, vector<Outcome>* outcomes = nullptr) {
    const int W = p.width;
    u64 r = p.seed * 0x9E3779B97F4A7C15ULL | 1;
    for (int i = 0; i < 4; i++) rng(r);
    found.clear(), rank.assign(MOST + 2, -1);
    lowLevel = p.below, lowUntil = p.belowUntil;
    u64 rw = p.whimSeed ? p.whimSeed * 0x9E3779B97F4A7C15ULL | 1 : r;
    for (int i = 0; i < 64; i++) {
      const auto chance = [&] { return p.whim > 0 ? p.whim * (float)(uniform(rw) + uniform(rw) + uniform(rw) - 1.5) * 2 : 0.f; };
      visitWhim[i] = chance(), waitWhim[i] = chance();
    }
    styled = p.style > 0;
    if (styled) {
      const auto chance = [&](double share) { return uniform(rw) < share ? p.style * (float)(uniform(rw) + uniform(rw) + uniform(rw) - 1.5) * 2 : 0.f; };
      for (auto& x : waitStyle) for (auto& y : x) y = chance(.5);
      for (auto& x : oppositeStyle) x = chance(.4);
      for (auto& x : stepStyle) x = chance(.4) * .5f;
      styleFrom = p.styleFrom, styleTo = p.styleTo;
    }
    cur.assign(1, states[cut]);
    cur[0].extra = 0;
    ways[cut].assign(1, {-1, {0, 0}});
    bool on = (p.keep || lessons) && cut < (int)line.m.size();   // position 0 of the beam is the line's
    finishes.clear();
    int end = cut;
    firstJump = cut;
    for (int n = cut; n < p.last && !cur.empty(); n++) {
      cs.clear();
      ends[n].assign(cur.size(), {0, 0}), end = n;
      int good = -1;
      for (int i = 0; i < (int)cur.size(); i++) expand(net, p, cur[i], i, n, r, on && i == 0 ? &line.m[n] : nullptr, p.leave && n == cut && n < (int)line.m.size() ? &line.m[n] : nullptr, good);
      on = on && good >= 0;
      const Cand own = on ? cs[good] : Cand();
      if (on) {
        int k = 0;
        for (auto& x : cs) k += x.sc > own.sc;
        rank[n + 1] = k;
      }
      const auto better = [](const Cand& a, const Cand& b) { return a.sc > b.sc; };
      const size_t enough = min(cs.size(), (size_t)(W * 2.5) + 8);
      if (enough < cs.size()) nth_element(cs.begin(), cs.begin() + enough, cs.end(), better);
      sort(cs.begin(), cs.begin() + enough, better);
      if (lessons && on) teach(*lessons, line, states, own, enough, W, n, r);
      next.clear();
      auto& way = ways[n + 1];
      way.clear();
      same.reset(W), shape.reset(W);
      const int most = max(4, (int)(W * p.alike));
      off = p.known && n + 1 >= p.offFrom && n + 1 < p.offTo ? p.known : nullptr;
      if (on) add(own, way, 1 << 30);
      size_t k = 0;
      if (p.strata > 0 && !cs.empty()) {
        const int first = max(1, (int)(W * (1 - p.strata))), quota = max(1, (W - first) / STEPS), T0 = cs[0].T;
        for (; k < enough && (int)next.size() < first; k++) add(cs[k], way, most);
        for (auto& x : steps) x.clear();
        for (int i = k; i < (int)cs.size(); i++) {
          const int b = (cs[i].T - T0 + 32 + 64 * (STEPS / 2)) >> 6;
          if (b >= 0 && b < STEPS) steps[b].push_back(i);
        }
        for (auto& x : steps) {
          const size_t n = min(x.size(), (size_t)quota * 3 + 8), goal = next.size() + quota;
          const auto higher = [&](int a, int b) { return cs[a].sc > cs[b].sc; };
          if (n < x.size()) nth_element(x.begin(), x.begin() + n, x.end(), higher);
          sort(x.begin(), x.begin() + n, higher);
          for (size_t i = 0; i < n && next.size() < goal; i++) add(cs[x[i]], way, most);
        }
      }
      for (; k < enough && (int)next.size() < W; k++) add(cs[k], way, most);
      swap(cur, next);
    }
    if (outcomes && !finishes.empty()) harvest(*outcomes, states[cut], cut, end, r);
    sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.T > b.T; });
  }
  // The best ways to h8 as moves from the root on, at most `most`, those with other visits first: for plans/fitter.h
  void ways_(const Pos& root, int cut, int most, vector<vector<Move>>& to) const {
    vector<pair<int, pair<int, int>>> l;
    for (auto& f : finishes) l.push_back({-ends[f.first][f.second].first, f});
    const size_t look = min(l.size(), (size_t)most * 4);
    partial_sort(l.begin(), l.begin() + look, l.end());
    set<pair<u64, u64>> had;
    for (size_t k = 0; k < look && (int)to.size() < most; k++) {
      vector<Move> back;
      auto [n, i] = l[k].second;
      for (; n > cut; n--) back.push_back(ways[n][i].m), i = ways[n][i].par;
      reverse(back.begin(), back.end());
      alignas(64) Pos s = root, t;
      for (auto& x : back) play(s, groupOf(s), x.d, x.q, t), s = t;
      const u64 m = groupOf(s);
      Options z;
      options(s, m, 20, z);
      Move best{-1, 63};
      for (int j = 0; j < z.n; j++) if (z.m[j].q == 63 && z.m[j].d > best.d && !(z.m[j].d && m >> 63 & 1)) best = z.m[j];
      if (best.d < 0 || !had.insert({s.v0, s.v1}).second) continue;
      back.push_back(best), to.push_back(back);
    }
  }
  // the whole tour of a finish
  Line tour(const Found& f, const Line& line) const {
    vector<Move> back = {f.last};
    int n = f.n, i = f.par;
    while (ways[n][i].par >= 0) {
      back.push_back(ways[n][i].m);
      i = ways[n][i].par, n--;
    }
    Line r;
    r.m.assign(line.m.begin(), line.m.begin() + n);
    r.m.insert(r.m.end(), back.rbegin(), back.rend());
    r.T = f.T;
    return r;
  }

 private:
  Options o;
  int firstJump = 0;
  const vector<u64>* off = nullptr;
  int lowLevel = 99, lowUntil = 0;
  float visitWhim[64], waitWhim[64];
  bool styled = false;
  int styleFrom = 0, styleTo = 0;
  float waitStyle[6][3], oppositeStyle[4], stepStyle[5];   // by levels and size of the group; by the opposite point: level, below, above, far; by the step after the wait
  float styleOf(const Pos& s, int count, int d, int level) const {   // level: height of the next square over the old level of the knight
    if (s.n < styleFrom || s.n >= styleTo) return 0;
    float r = stepStyle[max(0, min(4, level + d + 2))];
    if (d) {
      const int h = s.h[63 - s.p];
      r += waitStyle[min(d, 5)][count < 8 ? 0 : count < 24 ? 1 : 2] + oppositeStyle[h == 0 ? 0 : abs(h) > 6 ? 3 : h < 0 ? 1 : 2];
    }
    return r;
  }
  float whims(int from, const Move& m) const { return visitWhim[m.q] + (m.d ? waitWhim[from] : 0); }
  vector<pair<int, int>> finishes;   // positions one jump before h8: jumps, index
  vector<vector<pair<int, int>>> ends = vector<vector<pair<int, int>>>(MOST + 2);   // best tour from every position of the beam: minutes, jumps
  void add(const Cand& x, vector<Way>& way, int most) {
    const Pos& s = cur[x.par];
    alignas(64) Pos t;
    play(s, groupOf(s), x.m.d, x.m.q, t);
    if (t.n < lowUntil && 17 - t.down - t.h[63] > lowLevel) return;
    const u64 h = heightsKey(t);
    if (off && binary_search(off->begin(), off->end(), h)) return;
    int& a = same.at(key(t, h));
    if (a) return;
    int& b = shape.at(h);
    if (b >= most) return;
    a++, b++;
    t.extra = s.extra + whims(s.p, x.m);
    if (styled) {
      const u64 m = groupOf(s);
      t.extra += styleOf(s, PC(m), x.m.d, heightAfter(s, m, x.m.d, x.m.q));
    }
    next.push_back(t);
    way.push_back({x.par, x.m});
  }
  void expand(const Net& net, const Settings& p, const Pos& s, int index, int n, u64& r, const Move* own, const Move* banned, int& good) {
    const u64 m = groupOf(s);
    options(s, m, p.free, o);
    if (!o.n) return;
    const int count = PC(m);
    u64 v0 = s.v0, v1 = s.v1;
    useVisit(v0, v1, s.p);
    // moves with the same wait and the same new height of the knight share the first layer
    struct Same { int8_t d, level; };
    alignas(64) i16 acc[Net::D];
    alignas(64) u8 fine[64], rough[64];
    int order[Options::MOST], kind[Options::MOST];
#ifdef ANYWHERE
    u8 place[64];   // where a square stands once the new position is sorted
#endif
    for (int i = 0; i < o.n; i++) order[i] = i, kind[i] = o.m[i].d * 256 + heightAfter(s, m, o.m[i].d, o.m[i].q) + 128;
    if (o.n > 1) sort(order, order + o.n, [&](int a, int b) { return kind[a] < kind[b]; });
    int last = -1;
    for (int k = 0; k < o.n; k++) {
      const Move x = o.m[order[k]];
      const int T = s.T + count * x.d - ((v0 | v1 | bit(s.p)) >> x.q & 1 ? 0 : GIFT);
      if ((banned && x == *banned) || (p.still && n == firstJump && x.d) || (p.noDance >> s.p & 1 && x.d >= 3 && count >= 12)) continue;
      if (x.q == 63) {   // the end: every wait must be fixed by a later jump
        u64 open = s.open;
        if (open && ((open >> s.p ^ open >> 63) & 1)) open = 0;
        if (!open && !(x.d && (m >> 63 & 1))) {
          finish({T, n, index, x});
          ends[n][index] = max(ends[n][index], {T, n + 1});
          finishes.push_back({n, index});
        }
        if (own && x == *own) good = -2;
        continue;
      }
      float sc;
      if (!p.plain) {
        if (kind[order[k]] != last) {
          last = kind[order[k]];
          const __m512i h = rebase(sunk(s, m, x.d), heightAfter(s, m, x.d, x.q));
#ifdef ANYWHERE
          alignas(64) i8 g[64], g2[64];
          _mm512_store_si512(g, h);
          u64 k[31], w0 = v0 & (1ULL | 1ULL << 63), w1 = v1 & (1ULL | 1ULL << 63);
          const auto code = [&](int q) { return (u64)codeOf(g[q], (v0 >> q & 1) + 2 * (v1 >> q & 1)); };
          for (int i = 1; i < 32; i++) {
            const u64 a = code(i), b = code(63 - i);
            k[i - 1] = min(a, b) << 40 | max(a, b) << 20 | (u64)i;
          }
          sort(k, k + 31);
          g2[0] = g[0], g2[63] = g[63], place[0] = 0, place[63] = 63;
          for (int i = 31, last = 31; i > 0; i--) {   // among equal pairs the knight's comes last
            if (i < 31 && k[i - 1] >> 20 != k[i] >> 20) last = i;
            const int o = k[i - 1] & 63;
            const u64 a = k[i - 1] >> 40, b = k[i - 1] >> 20 & 0xFFFFF;
            const bool turned = code(o) > code(63 - o);
            const bool even = a == b;
            place[o] = even || turned ? 63 - last : last, place[63 - o] = even || !turned ? 63 - last : last;
            g2[i] = (int)(a >> 2) - 128, g2[63 - i] = (int)(b >> 2) - 128;
            w0 |= (a & 1) << i | (b & 1) << (63 - i), w1 |= (a >> 1 & 1) << i | (b >> 1 & 1) << (63 - i);
          }
          Net::codes(_mm512_load_si512(g2), w0, w1, fine, rough);
#else
          Net::codes(h, v0, v1, fine, rough);
#endif
          net.squares(fine, rough, acc);
        }
#ifdef ANYWHERE
        sc = T * .01f + net.eval(acc, place[x.q], s.n + 1);
#else
        sc = T * .01f + net.eval(acc, x.q, s.n + 1);
#endif
      } else {
        const int up = s.h[63] + (s.p == 0 && s.h[63] ? x.d : 0) - (m >> 63 & 1 ? x.d : 0) - heightAfter(s, m, x.d, x.q);
        sc = T * .01f * p.minutes - p.gap * abs(up) + p.deep * (s.down + (m >> 63 & 1 ? x.d : 0));
      }
      scored++;
      sc += s.extra + whims(s.p, x);
      if (styled) sc += styleOf(s, count, x.d, heightAfter(s, m, x.d, x.q));
      if (p.noise > 0) sc += p.noise * (float)((rng(r) >> 40) * 0x1p-24);
      if (own && x == *own) good = cs.size();
      cs.push_back({sc, index, x, (u16)T});
    }
  }
  // the best way to h8 and some others, with the longest tour that came out of every position on them
  void harvest(vector<Outcome>& to, const Pos& root, int cut, int end, u64& r) {
    for (int n = end; n > cut; n--)
      for (size_t i = 0; i < ends[n].size(); i++) {
        auto& a = ends[n - 1][ways[n][i].par];
        a = max(a, ends[n][i]);
      }
    const auto best = max_element(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.T < b.T; });
    vector<pair<int, Move>> path;
    for (int k = 0; k < paths; k++) {
      auto [n, i] = k ? finishes[rng(r) % finishes.size()] : pair{best->n, best->par};
      path.clear();
      for (; n > cut; n--) path.push_back({i, ways[n][i].m}), i = ways[n][i].par;
      alignas(64) Pos s = root, t;
      for (int j = (int)path.size() - 1; j >= 0; j--) {
        play(s, groupOf(s), path[j].second.d, path[j].second.q, t);
        s = t, n++;
        if (rng(r) % 3 && j) continue;
        const auto& e = ends[n][path[j].first];
        to.push_back({{}, e.first, e.second});
        copyRow(s, to.back().row);
      }
    }
  }
  void finish(const Found& f) {
    for (auto& x : found)
      if (x.T == f.T) return;
    if (found.size() >= 8) {
      auto w = min_element(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.T < b.T; });
      if (w->T >= f.T) return;
      *w = f;
    } else
      found.push_back(f);
  }
  void teach(vector<Lesson>& to, const Line& line, const vector<Pos>& states, const Cand& own, size_t enough, int W, int n, u64& r) {
    if ((int)cs.size() < 4) return;
    if (rank[n + 1] == 0 && uniform(r) > .15) return;   // nothing to learn
    to.emplace_back();
    Lesson& l = to.back();
    int k = 0;
    const auto put = [&](const Cand& x, float weight) {
      if (weight > 0 && x.par == 0 && x.m == own.m) return;
      alignas(64) Pos t;
      const Pos& s = cur[x.par];
      play(s, groupOf(s), x.m.d, x.m.q, t);
      copyRow(t, l.row[k]);
      l.weight[k++] = weight;
    };
    put(own, 0);
    const size_t a = min<size_t>(W, enough), b = enough - a, c = cs.size() - enough;
    const int na = 16, nb = b ? 8 : 0, nc = c ? 7 : 0;
    for (int i = 0; i < na; i++) put(cs[rng(r) % a], a / (float)na);
    for (int i = 0; i < nb; i++) put(cs[a + rng(r) % b], b / (float)nb);
    for (int i = 0; i < nc; i++) put(cs[enough + rng(r) % c], c / (float)nc);
    while (k < Lesson::N) l.row[k] = l.row[0], l.weight[k++] = 0;
    l.left = line.T - l.row[0].T;
    l.rank = rank[n + 1];
  }
};
