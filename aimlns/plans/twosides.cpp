// twosides: is there a tour of at least CUT minutes through a given board? Branch and price with whole ways to the board and whole walks from it (with their dances) as columns.
//   ./build/twosides OUT THREADS LINENET WALKNET,WALKNET[,WALKNET] CLIMBS CUT SECONDS BOARDS..      the first walk network is the one of walk2.h, for walks without prices
// A board: the groups of all points, the levels, and the square on which the knight stands. A tour through it is one way and one walk that together visit no square more than three times.
// The linear program over both (a mixture of ways, a mixture of walks, three visits per square on average) says what a visit of each square is worth. For these prices linebeam.h finds
// better ways and walk2.h better walks. best way + best walk + 3 x all prices is a bound for all tours through the board (as far as the beams find the best ones). If the bound does
// not fall below CUT, the search branches on a square: the way uses it at most k times, or the walk at most 2 - k times.
// BOARDS: rows whose last column is a tour or a line up to a board, with the dance squares (hex) in the column before last but one (minutes, too many, squares, last, moves).
// OUT.txt: one row per board: bound at the root, bound at the end, best legal tour, nodes, seconds, squares, line.   OUT.legal: tours.    stop: touch OUT.STOP
#include "../src/boardvalue.h"
#include "../src/walktrain2.h"
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
struct Climb { State s; vector<Move> m; };
struct Three { u64 a = 0, b = 0, c = 0; bool operator==(const Three& o) const { return a == o.a && b == o.b && c == o.c; } };   // squares with at least one, two, three visits
struct HashThree { size_t operator()(const Three& t) const { return mixKey(t.a, t.b, t.c * 0x9E3779B97F4A7C15ULL); } };
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
static bool visit(Three& u, int q) { const u64 m = 1ULL << q; if (u.c & m) return false; u.c |= u.b & m, u.b |= u.a & m, u.a |= m; return true; }
static inline int clash(const Three& x, const Three& y) { return PC((x.a & y.c) | (x.b & y.b) | (x.c & y.a)); }
static inline int times(const Three& x, int q) { return (int)(x.a >> q & 1) + (int)(x.b >> q & 1) + (int)(x.c >> q & 1); }
static inline float priceOf(const Three& x, const float* p) { float r = 0; for (u64 t = x.a; t; t &= t - 1) r += p[__builtin_ctzll(t)]; for (u64 t = x.b; t; t &= t - 1) r += p[__builtin_ctzll(t)]; for (u64 t = x.c; t; t &= t - 1) r += p[__builtin_ctzll(t)]; return r; }
struct Column { Three v; int T; bool walk; vector<Move> m; int wait = 0, parts = 0, family = -1; };   // parts: moves of the climb; moves of the walk before the dance   // way: moves up to the board, then a wait of `wait` levels; walk: moves from the board on, as (levels, square)

// max c x, one way, one walk, visits <= 3 + e (every e costs PENALTY). The simplex method with a dense inverse; it starts from the last basis.
struct Program {
  static constexpr double PENALTY = 60;   // with a tour of 10,440 minutes and one visit too many: still below the record
  int rows = 0;              // squares, then the two rows "one way", "one walk"
  vector<int> square;        // of the rows
  int rowOf[64];
  vector<array<float, 40>> a;
  vector<double> cost;       // of the columns: slacks, extra visits, two artificial ones, then ways and walks
  vector<int> basis;
  vector<double> inv, x, rhs;
  vector<double> y;          // prices
  int fixedColumns = 0;
  double value = 0;
  void start(u64 rest) {
    square.clear(), a.clear(), cost.clear(), basis.clear();
    for (int q = 0; q < 63; q++) { rowOf[q] = -1; if (rest >> q & 1) rowOf[q] = square.size(), square.push_back(q); }
    const int n = square.size();
    rows = n + 2;
    rhs.assign(rows, 1);
    for (int i = 0; i < n; i++) rhs[i] = 3 + 1e-4 * (1 + (i * 7919 % 101) / 101.);   // slightly different, so that no two ratios are the same
    auto unit = [&](int r, float s, double c) { array<float, 40> v{}; v[r] = s; a.push_back(v), cost.push_back(c); };
    for (int i = 0; i < n; i++) unit(i, 1, 0);
    for (int i = 0; i < n; i++) unit(i, -1, -PENALTY);
    unit(n, 1, -1e5), unit(n + 1, 1, -1e5);
    fixedColumns = a.size();
    basis.resize(rows), x = rhs, inv.assign(rows * rows, 0), y.assign(rows, 0);
    for (int i = 0; i < rows; i++) basis[i] = i < n ? i : fixedColumns - 2 + i - n, inv[i * rows + i] = 1;
  }
  void add(const Column& c) {
    array<float, 40> v{};
    for (size_t i = 0; i < square.size(); i++) v[i] = times(c.v, square[i]);
    v[square.size() + c.walk] = 1;
    a.push_back(v), cost.push_back(c.T);
  }
  void refactor() {   // the inverse anew
    const int n = rows;
    vector<double> m(n * 2 * n, 0);
    for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) m[i * 2 * n + j] = a[basis[j]][i]; m[i * 2 * n + n + i] = 1; }
    for (int c = 0; c < n; c++) {
      int p = c;
      for (int i = c; i < n; i++) if (fabs(m[i * 2 * n + c]) > fabs(m[p * 2 * n + c])) p = i;
      if (fabs(m[p * 2 * n + c]) < 1e-12) return;
      if (p != c) for (int j = 0; j < 2 * n; j++) swap(m[p * 2 * n + j], m[c * 2 * n + j]);
      const double d = 1 / m[c * 2 * n + c];
      for (int j = 0; j < 2 * n; j++) m[c * 2 * n + j] *= d;
      for (int i = 0; i < n; i++) if (i != c) if (const double f = m[i * 2 * n + c]) for (int j = c; j < 2 * n; j++) m[i * 2 * n + j] -= f * m[c * 2 * n + j];
    }
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) inv[i * n + j] = m[i * 2 * n + n + j];
    for (int i = 0; i < n; i++) { x[i] = 0; for (int j = 0; j < n; j++) x[i] += inv[i * n + j] * rhs[j]; }
  }
  // closed: columns that a branch does not allow (their cost counts as very low)
  void solve(const vector<char>& closed) {
    const int n = rows;
    auto c = [&](int j) { return j >= fixedColumns && closed[j - fixedColumns] ? -2e4 : cost[j]; };
    refactor();
    vector<double> u(n);
    for (int it = 0; it < 4000; it++) {
      if (it % 60 == 59) refactor();
      for (int j = 0; j < n; j++) { y[j] = 0; for (int i = 0; i < n; i++) y[j] += c(basis[i]) * inv[i * n + j]; }
      float yf[40] = {};
      for (int j = 0; j < n; j++) yf[j] = y[j];
      int in = -1;
      double most = 1e-3;
      for (int j = 0; j < (int)a.size(); j++) {
        const __m512 s = _mm512_add_ps(_mm512_mul_ps(_mm512_loadu_ps(yf), _mm512_loadu_ps(a[j].data())), _mm512_mul_ps(_mm512_loadu_ps(yf + 16), _mm512_loadu_ps(a[j].data() + 16)));
        float r = _mm512_reduce_add_ps(s);
        for (int k = 32; k < n; k++) r += yf[k] * a[j][k];
        const double d = c(j) - r;
        if (d > most) most = d, in = j;
      }
      if (in < 0) break;
      for (int i = 0; i < n; i++) { u[i] = 0; for (int j = 0; j < n; j++) u[i] += inv[i * n + j] * a[in][j]; }
      int out = -1;
      double least = 1e18;
      for (int i = 0; i < n; i++) if (u[i] > 1e-9 && max(0., x[i]) / u[i] < least) least = max(0., x[i]) / u[i], out = i;
      if (out < 0) break;
      const double d = 1 / u[out];
      for (int j = 0; j < n; j++) inv[out * n + j] *= d;
      for (int i = 0; i < n; i++) if (i != out && u[i]) { const double f = u[i]; for (int j = 0; j < n; j++) inv[i * n + j] -= f * inv[out * n + j]; x[i] -= f * least; }
      x[out] = least, basis[out] = in;
    }
    value = 0;
    for (int i = 0; i < n; i++) value += x[i] * c(basis[i]);
  }
};

struct Spec {   // a board
  int16_t at[64];                 // heights
  int8_t used[64];                // visits of dance squares by the way
  int entry; u64 dance; vector<int> lasts;
  array<float, 64> price;         // to begin with (from a board like this one)
  double hope = 1e6;              // no tour through it is longer, or so it seemed at these prices
  int depth = 0, change = 0;      // steps from a given board; what the last one was
  u64 key() const { u64 h = entry + 1000 + 64 * (lasts.empty() ? 0 : lasts[0]); for (int q = 0; q < 64; q++) h = mixKey(h, at[q] + 77, q * 8 + used[q]); return mixKey(h, dance); }
};
struct Start { vector<Move> m; vector<vector<Move>> tours; Spec spec; int L; u64 key; string name; };
static vector<Climb> climbs;
struct Search {
  LineBeam b;
  unique_ptr<Walk2> w = make_unique<Walk2>();
  vector<const WalkNet2*> nets;      // that know prices
  const WalkNet2* plain = nullptr;   // for walks with given visits and no prices
  Families* F;
  u64 r = 1;
  int cut = 10383, wayWidth = 300, walkWidth = 400;
  // the board
  int16_t at[64];
  int entry, T0, D0, used[64];   // used: visits of dance squares by the way
  u64 dance, rest, lowSet;   // lowSet: dance squares in the lower group
  Goal G;
  State board;
  vector<int> families;
  int firstSum = 0;
  vector<Column> pool;
  unordered_map<Three, int, HashThree> known[2];
  unordered_map<u64, pair<int, vector<Move>>> dances;    // by the position after the walk: minutes of the dance and its moves
  Program lp;
  int best = 0;
  vector<Move> bestTour;
  long wayRuns = 0, walkRuns = 0;
  double waySeconds = 0, walkSeconds = 0, lpSeconds = 0, danceSeconds = 0;
  long danceRuns = 0;
  bool tell = false, lessons = false, drill = false;   // lessons: collect them; drill: and nothing else matters
  int mostLessons = 30;

  static bool boardAt(const vector<Move>& m, int L, u64 dance, int16_t* at, int& entry, int& T, int& D) {
    const State s0 = startState();
    memcpy(at, s0.z, 128);
    int p = 0;
    T = 0;
    for (int i = 0; i <= L; i++) {
      const u64 g = atLevel(at, at[p]) & ~(1ULL << (63 - p));
      if (m[i].w % PC(g)) return false;
      D = m[i].w / PC(g), T += m[i].w;
      if (at[63 - p] != at[p]) at[63 - p] += D;
      for (u64 t = g; t; t &= t - 1) at[__builtin_ctzll(t)] -= D;
      entry = p, p = m[i].q;
    }
    const int low = *min_element(at, at + 64), up = *max_element(at, at + 64);
    int between = 0;
    for (int q = 0; q < 64; q++) between += at[q] != low && at[q] != up;
    return D && up - low <= 2 && up > low && between <= 4 && !(dance >> entry & 1) && entry && (at[63] == low || at[63] == up);
  }
  bool begin(const Spec& x) {
    dance = x.dance, rest = ~dance & ~(1ULL << 63);
    memcpy(at, x.at, sizeof at), entry = x.entry, start = x.price;
    for (int q = 0; q < 64; q++) used[q] = x.used[q];
    const State s0 = startState();
    firstSum = 0;
    for (int q = 0; q < 64; q++) firstSum += s0.z[q];
    G = Goal();
    G.dance = dance, G.rest = ~dance, G.spares = 0;
    G.low = *min_element(at, at + 64), G.up = *max_element(at, at + 64);
    for (int q = 0; q < 64; q++) {
      G.end[q] = at[q], G.entry[q] = q == entry ? 0 : 1e9f, G.label[q][0] = G.label[q][1] = 0;
      if (dance >> q & 1) G.label[q][at[q] == G.low ? 0 : 1] = 2000;
      if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
    }
    G.perWait = 4, G.alone = 3, G.mend = 3;
    lowSet = 0;
    for (int q = 0; q < 64; q++) if (dance >> q & 1 && at[q] == G.low) lowSet |= 1ULL << q;
    board = s0;
    memcpy(board.z, at, sizeof at);
    board.pos = entry, board.T = 0, board.in = 0;
    for (int q = 0; q < 63; q++) for (int k = 0; k < used[q]; k++) useVisit(board.b0, board.b1, q);
    families.clear();
    for (int last : x.lasts) {
      const int k = F->find(dance, last, 0, 0);
      if (k >= 0 && F->list[k].lastUp != (at[63] == G.low)) families.push_back(k);
    }
    if (families.empty()) return false;
    pool.clear(), known[0].clear(), known[1].clear(), dances.clear();
    lp.start(rest);
    best = 0, bestTour.clear(), wayRuns = walkRuns = 0, waySeconds = walkSeconds = lpSeconds = danceSeconds = 0, danceRuns = 0;
    return true;
  }
  array<float, 64> start{};   // prices to begin with
  // The best ways at these prices to all boards with the same groups of the points off the dance: {groups of the dance squares, square of the knight} -> minutes less prices
  map<pair<u64, int>, double> boardsNear(const float* price, int width, float noise) {
    const Goal keep = G;
    for (int q = 0; q < 64; q++) G.label[q][0] = G.label[q][1] = 0, G.entry[q] = q && q < 63 && !(dance >> q & 1) ? 0 : 1e9f;
    int8_t most[64];
    memset(most, 3, sizeof most);
    map<pair<u64, int>, double> r;
    anyBoard = &r, findWays(price, most, width, noise), anyBoard = nullptr;
    G = keep;
    return r;
  }
  map<pair<u64, int>, double>* anyBoard = nullptr;
  // keeps a column; the longer one if there is one with the same visits
  bool add(Column&& c) {
    auto [it, fresh] = known[c.walk].emplace(c.v, (int)pool.size());
    if (!fresh) {
      Column& o = pool[it->second];
      if (c.T <= o.T) return false;
      lp.cost[lp.fixedColumns + it->second] = c.T, o = move(c);
      pairs(it->second);
      return true;
    }
    lp.add(c), pool.push_back(move(c));
    pairs(pool.size() - 1);
    return true;
  }
  void pairs(int i) {   // does it make a tour with one of the others?
    const Column& c = pool[i];
    for (int j = 0; j < (int)pool.size(); j++) {
      const Column& o = pool[j];
      if (o.walk == c.walk || o.T + c.T <= best || clash(o.v, c.v)) continue;
      const Column &way = c.walk ? o : c, &walk = c.walk ? c : o;
      State s = startState(), n;
      vector<Move> m = way.m;
      bool ok = m.empty() || replay(m, s);
      for (size_t k = 0; k < walk.m.size() && ok; k++) {
        ok = step(s, walk.m[k].w + (k ? 0 : way.wait), walk.m[k].q, n);
        if (ok) m.push_back({n.T - s.T, walk.m[k].q}), s = n;
      }
      if (!ok || s.pos != 63) { if (tell) printf("  a pair of %d minutes cannot be played\n", o.T + c.T); continue; }
      best = s.T, bestTour = m;
      if (tell) printf("  legal: %d minutes (expected %d)\n", best, o.T + c.T), fflush(stdout);
    }
  }
  // the way and the walk of a tour as columns; false if one of them alone is not legal
  bool split(const vector<Move>& tour, int L, Column& a, Column& c) const {
    a = Column(), c = Column();
    a.walk = false, c.walk = true;
    State s = startState(), n;
    bool ok = visit(a.v, 0), climbing = true;
    int d0 = 0;
    for (int i = 0; i < (int)tour.size() && ok; i++) {
      const int g = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), d = tour[i].w / g, q = tour[i].q;
      if (climbing && s.z[s.pos] == s.z[63]) climbing = false, a.parts = i;
      State u = s;
      u.b0 = u.b1 = ~0ULL;   // whether both together are legal does not matter here
      if (!step(u, d, q, n)) return false;
      if (i < L) { a.m.push_back(tour[i]); if (!(dance >> q & 1)) ok = visit(a.v, q); }
      else { if (i == L) a.wait = d, a.T = s.T + d * g, d0 = d; c.m.push_back({i == L ? 0 : d, q}); if (q != 63 && !(dance >> q & 1)) ok = visit(c.v, q); if (!c.parts && dance >> q & 1) c.parts = 0; }
      s = n;
    }
    (void)d0;
    c.T = s.T - a.T;
    if (!ok || s.pos != 63 || a.parts < 15) return false;
    // the walk ends where the dance begins: from there on only dance squares, but for hops and the last steps; take the first dance square after which the knight stays among them
    for (int i = 0; i < (int)c.m.size(); i++) if (dance >> c.m[i].q & 1) { int out = 0; for (int k = i; k < min<int>(i + 12, c.m.size()); k++) out += !(dance >> c.m[k].q & 1); if (!out) { c.parts = i + 1; break; } }
    c.family = families.empty() ? -1 : families[0];
    for (int f : families) if (c.m.size() > 1 && (F->list[f].last == c.m[c.m.size() - 2].q || (F->list[f].via == c.m[c.m.size() - 2].q && F->list[f].last == c.m[c.m.size() - 3].q))) c.family = f;
    return c.parts > 0;
  }
  // what the beams find at even prices against the two columns of a tour
  void compare(const vector<Move>& tour, int L) {
    Column a, c;
    if (!split(tour, L, a, c)) { printf("  the tour cannot be split\n"); return; }
    printf("  tour: %d minutes, way %d with %d visits, walk %d with %d visits\n", a.T + c.T, a.T, PC(a.v.a) + PC(a.v.b) + PC(a.v.c), c.T, PC(c.v.a) + PC(c.v.b) + PC(c.v.c));
    int8_t most[64];
    memset(most, 3, sizeof most);
    for (float level : {1.5f, 5.f, 15.f, 30.f, 45.f}) {
      float p[64];
      for (int q = 0; q < 64; q++) p[q] = q && q < 63 && (rest >> q & 1) ? level : 0;
      printf("  price %4.1f: way of the tour %.0f, walk %.0f;", level, a.T - priceOf(a.v, p), c.T - priceOf(c.v, p));
      for (float x : {1.f, .1f, .3f, .6f, 1.5f}) {
        b.scale = x < 0 ? 1 : max(1.f, level / 1.5f * x);
        const double u = findWays(p, most, wayWidth, 0), v = findWays(p, most, wayWidth * 10, 0);
        printf(" [scale %.1f: ways %.0f %.0f]", x, u, v);
      }
      const double u = findWalks(p, most, walkWidth, 0), v = findWalks(p, most, walkWidth * 10, 0);
      printf(" walks %.0f %.0f\n", u, v), fflush(stdout);
    }
    add(move(a)), add(move(c));
  }
  float scaleOf(const float* price) const { float sum = 0; for (int q : lp.square) sum += price[q]; return max(1.f, sum / lp.square.size() / 1.5f); }
  // Lessons for both networks: at these prices, the best way and the best walk that the pool has, next to what a narrow beam would keep
  vector<LineBeam::Lesson> wayLessons;
  struct WalkLesson {
    vector<Rival> g; array<float, 64> price;
    void write(ostream& f) const {   // for plans/train_sides.py
      const int32_t head[2] = {(int32_t)g.size(), 2};
      f.write((const char*)head, 8), f.write((const char*)price.data(), 256);
      for (auto& x : g) { uint16_t r[44]; for (int k = 0; k < 44; k++) r[k] = k < x.n ? x.row[k] : 65535; f.write((const char*)r, sizeof r), f.write((const char*)&x.known, 4), f.write((const char*)&x.weight, 4); }
    }
  };
  vector<WalkLesson> walkLessons;
  long wayTaught = 0, wayKept = 0, walkTaught = 0, walkKept = 0, notFollowed = 0;
  void teach(const float* price, const int8_t* mostWay, const int8_t* mostWalk) {
    int way = -1, walk = -1;
    double vw = -1e9, vk = -1e9;
    for (int i = 0; i < (int)pool.size(); i++) {
      const int8_t* most = pool[i].walk ? mostWalk : mostWay;
      const double v = pool[i].T - priceOf(pool[i].v, price);
      if (v <= (pool[i].walk ? vk : vw)) continue;
      bool ok = true;
      for (int q : lp.square) if (times(pool[i].v, q) > most[q]) { ok = false; break; }
      if (ok) (pool[i].walk ? vk : vw) = v, (pool[i].walk ? walk : way) = i;
    }
    if (way >= 0) {
      const Column& c = pool[way];
      State s;
      vector<Move> climb(c.m.begin(), c.m.begin() + c.parts);
      vector<State> aim, from;
      auto closed = [&](State& x) { for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int k = mostWay[q]; k < 3; k++) { if (visitsLeft(x, q) <= (q == x.pos)) return false; useVisit(x.b0, x.b1, q); } return true; };
      bool ok = replay(climb, s);
      for (size_t i = c.parts; ok; i++) {
        State x = s, n;
        x.in = 0, x.ex = x.pd = 0;
        ok = closed(x), aim.push_back(x);
        if (i == c.m.size() || !ok) break;
        const int g = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        ok = step(s, c.m[i].w / g, c.m[i].q, n), s = n;
      }
      if (ok && aim.size() > 6) {
        for (int q = 0; q < 64; q++) G.price[q] = q && q < 63 ? price[q] : 0;
        b.G = G, b.gift = 0, b.mostGifts = 0, b.scale = scaleOf(price);
        vector<pair<float, int>> order;
        int mine = -1;
        for (int i = 0; i < (int)climbs.size(); i++) {
          State x = climbs[i].s;
          bool room = true;
          float cost = firstSum - x.T;
          for (int q = 0; q < 63 && room; q++) {
            const int n = 3 - visitsLeft(x, q) + (q == x.pos);
            room = dance >> q & 1 ? n == used[q] || (n < used[q] && q != 61) : n <= mostWay[q];
            cost += G.price[q] * n;
          }
          if (!room) continue;
          for (int q = 0; q < 64; q++) cost -= x.z[q];
          x.in = 0, x.ex = x.pd = 0;
          if (mine < 0 && closed(x) && LineBeam::alike(x, aim[0])) mine = i, order.push_back({-1e9f, i}); else order.push_back({cost, i});
        }
        if (mine >= 0) {
          sort(order.begin(), order.end());
          const size_t n = min<size_t>(order.size(), 700);
          for (size_t i = 400; i < n; i++) swap(order[i], order[i + rng(r) % (order.size() - i)]);
          for (size_t i = 0; i < n; i++) {
            State x = climbs[order[i].second].s;
            closed(x), x.in = 0, x.pd = 0, x.ex = 0;
            float cost = firstSum - x.T;
            for (int q = 0; q < 64; q++) cost -= x.z[q];
            for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) cost += G.price[q] * (3 - visitsLeft(climbs[order[i].second].s, q) + (q == x.pos));
            x.sc = cost, from.push_back(x);
          }
          int lost;
          static const int widths[] = {60, 100, 150, 300};
          b.run(from, widths[rng(r) % 4], aim.size() + 1, 1e9, r, 0, 60, &aim, &wayLessons, &lost);
          wayTaught++, wayKept += lost < 0;
        }
      }
    }
    if (walk >= 0) {
      const Column& c = pool[walk];
      int vis[64];
      float cost[64];
      for (int q = 0; q < 64; q++) vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : min<int>(mostWalk[q], 3 - (q == entry)), cost[q] = dance >> q & 1 || q == 63 ? 0 : price[q];
      w->net = nets[0], w->visitPrice = cost, w->noise = 0;
      vector<pair<int, int>> steps;
      for (int i = 0; i < c.parts; i++) steps.push_back({c.m[i].w, c.m[i].q});
      vector<Walk2::Pos> path;
      if (w->setup(*F, c.family, at, G.up, G.low, entry, vis, 0, 900)) {
        const int usual = w->paths;
        w->paths = 8;
        const bool can = Lab2::translate(*w, steps, entry, 1, path);
        w->paths = usual;
        if (can && path.size() > 5) {
          static const int widths[] = {12, 25, 25, 50, 120};
          vector<vector<Rival>> groups;
          walkKept += Lab2::follow(*w, path, widths[rng(r) % 5], r, &groups) == 999, walkTaught++;
          for (auto& g : groups) { walkLessons.push_back({move(g), {}}); for (int q = 0; q < 64; q++) walkLessons.back().price[q] = cost[q]; }
        } else notFollowed++;
      }
      w->visitPrice = nullptr;
    }
  }
  // ways for these prices; returns the best value (minutes less prices)
  double findWays(const float* price, const int8_t* most, int width, float noise) {
    const double t = seconds();
    static thread_local vector<pair<float, int>> order;
    order.clear();
    for (int q = 0; q < 64; q++) G.price[q] = q && q < 63 ? price[q] : 0;
    b.G = G, b.gift = 0, b.mostGifts = 0, b.scale = scaleOf(price);
    for (int i = 0; i < (int)climbs.size(); i++) {
      const State& s = climbs[i].s;
      bool room = true;
      float cost = firstSum - s.T;
      for (int q = 0; q < 63 && room; q++) {
        const int n = 3 - visitsLeft(s, q) + (q == s.pos);
        room = dance >> q & 1 ? n == used[q] || (n < used[q] && q != 61) : n <= most[q];
        cost += G.price[q] * n;
      }
      if (!room) continue;
      for (int q = 0; q < 64; q++) cost -= s.z[q];
      order.push_back({cost, i});
    }
    wayRuns++;
    double top = -1e9;
    if (!order.empty()) {
      sort(order.begin(), order.end());
      const size_t n = min<size_t>(order.size(), 1200);
      for (size_t i = 800; i < n; i++) swap(order[i], order[i + rng(r) % (order.size() - i)]);
      vector<State> from;
      for (size_t i = 0; i < n; i++) {
        State s = climbs[order[i].second].s;
        for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int k = most[q]; k < 3; k++) useVisit(s.b0, s.b1, q);
        s.in = 0, s.pd = 0, s.ex = 0, s.sc = order[i].first;
        from.push_back(s);
      }
      b.run(from, width, 40, 1e9, r, noise, 1500);
      vector<pair<float, u64>> list;
      for (auto& f : b.found) list.push_back({f.second.cost, f.first});
      sort(list.begin(), list.end());
      int added = 0;
      for (auto& [cost, k] : list) {
        const auto& y = b.found[k];
        if (anyBoard) {   // minutes at the board: all heights are known but for the dance squares
          double sum = 0;
          for (int q = 0; q < 64; q++) sum += dance >> q & 1 ? (y.low >> q & 1 ? G.low : G.up) : at[q];
          auto [it, fresh] = anyBoard->emplace(make_pair(y.low, y.end), 0.);
          const double worth = firstSum - sum - cost;   // cost = prices of the visits less what the opposites gained
          if (fresh || worth > it->second) it->second = worth;
          continue;
        }
        if (y.low != lowSet) continue;   // a dance square in the wrong group
        Column c;
        c.walk = false;
        bool ok = true;
        for (int q = 0; q < 63 && ok; q++) if (!(dance >> q & 1)) for (int n = 3 - (int)(y.b0 >> q & 1) - 2 * (int)(y.b1 >> q & 1) - (q ? 3 - most[q] : 0) + (q == y.end); n > 0 && ok; n--) ok = visit(c.v, q);
        if (!ok) continue;
        vector<Move> back;
        int i = y.index;
        for (int l = y.level; l > 0; l--) back.push_back({b.hist[l][i].w, b.hist[l][i].q}), i = b.hist[l][i].parent;
        c.m = climbs[order[b.hist[0][i].parent].second].m, c.parts = c.m.size();
        c.m.insert(c.m.end(), back.rbegin(), back.rend());
        c.wait = y.w;
        State s;
        if (!replay(c.m, s)) continue;
        c.T = s.T + y.w * PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        const double v = c.T - priceOf(c.v, price);
        if (v < top - 60 || added > 250) break;
        top = max(top, v);
        added += add(move(c));
      }
    }
    waySeconds += seconds() - t;
    return top;
  }
  // the best walks for the visits that a way leaves (and a few more on some squares); the network was trained for such cases
  int walksFor(const Three& way, const int8_t* most, int width, int more) {
    int8_t left[64];
    for (int q = 0; q < 64; q++) left[q] = min<int>(most[q], 3 - times(way, q));
    for (int i = 0; i < more; i++) if (const int q = lp.square[rng(r) % lp.square.size()]; left[q] < most[q]) left[q]++;
    float none[64] = {};
    const size_t before = pool.size();
    leftOver = true, findWalks(none, left, width, 0), leftOver = false;
    return pool.size() - before;
  }
  bool leftOver = false;   // see walksFor: the visits of the present stay are taken off already
  double findWalks(const float* price, const int8_t* most, int width, float noise) {
    const double t = seconds();
    double top = -1e9;
    int vis[64];
    float cost[64];
    for (int q = 0; q < 64; q++) cost[q] = dance >> q & 1 || q == 63 ? 0 : price[q];
    for (int family : families) {
      const auto& f = F->list[family];
      for (int q = 0; q < 64; q++) vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : min<int>(most[q], 3 - (q == entry && !leftOver));
      vector<Walk2::End> ends;
      w->net = leftOver ? plain : nets[rng(r) % nets.size()], w->visitPrice = leftOver ? nullptr : cost, w->allEnds = &ends, w->within = 45, w->noise = noise;
      walkRuns++;
      if (w->setup(*F, family, at, G.up, G.low, entry, vis, 0, 900) && w->run(width, rng(r), 1) > -1e8 && w->playable) {
        sort(ends.begin(), ends.end(), [](const Walk2::End& a, const Walk2::End& b) { return a.value > b.value; });
        int kept = 0;
        if (getenv("COMPARE")) printf("\n     %zu walks to the end, best %.0f, played %.0f;", ends.size(), ends.empty() ? 0. : ends[0].value, w->best);
        int shown = 0;
        for (auto& e : ends) {
          if (kept >= 150 || e.value < ends[0].value - 45) break;
          w->choose(e);
          const auto steps = w->steps();
          State s = board, n;
          bool ok = true;
          Column c;
          c.walk = true;
          for (auto& x : steps) { ok = ok && step(s, x.first, x.second, n); if (!ok) break; c.m.push_back({x.first, x.second}), s = n; if (!(dance >> x.second & 1)) ok = visit(c.v, x.second); }
          if (!ok) continue;
          c.parts = c.m.size(), c.family = family;
          u64 key = mixKey(hashHeights(s.z), s.pos + 64 * w->first + 4096 * family, mixKey(s.b0 & dance, s.b1 & dance));
          auto it = dances.find(key);
          if (it == dances.end()) {
            struct Done { double best = 0; int first; vector<pair<int, int>> steps() { return {}; } } done;
            done.first = w->first;
            vector<Move> m;
            const double t2 = seconds();
            const int T = playExact(done, *F, s, family, m, 64);
            danceSeconds += seconds() - t2, danceRuns++;
            // in levels, so that it can be played after any way
            vector<Move> levels;
            State u = s, o;
            for (auto& x : m) { const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos))); if (T <= 0 || !step(u, x.w / g, x.q, o)) break; levels.push_back({x.w / g, x.q}), u = o; }
            it = dances.emplace(key, make_pair(T > 0 && u.pos == 63 ? T - s.T : -1, levels)).first;
          }
          if (getenv("COMPARE") && shown++ < 3) printf(" [value %.0f, %zu steps, %d minutes, dance %d]", e.value, steps.size(), s.T, it->second.first);
          if (it->second.first < 0) continue;
          c.T = s.T + it->second.first;
          for (auto& x : it->second.second) { c.m.push_back(x); if (x.q != 63 && !(dance >> x.q & 1)) ok = ok && visit(c.v, x.q); }
          if (!ok) continue;
          for (int q = 1; q < 63 && ok; q++) ok = dance >> q & 1 || times(c.v, q) <= most[q];
          if (!ok) continue;
          top = max(top, (double)c.T - priceOf(c.v, price));
          kept += add(move(c));
        }
        (void)f;
      }
      w->visitPrice = nullptr, w->allEnds = nullptr, w->noise = 0;
    }
    walkSeconds += seconds() - t;
    return top;
  }
  struct Node { int8_t way[64], walk[64]; double bound; int depth; array<float, 64> center; };
  // BENCH=walks or ways: after a board is done, the beams are measured at its last prices against the best that is known by then
  struct Bench { string name; int width, alike, paths, net; double gap = 0, seconds = 0; long n = 0, good = 0, none = 0; };
  vector<Bench> bench;
  bool benchWalks = false;
  vector<array<float, 64>> lastSeen;
  void measure() {
    int8_t most[64];
    memset(most, 3, sizeof most);
    for (size_t i = lastSeen.size() > 4 ? lastSeen.size() - 4 : 0; i < lastSeen.size(); i++) {
      const float* p = lastSeen[i].data();
      vector<double> v;
      double top = -1e9;
      for (auto& x : pool) if (x.walk == benchWalks) top = max(top, x.T - (double)priceOf(x.v, p));
      const auto all = nets;
      for (auto& c : bench) {
        const double t = seconds();
        w->alike = c.alike, w->paths = c.paths;
        if (c.net >= 0 && c.net < (int)all.size()) nets = {all[c.net]};
        b.same = c.alike ? c.alike : 40;
        v.push_back(benchWalks ? findWalks(p, most, c.width, 0) : findWays(p, most, c.width, 0));
        c.seconds += seconds() - t, nets = all;
      }
      w->alike = 0, w->paths = 3, b.same = 40;
      for (double x : v) top = max(top, x);
      for (size_t k = 0; k < bench.size(); k++) bench[k].n++, bench[k].good += v[k] > top - 1, bench[k].none += v[k] < -1e8, bench[k].gap += min(200., top - v[k]);
    }
  }
  array<float, 64> lastCenter{};
  vector<pair<array<float, 64>, Node>> asked;
  double root = 0, open = 0;
  int nodes = 0, wrong = 0;   // wrong: nodes that a wide beam saved
  // value of the best way and the best walk of the pool at these prices, plus three times the prices: no tour is longer, as far as the pool has the best ones
  double boundAt(const float* p, const vector<char>& closed) const {
    double way = -1e9, walk = -1e9, all = 0;
    for (size_t i = 0; i < pool.size(); i++) if (!closed[i]) { const double v = pool[i].T - priceOf(pool[i].v, p); double& m = pool[i].walk ? walk : way; m = max(m, v); }
    for (int q : lp.square) all += 3 * p[q];
    return way < -1e8 || walk < -1e8 ? -1e9 : way + walk + all;
  }
  void close(const Node& n, vector<char>& closed) const {
    closed.assign(pool.size(), 0);
    for (size_t i = 0; i < pool.size(); i++) {
      const int8_t* most = pool[i].walk ? n.walk : n.way;
      for (int q : lp.square) if (times(pool[i].v, q) > most[q]) { closed[i] = 1; break; }
    }
  }
  // the highest number of minutes that a tour through this board could have, or something below `cut`
  double run(double limitSeconds) {
    const double t0 = seconds();
    Node n;
    memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk);
    n.bound = 1e6, n.depth = 0, nodes = wrong = 0, root = 0;
    n.center = start;
    vector<Node> stack{n};
    // something to begin with
    for (float level : {30.f, 15.f, 22.f, 38.f, 30.f, 30.f}) {
      float p[64];
      for (int q = 0; q < 64; q++) p[q] = n.center[q] * level / 30 * exp((pool.empty() ? 0 : .8f) * (float)(uniform01(r) - .5));
      findWays(p, n.way, wayWidth, 0), findWalks(p, n.walk, walkWidth, 0);
    }
    { vector<int> ids; for (int i = 0; i < (int)pool.size(); i++) if (!pool[i].walk) ids.push_back(i);
      for (int k = 0; k < (drill ? 16 : 40) && !ids.empty(); k++) walksFor(pool[ids[rng(r) % ids.size()]].v, n.walk, walkWidth, k % 4); }
    vector<char> closed;
    double told = 0;
    while (!stack.empty()) {
      size_t k = 0;   // the most promising one
      for (size_t i = 1; i < stack.size(); i++) if (stack[i].bound > stack[k].bound) k = i;
      swap(stack[k], stack.back());
      n = stack.back(), stack.pop_back();
      if (n.bound < max(cut, best + 1)) continue;
      nodes++;
      vector<array<float, 64>> seen{n.center};      // the prices of this node so far
      double bound = n.bound, value = 0;
      int still = 0, checked = 0;
      array<float, 64> center = n.center;
      for (int round = 0; round < 60; round++) {
        close(n, closed);
        const double t = seconds();
        lp.solve(closed), value = lp.value;
        lpSeconds += seconds() - t;
        bound = 1e9;
        for (auto& p : seen) if (const double b2 = boundAt(p.data(), closed); b2 < bound) bound = b2, center = p;
        const bool dead = bound < max(cut, best + 1), same = value >= bound - 1;
        if (seconds() - t0 > limitSeconds) break;
        if ((dead || same) && !drill) {       // believe it only if wide beams have nothing better to say
          if (checked >= 2 || (same && !dead && checked >= 1)) break;
          checked++;
          const size_t before = pool.size();
          findWays(center.data(), n.way, wayWidth * 5, checked), findWalks(center.data(), n.walk, walkWidth * 5, checked);
          close(n, closed);
          const double again = boundAt(center.data(), closed);
          if (again > bound + 1) { if (dead && again >= max(cut, best + 1)) wrong++; checked = 0; continue; }
          if (pool.size() == before) break;
          continue;
        }
        if (still > (drill ? 8 : 4)) break;
        array<float, 64> p{};
        for (size_t i = 0; i < lp.square.size(); i++) p[lp.square[i]] = max(0., lp.y[i]);
        const float own = still == 0 ? .35f : still == 1 ? .6f : 1.f;   // prices between the best ones so far and those of the linear program
        for (int q = 0; q < 64; q++) p[q] = own * p[q] + (1 - own) * center[q];
        const size_t before = pool.size();
        const int wide = still < 2 ? 1 : 3;
        findWays(p.data(), n.way, wayWidth * wide, still ? 1 : 0), findWalks(p.data(), n.walk, walkWidth * wide, still ? 1 : 0);
        {   // walks for the ways in the mixture, and for those that are best at these prices
          vector<int> ids;
          for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > .02 && !pool[j].walk) ids.push_back(j);
          for (int k = 0; k < 6 && !ids.empty(); k++) walksFor(pool[ids[rng(r) % ids.size()]].v, n.walk, walkWidth, rng(r) % 4);
        }
        if (lessons) {
          asked.push_back({p, n});
          if (drill && rng(r) % 4 == 0) { array<float, 64> o = p; for (int q : lp.square) o[q] = max(0.f, o[q] * (float)exp(.9 * (uniform01(r) - .5)) + 4 * (float)(uniform01(r) - .5)); findWays(o.data(), n.way, wayWidth, 0), findWalks(o.data(), n.walk, walkWidth, 0), asked.push_back({o, n}); }
        }
        close(n, closed);
        const double here = boundAt(p.data(), closed);
        seen.push_back(p);
        if (seen.size() > 30) seen.erase(seen.begin());
        still = here < bound - .5 || pool.size() > before + 5 ? 0 : still + 1;
        if (tell && nodes == 1) printf("  round %d: linear program %.1f, bound %.1f, at the new prices %.1f; %zu columns, best tour %d\n", round, value, bound, here, pool.size(), best), fflush(stdout);
      }
      if (nodes == 1) root = bound, lastCenter = center, lastSeen = seen;
      if (tell && (nodes < 30 || seconds() - told > 5)) told = seconds(), printf(" node %d (depth %d, %zu open): %.1f, linear program %.1f, %zu columns, best tour %d, %.0f s\n", nodes, n.depth, stack.size(), bound, value, pool.size(), best, seconds() - t0), fflush(stdout);
      if (bound < max(cut, best + 1)) continue;
      if (seconds() - t0 > limitSeconds) { n.bound = min(n.bound, bound), stack.push_back(n); break; }
      // where the way or the walk must give in
      double most = 0;
      int bq = -1, bk = 0;
      for (int q : lp.square) {
        double way[5] = {}, walk[5] = {};
        for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > 1e-6) (pool[j].walk ? walk : way)[times(pool[j].v, q)] += lp.x[i];
        for (int k = 0; k < 3; k++) {
          double more = 0, rich = 0;
          for (int i = k + 1; i < 4; i++) more += way[i];
          for (int i = 3 - k; i < 4; i++) rich += walk[i];
          const double s = min(more, rich) + .1 * more * rich + .002 * lp.y[lp.rowOf[q]] * (min(more, rich) > .02);
          if (min(more, rich) > 1e-3 && s > most) most = s, bq = q, bk = k;
        }
      }
      if (bq < 0) {   // every way of the mixture fits every walk of it: a tour, `pairs` has seen it; or visits too many are paid for
        if (tell) printf("  nothing to branch on: %.1f\n", value);
        continue;
      }
      Node l = n, u = n;
      l.depth = u.depth = n.depth + 1, l.bound = u.bound = min(n.bound, bound), l.center = u.center = center;
      l.way[bq] = min<int>(l.way[bq], bk), u.walk[bq] = min<int>(u.walk[bq], 2 - bk);
      stack.push_back(l), stack.push_back(u);
    }
    // lessons at the end, when the pool knows the best answers to all these questions
    for (auto& x : asked) if ((int)(rng(r) % asked.size()) < mostLessons) teach(x.first.data(), x.second.way, x.second.walk);
    asked.clear();
    open = stack.size();
    double top = best;
    for (auto& s : stack) if (s.bound >= max(cut, best + 1)) top = max(top, s.bound);
    return top;
  }
};
int main(int argc, char** argv) {
  initTables(), initDance();
  const string out = argv[1];
  const int threads = atoi(argv[2]), cut = atoi(argv[6]);
  const double limit = atof(argv[7]);
  LineNet line;
  if (!line.load(argv[3])) return printf("no network for the ways\n"), 1;
  vector<unique_ptr<WalkNet2>> nets;
  { stringstream ss(argv[4]); for (string x; getline(ss, x, ',');) { nets.push_back(make_unique<WalkNet2>()); if (!nets.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  { stringstream ss(argv[5]); unordered_set<u64> known; for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { Climb c; c.m = parseMoves(l); if (!c.m.empty() && replay(c.m, c.s) && known.insert(hashState(c.s)).second) climbs.push_back(c); } } }
  Walk2::gift = 0;
  merge_options(3, nullptr, getenv("SAME") ? atoi(getenv("SAME")) : 12, 6);
  Families F;
  F.build();
  vector<Start> starts;
  unordered_map<u64, int> known;
  for (int i = 8; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() >= 13 && c[10].find('/') != string::npos) {   // a row of OUT.boards from an earlier run; LEAST: with a bound (at the end) of at least so many minutes
        static const double least = getenv("LEAST") ? atof(getenv("LEAST")) : cut;
        if (atof(c[1].c_str()) < least) continue;
        Start x;
        Spec& b = x.spec;
        b.dance = strtoull(c[8].c_str(), nullptr, 16);
        const u64 u = strtoull(c[9].c_str(), nullptr, 16);
        int up = 0, low = 0;
        sscanf(c[10].c_str(), "%d/%d", &up, &low);
        for (int q = 0; q < 64; q++) b.at[q] = u >> q & 1 ? up : low, b.used[q] = 0, b.price[q] = q && q < 63 && !(b.dance >> q & 1) ? 30 : 0;
        b.entry = (c[11][1] - '1') * 8 + c[11][0] - 'a';
        { stringstream s2(c.size() > 13 ? c[13] : "f8"); for (string y; s2 >> y;) b.used[(y[1] - '1') * 8 + y[0] - 'a']++; }
        { stringstream s2(getenv("LASTS") ? getenv("LASTS") : c[12]); for (string y; s2 >> y;) b.lasts.push_back((y[1] - '1') * 8 + y[0] - 'a'); }
        x.key = b.key(), x.L = 0, x.name = c[0] + "\t" + c[8] + "\t" + c[12];
        if (known.emplace(x.key, (int)starts.size()).second) starts.push_back(x);
        continue;
      }
      if (c.size() < 4) continue;
      const string d = c.size() == 4 ? c[1] : c[2], last = c.size() == 4 ? "" : c[3];
      if (d.find_first_of("/+*#~") != string::npos) continue;
      Start x;
      Spec& b = x.spec;
      b.dance = strtoull(d.c_str(), nullptr, 16);
      if (getenv("LASTS")) { stringstream s2(getenv("LASTS")); for (string y; getline(s2, y, ',');) b.lasts.push_back((y[1] - '1') * 8 + y[0] - 'a'); }
      else if (last.size() == 2) b.lasts = {(last[1] - '1') * 8 + last[0] - 'a'};
      const auto m = parseMoves(c.back());
      for (int L = 28; L < (int)m.size() && L < 66; L++) {
        int T, D;
        if (!m[L].w || !Search::boardAt(m, L, b.dance, b.at, b.entry, T, D)) continue;
        memset(b.used, 0, sizeof b.used);
        for (int k = 0; k < L; k++) if (b.dance >> m[k].q & 1) b.used[m[k].q]++;
        for (int q = 0; q < 64; q++) b.price[q] = q && q < 63 && !(b.dance >> q & 1) ? 30 : 0;
        const u64 h = b.key();
        x.key = h, x.L = L, x.tours = {m}, x.m.assign(m.begin(), m.begin() + L + 1), x.name = c[0] + "\t" + d + "\t" + last;
        const auto [it, fresh] = known.emplace(h, (int)starts.size());
        if (fresh) starts.push_back(x);
        else if (starts[it->second].tours.size() < 60 && m.back().q == 63) starts[it->second].tours.push_back(m);
        break;
      }
    }
  }
  printf("%zu boards, %zu climbs, %zu dances\n", starts.size(), climbs.size(), F.list.size()), fflush(stdout);
  mutex mu;
  // LESSONS=NAME in the environment: NAME.ways and NAME.walks get lessons for the two networks; the boards are taken again and again in random order, for SECONDS each, until HOURS are over
  const char* lessonFile = getenv("LESSONS");
  const double t0 = seconds(), hours = getenv("HOURS") ? atof(getenv("HOURS")) : .1;
  ofstream wayFile, walkFile;
  if (lessonFile) wayFile.open(string(lessonFile) + ".ways", ios::binary | ios::app), walkFile.open(string(lessonFile) + ".walks", ios::binary | ios::app);
  long wayTaught = 0, wayKept = 0, walkTaught = 0, walkKept = 0, notFollowed = 0, wayRows = 0, walkRows = 0;
  atomic<int> next{0};
  long missWay = 0, missWalk = 0, missBoth = 0, notSplit = 0, ownAll = 0, ownFound = 0, ownOpen = 0, ownWrong = 0, ownNodes = 0, ownSaved = 0;
  int bestAll = 0, done = 0;
  map<int, int> bounds;
  // CLIMB=1 in the environment: a search over the boards themselves. The board with the highest hope is solved; if its bound is not far below CUT, its neighbours are judged at its last
  // prices: one point off the dance in the other group, one group a level higher or lower, and with each of these all groups of the dance squares and all last squares that the beam finds.
  if (getenv("CLIMB")) {
    const double hours2 = getenv("HOURS") ? atof(getenv("HOURS")) : 1, near = getenv("NEAR") ? atof(getenv("NEAR")) : 12, margin = getenv("MARGIN") ? atof(getenv("MARGIN")) : 15;
    vector<Spec> all;
    vector<int> open;
    unordered_set<u64> seenBoards;
    struct Done { u64 up; int entry; array<float, 64> price; };
    vector<Done> solved;
    auto ups = [](const Spec& x) { const int low = *min_element(x.at, x.at + 64); u64 u = 0; for (int q = 0; q < 64; q++) u |= (u64)(x.at[q] > low) << q; return u; };
    for (auto& x : starts) if (seenBoards.insert(x.spec.key()).second) open.push_back(all.size()), all.push_back(x.spec);
    // what an earlier run has done: OUT.done has the keys of solved boards
    unordered_set<u64> old;
    { ifstream f(out + ".done"); for (u64 k; f >> k;) old.insert(k); }
    long nDone = 0, nJudged = 0, nKept = 0, nOpen = 0, nLegal = 0;
    int busy = 0, record = cut - 1;
    double highest = 0;
    map<int, int> roots;
    const double t1 = seconds();
    auto worker = [&](int id) {
      auto make = [&] {
        auto s = make_unique<Search>();
        s->b.net = &line, s->F = &F, s->cut = cut, s->r = 1000003ULL * (id + 1) + 17 + (u64)time(nullptr) * 7, s->plain = nets[0].get();
        for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
        if (getenv("WAYS")) s->wayWidth = atoi(getenv("WAYS"));
        if (getenv("WALKS")) s->walkWidth = atoi(getenv("WALKS"));
        for (int i = 0; i < 9; i++) rng(s->r);
        return s;
      };
      auto s = make(), probe = make();
      while (seconds() - t1 < hours2 * 3600 && access((out + ".STOP").c_str(), F_OK)) {
        Spec x;
        s->lessons = lessonFile && rng(s->r) % 4 == 0, s->mostLessons = 8;
        {
          unique_lock<mutex> g(mu);
          if (open.empty()) { if (!busy) return; g.unlock(); this_thread::sleep_for(chrono::milliseconds(300)); continue; }
          size_t k = 0;
          for (size_t i = 1; i < open.size(); i++) if (all[open[i]].hope > all[open[k]].hope) k = i;
          x = all[open[k]], swap(open[k], open.back()), open.pop_back(), busy++;
          if (x.depth == 0 && !solved.empty()) {   // prices of the most similar board
            const u64 u = ups(x);
            int least = 999;
            for (auto& d : solved) if (const int c = 3 * PC(d.up ^ u) + (d.entry != x.entry); c < least) least = c, x.price = d.price;
          }
        }
        const double t = seconds();
        double top = 0;
        bool fine = s->begin(x);
        if (fine) top = s->run(limit);
        {
          lock_guard<mutex> g(mu);
          for (auto& l : s->wayLessons) l.write(wayFile);
          for (auto& l : s->walkLessons) l.write(walkFile);
          s->wayLessons.clear(), s->walkLessons.clear();
          if (fine) {
            nDone++, roots[(int)floor(max(9999., s->root) / 5) * 5]++, highest = max(highest, s->root < 1e5 ? s->root : 0.);
            nOpen += s->open > 0 && s->best < cut;
            if (s->root > 0 && s->root < 1e5) solved.push_back({ups(x), x.entry, s->lastCenter});
            ofstream f(out + ".boards", ios::app);
            f << fixed << setprecision(1) << s->root << '\t' << top << '\t' << s->best << '\t' << s->nodes << '\t' << seconds() - t << '\t' << x.depth << '\t' << x.change << '\t' << min(99999., x.hope) << '\t' << hex << x.dance << '\t' << ups(x) << dec << '\t' << *max_element(x.at, x.at + 64) << '/' << *min_element(x.at, x.at + 64) << '\t' << nm(x.entry) << '\t';
            for (int l : x.lasts) f << nm(l) << ' ';
            f << '\t';
            for (int q = 0; q < 64; q++) for (int k = 0; k < x.used[q]; k++) f << nm(q) << ' ';
            f << '\n';
            ofstream(out + ".done", ios::app) << x.key() << '\n';
            if (s->best >= cut) nLegal++;
            if (s->best > record) {
              record = s->best;
              printf("*** %d minutes: %s\n", record, movesText(s->bestTour).c_str());
              ofstream(out + ".legal", ios::app) << record << '\t' << movesText(s->bestTour) << '\n';
              ofstream(out + "." + to_string(record) + ".txt") << "# " << record << " minutes, found by plans/twosides.cpp\n" << movesText(s->bestTour) << "\n";
            }
          }
        }
        if (fine && s->root >= cut - near && s->root < 1e5) {
          const auto price = s->lastCenter;
          double sum = 0;
          for (int q : s->lp.square) sum += 3 * price[q];
          struct Try { double worth; Spec x; };
          vector<Try> tries;
          const int low = s->G.low, up = s->G.up;
          vector<pair<int, Spec>> variants{{0, x}};
          for (int q = 0; q < 63; q++) if (!(x.dance >> q & 1)) { Spec y = x; y.at[q] = y.at[q] == low ? up : low; variants.push_back({q + 1, y}); }
          for (int k = 0; k < 4; k++) {
            Spec y = x;
            const int u2 = up + (k == 0) - (k == 1), l2 = low + (k == 2) - (k == 3);
            if (u2 - l2 < 1 || u2 - l2 > 2) continue;
            for (int q = 0; q < 64; q++) y.at[q] = x.at[q] == low ? l2 : u2;
            variants.push_back({70 + k, y});
          }
          for (auto& [what, y] : variants) {
            if (!probe->begin(y)) continue;
            const auto found = probe->boardsNear(price.data(), 600, 0);
            for (auto& [k, worth] : found) {
              Try z{worth, y};
              for (int q = 0; q < 64; q++) if (x.dance >> q & 1) z.x.at[q] = k.first >> q & 1 ? probe->G.low : probe->G.up;
              z.x.entry = k.second, z.x.change = what;
              tries.push_back(z);
            }
          }
          sort(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.worth > b.worth; });
          int judged = 0;
          int8_t most[64];
          memset(most, 3, sizeof most);
          for (auto& z : tries) {
            if (judged >= 400) break;
            const u64 k = z.x.key();
            { lock_guard<mutex> g(mu); if (!seenBoards.insert(k).second || old.count(k)) continue; }
            if (!probe->begin(z.x)) continue;
            judged++;
            const double v = z.worth + probe->findWalks(price.data(), most, 80, 0) + sum;
            lock_guard<mutex> g(mu);
            nJudged++;
            if (v < cut - margin) continue;
            nKept++, z.x.hope = v, z.x.depth = x.depth + 1, z.x.price = price;
            open.push_back(all.size()), all.push_back(z.x);
          }
        }
        lock_guard<mutex> g(mu);
        busy--;
      }
    };
    vector<thread> th;
    for (int i = 0; i < threads; i++) th.emplace_back(worker, i);
    double told = seconds();
    while (true) {
      this_thread::sleep_for(chrono::seconds(1));
      const bool over = seconds() - t1 > hours2 * 3600 || !access((out + ".STOP").c_str(), F_OK);
      lock_guard<mutex> g(mu);
      const bool idle = open.empty() && !busy;
      if (seconds() - told > 60 || idle || over) {
        told = seconds();
        time_t now = time(nullptr);
        char c[32];
        strftime(c, sizeof c, "%H:%M:%S", localtime(&now));
        double hope = 0;
        for (int i : open) hope = max(hope, all[i].hope);
        printf("%s %ld boards solved, %zu waiting (hope %.0f), %ld neighbours judged, %ld kept; highest bound %.1f, %ld not finished, %ld with a tour of %d or more; roots:", c, nDone, open.size(), min(99999., hope), nJudged, nKept, highest, nOpen, nLegal, cut);
        for (auto& x : roots) if (x.first >= cut - 25) printf(" %d: %d", x.first, x.second);
        printf("\n"), fflush(stdout);
      }
      if (idle || over) break;
    }
    for (auto& x : th) x.join();
    return 0;
  }
  vector<Search::Bench> benchAll;
  auto work = [&](int id) {
    auto s = make_unique<Search>();
    s->b.net = &line, s->F = &F, s->cut = cut, s->r = 1000003ULL * (id + 1) + 17, s->tell = getenv("TELL") != nullptr;
    if (getenv("WAYS")) s->wayWidth = atoi(getenv("WAYS"));
    if (getenv("WALKS")) s->walkWidth = atoi(getenv("WALKS"));
    // BENCH="walks 250/0/3/0 120/4/3/0": width / positions kept with the same groups / paths / number of the network
    if (const char* e = getenv("BENCH")) { stringstream s2(e); string x; s2 >> x, s->benchWalks = x == "walks"; while (s2 >> x) { Search::Bench c; c.name = x; sscanf(x.c_str(), "%d/%d/%d/%d", &c.width, &c.alike, &c.paths, &c.net); s->bench.push_back(c); } }
    s->plain = nets[0].get();
    for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
    for (int i = 0; i < 9; i++) rng(s->r);
    s->lessons = s->drill = lessonFile != nullptr;
    for (int k; (k = next++, lessonFile ? seconds() - t0 < hours * 3600 : k < (int)starts.size()) && access((out + ".STOP").c_str(), F_OK);) {
      if (lessonFile) k = rng(s->r) % starts.size();
      const double t = seconds();
      if (!s->begin(starts[k].spec)) continue;
      // OWN=1 in the environment, a test: is the tour of the row found again (or a longer one), or is the board given up? Only for legal tours.
      static const bool own = getenv("OWN") != nullptr;
      if (own) s->cut = atoi(starts[k].name.c_str());
      if (getenv("COMPARE")) { s->compare(starts[k].tours[0], starts[k].L); continue; }
      if (lessonFile) for (auto& m : starts[k].tours) { Column a, c; int16_t at[64]; int e, T, D, L = starts[k].L; for (L = 28; L < (int)m.size(); L++) if (m[L].w && Search::boardAt(m, L, starts[k].spec.dance, at, e, T, D)) break; if (L < (int)m.size() && s->split(m, L, a, c)) s->add(move(a)), s->add(move(c)); }
      const double top = s->run(limit);
      if (!s->bench.empty()) s->measure();
      if (own && s->best < s->cut) {   // which of the two halves of the known tour did the beams miss?
        Column a, c;
        if (s->split(starts[k].tours[0], starts[k].L, a, c)) {
          const float* p = s->lastCenter.data();
          double way = -1e9, walk = -1e9;
          for (auto& x : s->pool) { double& v = x.walk ? walk : way; v = max(v, x.T - (double)priceOf(x.v, p)); }
          const double u = a.T - priceOf(a.v, p) - way, v = c.T - priceOf(c.v, p) - walk;
          lock_guard<mutex> g(mu);
          missWay += u > .5, missWalk += v > .5, missBoth += u > .5 && v > .5;
          // can the walk search make this walk at all?
          vector<pair<int, int>> steps;
          for (int i = 0; i < c.parts; i++) steps.push_back({c.m[i].w, c.m[i].q});
          vector<Walk2::Pos> path;
          int vis[64];
          for (int q = 0; q < 64; q++) vis[q] = s->dance >> q & 1 ? 3 - s->used[q] : !q || q == 63 ? 0 : 3 - (q == s->entry);
          s->w->paths = 8;
          const bool can = s->w->setup(F, c.family, s->at, s->G.up, s->G.low, s->entry, vis, 0, 900) && Lab2::translate(*s->w, steps, s->entry, 1, path);
          s->w->paths = 3;
          if (s->tell || getenv("WHY")) printf(can ? "" : "(not a walk of walk2.h)"), printf("  %s: way %.1f better than all known here (%d visits), walk %.1f better (%d visits, %d jumps before the dance)\n", starts[k].name.c_str(), u, PC(a.v.a) + PC(a.v.b) + PC(a.v.c), v, PC(c.v.a) + PC(c.v.b) + PC(c.v.c), c.parts), fflush(stdout);
        } else notSplit++;
      }
      lock_guard<mutex> g(mu);
      if (own) ownAll++, ownFound += s->best >= s->cut, ownOpen += s->best < s->cut && s->open > 0, ownWrong += s->best < s->cut && !s->open, ownNodes += s->nodes, ownSaved += s->wrong;
      if (lessonFile) {
        for (auto& l : s->wayLessons) {
          l.write(wayFile), wayRows++;
        }
        for (auto& l : s->walkLessons) l.write(walkFile), walkRows++;
        s->wayLessons.clear(), s->walkLessons.clear();
        wayTaught += s->wayTaught, wayKept += s->wayKept, walkTaught += s->walkTaught, walkKept += s->walkKept, notFollowed += s->notFollowed;
        s->wayTaught = s->wayKept = s->walkTaught = s->walkKept = s->notFollowed = 0;
      }
      done++, bounds[(int)floor(s->root / 5) * 5]++;
      ofstream(out + ".txt", ios::app) << fixed << setprecision(1) << s->root << '\t' << top << '\t' << s->best << '\t' << s->nodes << '\t' << seconds() - t << '\t' << starts[k].name << '\t' << movesText(starts[k].m) << '\n';
      if (s->best >= cut || s->best > bestAll) {
        bestAll = max(bestAll, s->best);
        ofstream(out + ".legal", ios::app) << s->best << '\t' << movesText(s->bestTour) << '\n';
      }
      if (s->tell || done % 20 == 0 || s->best >= cut) {
        printf("%d boards; %s: root %.1f, end %.1f, tour %d, %d nodes, %.0f s (ways %ld runs %.0f s, walks %ld runs %.1f s, of them %.1f s for %ld dances, lp %.1f s)", done, starts[k].name.c_str(), s->root, top, s->best, s->nodes, seconds() - t, s->wayRuns, s->waySeconds, s->walkRuns, s->walkSeconds, s->danceSeconds, s->danceRuns, s->lpSeconds);
        if (!s->tell) { printf("; roots:"); for (auto& x : bounds) printf(" %d: %d", x.first, x.second); }
        printf("\n"), fflush(stdout);
      }
    }
    lock_guard<mutex> g(mu);
    if (benchAll.empty()) benchAll = s->bench;
    else for (size_t k = 0; k < s->bench.size(); k++) { auto &a = benchAll[k], &b2 = s->bench[k]; a.n += b2.n, a.good += b2.good, a.none += b2.none, a.gap += b2.gap, a.seconds += b2.seconds; }
  };
  vector<thread> th;
  for (int i = 0; i < threads; i++) th.emplace_back(work, i);
  for (auto& x : th) x.join();
  for (auto& c : benchAll) printf("%-16s %ld prices: %.1f%% within a minute of the best, %.1f%% nothing found, %.1f minutes below on average, %.0f ms\n", c.name.c_str(), c.n, 100. * c.good / max(1L, c.n), 100. * c.none / max(1L, c.n), c.gap / max(1L, c.n), 1000 * c.seconds / max(1L, c.n));
  if (ownAll) printf("boards of known tours: %ld, tour found again %ld, wrongly given up %ld, not finished %ld; %.1f nodes each, %ld nodes saved by a second look; the way was missed %ld times, the walk %ld times, both %ld times, %ld could not be split; %.0f s\n", ownAll, ownFound, ownWrong, ownOpen, (double)ownNodes / ownAll, ownSaved, missWay, missWalk, missBoth, notSplit, seconds() - t0);
  if (lessonFile) printf("ways: %ld followed, %.1f%% kept by a narrow beam, %ld lessons; walks: %ld followed, %.1f%% kept, %ld could not be followed, %ld lessons\n", wayTaught, 100. * wayKept / max(1L, wayTaught), wayRows, walkTaught, 100. * walkKept / max(1L, walkTaught), notFollowed, walkRows);
  printf("%d boards, best tour %d; roots:", done, bestAll);
  for (auto& x : bounds) printf(" %d: %d", x.first, x.second);
  printf("\n");
}
