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
  bool keep = false;     // the positions of the line stay in the beam at every jump, so all ways to leave it are searched at once
  bool leave = false;    // the first move must not be the line's
  int last = MOST;       // stop after so many jumps
  bool plain = false;    // no network: a plain score that only counts minutes and the levels between the knight and h8
  float minutes = .1f, gap = .5f, deep = 0;   // what 100 minutes, one of these levels, and a level that h8 has sunk are worth there
  const vector<u64>* known = nullptr;   // sorted keys of heights that good tours go through, and the jumps at which this run must keep off them
  int offFrom = 0, offTo = 0;
  u64 whimSeed = 0;      // 0: other whims in every run
  float whim = 0;        // every run may like or dislike visits of some squares and waits on them, by about so much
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
    u64 rw = p.whimSeed ? p.whimSeed * 0x9E3779B97F4A7C15ULL | 1 : r;
    for (int i = 0; i < 64; i++) {
      const auto chance = [&] { return p.whim > 0 ? p.whim * (float)(uniform(rw) + uniform(rw) + uniform(rw) - 1.5) * 2 : 0.f; };
      visitWhim[i] = chance(), waitWhim[i] = chance();
    }
    cur.assign(1, states[cut]);
    cur[0].extra = 0;
    ways[cut].assign(1, {-1, {0, 0}});
    bool on = (p.keep || lessons) && cut < (int)line.m.size();   // position 0 of the beam is the line's
    finishes.clear();
    int end = cut;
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
      for (size_t k = 0; k < enough && (int)next.size() < W; k++) add(cs[k], way, most);
      swap(cur, next);
    }
    if (outcomes && !finishes.empty()) harvest(*outcomes, states[cut], cut, end, r);
    sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.T > b.T; });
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
  const vector<u64>* off = nullptr;
  float visitWhim[64], waitWhim[64];
  float whims(int from, const Move& m) const { return visitWhim[m.q] + (m.d ? waitWhim[from] : 0); }
  vector<pair<int, int>> finishes;   // positions one jump before h8: jumps, index
  vector<vector<pair<int, int>>> ends = vector<vector<pair<int, int>>>(MOST + 2);   // best tour from every position of the beam: minutes, jumps
  void add(const Cand& x, vector<Way>& way, int most) {
    const Pos& s = cur[x.par];
    alignas(64) Pos t;
    play(s, groupOf(s), x.m.d, x.m.q, t);
    const u64 h = heightsKey(t);
    if (off && binary_search(off->begin(), off->end(), h)) return;
    int& a = same.at(key(t, h));
    if (a) return;
    int& b = shape.at(h);
    if (b >= most) return;
    a++, b++;
    t.extra = s.extra + whims(s.p, x.m);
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
    int order[400], kind[400];
    for (int i = 0; i < o.n; i++) order[i] = i, kind[i] = o.m[i].d * 256 + heightAfter(s, m, o.m[i].d, o.m[i].q) + 128;
    if (o.n > 1) sort(order, order + o.n, [&](int a, int b) { return kind[a] < kind[b]; });
    int last = -1;
    for (int k = 0; k < o.n; k++) {
      const Move x = o.m[order[k]];
      const int T = s.T + count * x.d;
      if (banned && x == *banned) continue;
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
          Net::codes(h, v0, v1, fine, rough);
          net.squares(fine, rough, acc);
        }
        sc = T * .01f + net.eval(acc, x.q, n + 1);
      } else {
        const int up = s.h[63] + (s.p == 0 && s.h[63] ? x.d : 0) - (m >> 63 & 1 ? x.d : 0) - heightAfter(s, m, x.d, x.q);
        sc = T * .01f * p.minutes - p.gap * abs(up) + p.deep * (s.down + (m >> 63 & 1 ? x.d : 0));
      }
      scored++;
      sc += s.extra + whims(s.p, x);
      if (p.noise > 0) sc += p.noise * (float)((rng(r) >> 40) * 0x1p-24);
      if (own && x == *own) good = cs.size();
      cs.push_back({sc, index, x});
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
