// patterns: is there a tour of at least CUT minutes for a whole family of boards? Branch and price like twosides.cpp, but a board here says only in which group the points OFF the dance
// stand and on which levels the groups are. The groups of the 30 dance squares and the square where way and walk meet are left to the linear program: way and walk must agree on them.
//   ./build/patterns OUT THREADS LINENET PLAINWALKNET,OPENWALKNET[,..] CLIMBS CUT HOURS BOARDS..       BOARDS: OUT.boards files of twosides (LEAST: with bounds of at least so many minutes)
// Rows of the linear program: three visits for every square; for every dance square, as many ways as walks (in parts of one) with it in the lower group; the same for every square where they
// can meet; one way, one walk. Its prices: for a visit, for a dance square in the lower group (paid by the way, given to the walk), for a meeting square (likewise).
// Any prices give a bound for all tours of the pattern: best way + best walk + 3 x prices of the visits. Branches: a square's visits are split, a dance square's group, or a meeting square is fixed.
// OUT.txt: one row per pattern. OUT.legal: tours. OUT.duals: last prices (for later runs). LESSONS=NAME: lessons for train_sides.py. stop: touch OUT.STOP
#include "../src/boardvalue.h"
#include "../src/walktrain2.h"
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
struct Climb { State s; vector<Move> m; };
struct Three { u64 a = 0, b = 0, c = 0; bool operator==(const Three& o) const { return a == o.a && b == o.b && c == o.c; } };   // squares with at least one, two, three visits
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
static bool visit(Three& u, int q) { const u64 m = 1ULL << q; if (u.c & m) return false; u.c |= u.b & m, u.b |= u.a & m, u.a |= m; return true; }
static inline int clash(const Three& x, const Three& y) { return PC((x.a & y.c) | (x.b & y.b) | (x.c & y.a)); }
static inline int times(const Three& x, int q) { return (int)(x.a >> q & 1) + (int)(x.b >> q & 1) + (int)(x.c >> q & 1); }
static inline float sumOver(u64 t, const float* p) { float r = 0; for (; t; t &= t - 1) r += p[__builtin_ctzll(t)]; return r; }
static inline float priceOf(const Three& x, const float* p) { return sumOver(x.a, p) + sumOver(x.b, p) + sumOver(x.c, p); }
struct Column {   // way: moves up to the board, then a wait of `wait` levels; walk: moves from the board on, as (levels, square)
  Three v; int T = 0; bool walk = false; u64 low = 0; int square = 0;   // low: dance squares in the lower group of the board; square: where the knight stands there
  vector<Move> m; int wait = 0, parts = 0, family = -1;                 // parts: moves of the climb; moves of the walk before the dance
  u64 key() const { return mixKey(mixKey(v.a, v.b, v.c), low, square * 2 + walk); }
};
struct Duals { array<float, 64> visit{}, low{}, at{}; };
struct Node { int8_t way[64], walk[64]; u64 forceLow = 0, forceUp = 0, squares = 0; double bound = 1e6; int depth = 0; Duals center; };
typedef shared_ptr<const Column> Col;
static const int16_t FREE = 100;
static const u64 USUAL = 0x3f3f3f0f0f030300ULL;
struct Pattern {
  int16_t at[64];     // heights of the points off the dance
  u64 dance = USUAL;
  array<int8_t, 64> used{};   // visits of dance squares by the climb
  int up, low, number = 0;
  string name;
  mutex mu;           // for what follows
  vector<Col> columns, given;   // given: halves of known tours
  unordered_map<u64, int> known;
  vector<Node> open;
  int best = 0, nodes = 0, busy = 0, rounds = 0;
  vector<Move> bestTour;
  double root = 0, mixture = 0, seconds = 0, last = 1e6;   // last: the highest bound among open nodes when it was seen last
  bool started = false, done = false, quick = false, known0 = false;   // known0: `center` has prices from a similar pattern
  Duals center;
  double top() const { double t = -1e9; for (auto& n : open) t = max(t, n.bound); return t; }
};
static vector<Climb> climbs;

struct Program {
  static constexpr int N = 112;
  static constexpr double VISIT = 60, GROUP = 60, SQUARE = 60;   // minutes for a visit too many, a dance square in different groups, different meeting squares: what the prices can be at most
  int rows = 0, fixedColumns = 0;
  vector<int> square, dancer;
  int rowVisit[64], rowLow[64], rowAt[64], rowWay, rowWalk;
  vector<array<float, N>> a;
  vector<double> cost, inv, x, rhs, y;
  vector<int> basis;
  double value = 0;
  void start(u64 rest, u64 dance) {
    square.clear(), dancer.clear(), a.clear(), cost.clear(), basis.clear();
    fill(rowVisit, rowVisit + 64, -1), fill(rowLow, rowLow + 64, -1), fill(rowAt, rowAt + 64, -1);
    int n = 0;
    for (int q = 0; q < 63; q++) if (rest >> q & 1) rowVisit[q] = n++, square.push_back(q);
    for (int q = 0; q < 63; q++) if (dance >> q & 1) rowLow[q] = n++, dancer.push_back(q);
    for (int q : square) if (q) rowAt[q] = n++;
    rowWay = n++, rowWalk = n++, rows = n;
    if (rows > N) abort();
    rhs.assign(rows, 1);
    auto unit = [&](int r, float s, double c) { array<float, N> v{}; v[r] = s; a.push_back(v), cost.push_back(c); };
    basis.assign(rows, -1);
    for (int i = 0; i < rows; i++) {
      const double little = 1e-4 * (1 + (i * 7919 % 101) / 101.);   // so that no two ratios are the same
      const bool visits = i < (int)square.size(), one = i >= rowWay;
      rhs[i] = visits ? 3 + little : one ? 1 : little;
      basis[i] = a.size();
      if (visits) unit(i, 1, 0), unit(i, -1, -VISIT);
      else if (one) unit(i, 1, -1e5);
      else { const double c = i < rowLow[dancer[0]] + (int)dancer.size() ? GROUP : SQUARE; unit(i, 1, -c), unit(i, -1, -c); }
    }
    fixedColumns = a.size(), x = rhs, inv.assign(rows * rows, 0), y.assign(rows, 0);
    for (int i = 0; i < rows; i++) inv[i * rows + i] = 1;
  }
  void add(const Column& c) {
    array<float, N> v{};
    for (int q : square) v[rowVisit[q]] = times(c.v, q);
    const float s = c.walk ? -1 : 1;
    for (u64 t = c.low; t; t &= t - 1) v[rowLow[__builtin_ctzll(t)]] = s;
    v[rowAt[c.square]] = s, v[c.walk ? rowWalk : rowWay] = 1;
    a.push_back(v), cost.push_back(c.T);
  }
  void refactor() {
    const int n = rows;
    vector<double> m(n * 2 * n, 0);
    for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) m[i * 2 * n + j] = a[basis[j]][i]; m[i * 2 * n + n + i] = 1; }
    for (int c = 0; c < n; c++) {
      int p = c;
      for (int i = c; i < n; i++) if (fabs(m[i * 2 * n + c]) > fabs(m[p * 2 * n + c])) p = i;
      if (fabs(m[p * 2 * n + c]) < 1e-12) return;
      if (p != c) for (int j = 0; j < 2 * n; j++) swap(m[p * 2 * n + j], m[c * 2 * n + j]);
      const double d = 1 / m[c * 2 * n + c];
      for (int j = c; j < 2 * n; j++) m[c * 2 * n + j] *= d;
      for (int i = 0; i < n; i++) if (i != c) if (const double f = m[i * 2 * n + c]) for (int j = c; j < 2 * n; j++) m[i * 2 * n + j] -= f * m[c * 2 * n + j];
    }
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) inv[i * n + j] = m[i * 2 * n + n + j];
    for (int i = 0; i < n; i++) { x[i] = 0; for (int j = 0; j < n; j++) x[i] += inv[i * n + j] * rhs[j]; }
  }
  void solve(const vector<char>& closed) {
    const int n = rows, blocks = (n + 15) / 16;
    auto c = [&](int j) { return j >= fixedColumns && closed[j - fixedColumns] ? -2e4 : cost[j]; };
    refactor();
    vector<double> u(n);
    for (int it = 0; it < 6000; it++) {
      if (it % 80 == 79) refactor();
      fill(y.begin(), y.end(), 0.);
      for (int i = 0; i < n; i++) if (const double k = c(basis[i])) { const double* v = &inv[i * n]; for (int j = 0; j < n; j++) y[j] += k * v[j]; }
      alignas(64) float yf[N] = {};
      for (int j = 0; j < n; j++) yf[j] = y[j];
      int in = -1;
      double most = 2e-3;
      for (int j = 0; j < (int)a.size(); j++) {
        __m512 s = _mm512_setzero_ps();
        for (int k = 0; k < blocks; k++) s = _mm512_fmadd_ps(_mm512_load_ps(yf + 16 * k), _mm512_loadu_ps(a[j].data() + 16 * k), s);
        const double d = c(j) - _mm512_reduce_add_ps(s);
        if (d > most) most = d, in = j;
      }
      if (in < 0) break;
      for (int i = 0; i < n; i++) { double s = 0; const double* v = &inv[i * n]; for (int j = 0; j < n; j++) s += v[j] * a[in][j]; u[i] = s; }
      int out = -1;
      double least = 1e18;
      for (int i = 0; i < n; i++) if (u[i] > 1e-9 && max(0., x[i]) / u[i] < least) least = max(0., x[i]) / u[i], out = i;
      if (out < 0) break;
      const double d = 1 / u[out];
      double* o = &inv[out * n];
      for (int j = 0; j < n; j++) o[j] *= d;
      for (int i = 0; i < n; i++) if (i != out && u[i]) { const double f = u[i]; double* v = &inv[i * n]; for (int j = 0; j < n; j++) v[j] -= f * o[j]; x[i] -= f * least; }
      x[out] = least, basis[out] = in;
    }
    value = 0;
    for (int i = 0; i < n; i++) value += x[i] * c(basis[i]);
  }
  Duals duals() const {
    Duals d;
    for (int q : square) { d.visit[q] = max(0., y[rowVisit[q]]); if (q) d.at[q] = y[rowAt[q]]; }
    for (int q : dancer) d.low[q] = y[rowLow[q]];
    return d;
  }
};

struct Solver {
  LineBeam b;
  unique_ptr<Walk2> w = make_unique<Walk2>();
  const WalkNet2* plain = nullptr;
  // Several networks judge together: each question goes to one of them by chance, the last checks to all. (One network alone put a pattern 50 minutes too low that another one knew better.)
  vector<const LineNet*> lines;
  int netWay = -1, netWalk = -1;     // the one to ask, -1: any
  vector<const WalkNet2*> nets;      // for open groups
  Families* F;
  u64 r = 1;
  int cut = 10383, wayWidth = 700, walkWidth = 300;
  static inline const double slack = getenv("SLACK") ? atof(getenv("SLACK")) : 3;
  // d3, e6, e4, d5: where the groups are exchanged; those of them that are dance squares start in both groups
  // (not needed any more: the exchange settles the group of its square by itself, see walk2.h; CHANGERS brings them back)
  static inline const u64 changers = getenv("CHANGERS") ? strtoull(getenv("CHANGERS"), nullptr, 16) : 0;
  Pattern* p = nullptr;
  u64 dance = USUAL, rest = 0, wantTop = 0;   // wantTop: dance squares that must end in the upper group
  int used[64] = {}, firstSum = 0;
  Goal G;
  vector<int> families;
  vector<Col> pool;
  unordered_map<u64, int> known;
  unordered_map<u64, vector<int>> places;                     // columns by groups and meeting square
  vector<Col> fresh;
  Program lp;
  unordered_map<u64, pair<int, vector<Move>>> dances;
  int best = 0;
  vector<Move> bestTour;
  long wayRuns = 0, walkRuns = 0, wrong = 0;
  double waySeconds = 0, walkSeconds = 0, lpSeconds = 0;
  bool tell = false;
  int only = -1, bestFamily = 0;

  double goal() const { return max(cut, best + 1) - slack; }
  void begin(Pattern* x) {
    p = x, dance = p->dance;
    for (int q = 0; q < 64; q++) used[q] = p->used[q];
    rest = ~dance & ~(1ULL << 63);
    const State s0 = startState();
    firstSum = 0;
    for (int q = 0; q < 64; q++) firstSum += s0.z[q];
    G = Goal();
    G.dance = dance, G.rest = ~dance, G.spares = 0, G.low = p->low, G.up = p->up;
    for (int q = 0; q < 64; q++) {
      G.end[q] = dance >> q & 1 ? 0 : p->at[q];
      if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
    }
    G.perWait = 4, G.alone = 3, G.mend = 3;
    families.clear();
    for (int last : {61, 45, 52, 47, 38, 18, 20}) if (const int k = F->find(dance, last, 0, 0); k >= 0 && !F->list[k].lastUp) families.push_back(k);   // endings on f8, or over g8 (h7)
    const auto& f = F->list[families[0]];
    const int low1 = Families::lowerColour(f);
    wantTop = 0;
    for (u64 t = dance; t; t &= t - 1) { const int o = __builtin_ctzll(t); if ((((o % 8 + o / 8) & 1) != low1) != (f.flip >> o & 1)) wantTop |= 1ULL << o; }
    dances.clear(), best = 0, bestTour.clear();
  }
  // The columns for a node: of those that all threads know, the ones that are allowed there and best at its prices. (With all of them a pattern soon has several 100,000, and the
  // linear programs take more time than the beams.)
  void load(const Node& n) {
    pool.clear(), known.clear(), places.clear(), fresh.clear();
    lp.start(rest, dance);
    vector<Col> all;
    { lock_guard<mutex> g(p->mu); all = p->columns, best = max(best, p->best); }
    vector<pair<double, int>> list[2];
    for (int i = 0; i < (int)all.size(); i++) if (allowed(*all[i], n)) list[all[i]->walk].push_back({-worth(*all[i], n.center), i});
    static const size_t most = getenv("COLUMNS") ? atoi(getenv("COLUMNS")) : 4000;
    for (auto& l : list) {
      if (l.size() > most) nth_element(l.begin(), l.begin() + most, l.end()), l.resize(most);
      for (auto& x : l) add(all[x.second], false);
    }
  }
  // and what it leaves behind for the others
  void store(const Node& n) {
    vector<pair<double, Col>> list[2];
    for (auto& c : fresh) list[c->walk].push_back({-worth(*c, n.center), c});
    lock_guard<mutex> g(p->mu);
    for (auto& l : list) {
      sort(l.begin(), l.end());
      for (size_t i = 0; i < l.size() && i < 700 && l[i].first < l[0].first + 25; i++) {
        const Col& c = l[i].second;
        auto [it, isNew] = p->known.emplace(c->key(), (int)p->columns.size());
        if (isNew) p->columns.push_back(c);
        else if (it->second < (int)p->columns.size() && p->columns[it->second]->T < c->T) p->columns[it->second] = c;
      }
    }
    fresh.clear();
    if (best > p->best) p->best = best, p->bestTour = bestTour;
    best = max(best, p->best);
  }
  bool add(const Col& c, bool mine) {
    auto [it, isNew] = known.emplace(c->key(), (int)pool.size());
    if (!isNew) {
      if (c->T <= pool[it->second]->T) return false;
      pool[it->second] = c, lp.cost[lp.fixedColumns + it->second] = c->T;
    } else { lp.add(*c), pool.push_back(c); places[mixKey(c->low, c->square)].push_back(it->second); }
    if (mine) fresh.push_back(c);
    for (int j : places[mixKey(c->low, c->square)]) tour(*c, *pool[j]);
    return true;
  }
  void tour(const Column& a, const Column& c) {
    if (a.walk == c.walk || a.T + c.T <= best || clash(a.v, c.v)) return;
    const Column &way = a.walk ? c : a, &walk = a.walk ? a : c;
    State s, n;
    vector<Move> m = way.m;
    bool ok = replay(m, s);
    for (size_t k = 0; k < walk.m.size() && ok; k++) {
      ok = step(s, walk.m[k].w + (k ? 0 : way.wait), walk.m[k].q, n);
      if (ok) m.push_back({n.T - s.T, walk.m[k].q}), s = n;
    }
    if (!ok || s.pos != 63) { if (tell) printf("  a pair of %d minutes cannot be played\n", a.T + c.T); return; }
    if (s.T <= best) return;
    best = s.T, bestTour = m;
    if (tell) printf("  legal: %d minutes (expected %d)\n", best, a.T + c.T), fflush(stdout);
  }
  float scaleOf(const Duals& d) const { float sum = 0; for (int q : lp.square) sum += d.visit[q]; return max(1.f, sum / lp.square.size() / 1.5f); }
  // value of a column at these prices
  double worth(const Column& c, const Duals& d) const { const double x = priceOf(c.v, d.visit.data()), y = sumOver(c.low, d.low.data()) + d.at[c.square]; return c.walk ? c.T - x + y : c.T - x - y; }
  bool allowed(const Column& c, const Node& n) const {
    if (!(n.squares >> c.square & 1) || (c.low & n.forceUp) || (~c.low & n.forceLow)) return false;
    const int8_t* most = c.walk ? n.walk : n.way;
    for (u64 t = c.v.a; t; t &= t - 1) if (const int q = __builtin_ctzll(t); times(c.v, q) > most[q]) return false;
    return true;
  }
  void setGoal(const Duals& d, const Node& n) {
    for (int q = 0; q < 64; q++) {
      G.price[q] = q && q < 63 && !(dance >> q & 1) ? d.visit[q] : 0;
      G.label[q][0] = G.label[q][1] = 0;
      if (dance >> q & 1) { if (n.forceLow >> q & 1) G.label[q][0] = 2000; else if (n.forceUp >> q & 1) G.label[q][1] = 2000; else G.label[q][1] = d.low[q]; }
      G.entry[q] = n.squares >> q & 1 ? d.at[q] : 1e9f;
    }
    b.G = G, b.gift = 0, b.mostGifts = 0, b.scale = scaleOf(d), b.loose = 0, b.someone = false;
  }
  static thread_local vector<pair<float, int>> order;
  vector<State> firstStates(const Node& n, size_t cheap, size_t others) {
    order.clear();
    for (int i = 0; i < (int)climbs.size(); i++) {
      const State& s = climbs[i].s;
      bool room = true;
      float cost = firstSum - s.T;
      for (int q = 0; q < 63 && room; q++) {
        const int k = 3 - visitsLeft(s, q) + (q == s.pos);
        room = dance >> q & 1 ? k == used[q] || (k < used[q] && q != 61) : k <= n.way[q];
        cost += G.price[q] * k;
      }
      if (!room) continue;
      for (int q = 0; q < 64; q++) cost -= s.z[q];
      order.push_back({cost, i});
    }
    sort(order.begin(), order.end());
    const size_t k = min<size_t>(order.size(), cheap + others);
    for (size_t i = cheap; i < k; i++) swap(order[i], order[i + rng(r) % (order.size() - i)]);
    vector<State> from;
    for (size_t i = 0; i < k; i++) from.push_back(taken(climbs[order[i].second].s, n)), from.back().sc = order[i].first;
    return from;
  }
  State taken(State s, const Node& n) const {   // the visits that a branch does not allow are gone from the start
    for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int k = n.way[q]; k < 3; k++) if (visitsLeft(s, q)) useVisit(s.b0, s.b1, q);
    s.in = 0, s.pd = 0, s.ex = 0;
    return s;
  }
  double findWays(const Duals& d, const Node& n, int width, float noise) {
    const double t = seconds();
    b.net = lines[netWay >= 0 ? netWay % lines.size() : rng(r) % lines.size()];
    setGoal(d, n);
    const auto from = firstStates(n, 800, 400);
    wayRuns++;
    double top = -1e9;
    if (!from.empty()) {
      b.run(from, width, 40, 1e9, r, noise, 1500);
      vector<pair<double, u64>> list;
      for (auto& f : b.found) if (const auto& y = f.second; !(y.low & n.forceUp) && !(~y.low & n.forceLow)) list.push_back({-(y.T - (double)(y.cost + y.gain)), f.first});
      sort(list.begin(), list.end());
      int added = 0;
      for (auto& [value, k] : list) {
        const auto& y = b.found[k];
        if (-value < top - 50 || added > 80) break;
        auto c = make_shared<Column>();
        bool ok = true;
        for (int q = 0; q < 63 && ok; q++) if (!(dance >> q & 1)) for (int m = 3 - (int)(y.b0 >> q & 1) - 2 * (int)(y.b1 >> q & 1) - (q ? 3 - n.way[q] : 0) + (q == y.end); m > 0 && ok; m--) ok = visit(c->v, q);
        if (!ok) continue;
        vector<Move> back;
        int i = y.index;
        for (int l = y.level; l > 0; l--) back.push_back({b.hist[l][i].w, b.hist[l][i].q}), i = b.hist[l][i].parent;
        c->m = climbs[order[b.hist[0][i].parent].second].m, c->parts = c->m.size();
        c->m.insert(c->m.end(), back.rbegin(), back.rend());
        c->wait = y.w, c->T = y.T, c->low = y.low, c->square = y.end;
        if (p->up - p->low > 1 && !fits(*c)) continue;   // a dance square may still hang between the groups
        top = max(top, worth(*c, d));
        added += add(c, true);
      }
    }
    waySeconds += seconds() - t;
    return top;
  }
  // do all points stand where the pattern and `low` say when this way is over?
  bool fits(const Column& c) const {
    State s;
    if (!replay(c.m, s)) return false;
    const int A = s.z[s.pos], O = 63 - s.pos;
    const u64 g = atLevel(s.z, A) & ~(1ULL << O);
    if (s.z[O] != A) s.z[O] += c.wait;
    for (u64 t = g; t; t &= t - 1) s.z[__builtin_ctzll(t)] -= c.wait;
    const State b2 = boardOf(c.low, c.square);
    return s.pos == c.square && !memcmp(s.z, b2.z, sizeof s.z);
  }
  // the way and the walk of a tour, cut after its wait number L
  bool split(const vector<Move>& tour, int L, Column& a, Column& c) const {
    a = Column(), c = Column(), c.walk = true;
    State s = startState(), n;
    bool ok = visit(a.v, 0), climbing = true;
    for (int i = 0; i < (int)tour.size() && ok; i++) {
      const int g = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), d = tour[i].w / g, q = tour[i].q;
      if (tour[i].w % g) return false;
      if (climbing && s.z[s.pos] == s.z[63]) climbing = false, a.parts = i;
      State u = s;
      u.b0 = u.b1 = ~0ULL;   // each half has to be legal alone, not both together
      if (!step(u, d, q, n)) return false;
      if (i < L) { a.m.push_back(tour[i]); if (!(dance >> q & 1)) ok = visit(a.v, q); }
      else { if (i == L) a.wait = d, a.T = s.T + d * g, a.square = c.square = s.pos; c.m.push_back({i == L ? 0 : d, q}); if (q != 63 && !(dance >> q & 1)) ok = visit(c.v, q); }
      if (i == L) for (u64 t = dance; t; t &= t - 1) if (const int o = __builtin_ctzll(t); n.z[o] == p->low) a.low |= 1ULL << o;
      s = n;
    }
    c.T = s.T - a.T, c.low = a.low;
    if (!ok || s.pos != 63 || a.parts < 15 || !fits(a)) return false;
    for (int i = 0; i < (int)c.m.size(); i++) if (dance >> c.m[i].q & 1) { int off = 0; for (int k = i; k < min<int>(i + 12, c.m.size()); k++) off += !(dance >> c.m[k].q & 1); if (!off) { c.parts = i + 1; break; } }
    c.family = families[0];
    for (int f : families) if (c.m.size() > 2 && (F->list[f].last == c.m[c.m.size() - 2].q || (F->list[f].via == c.m[c.m.size() - 2].q && F->list[f].last == c.m[c.m.size() - 3].q))) c.family = f;
    return c.parts > 0;
  }
  // A second opinion that does not depend on the network: the old guesses of mergelib.cpp decide the order of the beam. For patterns unlike those of the lessons the network can fail to
  // find any way at all (until 2026-12-29, 08:00, such patterns counted as impossible).
  double guessWays(const Duals& d, const Node& n, int width) {
    static const float guesses[][3] = {{4, 3, 3}, {2, 1, 2}, {8, 5, 8}};
    double top = -1e9;
    b.sharp = false;
    for (auto& g : guesses) { G.perWait = g[0] * scaleOf(d), G.alone = g[1] * scaleOf(d), G.mend = g[2] * scaleOf(d); top = max(top, findWays(d, n, width, 0)); }
    b.sharp = true, G.perWait = 4, G.alone = 3, G.mend = 3;
    return top;
  }
  bool noWay = false;   // neither the network nor the guesses found any way
  State boardOf(u64 low, int at) const {
    State s = startState();
    for (int q = 0; q < 64; q++) s.z[q] = dance >> q & 1 ? (low >> q & 1 ? p->low : p->up) : p->at[q];
    s.pos = at, s.T = 0, s.in = 0;
    for (int q = 0; q < 63; q++) for (int k = 0; k < used[q]; k++) useVisit(s.b0, s.b1, q);
    return s;
  }
  float waitPrice[64], startLow[64], entryPrice[64], cost[64];
  int16_t z[64];
  int vis[64];
  // the walk search for open groups at these prices, ready to run for one ending
  bool openWalk(const Duals& d, const Node& n, int family) {
    const u64 forced = n.forceLow | n.forceUp, twice = changers & dance & ~forced;
    int any = 0;
    for (int q = 0; q < 64; q++) {
      z[q] = dance >> q & 1 ? (n.forceLow >> q & 1 ? p->low : n.forceUp >> q & 1 ? p->up : wantTop >> q & 1 ? p->low : p->up) : p->at[q];
      vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : n.walk[q];
      cost[q] = dance >> q & 1 || q == 63 ? 0 : d.visit[q];
      startLow[q] = d.low[q], waitPrice[q] = 0, entryPrice[q] = n.squares >> q & 1 ? -d.at[q] : 1e9f;
      if (n.squares >> q & 1) any = q;
      const int o = 63 - q;
      if (!(dance >> q & 1) && dance >> o & 1) waitPrice[q] = wantTop >> o & 1 ? d.low[o] : -d.low[o];
    }
    w->net = nets[netWalk >= 0 ? netWalk % nets.size() : rng(r) % nets.size()], w->visitPrice = cost, w->openGroups = true, w->openOpposite = rev64(dance & ~forced & ~twice), w->doubled = twice;
    w->waitPrice = waitPrice, w->startLow = startLow, w->entryPrice = entryPrice, w->within = 45;
    return w->setup(*F, family, z, p->up, p->low, any, vis, 0, 900);
  }
  void closeWalk() { w->visitPrice = nullptr, w->allEnds = nullptr, w->noise = 0, w->openGroups = false, w->openOpposite = 0, w->doubled = 0, w->waitPrice = w->startLow = w->entryPrice = nullptr; }
  // turns the walks that were found into columns; returns the best value
  double takeWalks(const Duals& d, const Node& n, int family, vector<Walk2::End>& ends, bool open, u64 low0, int most) {
    double top = -1e9;
    sort(ends.begin(), ends.end(), [](const Walk2::End& a, const Walk2::End& c) { return a.value > c.value; });
    int kept = 0;
    for (auto& e : ends) {
      if (kept >= most || e.value < ends[0].value - 45) break;
      w->choose(e);
      const auto steps = w->steps();
      auto c = make_shared<Column>();
      c->walk = true, c->low = open ? w->firstLow(e) : low0, c->square = w->started, c->family = family;
      State s = boardOf(c->low, c->square), o;
      bool ok = true;
      for (auto& x : steps) { ok = ok && step(s, x.first, x.second, o); if (!ok) break; c->m.push_back({x.first, x.second}), s = o; if (!(dance >> x.second & 1)) ok = visit(c->v, x.second); }
      if (!ok) { badWalks++; continue; }
      c->parts = c->m.size();
      const u64 key = mixKey(hashHeights(s.z), s.pos + 64 * w->first + 4096 * family, mixKey(s.b0 & dance, s.b1 & dance));
      auto it = dances.find(key);
      if (it == dances.end()) {
        struct Done { double best = 0; int first; vector<pair<int, int>> steps() { return {}; } } done;
        done.first = w->first;
        vector<Move> m, levels;
        const int T = playExact(done, *F, s, family, m, 64);
        State u = s, q;
        for (auto& x : m) { const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos))); if (T <= 0 || !step(u, x.w / g, x.q, q)) break; levels.push_back({x.w / g, x.q}), u = q; }
        it = dances.emplace(key, make_pair(T > 0 && u.pos == 63 ? T - s.T : -1, levels)).first;
      }
      if (it->second.first < 0) { badWalks++; continue; }
      c->T = s.T + it->second.first;
      for (auto& x : it->second.second) { c->m.push_back(x); if (x.q != 63 && !(dance >> x.q & 1)) ok = ok && visit(c->v, x.q); }
      if (!ok || !allowed(*c, n)) continue;
      top = max(top, worth(*c, d));
      goodWalks++, kept += add(c, true);
    }
    return top;
  }
  long badWalks = 0, goodWalks = 0;
  double findWalks(const Duals& d, const Node& n, int width, float noise) {
    const double t = seconds();
    double top = -1e9;
    for (int nf = 0; nf < (int)families.size(); nf++) {
      if (only >= 0 && nf != only) continue;
      vector<Walk2::End> ends;
      walkRuns++;
      if (openWalk(d, n, families[nf])) {
        w->allEnds = &ends, w->noise = noise;
        if (w->run(width, rng(r), 1) > -1e8 && w->playable) if (const double v = takeWalks(d, n, families[nf], ends, true, 0, 50); v > top) top = v, bestFamily = nf;
      }
      closeWalk();
    }
    walkSeconds += seconds() - t;
    return top;
  }
  // the best walks for the visits that a way leaves, and a few more
  void walksFor(const Column& way, const Duals& d, const Node& n, int width, int more) {
    const double t = seconds();
    const State s = boardOf(way.low, way.square);
    for (int q = 0; q < 64; q++) vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : min<int>(n.walk[q], 3 - times(way.v, q));
    for (int i = 0; i < more; i++) if (const int q = lp.square[rng(r) % lp.square.size()]; q && vis[q] < n.walk[q]) vis[q]++;
    vector<Walk2::End> ends;
    const int nf = rng(r) % 3 ? bestFamily : (int)(rng(r) % families.size());
    walkRuns++;
    w->net = plain, w->allEnds = &ends, w->within = 45;
    if (w->setup(*F, families[nf], s.z, p->up, p->low, way.square, vis, 0, 900) && w->run(width, rng(r), 1) > -1e8 && w->playable) takeWalks(d, n, families[nf], ends, false, way.low, 25);
    closeWalk();
    walkSeconds += seconds() - t;
  }
  // the same question to all networks, with wide beams
  void askAll(const Duals& d, const Node& n, int ways, int walks, float noise) {
    for (netWay = 0; netWay < (int)lines.size(); netWay++) findWays(d, n, wayWidth * ways, noise);
    for (netWalk = 0; netWalk < (int)nets.size(); netWalk++) findWalks(d, n, walkWidth * walks, noise);
    netWay = netWalk = -1;
  }
  double boundAt(const Duals& d, const vector<char>& closed) const {
    double way = -1e9, walk = -1e9, all = 0;
    for (size_t i = 0; i < pool.size(); i++) if (!closed[i]) { const double v = worth(*pool[i], d); double& m = pool[i]->walk ? walk : way; m = max(m, v); }
    for (int q : lp.square) all += 3 * d.visit[q];
    return way < -1e8 || walk < -1e8 ? -1e9 : way + walk + all;
  }
  void close(const Node& n, vector<char>& closed) const {
    const size_t had = closed.size();
    closed.resize(pool.size());
    for (size_t i = had; i < pool.size(); i++) closed[i] = !allowed(*pool[i], n);
  }
  // ---- lessons
  struct WalkLesson {
    vector<Rival> g; array<float, 64> price, with;
    void write(ostream& f) const {   // for plans/train_sides.py
      const int32_t head[2] = {(int32_t)g.size(), 4};
      f.write((const char*)head, 8), f.write((const char*)price.data(), 256), f.write((const char*)with.data(), 256);
      for (auto& x : g) { uint16_t q[44]; for (int k = 0; k < 44; k++) q[k] = k < x.n ? x.row[k] : 65535; f.write((const char*)q, sizeof q), f.write((const char*)&x.known, 4), f.write((const char*)&x.weight, 4); }
    }
  };
  vector<LineBeam::Lesson> wayLessons;
  vector<WalkLesson> walkLessons;
  long wayTaught = 0, walkTaught = 0, walkKept = 0, notFollowed = 0;
  void teach(const Duals& d, const Node& n) {
    const Column *way = nullptr, *walk = nullptr;
    double vw = -1e9, vk = -1e9;
    for (auto& c : pool) if (const double v = worth(*c, d); v > (c->walk ? vk : vw) && allowed(*c, n)) (c->walk ? vk : vw) = v, (c->walk ? walk : way) = c.get();
    if (way) {
      setGoal(d, n);
      vector<State> aim;
      State s, o;
      bool ok = replay(vector<Move>(way->m.begin(), way->m.begin() + way->parts), s);
      for (size_t i = way->parts; ok; i++) {
        aim.push_back(taken(s, n));
        if (i == way->m.size()) break;
        ok = step(s, way->m[i].w / PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), way->m[i].q, o), s = o;
      }
      if (ok && aim.size() > 6) {
        auto from = firstStates(n, 400, 300);
        if (none_of(from.begin(), from.end(), [&](const State& x) { return LineBeam::alike(x, aim[0]); })) {
          State x = aim[0];
          float c = firstSum - x.T;
          State whole;
          replay(vector<Move>(way->m.begin(), way->m.begin() + way->parts), whole);
          for (int q = 0; q < 64; q++) c -= x.z[q];
          for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) c += G.price[q] * (3 - visitsLeft(whole, q) + (q == x.pos));
          x.sc = c, from.push_back(x);
        }
        int lost;
        static const int widths[] = {60, 100, 150, 300};
        b.run(from, widths[rng(r) % 4], aim.size() + 1, 1e9, r, 0, 60, &aim, &wayLessons, &lost);
        wayTaught++;
      }
    }
    if (walk) {
      vector<pair<int, int>> steps;
      for (int i = 0; i < walk->parts; i++) steps.push_back({walk->m[i].w, walk->m[i].q});
      if (openWalk(d, n, walk->family)) {
        vector<Walk2::Pos> path;
        const int usual = w->paths;
        w->paths = 8;
        const bool can = Lab2::translate(*w, steps, walk->square, 1, path, walk->low);
        w->paths = usual;
        if (can && path.size() > 5) {
          static const int widths[] = {25, 50, 50, 100, 200};
          vector<vector<Rival>> groups;
          walkKept += Lab2::follow(*w, path, widths[rng(r) % 5], r, &groups) == 999, walkTaught++;
          for (auto& g : groups) { walkLessons.push_back({move(g), {}, {}}); for (int q = 0; q < 64; q++) walkLessons.back().price[q] = cost[q], walkLessons.back().with[q] = cost[q] + waitPrice[q]; }
        } else {
          notFollowed++;
          if (getenv("WHY")) {   // on which square are the groups exchanged, and how far could the walk be followed?
            string s;
            int at = walk->square;
            for (auto& x : steps) { if (x.first > 1) s += " " + nm(at) + ":" + to_string(x.first); at = x.second; }
            printf("not followed: %s |%s | %zu of %d\n", p->name.c_str() + 25, s.c_str(), path.size(), (int)count_if(steps.begin(), steps.end(), [](auto& x) { return x.first > 0; })), fflush(stdout);
          }
        }
      }
      closeWalk();
    }
  }
  vector<pair<Duals, Node>> asked;
  bool lessons = false, drill = false;   // drill: only the lessons matter; the root is worked on until the time is over
  static Duals mix(const Duals& a, const Duals& c, float t) {
    Duals d;
    for (int q = 0; q < 64; q++) d.visit[q] = t * a.visit[q] + (1 - t) * c.visit[q], d.low[q] = t * a.low[q] + (1 - t) * c.low[q], d.at[q] = t * a.at[q] + (1 - t) * c.at[q];
    return d;
  }
  // Works on one node: returns its bound (below goal(): nothing here) and the branches. until: seconds() at which to stop
  vector<Duals> others;   // last prices of similar patterns
  double work(Node& n, vector<Node>& children, double until, bool first) {
    vector<char> closed;
    vector<Duals> seen{n.center};
    noWay = false;
    if (first) {
      double some = -1e9;
      for (auto& c : pool) if (!c->walk) some = 0;   // known from an earlier run
      for (netWay = 0; netWay < (int)lines.size(); netWay++) some = max(some, findWays(n.center, n, wayWidth, 0));
      netWay = -1;
      if (some < -1e8 && findWays(n.center, n, wayWidth * 4, 1) < -1e8 && guessWays(n.center, n, 3000) < -1e8 && guessWays(n.center, n, 12000) < -1e8) {
        noWay = true;
        p->quick = true, n.bound = -1e9;
        return -1e9;
      }
      findWalks(n.center, n, walkWidth, 0);
      close(n, closed);
      double bound = boundAt(n.center, closed);
      // An end at once needs a clear margin; otherwise the linear program has to say it
      static const double margin = getenv("QUICK") ? atof(getenv("QUICK")) : 100;
      for (int k = 1; k <= 2 && bound < goal() - margin && !drill && (k == 1 || bound > goal() - 400); k++) askAll(n.center, n, k == 1 ? 1 : 4, k == 1 ? 1 : 4, k == 1), close(n, closed), bound = boundAt(n.center, closed);
      if (bound < goal() - margin && !drill) { p->quick = true; n.bound = bound; return bound; }
      // prices of other patterns and plain ones too: what the beams find depends on the prices, and a pool that is too small makes every bound too low
      Duals even;
      for (int q : lp.square) even.visit[q] = q ? 30 : 0;
      vector<Duals> starts{n.center, n.center, n.center, even, even};
      for (auto& d : others) starts.push_back(d);
      int number = 0;
      for (auto& start : starts) {
        static const float levels[] = {.7f, 1.2f, 1.f, 1.f, .7f, 1.f, 1.f, 1.f, 1.f};
        const float level = levels[min(8, number++)];
        Duals d = start;
        for (int q = 0; q < 64; q++) d.visit[q] *= level * exp(.8f * (float)(uniform01(r) - .5)), d.low[q] += 20 * (float)(uniform01(r) - .5), d.at[q] += 20 * (float)(uniform01(r) - .5);
        findWays(d, n, wayWidth, 0), findWalks(d, n, walkWidth, 0);
      }
    }
    // the root is not given up before so many rounds
    static const int least = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 25;
    double bound = n.bound, value = 0;
    int still = 0, checked = 0;
    Duals center = n.center;
    for (int round = 0; round < 150; round++) {
      close(n, closed);
      const double t = seconds();
      lp.solve(closed), value = lp.value;
      lpSeconds += seconds() - t;
      bound = 1e9;
      for (auto& d : seen) if (const double b2 = boundAt(d, closed); b2 < bound) bound = b2, center = d;
      const bool dead = bound < goal() && (!first || round >= least || bound < goal() - 400), same = value >= bound - 1;
      if (seconds() > until) break;
      if ((dead || same) && !drill) {
        if (checked >= 2) break;
        checked++;
        const size_t before = pool.size();
        askAll(center, n, checked == 1 ? 2 : 6, checked == 1 ? 2 : 6, checked == 1);
        close(n, closed);
        const double again = boundAt(center, closed);
        if (again > bound + 1) { if (dead && again >= goal()) wrong++; checked = 0; continue; }
        if (pool.size() == before) break;
        continue;
      }
      if (still > (drill ? 25 : 6)) break;
      // The columns at hand already make a mixture above the goal, so this node cannot be closed: branch as soon as the prices are reasonable
      if (!drill && n.depth > 0 && value >= goal() + 1 && (bound - value < 12 || round >= 12)) break;
      const Duals d = mix(lp.duals(), center, still == 0 ? .3f : still == 1 ? .5f : still < 4 ? .75f : 1.f);
      const size_t before = pool.size();
      const int wide = still < 2 ? 1 : 3;
      only = still || rng(r) % 3 == 0 ? -1 : bestFamily;
      findWays(d, n, wayWidth * wide, still ? 1 : 0), findWalks(d, n, walkWidth * wide, still ? 1 : 0);
      only = -1;
      vector<int> ids;
      for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > .02 && !pool[j]->walk) ids.push_back(j);
      for (int k = 0; k < (value > cut - 60 ? 3 : 1) && !ids.empty(); k++) { const Col c = pool[ids[rng(r) % ids.size()]]; walksFor(*c, d, n, walkWidth, rng(r) % 4); }
      if (lessons && (drill || rng(r) % 2)) asked.push_back({d, n});
      close(n, closed);
      const double here = boundAt(d, closed);
      seen.push_back(d);
      if (seen.size() > 24) seen.erase(seen.begin());
      still = here < bound - .5 || pool.size() > before + 5 ? 0 : still + 1;
      if (tell && n.depth == 0) printf("  %s round %d: linear program %.1f, bound %.1f, at the new prices %.1f; %zu columns, best tour %d; %ld walks good, %ld bad\n", p->name.c_str(), round, value, bound, here, pool.size(), best, goodWalks, badWalks), fflush(stdout);
    }
    n.center = center, n.bound = min(n.bound, bound);
    // CHECK=1, a test: do halves of known tours (TOURS), which the search does not get, have more to offer at these prices than all that it found?
    static const bool check = getenv("CHECK") != nullptr;
    if (check && !p->given.empty()) {
      double gap[2] = {}, worst[2] = {};
      int miss[2] = {};
      const Column* what[2] = {};
      for (auto& d : seen) {
        double have[2] = {-1e9, -1e9}, could[2] = {-1e9, -1e9};
        const Column* c0[2] = {};
        for (auto& c : pool) if (allowed(*c, n)) have[c->walk] = max(have[c->walk], worth(*c, d));
        for (auto& c : p->given) if (allowed(*c, n)) if (const double v = worth(*c, d); v > could[c->walk]) could[c->walk] = v, c0[c->walk] = c.get();
        for (int k = 0; k < 2; k++) if (could[k] > have[k] + .5) { const double x = min(200., could[k] - have[k]); gap[k] += x, miss[k]++; if (x > worst[k]) worst[k] = x, what[k] = c0[k]; }
      }
      printf("  check %s depth %d: %zu prices; ways missed at %d (%.1f minutes on average, at most %.1f), walks at %d (%.1f, %.1f); linear program %.1f, bound %.1f\n", p->name.c_str(), n.depth, seen.size(), miss[0], miss[0] ? gap[0] / miss[0] : 0., worst[0], miss[1], miss[1] ? gap[1] / miss[1] : 0., worst[1], value, bound), fflush(stdout);
      // the known tours that this node allows and gives up
      if (bound < goal()) {
        double top2 = 0;
        for (auto& a : p->given) if (!a->walk && allowed(*a, n)) for (auto& c : p->given) if (c->walk && a->low == c->low && a->square == c->square && a->T + c->T > top2 && !clash(a->v, c->v) && allowed(*c, n)) top2 = a->T + c->T;
        if (top2 >= goal()) printf("  *** given up although there is a tour of %.0f minutes (bound %.1f, depth %d)\n", top2, bound, n.depth), fflush(stdout);
      }
    }
    for (auto& x : asked) if ((int)(rng(r) % asked.size()) < (drill ? 40 : 12)) teach(x.first, x.second);
    asked.clear();
    if (bound < goal()) return bound;
    branch(n, center, closed, children);
    return bound;
  }
  // The branch that is best for the columns known now: both sides should lose much
  void branch(const Node& n, const Duals& d, const vector<char>& closed, vector<Node>& children) {
    vector<pair<double, int>> list[2];
    for (int i = 0; i < (int)pool.size(); i++) if (!closed[i]) list[pool[i]->walk].push_back({-worth(*pool[i], d), i});
    for (auto& l : list) sort(l.begin(), l.end());
    if (list[0].empty() || list[1].empty()) return;
    auto drop = [&](bool walk, auto&& ok) { for (auto& [v, i] : list[walk]) if (ok(*pool[i])) return v - list[walk][0].first; return 1e4; };
    vector<pair<double, const Column*>> part[2];
    for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > 1e-6) part[pool[j]->walk].push_back({lp.x[i], pool[j].get()});
    double most = -1;
    Node a, c;
    auto offer = [&](double x, double y, auto&& change) {
      const double s = min(min(x, y), 60.) + .15 * min(max(x, y), 120.);
      if (s > most) most = s, a = n, c = n, change(a, c);
    };
    for (int q : lp.square) for (int k = 0; k < 3; k++) {
      double more = 0, rich = 0;
      for (auto& [x, y] : part[0]) more += x * (times(y->v, q) > k);
      for (auto& [x, y] : part[1]) rich += x * (times(y->v, q) > 2 - k);
      if (min(more, rich) < .01) continue;
      offer(drop(false, [&](const Column& y) { return times(y.v, q) <= k; }), drop(true, [&](const Column& y) { return times(y.v, q) <= 2 - k; }),
            [&](Node& l, Node& u) { l.way[q] = min<int>(l.way[q], k), u.walk[q] = min<int>(u.walk[q], 2 - k); });
    }
    for (int o : lp.dancer) {
      double low[2] = {};
      for (int g = 0; g < 2; g++) for (auto& [x, y] : part[g]) low[g] += x * (y->low >> o & 1);
      if (max(low[0], low[1]) < .01 || min(low[0], low[1]) > .99) continue;
      auto isLow = [&](const Column& y) { return y.low >> o & 1; };
      auto isUp = [&](const Column& y) { return !(y.low >> o & 1); };
      offer(drop(false, isLow) + drop(true, isLow), drop(false, isUp) + drop(true, isUp), [&](Node& l, Node& u) { l.forceLow |= 1ULL << o, u.forceUp |= 1ULL << o; });
    }
    for (int q : lp.square) if (q) {
      double here[2] = {};
      for (int g = 0; g < 2; g++) for (auto& [x, y] : part[g]) here[g] += x * (y->square == q);
      if (max(here[0], here[1]) < .01 || min(here[0], here[1]) > .99) continue;
      auto in = [&](const Column& y) { return y.square == q; };
      auto out = [&](const Column& y) { return y.square != q; };
      offer(drop(false, in) + drop(true, in), drop(false, out) + drop(true, out), [&](Node& l, Node& u) { l.squares = 1ULL << q, u.squares &= ~(1ULL << q); });
    }
    if (most < 0) { if (tell) printf("  nothing to branch on\n"); return; }
    a.depth = c.depth = n.depth + 1, a.center = c.center = d, a.bound = c.bound = n.bound;
    children = {a, c};
  }
};
thread_local vector<pair<float, int>> Solver::order;
static string hexOf(u64 x) { char t[20]; snprintf(t, sizeof t, "%016llx", x); return t; }

int main(int argc, char** argv) {
  initTables(), initDance();
  if (argc < 9) return printf("see the head of plans/patterns.cpp\n"), 1;
  const string out = argv[1];
  const int threads = atoi(argv[2]), cut = atoi(argv[6]);
  const double hours = atof(argv[7]), t0 = seconds();
  vector<unique_ptr<LineNet>> lines;
  { stringstream ss(argv[3]); for (string x; getline(ss, x, ',');) { lines.push_back(make_unique<LineNet>()); if (!lines.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  vector<unique_ptr<WalkNet2>> nets;
  { stringstream ss(argv[4]); for (string x; getline(ss, x, ',');) { nets.push_back(make_unique<WalkNet2>()); if (!nets.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  { stringstream ss(argv[5]); unordered_set<u64> known; for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { Climb c; c.m = parseMoves(l); if (!c.m.empty() && replay(c.m, c.s) && known.insert(hashState(c.s)).second) climbs.push_back(c); } } }
  Walk2::gift = 0;
  merge_options(3, nullptr, 12, 6);
  Families F;
  F.build();
  vector<unique_ptr<Pattern>> patterns;
  set<string> names;
  const State s0 = startState();
  // A name: the groups of the starting levels 0 to 14, then those of b1, g8, c1 and of other points opposite which the climb waits, the levels; the dance squares (hex) if they are not the
  // usual ones; "u:f8,a3" if the climb uses other dance squares than f8, once each
  typedef array<int8_t, 64> Used;
  Used usual{};
  usual[61] = 1;
  auto singles = [](u64 dance, const Used& used) {
    vector<int> v;
    for (int q : {1, 62, 2}) if (!(dance >> q & 1)) v.push_back(q);
    for (int q = 1; q < 63; q++) if (!(dance >> q & 1) && q != 1 && q != 62 && q != 2 && (!(dance >> (63 - q) & 1) || used[63 - q])) v.push_back(q);
    return v;
  };
  auto nameOf = [&](const int16_t* at, int up, int low, u64 dance, const Used& used) {
    string s(15, '.'), t;
    const auto alone = singles(dance, used);
    for (int q = 1; q < 63; q++) if (!(dance >> q & 1) && !count(alone.begin(), alone.end(), q)) { const char g = at[q] == up ? 'U' : 'L'; char& c = s[s0.z[q]]; c = c == '.' || c == g ? g : 'x'; }
    for (int q : alone) t += at[q] == up ? 'U' : 'L';
    s += " " + t + " " + to_string(up) + "/" + to_string(low);
    if (dance != USUAL) s += " " + hexOf(dance);
    if (used != usual) { s += " u:"; for (int q = 0; q < 64; q++) for (int k = 0; k < used[q]; k++) s += (s.back() == ':' ? "" : ",") + nm(q); }
    return s;
  };
  auto addPattern = [&](const int16_t* at, int up, int low, u64 dance, const Used& used) {
    // With the groups two levels apart a point usually hangs between them (the one opposite the last wait). Every tour that passes such a board stands one level apart after its next wait.
    if (up - low != 1) return;
    if (PC(dance) != 30 || F.find(dance, 61, 0, 0) + F.find(dance, 45, 0, 0) + F.find(dance, 52, 0, 0) < -2) return;
    for (int q = 0; q < 64; q++) if (used[q] && !(dance >> q & 1)) return;
    const string n = nameOf(at, up, low, dance, used);
    if (!names.insert(n).second) return;
    auto p = make_unique<Pattern>();
    memcpy(p->at, at, sizeof p->at), p->dance = dance, p->used = used, p->up = up, p->low = low, p->name = n, p->number = patterns.size();
    patterns.push_back(move(p));
  };
  const double least = getenv("LEAST") ? atof(getenv("LEAST")) : 0;
  vector<tuple<double, u64, int, int, u64>> rows;
  for (int i = 8; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() < 13 || atof(c[0].c_str()) < least || atof(c[0].c_str()) > 12000) continue;
      int up = 0, low = 0;
      sscanf(c[10].c_str(), "%d/%d", &up, &low);
      rows.push_back({-atof(c[0].c_str()), strtoull(c[9].c_str(), nullptr, 16), up, low, strtoull(c[8].c_str(), nullptr, 16)});
    }
  }
  sort(rows.begin(), rows.end());
  for (auto& [v, u, up, low, d] : rows) { int16_t at[64]; for (int q = 0; q < 64; q++) at[q] = u >> q & 1 ? up : low; addPattern(at, up, low, d, usual); }
  // PATTERNS="ULLUUULULLLLLLL LLU -7/-8;..": by name
  auto parsePattern = [&](const string& n, int16_t* at, int& up, int& low, u64& dance, Used& used) {
    stringstream ss(n);
    string levels, single, between, x;
    if (!(ss >> levels >> single >> between) || levels.size() != 15 || sscanf(between.c_str(), "%d/%d", &up, &low) != 2) return false;
    dance = USUAL, used = usual;
    while (ss >> x) {
      if (x.substr(0, 2) == "u:") { used.fill(0); stringstream s2(x.substr(2)); for (string q; getline(s2, q, ',');) used[(q[1] - '1') * 8 + q[0] - 'a']++; }
      else dance = strtoull(x.c_str(), nullptr, 16);
    }
    for (int q = 0; q < 64; q++) at[q] = dance >> q & 1 ? 0 : q == 63 ? low : levels[s0.z[q]] == 'U' ? up : low;
    const auto alone = singles(dance, used);
    for (size_t i = 0; i < alone.size() && i < single.size(); i++) at[alone[i]] = single[i] == 'U' ? up : low;   // others go with their level
    return true;
  };
  auto addNamed = [&](const string& n) { int16_t at[64]; int up, low; u64 d; Used used; if (parsePattern(n, at, up, low, d, used)) addPattern(at, up, low, d, used); };
  const int spread = getenv("SPREAD") ? atoi(getenv("SPREAD")) : 0;
  const double spreadFrom = getenv("SPREADFROM") ? atof(getenv("SPREADFROM")) : cut - 20;
  // SPREAD=1 or 2: a pattern with a bound of at least SPREADFROM gets its neighbours looked at too: so many levels (or single points) in the other group
  auto spreadOut = [&](const string& name) {
    const size_t end = name.find(' ', 16);   // the letters are before that
    auto flip = [](string x, int i) { x[i] = x[i] == 'U' ? 'L' : 'U'; return x; };
    for (size_t i = 0; i < end; i++) {
      if (name[i] != 'U' && name[i] != 'L') continue;
      addNamed(flip(name, i));
      if (spread > 1) for (size_t j = i + 1; j < end; j++) if (name[j] == 'U' || name[j] == 'L') addNamed(flip(flip(name, i), j));
    }
  };
  // The same command goes on where it stopped: patterns in OUT.txt are done
  if (!getenv("AGAIN")) {
    ifstream f(out + ".txt");
    vector<pair<string, double>> had;
    for (string l; getline(f, l);) { vector<string> c; stringstream ss(l); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() > 5) names.insert(c[5]), had.push_back({c[5], atof(c[0].c_str())}); }
    if (spread) for (auto& x : had) if (x.second >= spreadFrom) spreadOut(x.first);
    if (!had.empty()) printf("%zu patterns are done already\n", had.size());
  }
  // SETS=FILE: rows that begin with a set of dance squares (hex); every pattern of PATTERNS with each of them. Points that leave the dance go with their level. USED="f8,a3;f7,f8": the same
  // with climbs that use these dance squares
  if (getenv("PATTERNS")) {
    vector<string> given;
    { stringstream ss(getenv("PATTERNS")); for (string x; getline(ss, x, ';');) if (x.size() > 20) given.push_back(x); }
    for (auto& x : given) addNamed(x);
    auto first3 = [](const string& x) { stringstream ss(x); string a, b2, c; ss >> a >> b2 >> c; return a + " " + b2 + " " + c; };
    if (getenv("SETS")) { ifstream f(getenv("SETS")); for (string l; getline(f, l);) for (auto& x : given) addNamed(first3(x) + " " + l.substr(0, 16)); }
    if (getenv("USED")) { stringstream ss(getenv("USED")); for (string u; getline(ss, u, ';');) for (auto& x : given) addNamed(x + " u:" + u); }
  }
  printf("%zu patterns, %zu climbs\n", patterns.size(), climbs.size()), fflush(stdout);
  // TOURS=FILE[,FILE] (minutes, visits too many, squares, last, moves): their halves are known from the start, for the lessons
  if (getenv("TOURS")) {
    map<string, int> number;
    for (auto& p : patterns) number[p->name] = p->number;
    Solver s;
    s.F = &F;
    int rowsRead = 0, halves = 0;
    vector<vector<tuple<vector<Move>, int>>> by(patterns.size());
    stringstream ss(getenv("TOURS"));
    for (string fn; getline(ss, fn, ',');) {
      ifstream f(fn);
      for (string row; getline(f, row);) {
        vector<string> c;
        stringstream s2(row);
        for (string x; getline(s2, x, '\t');) c.push_back(x);
        if (c.size() < 5 || c[2].size() != 16) continue;
        const u64 dance = strtoull(c[2].c_str(), nullptr, 16);
        rowsRead++;
        const auto m = parseMoves(c[4]);
        State u = s0, n;
        u.b0 = u.b1 = ~0ULL;
        for (int L = 0; L < (int)m.size() && L < 80; L++) {
          const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
          if (m[L].w % g || !step(u, m[L].w / g, m[L].q, n)) break;
          if (L >= 28 && m[L].w && !(dance >> u.pos & 1)) {
            const int low = *min_element(n.z, n.z + 64), up = *max_element(n.z, n.z + 64);
            bool two = up - low <= 2 && up > low;
            for (int q = 0; q < 64 && two; q++) two = n.z[q] == up || n.z[q] == low;
            if (two) if (const auto it = number.find(nameOf(n.z, up, low, dance, usual)); it != number.end() && by[it->second].size() < 600) by[it->second].push_back({m, L});
          }
          u = n, u.b0 = u.b1 = ~0ULL;
        }
      }
    }
    for (auto& p : patterns) if (!by[p->number].empty()) {
      s.begin(p.get());
      for (auto& [m, L] : by[p->number]) { Column a, c; if (s.split(m, L, a, c)) for (auto* x : {&a, &c}) if (p->known.emplace(x->key(), (int)p->columns.size()).second) p->columns.push_back(make_shared<Column>(*x)), halves++; }
      p->given = p->columns;
      if (getenv("CHECK")) p->columns.clear(), p->known.clear();
    }
    printf("%d tours read, %d different halves\n", rowsRead, halves), fflush(stdout);
  }
  // prices of earlier runs
  mutex mu;
  map<string, Duals> prices;
  auto readDuals = [&](const string& fn) { ifstream f(fn); for (string l; getline(f, l);) { const size_t bar = l.find('|'); stringstream ss(l); string name; Duals d; if (bar != string::npos) name = l.substr(0, bar - 1), ss.str(l.substr(bar + 1)); else { string a, b2, c; ss >> a >> b2 >> c, name = a + " " + b2 + " " + c; } bool ok = true; for (auto* v : {&d.visit, &d.low, &d.at}) for (float& x : *v) ok = ok && (ss >> x); if (ok) prices[name] = d; } };
  readDuals(out + ".duals");
  if (getenv("DUALS")) readDuals(getenv("DUALS"));
  auto distance = [](const string& a, const string& b2) {
    stringstream x(a), y(b2);
    string u[3], v[3], w;
    for (auto& s : u) x >> s;
    for (auto& s : v) y >> s;
    int n = 0;
    for (int k = 0; k < 3; k++) for (size_t i = 0; i < min(u[k].size(), v[k].size()); i++) n += u[k][i] != v[k][i];
    u64 d = USUAL, e = USUAL;
    string c, f;
    while (x >> w) if (w[0] == 'u') c = w; else d = strtoull(w.c_str(), nullptr, 16);
    while (y >> w) if (w[0] == 'u') f = w; else e = strtoull(w.c_str(), nullptr, 16);
    return n + 2 * PC(d ^ e) + 2 * (c != f);
  };
  const char* lessonFile = getenv("LESSONS");
  ofstream wayFile, walkFile;
  if (lessonFile) wayFile.open(string(lessonFile) + ".ways", ios::binary | ios::app), walkFile.open(string(lessonFile) + ".walks", ios::binary | ios::app);
  int record = cut - 1, finished = 0, quick = 0;
  long allNodes = 0, taught[4] = {};
  const double each = getenv("EACH") ? atof(getenv("EACH")) : 1e9;   // seconds for one pattern at most (the test and drill modes)
  const bool rootOnly = getenv("ROOT") != nullptr, again = getenv("AGAIN") != nullptr;   // ROOT: only the bound without branching. AGAIN: go on from the start when all are done (drill)
  const double rootTime = getenv("ROOTTIME") ? atof(getenv("ROOTTIME")) : 240;
  // STORE=DIR: the best halves of every pattern are kept there, and each run begins with those of all runs before
  const char* store = getenv("STORE");
  auto fileOf = [&](const string& name) { string f = name; for (char& c : f) if (c == ' ' || c == '/' || c == ':' || c == ',') c = '_'; return string(store) + "/" + f + ".txt"; };
  auto fetch = [&](Pattern& p) {
    ifstream f(fileOf(p.name));
    for (string l; getline(f, l);) {
      auto c = make_shared<Column>();
      stringstream ss(l);
      string kind, bar;
      if (!(ss >> kind >> c->T >> hex >> c->low >> dec >> c->square >> c->parts >> c->wait >> c->family >> bar) || bar != "|") continue;
      c->walk = kind == "V";
      string moves;
      getline(ss, moves);
      c->m = parseMoves(moves.substr(1));
      bool ok = !c->m.empty();
      if (!c->walk) ok = ok && visit(c->v, 0);
      for (auto& x : c->m) if (x.q != 63 && !(p.dance >> x.q & 1)) ok = ok && visit(c->v, x.q);
      if (ok && p.known.emplace(c->key(), (int)p.columns.size()).second) p.columns.push_back(c);
    }
  };
  auto keep = [&](Pattern& p, Solver& s) {   // the best ones at the last prices
    vector<pair<double, Col>> l[2];
    s.p = &p;
    for (auto& c : p.columns) l[c->walk].push_back({-s.worth(*c, p.center), c});
    ofstream f(fileOf(p.name) + ".new");
    for (auto& x : l) {
      sort(x.begin(), x.end());
      for (size_t i = 0; i < x.size() && i < 1200; i++) { const auto& c = *x[i].second; f << (c.walk ? "V " : "W ") << c.T << ' ' << hex << c.low << dec << ' ' << c.square << ' ' << c.parts << ' ' << c.wait << ' ' << c.family << " | " << movesText(c.m) << '\n'; }
    }
    f.close(), rename((fileOf(p.name) + ".new").c_str(), fileOf(p.name).c_str());
  };
  auto stop = [&] { return seconds() - t0 > hours * 3600 || !access((out + ".STOP").c_str(), F_OK); };
  auto worker = [&](int id) {
    this_thread::sleep_for(chrono::milliseconds(200 * id));
    auto s = make_unique<Solver>();
    for (auto& l : lines) s->lines.push_back(l.get());
    s->b.net = lines[0].get(), s->F = &F, s->cut = cut, s->r = 1000003ULL * (id + 1) + 17 + (u64)time(nullptr) * 7, s->plain = nets[0].get(), s->tell = getenv("TELL") != nullptr, s->lessons = lessonFile != nullptr, s->drill = lessonFile && again;
    for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
    if (getenv("WAYS")) s->wayWidth = atoi(getenv("WAYS"));
    if (getenv("WALKS")) s->walkWidth = atoi(getenv("WALKS"));
    for (int i = 0; i < 9; i++) rng(s->r);
    while (!stop()) {
      Pattern* p = nullptr;
      Node n;
      bool first = false;
      {
        unique_lock<mutex> g(mu);
        if (s->drill) {   // any pattern, also several threads on one; what they find together makes better teachers
          p = patterns[rng(s->r) % patterns.size()].get(), first = p->started = true;
          if (!p->busy && p->columns.size() > 25000) p->columns = p->given, p->known.clear();
        }
        // the open node with the highest bound, rather of the pattern at hand; new patterns as long as fewer than a third of the threads work on trees
        double top = -1e9;
        int waiting = 0, active = 0, openNodes = 0;
        if (!s->drill) for (auto& x : patterns) {
          if (!x->started) { waiting++; continue; }
          if (x->done) continue;
          active++, openNodes += x->open.size();
          if (x->open.empty()) continue;
          const double v = x->top() + (x.get() == s->p ? 4 : 0);
          if (v > top) top = v, p = x.get();
        }
        if (waiting && (openNodes == 0 || id % 3 == 0 || rootOnly)) {
          for (auto& x : patterns) if (!x->started) { p = x.get(); break; }
          first = true, p->started = true;
          if (store && p->columns.empty()) fetch(*p);
        }
        if (!p) {
          if (!active && !waiting) { if (!again) return; for (auto& x : patterns) x->started = x->done = x->quick = false, x->open.clear(), x->columns = x->given, x->known.clear(), x->best = 0, x->nodes = 0, x->seconds = 0; continue; }
          g.unlock(), this_thread::sleep_for(chrono::milliseconds(200));
          continue;
        }
        if (first) {
          memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk);
          int d = 999;
          const u64 dance = p->dance;
          n.squares = ~dance & ~(1ULL << 63) & ~1ULL;
          for (int q = 1; q < 63; q++) n.center.visit[q] = dance >> q & 1 ? 0 : 30;
          for (auto& x : prices) if (const int k = distance(x.first, p->name); k < d) d = k, n.center = x.second;
          if (p->known0 && d > 0) n.center = p->center;
          vector<pair<int, const Duals*>> like;
          for (auto& x : prices) like.push_back({distance(x.first, p->name), &x.second});
          const size_t some = min<size_t>(like.size(), 4);
          partial_sort(like.begin(), like.begin() + some, like.end());
          s->others.clear();
          for (size_t i = 0; i < some; i++) s->others.push_back(*like[i].second);
          // prices of another set: squares that have changed sides begin with an average
          for (int q = 1; q < 63; q++) if (dance >> q & 1) n.center.visit[q] = n.center.at[q] = 0; else { n.center.low[q] = 0; if (d >= 2 && n.center.visit[q] == 0) n.center.visit[q] = 25; }
        } else {
          size_t k = 0;
          for (size_t i = 1; i < p->open.size(); i++) if (p->open[i].bound > p->open[k].bound) k = i;
          n = p->open[k], swap(p->open[k], p->open.back()), p->open.pop_back();
        }
        p->busy++;
      }
      const double t = seconds();
      if (s->p != p || first) s->begin(p);
      // Drill: three times out of four with limits as they come up deep in a tree, always so that some good way still fits
      if (s->drill && uniform01(s->r) < .75) {
        Col guide;
        {
          lock_guard<mutex> g(p->mu);
          vector<int> ways;
          double top = -1e9;
          for (auto& c : p->columns) if (!c->walk) top = max(top, s->worth(*c, n.center));
          for (int i = 0; i < (int)p->columns.size(); i++) if (!p->columns[i]->walk && s->worth(*p->columns[i], n.center) > top - 60) ways.push_back(i);
          if (!ways.empty()) guide = p->columns[ways[rng(s->r) % ways.size()]];
        }
        if (guide) {
          const double groups = pow(uniform01(s->r), 1.5), visits = .6 * pow(uniform01(s->r), 1.5);
          const u64 dance = p->dance;
          for (u64 t2 = dance; t2; t2 &= t2 - 1) if (const int o = __builtin_ctzll(t2); uniform01(s->r) < groups) (guide->low >> o & 1 ? n.forceLow : n.forceUp) |= 1ULL << o;
          for (int q = 1; q < 63; q++) if (!(dance >> q & 1) && uniform01(s->r) < visits) {
            const int k = times(guide->v, q);
            if (rng(s->r) & 1) n.way[q] = min(3, k + (int)(rng(s->r) % 4 == 0)); else n.walk[q] = 3 - k;
          }
          if (uniform01(s->r) < .45) n.squares = 1ULL << guide->square;
          else for (int q = 1; q < 63; q++) if (q != guide->square && uniform01(s->r) < .15) n.squares &= ~(1ULL << q);
        }
      }
      s->load(n);
      vector<Node> children;
      double bound = n.bound;
      if (n.bound >= s->goal()) bound = s->work(n, children, t + (s->drill ? each : first ? rootTime : 120), first);
      if (first) p->mixture = s->lp.value;
      if (s->drill) children.clear();
      s->store(n);
      lock_guard<mutex> g(mu);
      p->busy--, p->nodes++, p->seconds += seconds() - t, allNodes++;
      if (first) p->root = bound;
      if (first || n.depth < 3) p->center = n.center, prices[p->name] = n.center;
      if (first && !s->drill && spread && bound >= spreadFrom) {
        const size_t before = patterns.size();
        spreadOut(string(p->name));
        for (size_t i = before; i < patterns.size(); i++) patterns[i]->center = n.center, patterns[i]->known0 = true;
      }
      if (!rootOnly) for (auto& c : children) if (c.bound >= max(cut, p->best + 1) - Solver::slack) p->open.push_back(c);
      if (p->seconds > each) p->last = p->open.empty() ? 0 : p->top(), p->open.clear();
      for (auto& l : s->wayLessons) l.write(wayFile);
      for (auto& l : s->walkLessons) l.write(walkFile);
      s->wayLessons.clear(), s->walkLessons.clear();
      taught[0] += s->wayTaught, taught[1] += s->walkTaught, taught[2] += s->walkKept, taught[3] += s->notFollowed, s->wayTaught = s->walkTaught = s->walkKept = s->notFollowed = 0;
      if (p->best > record) {
        record = p->best;
        printf("*** %d minutes: %s\n", record, movesText(p->bestTour).c_str());
        ofstream(out + ".legal", ios::app) << record << '\t' << movesText(p->bestTour) << '\n';
      }
      if (s->tell) printf(" %s: node %d (depth %d): %.1f, %zu open (highest %.1f), %zu columns, best tour %d; ways %ld runs %.0f s, walks %ld runs %.0f s, lp %.0f s\n", p->name.c_str(), p->nodes, n.depth, bound, p->open.size(), p->top(), p->columns.size(), p->best, s->wayRuns, s->waySeconds, s->walkRuns, s->walkSeconds, s->lpSeconds), fflush(stdout);
      if (s->drill) finished++, p->open.clear();
      else if (p->open.empty() && !p->busy && !p->done) {
        p->done = true, finished++, quick += p->quick;
        ofstream(out + ".txt", ios::app) << fixed << setprecision(1) << p->root << '\t' << (p->seconds > each ? p->last : 0.) << '\t' << p->best << '\t' << p->nodes << '\t' << p->seconds << '\t' << p->name << '\t' << p->columns.size() << '\t' << p->mixture << '\n';
        ofstream f(out + ".duals", ios::app);
        f << p->name << " |";
        for (auto* v : {&p->center.visit, &p->center.low, &p->center.at}) for (float x : *v) f << ' ' << x;
        f << '\n';
        if (store && p->mixture > cut - 250 && p->columns.size() > 50) keep(*p, *s);
        if (!again) p->columns.clear(), p->columns.shrink_to_fit(), p->known.clear();
      }
    }
  };
  vector<thread> th;
  for (int i = 0; i < threads; i++) th.emplace_back(worker, i);
  double told = seconds();
  while (true) {
    this_thread::sleep_for(chrono::seconds(1));
    lock_guard<mutex> g(mu);
    int waiting = 0, active = 0;
    size_t openNodes = 0;
    double top = 0;
    string name;
    for (auto& x : patterns) { waiting += !x->started; if (x->started && !x->done) { active++, openNodes += x->open.size(); if (x->top() > top) top = x->top(), name = x->name; } }
    const bool over = stop() || (!(again && lessonFile) && !waiting && !active);
    if (seconds() - told > 60 || over) {
      told = seconds();
      time_t now = time(nullptr);
      char c[32];
      strftime(c, sizeof c, "%H:%M:%S", localtime(&now));
      printf("%s %d patterns finished (%d at once), %d waiting, %d at work with %zu open nodes, highest bound %.1f (%s); %ld nodes; longest tour %d", c, finished, quick, waiting, active, openNodes, top, name.c_str(), allNodes, record);
      if (lessonFile) printf("; lessons: %ld ways, %ld walks (%.0f%% kept), %ld not followed", taught[0], taught[1], 100. * taught[2] / max(1L, taught[1]), taught[3]);
      printf("\n"), fflush(stdout);
    }
    if (over) break;
  }
  for (auto& x : th) x.join();
}
