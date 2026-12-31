// patterns: is there a tour of at least CUT minutes for a whole family of boards? Branch and price like twosides.cpp, but a board here says only in which group the points OFF the dance
// stand and on which levels the groups are. The groups of the 30 dance squares and the square where way and walk meet are left to the linear program: way and walk must agree on them.
//   ./build/patterns OUT THREADS LINENET PLAINWALKNET,OPENWALKNET[,..] CLIMBS CUT HOURS BOARDS..       BOARDS: OUT.boards files of twosides (LEAST: with bounds of at least so many minutes)
// Rows of the linear program: three visits for every square; for every dance square, as many ways as walks (in parts of one) with it in the lower group; the same for every square where they
// can meet; one way, one walk. Its prices: for a visit, for a dance square in the lower group (paid by the way, given to the walk), for a meeting square (likewise).
// Any prices give a bound for all tours of the pattern: best way + best walk + 3 x prices of the visits. Branches: a square's visits are split, a dance square's group, or a meeting square is fixed.
// OUT.txt: one row per pattern. OUT.legal: tours. OUT.duals: last prices (for later runs). LESSONS=NAME: lessons for train_sides.py. stop: touch OUT.STOP
#include "../src/boardvalue.h"
#include "../src/walktrain2.h"
#include "../src/walkbound.h"
#include "mergelib.cpp"
#include <atomic>
#include <numeric>
#include <mutex>
namespace gen {
#include "../../general/src/beam.h"
}
struct Climb { State s; vector<Move> m; int shape = 0; };   // shape: climbs with the same number leave the same heights and stand on the same square
static int climbShapes = 0;
static unordered_map<u64, int> climbIndex;   // by heights, visits and square
static u64 climbKey(const State& s) { return mixKey(hashHeights(s.z) ^ ZP[s.pos], s.b0, s.b1); }
template <class V> static void numberShapes(V& climbs) { for (size_t i = 0; i < climbs.size(); i++) climbIndex.emplace(climbKey(climbs[i].s), (int)i); unordered_map<u64, int> n; for (auto& c : climbs) c.shape = n.emplace(hashHeights(c.s.z) ^ ZP[c.s.pos], (int)n.size()).first->second; climbShapes = n.size(); }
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
// Prices of the visits by their number: by[k][q] is what the way pays for its visit number k+1 of square q, and the walk for its visit number 3-k. (Rows of the linear program: for every k the
// ways with more than k visits and the walks with more than 2-k are together at most one. That is sharper than three visits on average.)
// More conditions of this kind (CUTS=1 in the environment), found where the mixture violates them: ways with more than `most` visits on a group of squares and walks with more than `other` on
// them (together one more than the squares have) are at most one. Their prices do not belong to single visits; see `Guide`.
struct Cut {
  u64 squares = 0; int most = 0, other = 0;
  bool above(const Three& v, bool walk) const { return PC(v.a & squares) + PC(v.b & squares) + PC(v.c & squares) > (walk ? other : most); }
  bool operator==(const Cut& c) const { return squares == c.squares && most == c.most; }
};
struct Duals {
  array<array<float, 64>, 3> by{};
  array<float, 64> low{}, at{};
  vector<pair<Cut, float>> cuts;
  float cutCost(const Three& v, bool walk) const { float r = 0; for (auto& [c, p] : cuts) if (c.above(v, walk)) r += p; return r; }
  float mean(int q) const { return (by[0][q] + by[1][q] + by[2][q]) / 3; }
  void setAll(int q, float x) { for (auto& b : by) b[q] = x; }
  array<array<float, 64>*, 5> parts() { return {&by[0], &by[1], &by[2], &low, &at}; }
};
struct Cap { u64 squares; int most; };   // these squares together may be visited so often
static inline int visitsOn(const Three& v, u64 squares) { return PC(v.a & squares) + PC(v.b & squares) + PC(v.c & squares); }
struct Node { vector<Cap> caps[2];   // for ways / walks
  int8_t way[64], walk[64]; u64 forceLow = 0, forceUp = 0, squares = 0; double bound = 1e6; int depth = 0; Duals center; };
typedef shared_ptr<const Column> Col;
static const int16_t FREE = 100;
static const u64 USUAL = 0x3f3f3f0f0f030300ULL;
static const int G8 = 62;
struct Pattern {
  int16_t at[64];     // heights of the points off the dance
  u64 dance = USUAL;
  array<int8_t, 64> used{};   // visits of dance squares by the climb
  int up, low, number = 0;
  bool fixed = false;         // just one board (`b:HEX:square` in the name): dance squares in the lower group and the square of the knight
  u64 boardLow = 0;
  int boardAt = 0;
  int meet = 0;               // only this meeting square (`m:e1` in the name), 0: any. With the square fixed way and walk have to agree on the groups for that square alone, which is far sharper
  string name;
  mutex mu;           // for what follows
  vector<Col> columns, given;   // given: halves of known tours
  unordered_map<u64, int> known;
  unordered_map<u64, vector<int>> places;   // columns by groups and square of the board
  vector<Node> open;
  int best = 0, nodes = 0, busy = 0, rounds = 0;
  vector<Move> bestTour;
  double root = 0, mixture = 0, seconds = 0, last = 1e6;   // last: the highest bound among open nodes when it was seen last
  bool started = false, done = false, quick = false, known0 = false;   // known0: `center` has prices from a similar pattern
  Duals center;
  vector<pair<double, int>> hops;   // dances with hops (minutes behind the best walk at the root, family), best first; see askHops
  double top() const { double t = -1e9; for (auto& n : open) t = max(t, n.bound); return t; }
};
static vector<Climb> climbs;

struct Program {
  static constexpr int CUTS = 240, N = 416;
  static inline const int cutsMost = min(CUTS, getenv("CUTMOST") ? atoi(getenv("CUTMOST")) : 160);   // so many conditions on groups of squares at a time
  int base = 0, slots = 0;      // rows without the conditions on groups of squares; the first of their columns: one that fills the row up and one that violates it at a price
  vector<Cut> cuts;
  static constexpr double VISIT = 80, GROUP = 60, SQUARE = 60;   // minutes for a visit too many, a dance square in different groups, different meeting squares: what the prices can be at most
  int rows = 0, fixedColumns = 0;
  vector<int> square, dancer;
  int rowVisit[64][3], rowLow[64], rowAt[64], rowWay, rowWalk;
  vector<array<float, N>> a;
  vector<double> cost, inv, x, rhs, y;
  vector<int> basis;
  double value = 0;
  void start(u64 rest, u64 dance) {
    square.clear(), dancer.clear(), a.clear(), cost.clear(), basis.clear();
    fill(&rowVisit[0][0], &rowVisit[0][0] + 192, -1), fill(rowLow, rowLow + 64, -1), fill(rowAt, rowAt + 64, -1);
    int n = 0;
    for (int q = 0; q < 63; q++) if (rest >> q & 1) { for (int k = 0; k < 3; k++) rowVisit[q][k] = n++; square.push_back(q); }
    for (int q = 0; q < 63; q++) if (dance >> q & 1) rowLow[q] = n++, dancer.push_back(q);
    for (int q : square) if (q) rowAt[q] = n++;
    rowWay = n++, rowWalk = n++, rows = base = n, cuts.clear();
    if (rows + CUTS > N) abort();
    rhs.assign(rows, 1);
    auto unit = [&](int r, float s, double c) { array<float, N> v{}; v[r] = s; a.push_back(v), cost.push_back(c); };
    basis.assign(rows, -1);
    for (int i = 0; i < rows; i++) {
      const double little = 1e-4 * (1 + (i * 7919 % 101) / 101.);   // so that no two ratios are the same
      const bool visits = i < 3 * (int)square.size(), one = i >= rowWay;
      rhs[i] = visits ? 1 + little : one ? 1 : little;
      basis[i] = a.size();
      if (visits) unit(i, 1, 0), unit(i, -1, -VISIT);
      else if (one) unit(i, 1, -1e5);
      else { const double c = i < rowLow[dancer[0]] + (int)dancer.size() ? GROUP : SQUARE; unit(i, 1, -c), unit(i, -1, -c); }
    }
    slots = a.size();
    for (int i = 0; i < CUTS; i++) unit(base + i, 1, 0), unit(base + i, -1, -VISIT);
    fixedColumns = a.size(), x = rhs, inv.assign(rows * rows, 0), y.assign(rows, 0);
    for (int i = 0; i < rows; i++) inv[i * rows + i] = 1;
  }
  void add(const Column& c) {
    array<float, N> v{};
    for (int q : square) for (int k = 0, t = times(c.v, q); k < t; k++) v[rowVisit[q][c.walk ? 2 - k : k]] = 1;
    const float s = c.walk ? -1 : 1;
    for (u64 t = c.low; t; t &= t - 1) v[rowLow[__builtin_ctzll(t)]] = s;
    v[rowAt[c.square]] = s, v[c.walk ? rowWalk : rowWay] = 1;
    for (size_t i = 0; i < cuts.size(); i++) v[base + i] = cuts[i].above(c.v, c.walk);
    a.push_back(v), cost.push_back(c.T);
  }
  bool addCut(const Cut& c, const vector<Col>& pool) {
    if ((int)cuts.size() >= cutsMost || count(cuts.begin(), cuts.end(), c)) return false;
    const int r = rows, slot = slots + 2 * cuts.size();
    for (size_t j = 0; j < pool.size(); j++) a[fixedColumns + j][r] = c.above(pool[j]->v, pool[j]->walk);
    double have = 0;
    for (int i = 0; i < rows; i++) have += x[i] * a[basis[i]][r];
    const double most = 1 + 1e-4 * (1 + (r * 7919 % 101) / 101.);
    cuts.push_back(c), rows++, rhs.push_back(most), basis.push_back(have <= most ? slot : slot + 1), x.push_back(fabs(most - have)), y.push_back(0), inv.assign(rows * rows, 0);   // solve() begins with refactor()
    return true;
  }
  // conditions that do not matter now make room for others
  void dropCuts(const vector<Col>& pool) {
    vector<char> filled(cuts.size(), 0);
    for (int i = 0; i < rows; i++) if (basis[i] >= slots && basis[i] < fixedColumns && (basis[i] - slots) % 2 == 0 && x[i] > .1) filled[(basis[i] - slots) / 2] = 1;
    vector<int> stay, place(cuts.size(), -1);
    for (size_t i = 0; i < cuts.size(); i++) if (!filled[i]) place[i] = stay.size(), stay.push_back(i);
    if (stay.size() == cuts.size()) return;
    for (size_t j = 0; j < pool.size(); j++) { auto& v = a[fixedColumns + j]; for (size_t i = 0; i < stay.size(); i++) v[base + i] = v[base + stay[i]]; for (size_t i = stay.size(); i < cuts.size(); i++) v[base + i] = 0; }
    vector<int> b2; vector<double> x2;
    for (int i = 0; i < rows; i++) {
      int k = basis[i];
      if (k >= slots && k < fixedColumns) { const int c = (k - slots) / 2; if (place[c] < 0) continue; k = slots + 2 * place[c] + (k - slots) % 2; }
      b2.push_back(k), x2.push_back(x[i]);
    }
    vector<Cut> c2;
    for (int i : stay) c2.push_back(cuts[i]);
    cuts = c2, basis = b2, x = x2, rows = base + cuts.size(), rhs.resize(rows), y.resize(rows), inv.assign(rows * rows, 0);
    for (int i = base; i < rows; i++) rhs[i] = 1 + 1e-4 * (1 + (i * 7919 % 101) / 101.);
  }
  bool broken = false;
  long resets = 0;
  // back to the start: every row is filled by its own column (or violated at a price)
  void reset() {
    resets++, broken = false;
    basis.assign(rows, -1);
    int k = 0;
    for (int i = 0; i < base; i++) { basis[i] = k, k += i >= rowWay ? 1 : 2; }
    for (int i = base; i < rows; i++) basis[i] = slots + 2 * (i - base);
    x = rhs;
    fill(inv.begin(), inv.end(), 0.);
    for (int i = 0; i < rows; i++) inv[i * rows + i] = 1;
  }
  void refactor() {
    const int n = rows;
    vector<double> m(n * 2 * n, 0);
    for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) m[i * 2 * n + j] = a[basis[j]][i]; m[i * 2 * n + n + i] = 1; }
    for (int c = 0; c < n; c++) {
      int p = c;
      for (int i = c; i < n; i++) if (fabs(m[i * 2 * n + c]) > fabs(m[p * 2 * n + c])) p = i;
      if (fabs(m[p * 2 * n + c]) < 1e-9) { broken = true; return; }
      if (p != c) for (int j = 0; j < 2 * n; j++) swap(m[p * 2 * n + j], m[c * 2 * n + j]);
      const double d = 1 / m[c * 2 * n + c];
      for (int j = c; j < 2 * n; j++) m[c * 2 * n + j] *= d;
      for (int i = 0; i < n; i++) if (i != c) if (const double f = m[i * 2 * n + c]) for (int j = c; j < 2 * n; j++) m[i * 2 * n + j] -= f * m[c * 2 * n + j];
    }
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) inv[i * n + j] = m[i * 2 * n + n + j];
    for (int i = 0; i < n; i++) { x[i] = 0; for (int j = 0; j < n; j++) x[i] += inv[i * n + j] * rhs[j]; }
  }
  void solve(const vector<char>& closed, const vector<int>* some = nullptr, int steps = 8000) {   // some: only these columns may come in
    const int n = rows, blocks = (n + 15) / 16;
    auto c = [&](int j) { return j >= fixedColumns && closed[j - fixedColumns] ? -2e4 : cost[j]; };
    refactor();
    auto bad = [&] { if (broken) return true; for (int i = 0; i < n; i++) if (x[i] < -1e-5 || !(fabs(x[i]) < 1e4)) return true; return false; };   // columns that came or went, or lost digits
    if (bad()) reset();
    vector<double> u(n);
    for (int it = 0; it < steps; it++) {
      if (it % 80 == 79) { refactor(); if (bad()) { if (resets > 1000000) break; reset(); } }
      fill(y.begin(), y.end(), 0.);
      for (int i = 0; i < n; i++) if (const double k = c(basis[i])) { const double* v = &inv[i * n]; for (int j = 0; j < n; j++) y[j] += k * v[j]; }
      alignas(64) float yf[N] = {};
      for (int j = 0; j < n; j++) yf[j] = y[j];
      int in = -1;
      double most = 2e-3;
      for (int i = 0, end = some ? fixedColumns + (int)some->size() : (int)a.size(); i < end; i++) {
        const int j = some && i >= fixedColumns ? fixedColumns + (*some)[i - fixedColumns] : i;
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
    for (int q : square) { for (int k = 0; k < 3; k++) d.by[k][q] = max(0., y[rowVisit[q][k]]); if (q) d.at[q] = y[rowAt[q]]; }
    for (int q : dancer) d.low[q] = y[rowLow[q]];
    for (size_t i = 0; i < cuts.size(); i++) if (y[base + i] > .01) d.cuts.push_back({cuts[i], y[base + i]});
    return d;
  }
};

struct Solver {
  // What guides a beam: the prices of single visits (for ways by[k] is that of visit k+1, for walks that of visit 3-k), and what the groups of squares will probably cost in the end (toll.h). The
  // results are then judged at the true prices.
  struct Guide {
    array<array<float, 64>, 3> by{};
    float cost(const Three& v, bool walk) const { const int w = walk ? 2 : 0; return sumOver(v.a, by[w].data()) + sumOver(v.b, by[1].data()) + sumOver(v.c, by[2 - w].data()); }
  };
  Guide guides[2];
  LineBeam b;
  unique_ptr<Walk2> w = make_unique<Walk2>();
  const WalkNet2* plain = nullptr;
  // Several networks judge together: each question goes to one of them by chance, the last checks to all. (One network alone put a pattern 50 minutes too low that another one knew better.)
  vector<const LineNet*> lines;
  int netWay = -1, netWalk = -1;     // the one to ask, -1: any
  vector<const WalkNet2*> nets;      // for open groups
  Families* F;
  u64 r = 1;
  int cut = 10383, wayWidth = 700, walkWidth = 300;   // of the beams in the rounds (WAYS, WALKS); the checks before a branch is given up have their own
  static inline const int WAY_CHECK = getenv("WAY_CHECK") ? atoi(getenv("WAY_CHECK")) : 700, WALK_CHECK = getenv("WALK_CHECK") ? atoi(getenv("WALK_CHECK")) : 300;   // the last checks take up to six times as many
  static inline const double slack = getenv("SLACK") ? atof(getenv("SLACK")) : 3;
  static inline const bool cutting = getenv("CUTS") != nullptr;
  // d3, e6, e4, d5: where the groups are exchanged; those of them that are dance squares start in both groups
  // (not needed any more: the exchange settles the group of its square by itself, see walk2.h; CHANGERS brings them back)
  static inline const u64 changers = getenv("CHANGERS") ? strtoull(getenv("CHANGERS"), nullptr, 16) : 0;
  Pattern* p = nullptr;
  u64 dance = USUAL, rest = 0, wantTop = 0;   // wantTop: dance squares that must end in the upper group, for dances without hops
  // Dances with hops (HOPS=1 or 2 in the environment: so many at most): between two dance squares of the same colour the knight passes over a square off the dance without a wait. That costs a
  // visit and turns the groups of a part of the dance squares over. There are hundreds of them for every set; `hopList` has those that matter for the pattern.
  static inline map<u64, vector<int>> hopsOf;   // by squares of the dance (with g8 for patterns with h8 above)
  u64 hopKey() const { return dance | (p->at[63] == p->up ? 1ULL << G8 : 0); }
  vector<int> hopList, hopRest;   // hopRest: the next few hundred, of which some are asked by chance
  int oneHop = -1;
  long hopRuns = 0, hopHits = 0;
  u64 topFor(int family) const { return wantTop ^ F->list[family].flip; }
  int used[64] = {}, firstSum = 0;
  Goal G;
  vector<int> families;             // dances without hops, one for each ending
  vector<vector<int>> endings;      // the same in groups that one search can serve (Walk2::alsoEnds): over g8, and all others
  vector<Col> pool;
  unordered_map<u64, int> known;
  unordered_map<u64, vector<int>> places;                     // columns by groups and meeting square
  vector<Col> fresh;
  Program lp;
  unordered_map<u64, pair<int, vector<Move>>> dances;
  int best = 0;
  vector<Move> bestTour;
  long wayRuns = 0, walkRuns = 0, wrong = 0;
  double waySeconds = 0, walkSeconds = 0, lpSeconds = 0, branchSeconds = 0, checkSeconds = 0, hopSeconds = 0, givenSeconds = 0;
  long checks = 0, rounds = 0;
  bool tell = false;
  int only = -1, bestFamily = 0;   // numbers of groups of endings
  int hopJobs = 1;                 // dances with hops asked in every round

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
    // Endings on f8, or over g8 (h7). With h8 in the upper group at the board (`h8` in the name of the pattern) the last wait is on g8: a 31st square of the dance that gets one visit.
    // It stands in the group of the first square, so h8 has to be in the other one. (g8 keeps its row in the linear program, because the climb needs its other two visits.)
    if (p->at[63] == p->up) { if (const int k = F->find(dance | 1ULL << G8, G8, 0, 0); k >= 0) families.push_back(k); }
    else for (int last : {61, 45, 52, 47, 38, 18, 20}) if (const int k = F->find(dance, last, 0, 0); k >= 0 && !F->list[k].lastUp) families.push_back(k);
    endings.clear();
    for (int over = 0; over < 2; over++) { vector<int> g; for (int k : families) if ((F->list[k].via == G8) == over) g.push_back(k); if (!g.empty()) endings.push_back(g); }
    const int low1 = families.empty() ? 0 : Families::lowerColour(F->list[families[0]]);   // it is 0 for every ending there is; some sets have only dances with hops
    wantTop = 0;
    for (u64 t = dance; t; t &= t - 1) { const int o = __builtin_ctzll(t); if (((o % 8 + o / 8) & 1) != low1) wantTop |= 1ULL << o; }
    dances.clear(), best = 0, bestTour.clear();
  }
  // which dance a walk ends with; -1 if it is none of those known here
  static bool endsOn(const Families::Family& f, const vector<Move>& m) {
    const int n = m.size();
    return n > 2 && (f.last == m[n - 2].q || (f.via == m[n - 2].q && f.last == m[n - 3].q));
  }
  vector<int8_t> hopSquares(const Column& c) const {   // squares off the dance that the dance passes over
    vector<int8_t> r;
    int last = c.m.size() - 1;
    while (last > 0 && !(dance >> c.m[last].q & 1)) last--;
    for (int i = c.parts; i < last; i++) if (!(dance >> c.m[i].q & 1)) r.push_back(c.m[i].q);
    return r;
  }
  int familyOf(const Column& c) const {
    if (c.parts <= 0) return -1;
    int breaks = 0, last = c.m.size() - 1;
    while (last > 0 && !(dance >> c.m[last].q & 1)) last--;
    for (int i = c.parts; i < last; i++) breaks += !(dance >> c.m[i].q & 1) && dance >> c.m[i - 1].q & 1;
    if (!breaks) { for (int f : families) if (endsOn(F->list[f], c.m)) return f; return families.empty() ? -1 : families[0]; }
    const auto it = hopsOf.find(hopKey());
    if (it == hopsOf.end()) return -1;
    State s = boardOf(c.low, c.square), o;
    for (int i = 0; i < c.parts; i++) { if (!step(s, c.m[i].w, c.m[i].q, o)) return -1; s = o; }
    u64 flip = wantTop;
    for (u64 t = dance; t; t &= t - 1) if (const int q = __builtin_ctzll(t); s.z[q] == s.z[s.pos]) flip ^= 1ULL << q;
    for (int f : it->second) if (F->list[f].flip == flip && F->list[f].breaks == breaks && endsOn(F->list[f], c.m)) return f;
    return -1;
  }
  // The columns for a node: of those that all threads know, the ones that are allowed there and best at its prices. (With all of them a pattern soon has several 100,000, and the
  // linear programs take more time than the beams.)
  void load(const Node& n) {
    pool.clear(), known.clear(), places.clear(), fresh.clear();
    lp.start(rest, dance);
    if (cutting) for (auto& [c, price] : n.center.cuts) if (price > .3) lp.addCut(c, pool);
    vector<Col> all;
    { lock_guard<mutex> g(p->mu); all = p->columns, best = max(best, p->best), readHops(); }
    vector<pair<double, int>> list[2];
    for (int i = 0; i < (int)all.size(); i++) if (allowed(*all[i], n)) list[all[i]->walk].push_back({-worth(*all[i], n.center), i});
    static const size_t most = getenv("COLUMNS") ? atoi(getenv("COLUMNS")) : 3000;
    aside.clear();
    for (auto& l : list) {
      if (l.size() > most) { nth_element(l.begin(), l.begin() + most, l.end()); for (size_t i = most; i < l.size(); i++) aside.push_back(all[l[i].second]); l.resize(most); }
      for (auto& x : l) add(all[x.second], false);
    }
  }
  // Known columns that did not seem good enough at the first prices. In every round those that are worth it now come in, before any beam is asked: that costs a few milliseconds.
  vector<Col> aside;
  int takeAside(const Duals& d) {
    if (aside.empty()) return 0;
    double top[2] = {-1e9, -1e9};
    for (auto& c : pool) top[c->walk] = max(top[c->walk], worth(*c, d));
    vector<pair<double, int>> l[2];
    for (int i = 0; i < (int)aside.size(); i++) if (const double v = worth(*aside[i], d); v > top[aside[i]->walk] - .5) l[aside[i]->walk].push_back({-v, i});
    int better = 0;
    vector<int> gone;
    for (int walk = 0; walk < 2; walk++) {
      const size_t k = min<size_t>(l[walk].size(), 40);
      partial_sort(l[walk].begin(), l[walk].begin() + k, l[walk].end());
      for (size_t i = 0; i < k; i++) better += -l[walk][i].first > top[walk] + .2, add(aside[l[walk][i].second], false), gone.push_back(l[walk][i].second);
    }
    sort(gone.rbegin(), gone.rend());
    for (int i : gone) aside[i] = aside.back(), aside.pop_back();
    asideTaken += gone.size();
    return better;
  }
  long asideTaken = 0, pairsHit = 0;
  // and what it leaves behind for the others
  void store(const Node& n) {
    vector<pair<double, Col>> list[2];
    for (auto& c : fresh) list[c->walk].push_back({-worth(*c, n.center), c});
    lock_guard<mutex> g(p->mu);
    // every new column is held against all that the other threads have found for the same board: together they may be a tour that no single node has seen
    best = max(best, p->best);
    if (p->places.empty()) for (int i = 0; i < (int)p->columns.size(); i++) p->places[mixKey(p->columns[i]->low, p->columns[i]->square)].push_back(i);
    for (auto& c : fresh) if (const auto it = p->places.find(mixKey(c->low, c->square)); it != p->places.end()) for (int j : it->second) if (const Column& o = *p->columns[j]; o.walk != c->walk && o.T + c->T > best && !clash(o.v, c->v)) tour(*c, o), pairsHit++;
    for (auto& l : list) {
      sort(l.begin(), l.end());
      for (size_t i = 0; i < l.size() && i < 700 && l[i].first < l[0].first + 25; i++) {
        const Col& c = l[i].second;
        auto [it, isNew] = p->known.emplace(c->key(), (int)p->columns.size());
        if (isNew) p->places[mixKey(c->low, c->square)].push_back(p->columns.size()), p->columns.push_back(c);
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
  float scaleOf(const Duals& d) const { float sum = 0; for (int q : lp.square) sum += d.mean(q); return max(1.f, sum / lp.square.size() / 1.5f); }
  // value of a column at these prices
  double worth(const Column& c, const Duals& d) const { const int w = c.walk ? 2 : 0; const double x = sumOver(c.v.a, d.by[w].data()) + sumOver(c.v.b, d.by[1].data()) + sumOver(c.v.c, d.by[2 - w].data()), y = sumOver(c.low, d.low.data()) + d.at[c.square], z = d.cuts.empty() ? 0 : d.cutCost(c.v, c.walk); return c.walk ? c.T - x - z + y : c.T - x - z - y; }
  bool allowed(const Column& c, const Node& n) const {
    if (!(n.squares >> c.square & 1) || (c.low & n.forceUp) || (~c.low & n.forceLow)) return false;
    const int8_t* most = c.walk ? n.walk : n.way;
    for (u64 t = c.v.a; t; t &= t - 1) if (const int q = __builtin_ctzll(t); times(c.v, q) > most[q]) return false;
    for (auto& x : n.caps[c.walk]) if (visitsOn(c.v, x.squares) > x.most) return false;
    return true;
  }
  void guide(const Duals& d, bool walk) {
    guides[walk].by = d.by;
    view(d, walk);
    Toll& t = tolls[walk];
    t.n = min<int>(d.cuts.size(), Toll::MOST);
    if (!t.n) return;
    if (t.table.empty()) t.table.assign((size_t)Toll::LAYERS * Toll::MOST * Toll::STEPS, 0);
    for (int c = 0; c < t.n; c++) t.squares[c] = d.cuts[c].first.squares, t.most[c] = walk ? d.cuts[c].first.other : d.cuts[c].first.most, t.price[c] = d.cuts[c].second, t.all[c] = 3 * PC(t.squares[c]);
    vector<pair<double, int>> l;
    for (int i = 0; i < (int)pool.size(); i++) if (pool[i]->walk == walk) l.push_back({-worth(*pool[i], d), i});
    const size_t most = min<size_t>(l.size(), 250);
    if (!most) { t.n = 0; return; }
    nth_element(l.begin(), l.begin() + most - 1, l.end()), l.resize(most);
    double top = -1e9;
    for (auto& x : l) top = max(top, -x.first);
    vector<int> on[64];
    for (int c = 0; c < t.n; c++) for (u64 x = t.squares[c]; x; x &= x - 1) on[__builtin_ctzll(x)].push_back(c);
    static constexpr int L = Toll::LAYERS;
    vector<float> sum(L * t.n, 0), square(L * t.n, 0), weight(L, 0);
    vector<int> rest(t.n);
    for (auto& x : l) {
      const Column& c = *pool[x.second];
      const float w = exp((-x.first - top) / 15);
      // from the end: how many visits come after layer k?
      fill(rest.begin(), rest.end(), 0);
      auto note = [&](int k) { if (k < L) { weight[k] += w; for (int i = 0; i < t.n; i++) sum[k * t.n + i] += w * rest[i], square[k * t.n + i] += w * rest[i] * rest[i]; } };
      int waits = 0;
      if (walk) for (int i = 0; i < c.parts; i++) waits += c.m[i].w > 0;
      for (int i = (int)c.m.size() - 1, k = walk ? waits : (int)c.m.size() - c.parts; i >= 0; i--) {
        if (!walk) { if (i == (int)c.m.size() - 1) note(k); if (i < c.parts) break; }
        if (const int q = c.m[i].q; q != 63) for (int j : on[q]) rest[j]++;
        if (!walk) note(--k);
        else if (i < c.parts && c.m[i].w > 0) note(k--);   // after the wait before this jump
      }
      if (walk) note(0);
    }
    for (int i = 0; i < t.n; i++) {
      float mean = 0, spread = .5f;
      for (int k = 0; k < L; k++) {
        if (weight[k] > 1e-3f * weight[0]) { mean = sum[k * t.n + i] / weight[k]; spread = sqrt(max(0.f, square[k * t.n + i] / weight[k] - mean * mean) + .15f); }
        else mean = max(0.f, mean - .3f);   // later than all known ones
        t.set(k, i, mean, spread);
      }
    }
    t.finish();
  }
  Toll tolls[2];
  // What the networks see as the price of a visit: its own price and its share of the prices of the groups of squares, so that the sum fits best for the columns that are good now. (With the own
  // prices alone, which go towards zero when the groups carry the costs, the networks think that visits are free.)
  Guide views[2];
  void view(const Duals& d, bool walk) {
    Guide& g = views[walk];
    g.by = d.by;
    if (d.cuts.empty()) return;
    vector<pair<double, int>> l;
    for (int i = 0; i < (int)pool.size(); i++) if (pool[i]->walk == walk) l.push_back({-worth(*pool[i], d), i});
    const size_t most = min<size_t>(l.size(), 900);
    if (most < 60) return;
    nth_element(l.begin(), l.begin() + most - 1, l.end()), l.resize(most);
    double top = -1e9;
    for (auto& x : l) top = max(top, -x.first);
    const int S = lp.square.size(), M = 3 * S;
    vector<double> A(M * M, 0), b2(M, 0), mean(M, 0);
    vector<vector<int>> on(l.size());
    vector<double> weight(l.size()), y(l.size());
    double sum = 0, middle = 0;
    for (size_t i = 0; i < l.size(); i++) {
      const Column& c = *pool[l[i].second];
      weight[i] = exp((-l[i].first - top) / 20), y[i] = d.cutCost(c.v, walk), sum += weight[i], middle += weight[i] * y[i];
      for (int j = 0; j < S; j++) for (int k = 0, t = times(c.v, lp.square[j]); k < t; k++) on[i].push_back(3 * j + k), mean[3 * j + k] += weight[i];
    }
    middle /= sum;
    for (double& x : mean) x /= sum;
    for (size_t i = 0; i < l.size(); i++) for (int u : on[i]) { b2[u] += weight[i] * (y[i] - middle); double* row = &A[u * M]; for (int v : on[i]) row[v] += weight[i]; }
    for (int u = 0; u < M; u++) { for (int v = 0; v < M; v++) A[u * M + v] -= sum * mean[u] * mean[v]; A[u * M + u] += .02 * sum + .5; }
    // Cholesky
    for (int i = 0; i < M; i++) for (int j = 0; j <= i; j++) { double x = A[i * M + j]; for (int k = 0; k < j; k++) x -= A[i * M + k] * A[j * M + k]; A[i * M + j] = i == j ? sqrt(max(x, 1e-9)) : x / A[j * M + j]; }
    for (int i = 0; i < M; i++) { double x = b2[i]; for (int k = 0; k < i; k++) x -= A[i * M + k] * b2[k]; b2[i] = x / A[i * M + i]; }
    for (int i = M - 1; i >= 0; i--) { double x = b2[i]; for (int k = i + 1; k < M; k++) x -= A[k * M + i] * b2[k]; b2[i] = x / A[i * M + i]; }
    for (int j = 0; j < S; j++) if (const int q = lp.square[j]; q) for (int k = 0; k < 3; k++) { float& x = g.by[walk ? 2 - k : k][q]; x = max(0.f, x + (float)b2[3 * j + k]); }
  }
  void setGoal(const Duals& d, const Node& n) {
    guide(d, false);
    const Guide& e = guides[0];
    for (int q = 0; q < 64; q++) {
      const bool has = q && q < 63 && !(dance >> q & 1);
      G.price[q] = has ? d.mean(q) : 0, G.stepped = true;
      for (int v = 0; v < 4; v++) G.step[q][v] = has ? e.by[max(0, min(2, n.way[q] - max(v, 1)))][q] : 0, G.view[q][v] = has ? views[0].by[max(0, min(2, n.way[q] - max(v, 1)))][q] : 0;   // visits that a branch does not allow are gone from the start
      G.label[q][0] = G.label[q][1] = 0;
      if (dance >> q & 1) { if (n.forceLow >> q & 1) G.label[q][0] = 2000; else if (n.forceUp >> q & 1) G.label[q][1] = 2000; else G.label[q][1] = d.low[q]; }
      G.entry[q] = n.squares >> q & 1 ? d.at[q] : 1e9f;
    }
    prices = &guides[0];
    b.caps.clear();
    for (auto& x : n.caps[0]) { int all = 0; for (u64 t = x.squares; t; t &= t - 1) all += n.way[__builtin_ctzll(t)]; b.caps.push_back({x.squares, all - x.most}); }
    b.toll = tolls[0].n ? &tolls[0] : nullptr;
    for (int c = 0; c < tolls[0].n; c++) { int all = 0; for (u64 t = tolls[0].squares[c]; t; t &= t - 1) all += n.way[__builtin_ctzll(t)]; tolls[0].all[c] = all; }
    b.G = G, b.gift = 0, b.mostGifts = 0, b.scale = scaleOf(d), b.loose = 0, b.someone = false;
  }
  static thread_local vector<pair<float, int>> order;
  const Guide* prices = nullptr;   // those of setGoal
  // expected price of the groups of squares after a climb
  float tollOf(const State& s) const {
    const Toll& t = tolls[0];
    float r = 0;
    for (int c = 0; c < t.n; c++) r += t.row(0, c)[t.slot(c, 3 * PC(t.squares[c]) - PC(s.b0 & t.squares[c]) - 2 * PC(s.b1 & t.squares[c]) + (int)(t.squares[c] >> s.pos & 1))];
    return r;
  }
  int starts = 0;   // for narrow beams: only so many climbs to begin with, the cheapest at these prices (now and then all shapes); 0: two of every shape
  vector<State> firstStates(const Node& n, size_t cheap, size_t others) {
    order.clear();
    for (int i = 0; i < (int)climbs.size(); i++) {
      const State& s = climbs[i].s;
      bool room = true;
      float cost = firstSum - s.T;
      for (int q = 0; q < 63 && room; q++) {
        const int k = 3 - visitsLeft(s, q) + (q == s.pos);
        room = dance >> q & 1 ? k == used[q] || (k < used[q] && q != 61) : k <= n.way[q];
        if (q && !(dance >> q & 1)) for (int j = 0; j < k && j < 3; j++) cost += prices->by[j][q];
      }
      for (size_t c = 0; c < b.caps.size() && room; c++) {
        int k = 0;
        for (u64 t = b.caps[c].squares; t; t &= t - 1) { const int q = __builtin_ctzll(t); k += 3 - visitsLeft(s, q) + (q == s.pos); }
        room = k <= n.caps[0][c].most;
      }
      if (!room) continue;
      if (b.toll) cost += tollOf(s);
      for (int q = 0; q < 64; q++) cost -= s.z[q];
      order.push_back({cost, i});
    }
    sort(order.begin(), order.end());
    // The cheapest two of every shape first: there are only 643 shapes, and a board may need a certain one. (Until 2026-12-30 it was the cheapest ones of all, and some by chance.)
    static const bool byShape = !getenv("OLDSTARTS");
    static const int perShape = getenv("PERSHAPE") ? atoi(getenv("PERSHAPE")) : 40;   // with 2 the best way to a board was missing in one of ten cases, because the climbs of a shape differ in the squares they use (until 2026-12-30, 19:00)
    if (byShape) {
      static thread_local vector<int8_t> had;
      had.assign(climbShapes, 0);
      size_t first = 0;
      for (size_t i = 0; i < order.size(); i++) if (auto& h = had[climbs[order[i].second].shape]; h < perShape) h++, swap(order[first++], order[i]);
      cheap = first, others = min<size_t>(others, 200);
      if (starts > 0 && uniform01(r) < .85) cheap = min<size_t>(first, starts), others = min<size_t>(others, starts / 6);
    }
    const size_t k = min<size_t>(order.size(), cheap + others);
    for (size_t i = cheap; i < k; i++) swap(order[i], order[i + rng(r) % (order.size() - i)]);
    vector<State> from;
    for (size_t i = 0; i < k; i++) from.push_back(taken(climbs[order[i].second].s, n)), from.back().sc = order[i].first - (b.toll ? tollOf(climbs[order[i].second].s) : 0);   // the beam adds it itself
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
    auto from = firstStates(n, 800, 400);
    b.seeds.clear();
    if (seedCount && !from.empty()) {   // the best known ways stay in the beam
      order.resize(from.size());
      for (int i : bestOf(false, d, n, nullptr)) {
        const Column& c = *pool[i];
        State s, o;
        if (!replay(vector<Move>(c.m.begin(), c.m.begin() + c.parts), s)) continue;
        const auto it = climbIndex.find(climbKey(s));
        if (it == climbIndex.end()) continue;
        vector<State> way{taken(s, n)};
        bool ok = true;
        for (size_t k = c.parts; k < c.m.size() && ok; k++) ok = step(s, c.m[k].w / PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), c.m[k].q, o), s = o, way.push_back(taken(s, n));
        if (!ok) continue;
        bool there = false;
        for (auto& x : from) if (LineBeam::alike(x, way[0])) { there = true; break; }
        if (!there) {
          const State& x = climbs[it->second].s;
          float cost = firstSum - x.T;
          for (int q = 0; q < 64; q++) cost -= x.z[q];
          for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int j = 0, k = 3 - visitsLeft(x, q) + (q == x.pos); j < k && j < 3; j++) cost += prices->by[j][q];
          way[0].sc = cost, from.push_back(way[0]), order.push_back({cost, it->second});
        }
        b.seeds.push_back(move(way));
      }
    }
    wayRuns++;
    double top = -1e9;
    if (!from.empty()) {
      b.run(from, width, 40, 1e9, r, noise, 1500);
      b.seeds.clear();
      vector<pair<double, u64>> list;
      for (auto& f : b.found) if (const auto& y = f.second; !(y.low & n.forceUp) && !(~y.low & n.forceLow)) {
        double value = y.T - (double)(y.cost + y.gain);
        if (!d.cuts.empty()) {
          Three v;
          for (int q : lp.square) if (q) for (int m = n.way[q] - (int)(y.b0 >> q & 1) - 2 * (int)(y.b1 >> q & 1) + (q == y.end); m > 0; m--) visit(v, q);
          value += guides[0].cost(v, false) - d.cutCost(v, false) - sumOver(v.a, d.by[0].data()) - sumOver(v.b, d.by[1].data()) - sumOver(v.c, d.by[2].data());
        }
        list.push_back({-value, f.first});
      }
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
    // The dance begins on the first dance square after which the knight stays among them, but for hops (up to two in twelve jumps, over one square each)
    for (int i = 0; i < (int)c.m.size() && !c.parts; i++) if (dance >> c.m[i].q & 1) {
      int off = 0, row = 0, longest = 0;
      for (int k = i; k < min<int>(i + 12, c.m.size()); k++) { const bool o = !(dance >> c.m[k].q & 1); off += o, row = o ? row + 1 : 0, longest = max(longest, row); }
      if (!off || (!hopsOf.empty() && off <= 2 && longest < 2)) c.parts = i + 1;
    }
    c.family = familyOf(c);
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
  float waitPrice[64], startLow[64], entryPrice[64], cost[64][4], seen_[64][4];   // seen_: what the network is told
  int16_t z[64];
  int vis[64];
  // squares for the hops of a dance: one of the best two choices
  const Families::Family::Pass* passFor(int family, const int16_t* heights) {
    const Families::Family::Pass* ways[2] = {};
    const int k = waysToPass(*F, heights, vis, p->up, p->low, 0, F->list[family], ways, 2);
    return k ? ways[k > 1 && rng(r) % 4 == 0] : nullptr;
  }
  // the walk search for open groups at these prices, ready to run for one ending
  const float* guideOf = nullptr;   // the prices that guides[1] was made for; findWalks and teach begin anew
  bool openWalk(const Duals& d, const Node& n, int family, const Families::Family::Pass* way = nullptr) {
    const u64 forced = n.forceLow | n.forceUp, twice = changers & dance & ~forced, wantTop = topFor(family);
    if (guideOf != d.by[0].data()) guide(d, true), guideOf = d.by[0].data();
    w->toll = tolls[1].n ? &tolls[1] : nullptr;
    int any = 0;
    for (int q = 0; q < 64; q++) {
      z[q] = dance >> q & 1 ? (n.forceLow >> q & 1 ? p->low : n.forceUp >> q & 1 ? p->up : wantTop >> q & 1 ? p->low : p->up) : p->at[q];
      vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : n.walk[q];
      for (int v = 0; v < 4; v++) { const int k = max(0, min(2, 2 - n.walk[q] + max(v, 1))); const bool has = !(dance >> q & 1) && q && q != 63; cost[q][v] = has ? guides[1].by[k][q] : 0, seen_[q][v] = has ? views[1].by[k][q] : 0; }
      startLow[q] = d.low[q], waitPrice[q] = 0, entryPrice[q] = n.squares >> q & 1 ? -d.at[q] : 1e9f;
      if (n.squares >> q & 1) any = q;
      const int o = 63 - q;
      if (!(dance >> q & 1) && dance >> o & 1) waitPrice[q] = wantTop >> o & 1 ? d.low[o] : -d.low[o];
    }
    w->net = nets[netWalk >= 0 ? netWalk % nets.size() : rng(r) % nets.size()], w->visitStep = cost, w->viewStep = seen_, w->openGroups = true, w->openOpposite = rev64(dance & ~forced & ~twice), w->doubled = twice;
    if (F->list[family].m == 31) vis[G8] = min(vis[G8], 1);
    w->waitPrice = waitPrice, w->startLow = startLow, w->entryPrice = entryPrice, w->within = 45;
    w->caps.clear();
    for (auto& x : n.caps[1]) w->caps.push_back({x.squares, x.most});
    if (F->list[family].breaks && !(way = way ? way : passFor(family, z))) return false;
    return w->setup(*F, family, z, p->up, p->low, any, vis, 0, 900, way);
  }
  // GUIDE=share: the bound of walkbound.h helps the network of the walks, which has to be trained for that; GUIDEROUNDS: rounds for its prices
  void lead() {
    if (!bounder) bounder = make_unique<WalkBound>();
    lastBound = -1e9, w->guide = nullptr;
    if (!bounder->setup(*w)) return;
    const double t = seconds();
    lastBound = bounder->solve(boundRounds, -1e9), boundSeconds += seconds() - t;
    if (guideShare > 0) bounder->prepare(*w), w->guide = bounder.get(), w->guideShare = guideShare, w->guideAdds = guideAdds;
  }
  bool guideAdds = getenv("GUIDE") != nullptr;
  unique_ptr<WalkBound> bounder;
  int boundRounds = !getenv("GUIDE") ? 0 : getenv("GUIDEROUNDS") ? atoi(getenv("GUIDEROUNDS")) : 150;
  double lastBound = -1e9, boundTarget = 0, boundSeconds = 0, boundWorth = -1e9;
  float guideShare = getenv("GUIDE") ? atof(getenv("GUIDE")) : 0;
  int seedCount = getenv("SEEDS") ? atoi(getenv("SEEDS")) : 12;   // so many of the best known ways and walks stay in every beam (LineBeam::seeds, Walk2::seeds)
  // the best columns of one kind at these prices, best first; group: walks that end with one of these dances
  vector<int> bestOf(bool walk, const Duals& d, const Node& n, const vector<int>* group) const {
    vector<pair<double, int>> l;
    for (int i = 0; i < (int)pool.size(); i++) if (pool[i]->walk == walk && (!group || count(group->begin(), group->end(), pool[i]->family)) && allowed(*pool[i], n)) l.push_back({-worth(*pool[i], d), i});
    const size_t k = min<size_t>(l.size(), seedCount);
    partial_sort(l.begin(), l.begin() + k, l.end());
    vector<int> r;
    for (size_t i = 0; i < k; i++) r.push_back(l[i].second);
    return r;
  }
  void closeWalk() { w->guide = nullptr, w->seeds.clear(), w->toll = nullptr, w->alsoEnds.clear(), w->caps.clear(), w->visitPrice = nullptr, w->visitStep = nullptr, w->viewStep = nullptr, w->allEnds = nullptr, w->noise = 0, w->openGroups = false, w->openOpposite = 0, w->doubled = 0, w->waitPrice = w->startLow = w->entryPrice = nullptr; }
  // turns the walks that were found into columns; returns the best value
  double takeWalks(const Duals& d, const Node& n, int asked, vector<Walk2::End>& ends, bool open, u64 low0, int most) {
    double top = -1e9;
    sort(ends.begin(), ends.end(), [](const Walk2::End& a, const Walk2::End& c) { return a.value > c.value; });
    int kept = 0;
    for (auto& e : ends) {
      if (kept >= most || e.value < ends[0].value - 45) break;
      w->choose(e);
      const auto steps = w->steps();
      auto c = make_shared<Column>();
      const int family = e.family >= 0 ? e.family : asked;
      c->walk = true, c->low = open ? w->firstLow(e) : low0, c->square = w->started, c->family = family;
      State s = boardOf(c->low, c->square), o;
      bool ok = true;
      for (auto& x : steps) { ok = ok && step(s, x.first, x.second, o); if (!ok) break; c->m.push_back({x.first, x.second}), s = o; if (!(dance >> x.second & 1)) ok = visit(c->v, x.second); }
      if (!ok) { badWalks++; continue; }
      c->parts = c->m.size();
      const u64 counts = F->list[family].breaks ? ~0ULL : dance;
      const u64 key = mixKey(hashHeights(s.z), s.pos + 64 * w->first + 4096 * family, mixKey(s.b0 & counts, s.b1 & counts));
      auto it = dances.find(key);
      if (it == dances.end()) {
        struct Done { double best = 0; int first; vector<pair<int, int>> steps() { return {}; } } done;
        done.first = w->first;
        vector<Move> m, levels;
        const double t1 = seconds();
        const int T = playExact(done, *F, s, family, m, 64);
        danceSeconds += seconds() - t1, dancesPlayed++;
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
  double danceSeconds = 0;
  long dancesPlayed = 0;
  int walksKept = 50;   // of every search; each new one has its dance played by the real rules, which takes longer than a narrow beam
  long badWalks = 0, goodWalks = 0;
  double findWalks(const Duals& d, const Node& n, int width, float noise) {
    const double t = seconds();
    double top = -1e9;
    boundWorth = -1e9;
    guideOf = nullptr;
    if (only >= (int)endings.size()) only = -1;
    vector<pair<int, int>> jobs;   // family, the number of its group among those without hops
    if (oneHop >= 0) jobs.push_back({oneHop, -1});
    else {
      for (int nf = 0; nf < (int)endings.size(); nf++) if (only < 0 || nf == only) jobs.push_back({endings[nf][0], nf});
      for (int k = 0; k < hopJobs && !hopList.empty(); k++) jobs.push_back({hopList[(size_t)(pow(uniform01(r), 2) * hopList.size())], -1});   // rather one of the first
    }
    for (auto& [family, nf] : jobs) {
      vector<Walk2::End> ends;
      walkRuns++;
      if (nf >= 0) w->alsoEnds = endings[nf];
      w->seeds.clear();
      if (seedCount && nf >= 0) for (int i : bestOf(true, d, n, &endings[nf])) {
        const Column& c = *pool[i];
        Walk2::Seed x;
        x.start = c.square;
        for (int k = 0; k < c.parts; k++) x.steps.push_back({c.m[k].w, c.m[k].q});
        w->seeds.push_back(move(x));
      }
      if (openWalk(d, n, family)) {
        w->allEnds = &ends, w->noise = noise;
        if (boundRounds) lead();
        if (w->run(width, rng(r), 1) > -1e8 && w->playable) { const double v = takeWalks(d, n, family, ends, true, 0, walksKept); if (boundRounds && !ends.empty() && v > -1e8) boundWorth = max(boundWorth, lastBound + v - ends[0].value); if (v > top) { top = v; if (nf >= 0) bestFamily = nf; } }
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
    if (families.empty() && hopList.empty()) return;
    const int group = endings.empty() ? -1 : rng(r) % 3 && bestFamily < (int)endings.size() ? bestFamily : (int)(rng(r) % endings.size());
    int family = group < 0 ? -1 : endings[group][0];
    const Families::Family::Pass* pass = nullptr;
    if (!hopList.empty() && (family < 0 || rng(r) % 3 == 0)) { family = hopList[(size_t)(pow(uniform01(r), 2) * hopList.size())]; if (!(pass = passFor(family, s.z))) return; }
    walkRuns++;
    if (F->list[family].m == 31) vis[G8] = min(vis[G8], 1);
    if (!pass) w->alsoEnds = endings[group];
    w->caps.clear();
    for (auto& x : n.caps[1]) w->caps.push_back({x.squares, x.most});
    w->net = plain, w->allEnds = &ends, w->within = 45;
    if (w->setup(*F, family, s.z, p->up, p->low, way.square, vis, 0, 900, pass) && w->run(width, rng(r), 1) > -1e8 && w->playable) takeWalks(d, n, family, ends, false, way.low, 25);
    closeWalk();
    walkSeconds += seconds() - t, givenSeconds += seconds() - t;
  }
  // the same question to all networks, with wide beams
  void askAll(const Duals& d, const Node& n, int ways, int walks, float noise, bool first = false) {
    checks++;
    const double t0 = seconds();
    struct Clock { double t, &sum; int &a, &b, &c; ~Clock() { sum += seconds() - t, a = b = c = -1; } } clock{t0, checkSeconds, netWay, netWalk, oneHop};
    const double way = first ? 1e9 : bestWay(d, n) + 1, walk = first ? 1e9 : bestWalk(d, n) + 1;   // first: a look at a new pattern, everything is asked
    for (netWay = 0; netWay < (int)lines.size(); netWay++) if (findWays(d, n, WAY_CHECK * ways, noise) > way) return;
    for (netWalk = 0; netWalk < (int)nets.size(); netWalk++) if (findWalks(d, n, WALK_CHECK * walks, noise) > walk) return;
    netWay = netWalk = -1;
    const double t1 = seconds();
    for (size_t i = 0; i < hopList.size(); i++) if (oneHop = hopList[i]; findWalks(d, n, WALK_CHECK, noise) > walk) { hopSeconds += seconds() - t1; return; }
    hopSeconds += seconds() - t1;
    if (!hopRest.empty()) {
      const double top = bestWalk(d, n);
      for (int i = 0; i < 16; i++) {
        const int k = oneHop = hopRest[rng(r) % hopRest.size()];
        hopRuns++;
        if (findWalks(d, n, 80, 0) < top - 4) continue;   // as good as the best: from now on it is one of the first
        hopHits++;
        lock_guard<mutex> g(p->mu);
        for (auto& x : p->hops) if (x.second == k) x.first = min(x.first, p->hops[0].first + 1);
        stable_sort(p->hops.begin(), p->hops.end());
        readHops();
      }
    }
    oneHop = -1;
  }
  static constexpr size_t HOPS_FIRST = 24, HOPS_ALL = 400;
  void readHops() {
    hopList.clear(), hopRest.clear();
    for (size_t i = 0; i < p->hops.size(); i++) (i < HOPS_FIRST ? hopList : hopRest).push_back(p->hops[i].second);
  }
  // the first of the two checks: one network, moderate beams, every dance with hops of the list once
  void quickCheck(const Duals& d, const Node& n) {
    quickChecks++;
    const double t = seconds(), way = bestWay(d, n) + 1, walk = bestWalk(d, n) + 1;
    struct Clock { double t, &sum; int &a, &b; ~Clock() { sum += seconds() - t, a = b = -1; } } clock{t, quickSeconds, netWalk, oneHop};
    // any improvement is enough: the linear program goes on with it
    if (findWays(d, n, 2 * WAY_CHECK, 1) > way) return;
    for (netWalk = 0; netWalk < (int)nets.size(); netWalk++) if (findWalks(d, n, WALK_CHECK, 1) > walk) return;
    netWalk = -1;
    for (size_t i = 0; i < hopList.size(); i++) if (oneHop = hopList[i]; findWalks(d, n, 100, 0) > walk) { rotate(hopList.begin(), hopList.begin() + i, hopList.begin() + i + 1); return; }
  }
  double bestWay(const Duals& d, const Node& n) const { double top = -1e9; for (auto& c : pool) if (!c->walk && allowed(*c, n)) top = max(top, worth(*c, d)); return top; }
  // the best walks for exactly the visits that a way leaves, for every group of endings and some dances with hops
  void judge(const Column& way, const Node& n, int width, int hops) {
    const State s = boardOf(way.low, way.square);
    Duals none;
    auto run = [&](int family, const vector<int>* group) {
      for (int q = 0; q < 64; q++) vis[q] = dance >> q & 1 ? 3 - used[q] : !q || q == 63 ? 0 : 3 - times(way.v, q);
      if (F->list[family].m == 31) vis[G8] = min(vis[G8], 1);
      const Families::Family::Pass* pass = nullptr;
      if (F->list[family].breaks && !(pass = passFor(family, s.z))) return;
      if (group) w->alsoEnds = *group;
      vector<Walk2::End> ends;
      w->net = plain, w->allEnds = &ends, w->within = 45;
      if (w->setup(*F, family, s.z, p->up, p->low, way.square, vis, 0, 900, pass) && w->run(width, rng(r), 1) > -1e8 && w->playable) takeWalks(none, n, family, ends, false, way.low, 25);
      closeWalk();
    };
    for (auto& g : endings) run(g[0], &g);
    if (hops) if (const auto it = hopsOf.find(hopKey()); it != hopsOf.end()) for (int k = 0; k < hops; k++) run(it->second[rng(r) % it->second.size()], nullptr);
  }
  long quickChecks = 0;
  double quickSeconds = 0;
  double bestWalk(const Duals& d, const Node& n) const { double top = -1e9; for (auto& c : pool) if (c->walk && allowed(*c, n)) top = max(top, worth(*c, d)); return top; }
  // Which dances with hops are worth it for this pattern? All of them once with a narrow beam at the prices of the root
  void askHops(const Duals& d, const Node& n, int width) {
    const auto it = hopsOf.find(hopKey());
    if (it == hopsOf.end()) return;
    const double top = bestWalk(d, n);
    vector<pair<double, int>> v;
    for (int k : it->second) { oneHop = k, hopRuns++; const double x = findWalks(d, n, width, 0); if (x > -1e8) v.push_back({top - x, k}); hopHits += x > top + .5; }
    oneHop = -1;
    sort(v.begin(), v.end());
    if (v.size() > HOPS_ALL) v.resize(HOPS_ALL);
    lock_guard<mutex> g(p->mu);
    p->hops = v, readHops();
    if (tell) { printf("  %s: %zu dances with hops, %zu possible (the best walk without: %.1f):", p->name.c_str(), it->second.size(), v.size(), top); for (size_t i = 0; i < v.size() && i < 8; i++) printf(" %s %s %+.1f", Families::name(F->list[v[i].second]).c_str(), nm(F->list[v[i].second].last).c_str(), -v[i].first); printf("\n"), fflush(stdout); }
  }
  double boundAt(const Duals& d, const vector<char>& closed) const {
    double way = -1e9, walk = -1e9, all = 0;
    for (size_t i = 0; i < pool.size(); i++) if (!closed[i]) { const double v = worth(*pool[i], d); double& m = pool[i]->walk ? walk : way; m = max(m, v); }
    for (int q : lp.square) all += 3 * d.mean(q);
    for (auto& [c, price] : d.cuts) all += price;
    return way < -1e8 || walk < -1e8 ? -1e9 : way + walk + all;
  }
  void close(const Node& n, vector<char>& closed) const {
    const size_t had = closed.size();
    closed.resize(pool.size());
    for (size_t i = had; i < pool.size(); i++) closed[i] = !allowed(*pool[i], n);
  }
  // ---- lessons
  struct WalkLesson {
    vector<Rival> g; float step[64][4]; array<float, 64> wait;   // wait: what a wait that settles an open group costs more
    void write(ostream& f) const {   // for plans/train_sides.py
      const int32_t head[2] = {(int32_t)g.size(), 6};
      f.write((const char*)head, 8), f.write((const char*)step, sizeof step), f.write((const char*)wait.data(), 256);
      for (auto& x : g) { uint16_t q[44]; for (int k = 0; k < 44; k++) q[k] = k < x.n ? x.row[k] : 65535; f.write((const char*)q, sizeof q), f.write((const char*)&x.known, 4), f.write((const char*)&x.weight, 4); }
    }
  };
  vector<LineBeam::Lesson> wayLessons;
  vector<WalkLesson> walkLessons;
  long wayTaught = 0, walkTaught = 0, walkKept = 0, notFollowed = 0;
  void teach(const Duals& d, const Node& n) {
    // TEACHER=WIDTH: a wide look first, so that the lesson is not just what the narrow beams have found themselves
    static const int teacher = getenv("TEACHER") ? atoi(getenv("TEACHER")) : 0;
    if (teacher) {
      findWays(d, n, teacher * 3 / 2, 0);
      if (!hopList.empty() && rng(r) % 2) oneHop = hopList[(size_t)(pow(uniform01(r), 2) * hopList.size())];   // half of the lessons are about a dance with hops
      findWalks(d, n, teacher, 0), oneHop = -1;
    }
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
          for (int q = 1; q < 63; q++) if (!(dance >> q & 1)) for (int j = 0; j < 3 - visitsLeft(whole, q) + (q == x.pos) && j < 3; j++) c += guides[0].by[j][q];
          x.sc = c, from.push_back(x);
        }
        int lost;
        static const int widths[] = {60, 100, 150, 300};
        b.run(from, widths[rng(r) % 4], aim.size() + 1, 1e9, r, 0, 60, &aim, &wayLessons, &lost);
        wayTaught++;
      }
    }
    const Families::Family::Pass* pass = nullptr;   // that the walk to learn from uses
    if (walk && walk->family >= 0 && F->list[walk->family].breaks) {
      const auto over = hopSquares(*walk);
      for (auto& x : F->list[walk->family].passes) if (x.count == (int)over.size() && equal(over.begin(), over.end(), x.q)) pass = &x;
      if (!pass) walk = nullptr;
    }
    if (walk && walk->family >= 0) {
      vector<pair<int, int>> steps;
      for (int i = 0; i < walk->parts; i++) steps.push_back({walk->m[i].w, walk->m[i].q});
      int asked = walk->family;
      for (auto& g : endings) if (count(g.begin(), g.end(), asked)) { asked = g[0], w->alsoEnds = g; break; }
      guideOf = nullptr;
      if (openWalk(d, n, asked, pass)) {
        if (boundRounds) lead();
        vector<Walk2::Pos> path;
        const int usual = w->paths;
        w->paths = 8;
        const bool can = Lab2::translate(*w, steps, walk->square, 1, path, walk->low);
        w->paths = usual;
        if (can && path.size() > 5) {
          static const int widths[] = {25, 50, 50, 100, 200};
          vector<vector<Rival>> groups;
          walkKept += Lab2::follow(*w, path, widths[rng(r) % 5], r, &groups) == 999, walkTaught++;
          for (auto& g : groups) { walkLessons.push_back({move(g), {}, {}}); memcpy(walkLessons.back().step, seen_, sizeof seen_); for (int q = 0; q < 64; q++) walkLessons.back().wait[q] = w->openOpposite >> q & 1 ? waitPrice[q] : 0; }
        } else {
          notFollowed++;
          if (getenv("WHY")) {   // on which square are the groups exchanged, and how far could the walk be followed?
            string s;
            int at = walk->square;
            for (auto& x : steps) { if (x.first > 1) s += " " + nm(at) + ":" + to_string(x.first); at = x.second; }
            string t = "at " + nm(Lab2::lostFrom ? steps[Lab2::lostFrom - 1].second : walk->square);
            { State u = boardOf(walk->low, walk->square), o; const auto group = [&](int q) { const int up2 = *max_element(u.z, u.z + 64), low2 = *min_element(u.z, u.z + 64); return u.z[q] == low2 ? "L" : up2 - low2 <= 2 && u.z[q] == up2 ? "U" : "+" + to_string(u.z[q] - low2); };
              for (int i = 0; i <= min<int>(Lab2::lostTo, steps.size() - 1); i++) { u.b0 = u.b1 = ~0ULL; if (i >= Lab2::lostFrom) t += "(" + group(u.pos) + (steps[i].first ? ",opp " + group(63 - u.pos) : "") + ") " + (steps[i].first ? "wait " + to_string(steps[i].first) + " " : "") + ">" + nm(steps[i].second); if (!::step(u, steps[i].first, steps[i].second, o)) break; u = o; } t += "(" + group(u.pos) + ")"; }
            printf("not followed: %s |%s | %zu of %d | %s | %s offset %d, stray %d\n", p->name.c_str() + 25, s.c_str(), path.size(), (int)count_if(steps.begin(), steps.end(), [](auto& x) { return x.first > 0; }), t.c_str(), dance >> steps[Lab2::lostTo].second & 1 ? "dance square," : "", path.back().offset, path.back().stray), fflush(stdout);
          }
        }
      }
      closeWalk();
    }
  }
  // SAMPLES=FILE: some of the questions that come up (prices and restrictions) are written there; BENCH=FILE measures networks and widths on them, see main
  static void writeSample(ostream& f, const string& name, Duals d, const Node& n) {
    f << name << " |";
    for (auto* v : d.parts()) for (float x : *v) f << ' ' << x;
    f << " |" << hex << ' ' << n.forceLow << ' ' << n.forceUp << ' ' << n.squares << dec;
    for (int q = 0; q < 64; q++) f << ' ' << (int)n.way[q] << ' ' << (int)n.walk[q];
    f << '\n';
  }
  vector<pair<Duals, Node>> asked;
  long kinds[5] = {};
  bool lessons = false, drill = false;   // drill: only the lessons matter; the root is worked on until the time is over
  static Duals mix(const Duals& a, const Duals& c, float t) {
    Duals d;
    for (int k = 0; k < 3; k++) for (int q = 0; q < 64; q++) d.by[k][q] = t * a.by[k][q] + (1 - t) * c.by[k][q];
    for (int q = 0; q < 64; q++) d.low[q] = t * a.low[q] + (1 - t) * c.low[q], d.at[q] = t * a.at[q] + (1 - t) * c.at[q];
    for (auto* from : {&a, &c}) for (auto& [x, price] : from->cuts) {
      const float part = price * (from == &a ? t : 1 - t);
      auto it = find_if(d.cuts.begin(), d.cuts.end(), [&](auto& y) { return y.first == x; });
      if (it != d.cuts.end()) it->second += part; else if (part > .02) d.cuts.push_back({x, part});
    }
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
      if (families.empty()) askHops(n.center, n, 60);
      findWalks(n.center, n, walkWidth, 0);
      close(n, closed);
      double bound = boundAt(n.center, closed);
      // An end at once needs a clear margin; otherwise the linear program has to say it
      static const double margin = getenv("QUICK") ? atof(getenv("QUICK")) : 100;
      for (int k = 1; k <= 2 && bound < goal() - margin && !drill && (k == 1 || bound > goal() - 400); k++) askAll(n.center, n, k == 1 ? 1 : 4, k == 1 ? 1 : 4, k == 1, true), close(n, closed), bound = boundAt(n.center, closed);
      if (bound < goal() - margin && !drill) { p->quick = true; n.bound = bound; return bound; }
      // prices of other patterns and plain ones too: what the beams find depends on the prices, and a pool that is too small makes every bound too low
      Duals even;
      for (int q : lp.square) even.setAll(q, q ? 25 : 0);
      vector<Duals> starts{n.center, n.center, n.center, even, even};
      for (auto& d : others) starts.push_back(d);
      int number = 0;
      for (auto& start : starts) {
        static const float levels[] = {.7f, 1.2f, 1.f, 1.f, .7f, 1.f, 1.f, 1.f, 1.f};
        const float level = levels[min(8, number++)];
        Duals d = start;
        for (int q = 0; q < 64; q++) { const float x = level * exp(.8f * (float)(uniform01(r) - .5)); for (auto& b2 : d.by) b2[q] *= x * exp(.3f * (float)(uniform01(r) - .5)); }
        for (int q = 0; q < 64; q++) d.low[q] += 20 * (float)(uniform01(r) - .5), d.at[q] += 20 * (float)(uniform01(r) - .5);
        findWays(d, n, wayWidth, 0), findWalks(d, n, walkWidth, 0);
      }
    }
    // the root is not given up before so many rounds
    static const int least = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 25;
    double bound = n.bound, value = 0;
    int still = 0, checked = 0;
    Duals center = n.center;
    bool hopsAsked = !first || hopsOf.empty() || (drill && !p->hops.empty() && rng(r) % 12);
    for (int round = 0; round < 150; round++) {
      if (!hopsAsked && (round == 10 || still > 1)) hopsAsked = true, askHops(center, n, 60);
      close(n, closed);
      const double t = seconds();
      lp.solve(closed), value = lp.value;
      for (int k = 0; k < 12 && takeAside(lp.duals()); k++) close(n, closed), lp.solve(closed), value = lp.value;
      for (int k = 0; k < 4 && separate(); k++) lp.solve(closed), value = lp.value;
      lpSeconds += seconds() - t;
      bound = 1e9;
      for (auto& d : seen) if (const double b2 = boundAt(d, closed); b2 < bound) bound = b2, center = d;
      const bool dead = bound < goal() && (!first || round >= least || bound < goal() - 400), same = value >= bound - 1;
      if (seconds() > until) break;
      if ((dead || same) && !drill) {
        if (checked >= 3) break;
        checked++;
        const size_t before = pool.size();
        if (!hopsAsked || (first && checked != 2 && !hopsOf.empty())) hopsAsked = true, askHops(center, n, checked == 3 ? 120 : 60);   // again, now that the prices are good
        if (checked == 1) quickCheck(center, n);
        else askAll(center, n, checked == 2 ? 2 : 6, checked == 2 ? 2 : 6, 0);
        close(n, closed);
        const double again = boundAt(center, closed);
        if (again > bound + 1) { if (dead && again >= goal()) wrong++; checked = 0; continue; }
        if (pool.size() == before) break;
        continue;
      }
      if (still > (drill ? 25 : 6)) break;
      // The columns at hand already make a mixture above the goal, so this node cannot be closed: branch as soon as the prices are reasonable
      if (!drill && n.depth > 0 && value >= goal() + 1 && (bound - value < 12 || round >= 12)) break;
      rounds++;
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
      if (tell && n.depth == 0) printf("  %s round %d: linear program %.1f, bound %.1f, at the new prices %.1f; %zu columns, best tour %d; %ld walks good, %ld bad; %zu conditions on groups of squares\n", p->name.c_str(), round, value, bound, here, pool.size(), best, goodWalks, badWalks, lp.cuts.size()), fflush(stdout);
    }
    if (first && getenv("DUMP")) {   // all columns, for experiments with other linear programs
      ofstream f(string(getenv("DUMP")) + to_string(p->number) + ".cols");
      for (size_t i = 0; i < pool.size(); i++) if (!closed[i]) {
        const auto& c = *pool[i];
        f << (c.walk ? "V " : "W ") << c.T << ' ' << hex << c.low << dec << ' ' << c.square << ' ' << worth(c, center);
        for (int q : lp.square) f << ' ' << times(c.v, q);
        f << '\n';
      }
    }
    if (first && getenv("SHOW")) {   // the mixture at the root
      vector<tuple<bool, double, const Column*>> l;
      for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > .004) l.push_back({pool[j]->walk, -lp.x[i], pool[j].get()});
      sort(l.begin(), l.end());
      for (auto& [walk, x, c] : l) {
        printf("  %s %.3f %5d at %s low %016llx visits", walk ? "walk" : "way ", -x, c->T, nm(c->square).c_str(), (unsigned long long)c->low);
        for (int q : lp.square) if (const int t = times(c->v, q)) printf(" %s%d", nm(q).c_str(), t);
        if (walk && c->family >= 0) printf(" | %s %s", Families::name(F->list[c->family]).c_str(), nm(F->list[c->family].last).c_str());
        printf("\n");
      }
      fflush(stdout);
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
      // LOST=1: where does the beam lose the best known walk?
      if (getenv("LOST") && what[1]) {
        const Column* c = what[1];
        const Duals d = seen.back();
        guideOf = nullptr;
        for (int width : {50, 100, 300, 1000, 3000}) { netWalk = 0; printf("  width %d finds %.1f;", width, findWalks(d, n, width, 0)); }
        netWalk = -1;
        printf(" the known walk has %.1f (minutes %d, price of its groups of squares %.1f)\n", worth(*c, d), c->T, d.cutCost(c->v, true));
        int asked = c->family;
        for (auto& g : endings) if (count(g.begin(), g.end(), asked)) { asked = g[0], w->alsoEnds = g; break; }
        guideOf = nullptr;
        vector<pair<int, int>> steps;
        for (int i = 0; i < c->parts; i++) steps.push_back({c->m[i].w, c->m[i].q});
        if (asked >= 0 && openWalk(d, n, asked)) {
          vector<Walk2::Pos> path;
          const int usual = w->paths;
          w->paths = 8;
          const bool can = Lab2::translate(*w, steps, c->square, 1, path, c->low);
          w->paths = usual;
          if (!can) printf("  it cannot be followed (%zu of its positions)\n", path.size());
          else {
            for (int width : {50, 100, 300, 1000, 3000}) printf("  width %d keeps it for %d of %zu positions;", width, Lab2::follow(*w, path, width, r, nullptr), path.size());
            printf("\n");
            // its score at every step next to the best and the last of a beam
            vector<vector<Rival>> g;
            Lab2::follow(*w, path, 100, r, &g);
            for (size_t l = 0; l + 1 < path.size(); l++) printf("  %zu: %s score %.0f, value %.0f, toll %.0f\n", l + 1, nm(path[l + 1].pos).c_str(), path[l + 1].score, path[l + 1].value, w->toll ? w->toll->at(l + 1, path[l + 1].v0 & ~dance, path[l + 1].v1 & ~dance) : 0);
          }
        }
        closeWalk();
        fflush(stdout);
      }
      // the known tours that this node allows and gives up
      if (bound < goal()) {
        double top2 = 0;
        for (auto& a : p->given) if (!a->walk && allowed(*a, n)) for (auto& c : p->given) if (c->walk && a->low == c->low && a->square == c->square && a->T + c->T > top2 && !clash(a->v, c->v) && allowed(*c, n)) top2 = a->T + c->T;
        if (top2 >= goal()) printf("  *** given up although there is a tour of %.0f minutes (bound %.1f, depth %d)\n", top2, bound, n.depth), fflush(stdout);
      }
    }
    static const int lessonsAt = getenv("LESSONS_AT") ? atoi(getenv("LESSONS_AT")) : 40;   // of a node, in a drill
    if (getenv("SAMPLES") && !asked.empty() && n.caps[0].empty() && n.caps[1].empty()) {
      static mutex m;
      lock_guard<mutex> g(m);
      ofstream f(getenv("SAMPLES"), ios::app);
      const auto& x = asked[rng(r) % asked.size()];
      writeSample(f, p->name, x.first, x.second);
    }
    for (auto& x : asked) if ((int)(rng(r) % asked.size()) < (drill ? lessonsAt : 12)) teach(x.first, x.second);
    // POOLLESSONS=n: n more questions for each piece of a drill, made from the columns at hand alone: random limits around a good column, the prices of the linear program for them. The best known
    // columns at such prices are good teachers, and a question costs a tenth of a second instead of a round of beams.
    static const int poolLessons = getenv("POOLLESSONS") ? atoi(getenv("POOLLESSONS")) : 0;
    if (drill && poolLessons && pool.size() > 500) {
      vector<int> good[2];
      for (int walk = 0; walk < 2; walk++) {
        double top = -1e9;
        for (auto& c : pool) if (c->walk == walk) top = max(top, worth(*c, center));
        for (int i = 0; i < (int)pool.size(); i++) if (pool[i]->walk == walk && worth(*pool[i], center) > top - 60) good[walk].push_back(i);
      }
      vector<char> shut;
      for (int k = 0; k < poolLessons && !good[0].empty() && !good[1].empty() && seconds() < until + 90; k++) {
        Node m = n;
        const int walk = rng(r) & 1;
        const Column& g = *pool[good[walk][rng(r) % good[walk].size()]];
        const double groups = pow(uniform01(r), 1.5), visits = .6 * pow(uniform01(r), 1.5);
        for (u64 t = dance; t; t &= t - 1) if (const int o = __builtin_ctzll(t); uniform01(r) < groups) (g.low >> o & 1 ? m.forceLow : m.forceUp) |= 1ULL << o;
        m.forceUp &= ~m.forceLow;
        for (int q : lp.square) if (q && uniform01(r) < visits) {
          const int v = times(g.v, q);
          int8_t &own = walk ? m.walk[q] : m.way[q], &other = walk ? m.way[q] : m.walk[q];
          if (rng(r) & 1) own = min<int>(own, v + (int)(rng(r) % 4 == 0)); else other = min<int>(other, 3 - v);
        }
        if (uniform01(r) < .45) m.squares = 1ULL << g.square;
        shut.clear(), close(m, shut);
        int left[2] = {};
        for (size_t i = 0; i < pool.size(); i++) if (!shut[i]) left[pool[i]->walk]++;
        if (min(left[0], left[1]) < 5) continue;
        lp.solve(shut);
        Duals d = lp.duals();
        bool wild = false;   // no solution with these limits: then the prices are those of the emergency columns
        for (int q : lp.square) for (auto& b2 : d.by) wild |= !(b2[q] < 100);
        if (wild) continue;
        if (uniform01(r) < .5) d = mix(d, center, .5f + .5f * (float)uniform01(r));
        if (uniform01(r) < .3) for (int q : lp.square) { const float x = exp(.4f * (float)(uniform01(r) - .5)); for (auto& b2 : d.by) b2[q] *= x; }
        teach(d, m);
      }
    }
    asked.clear();
    if (bound < goal()) return bound;
    branch(n, center, closed, children);
    return bound;
  }
  // Groups of squares for a branch. A way with more than K visits on m squares and a walk with more than 3m-1-K never fit together, but a mixture may have much of both. This looks for the
  // groups and thresholds where it has most of both (all squares together, or what a local search makes of random groups).
  struct Group { double score; u64 squares; int most; };
  vector<Group> groupsFor(const vector<pair<double, const Column*>>* part, size_t wanted, double bonus = .3) {
    vector<int> sq;
    for (int q : lp.square) if (q) sq.push_back(q);
    const int Z = sq.size(), n = part[0].size() + part[1].size(), ways = part[0].size();
    vector<vector<int8_t>> t(n, vector<int8_t>(Z));
    vector<double> x(n);
    double all[2] = {1e-9, 1e-9};
    for (int i = 0; i < n; i++) {
      const auto& [w, c] = i < ways ? part[0][i] : part[1][i - ways];
      x[i] = w, all[i >= ways] += w;
      for (int k = 0; k < Z; k++) t[i][k] = times(c->v, sq[k]);
    }
    for (int i = 0; i < n; i++) x[i] /= all[i >= ways];
    double h[2][256];
    auto judge = [&](const vector<int>& S, int m, int& most) {
      const int top = 3 * m;
      fill(h[0], h[0] + top + 2, 0.), fill(h[1], h[1] + top + 2, 0.);
      for (int i = 0; i < n; i++) h[i >= ways][S[i]] += x[i];
      for (int s = top - 1; s >= 0; s--) h[0][s] += h[0][s + 1], h[1][s] += h[1][s + 1];   // now: at least s visits
      double best = -9;
      for (int K = 0; K < top; K++) { const double p = h[0][K + 1], q = h[1][top - K]; if (p > .02 && q > .02) if (const double v = p + q - 1 + bonus * min(p, q); v > best) best = v, most = K; }
      return best;
    };
    vector<Group> found;
    set<pair<u64, int>> had;
    vector<int> S(n), S2(n);
    for (int start = 0; start < 32; start++) {
      const double share = start ? uniform01(r) : 1;
      vector<char> in(Z);
      int m = 0;
      for (int k = 0; k < Z; k++) m += in[k] = !start || uniform01(r) < share;
      if (!m) continue;
      for (int i = 0; i < n; i++) { S[i] = 0; for (int k = 0; k < Z; k++) if (in[k]) S[i] += t[i][k]; }
      int most = 0;
      double now = judge(S, m, most);
      for (int step = 0; step < 30; step++) {
        int which = -1, K = 0;
        double top = now + 1e-6;
        for (int k = 0; k < Z; k++) {
          if (in[k] && m == 1) continue;
          for (int i = 0; i < n; i++) S2[i] = in[k] ? S[i] - t[i][k] : S[i] + t[i][k];
          int K2 = 0;
          if (const double v = judge(S2, in[k] ? m - 1 : m + 1, K2); v > top) top = v, which = k, K = K2;
        }
        if (which < 0) break;
        for (int i = 0; i < n; i++) S[i] += in[which] ? -t[i][which] : t[i][which];
        m += in[which] ? -1 : 1, in[which] ^= 1, now = top, most = K;
      }
      if (now < -1) continue;
      u64 a = 0;
      for (int k = 0; k < Z; k++) if (in[k]) a |= 1ULL << sq[k];
      if (had.insert({a, most}).second) found.push_back({now, a, most});
    }
    sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.score > b.score; });
    if (found.size() > wanted) found.resize(wanted);
    return found;
  }
  // Adds conditions on groups of squares that the mixture violates; returns how many
  long cutsAdded = 0;
  int separate(double least = .04, size_t most = 10) {
    if (!cutting) return 0;
    vector<pair<double, const Column*>> part[2];
    for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > 1e-6) part[pool[j]->walk].push_back({lp.x[i], pool[j].get()});
    if (part[0].empty() || part[1].empty()) return 0;
    const auto found = groupsFor(part, most, 0);
    if ((int)(lp.cuts.size() + most) > Program::cutsMost) lp.dropCuts(pool);
    int added = 0;
    for (auto& g : found) if (g.score > least) added += lp.addCut({g.squares, g.most, 3 * PC(g.squares) - 1 - g.most}, pool);
    cutsAdded += added;
    return added;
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
    vector<tuple<double, Node, Node>> offers;
    auto offer = [&](double x, double y, auto&& change) {
      const double s = min(min(x, y), 60.) + .15 * min(max(x, y), 120.);
      if (s > most) most = s, a = n, c = n, change(a, c);
      offers.push_back({s, n, n}), change(get<1>(offers.back()), get<2>(offers.back()));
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
    static const int subsets = getenv("SUBSETS") ? atoi(getenv("SUBSETS")) : 0;   // branches on groups of squares that are tried. Not by default: the networks do not see such limits
    if (subsets && !part[0].empty() && !part[1].empty())
      for (auto& g : groupsFor(part, subsets)) {
        Node x = n, y = n;
        x.caps[0].push_back({g.squares, g.most}), y.caps[1].push_back({g.squares, 3 * PC(g.squares) - 1 - g.most});
        const double s = 60 + 15 * g.score;
        if (s > most) most = s, a = x, c = y;
        offers.push_back({s, x, y});
      }
    if (most < 0) { if (tell) printf("  nothing to branch on\n"); return; }
    // The best of these guesses are tried on the columns at hand: how much does the mixture lose on either side? (STRONG=0: only the guesses)
    static const size_t strong = getenv("STRONG") ? atoi(getenv("STRONG")) : 16;
    if (strong > 1 && offers.size() > 1) {
      const size_t k = min(strong, offers.size());
      partial_sort(offers.begin(), offers.begin() + k, offers.end(), [](auto& x, auto& y) { return get<0>(x) > get<0>(y); });
      const double t = seconds();
      vector<int> some;   // the best columns are enough for this
      vector<char> away(pool.size(), 1);
      for (auto& l : list) for (size_t i = 0; i < l.size() && i < 1200; i++) some.push_back(l[i].second), away[l[i].second] = 0;
      for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > 1e-6 && away[j]) away[j] = 0, some.push_back(j);
      lp.solve(away, &some);
      const double value = lp.value;
      most = -1;
      for (size_t i = 0; i < k; i++) {
        double loss[2];
        for (int side = 0; side < 2; side++) {
          const Node& x = side ? get<2>(offers[i]) : get<1>(offers[i]);
          vector<char> shut = away;
          vector<int> in;
          for (int j : some) if (allowed(*pool[j], x)) in.push_back(j); else shut[j] = 1;
          lp.solve(shut, &in, 250), loss[side] = max(0., value - lp.value);
        }
        const double s = min(min(loss[0], loss[1]), 60.) + .15 * min(max(loss[0], loss[1]), 120.) + .02 * get<0>(offers[i]);
        if (s > most) most = s, a = get<1>(offers[i]), c = get<2>(offers[i]);
      }
      branchSeconds += seconds() - t;
    }
    if (tell) {
      const int w = a.caps[0].size() > n.caps[0].size() ? 1 : a.squares != n.squares ? 2 : a.forceLow != n.forceLow ? 3 : 4;
      kinds[w]++;
      if (w == 1) printf("  branch: ways at most %d visits on %d squares, or walks at most %d; mixture %.1f\n", a.caps[0].back().most, PC(a.caps[0].back().squares), c.caps[1].back().most, lp.value);
      if (kinds[0]++ % 10 == 9) printf("  branches: %ld on groups of squares, %ld meeting square, %ld group of a dance square, %ld visits of one square\n", kinds[1], kinds[2], kinds[3], kinds[4]);
    }
    a.depth = c.depth = n.depth + 1, a.center = c.center = d, a.bound = c.bound = n.bound;
    children = {a, c};
  }
  // A dive (DIVE=1): rounds the mixture of the linear program to one board and one split of the visits, step by step. For every step it tries some decisions on the columns at hand and takes one
  // that costs little, with some luck. No proof: it looks for tours. Returns the number of steps it got down.
  long diveSteps = 0, diveBoards = 0;   // boards: dives that came down to one board
  double diveTop = 0;                   // highest mixture on one board
  int dive(Node n, double until) {
    vector<char> closed;
    double value = 0;
    int fails = 0, steps = 0;
    Duals d = n.center;
    auto fresh2 = [&](const Node& x) { closed.clear(), close(x, closed); };
    // rounds of new columns, until the mixture is good again or there is no hope for that
    auto generate = [&](const Node& x, int least, int most) {
      for (int k = 0; k < most; k++) {
        lp.solve(closed), value = lp.value;
        if (seconds() > until || (k >= least && value >= best + 3)) return;
        const Duals now = mix(lp.duals(), d, k & 1 ? .5f : .75f);
        only = rng(r) % 3 ? bestFamily : -1;
        findWays(now, x, wayWidth, k > 3), findWalks(now, x, walkWidth, k > 3);
        only = -1;
        vector<int> ids;
        for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > .02 && !pool[j]->walk) ids.push_back(j);
        for (int t = 0; t < 2 && !ids.empty(); t++) { const Col c = pool[ids[rng(r) % ids.size()]]; walksFor(*c, now, x, walkWidth, rng(r) % 3); }
        d = now, close(x, closed);
        if (k >= 2 && boundAt(now, closed) < best + 1) break;
      }
      lp.solve(closed), value = lp.value;
    };
    fresh2(n), generate(n, 4, 8);
    vector<Node> back;   // where to go if this way ends
    for (int step = 0; step < 90 && seconds() < until; step++) {
      if (value < best + 1) {   // nothing longer here
        if (back.empty() || ++fails > 5) break;
        n = back.back(), back.pop_back(), fresh2(n), generate(n, 2, 6);
        continue;
      }
      steps++;
      vector<pair<double, const Column*>> part[2];
      double all[2] = {1e-9, 1e-9};
      for (int i = 0; i < lp.rows; i++) if (const int j = lp.basis[i] - lp.fixedColumns; j >= 0 && lp.x[i] > 1e-6) part[pool[j]->walk].push_back({lp.x[i], pool[j].get()}), all[pool[j]->walk] += lp.x[i];
      if (part[0].empty() || part[1].empty()) { value = 0; continue; }
      vector<pair<Node, Node>> choice;   // a decision and its opposite
      int undecided = 0;
      vector<pair<double, int>> open;
      for (int o : lp.dancer) if (!((n.forceLow | n.forceUp) >> o & 1)) {
        double low[2] = {};
        for (int g = 0; g < 2; g++) for (auto& [x, y] : part[g]) low[g] += x * (y->low >> o & 1) / all[g];
        const double m = (low[0] + low[1]) / 2;
        if (m < .02) n.forceUp |= 1ULL << o;
        else if (m > .98) n.forceLow |= 1ULL << o;
        else open.push_back({-fabs(m - .5) + .5 * uniform01(r), o}), undecided++;
      }
      sort(open.begin(), open.end());
      for (size_t i = 0; i < open.size() && i < 5; i++) { Node a = n, c = n; a.forceLow |= 1ULL << open[i].second, c.forceUp |= 1ULL << open[i].second; choice.push_back({a, c}), choice.push_back({c, a}); }
      if (PC(n.squares) > 1) {
        double here[64] = {};
        for (int g = 0; g < 2; g++) for (auto& [x, y] : part[g]) here[y->square] += x / all[g] / 2;
        for (int q = 1; q < 63; q++) if (here[q] > .15 && n.squares >> q & 1) { Node a = n, c = n; a.squares = 1ULL << q, c.squares &= ~(1ULL << q); choice.push_back({a, c}); if (here[q] < .85) choice.push_back({c, a}); }
      }
      vector<tuple<double, int, int>> tight;   // visits that both halves want
      for (int q : lp.square) for (int k = 0; k < 3; k++) {
        if (n.way[q] <= k || n.walk[q] <= 2 - k) continue;
        double more = 0, rich = 0;
        for (auto& [x, y] : part[0]) more += x / all[0] * (times(y->v, q) > k);
        for (auto& [x, y] : part[1]) rich += x / all[1] * (times(y->v, q) > 2 - k);
        if (min(more, rich) > .01) tight.push_back({-min(more, rich) * (.4 + uniform01(r)), q, k});
      }
      sort(tight.begin(), tight.end());
      for (size_t i = 0; i < tight.size() && i < 5; i++) { const auto [v, q, k] = tight[i]; Node a = n, c = n; a.way[q] = min<int>(a.way[q], k), c.walk[q] = min<int>(c.walk[q], 2 - k); choice.push_back({a, c}), choice.push_back({c, a}); }
      const bool one = !undecided && PC(n.squares) == 1;
      if (one) diveTop = max(diveTop, value);
      if (choice.empty()) { diveBoards += one; break; }   // whole: the pair has been tried already
      vector<pair<double, int>> worthOf;
      for (int i = 0; i < (int)choice.size(); i++) { fresh2(choice[i].first), lp.solve(closed); worthOf.push_back({-lp.value - 4 * uniform01(r), i}); }
      sort(worthOf.begin(), worthOf.end());
      const auto& [take, other] = choice[worthOf[0].second];
      back.push_back(other);
      n = take, fresh2(n), generate(n, one ? 2 : 1, 7);
    }
    diveSteps += steps;
    n.center = d;
    return steps;
  }
};
thread_local vector<pair<float, int>> Solver::order;
#include "fitter.h"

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
  numberShapes(climbs);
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
    if (at[63] == up) s += " h8";
    if (used != usual) { s += " u:"; for (int q = 0; q < 64; q++) for (int k = 0; k < used[q]; k++) s += (s.back() == ':' ? "" : ",") + nm(q); }
    return s;
  };
  const int hopBreaks = getenv("HOPS") ? atoi(getenv("HOPS")) : 0;
  auto boardName = [](u64 l, int q) { char t[40]; snprintf(t, sizeof t, " b:%llx:%s", (unsigned long long)l, nm(q).c_str()); return string(t); };
  auto addPattern = [&](const int16_t* at, int up, int low, u64 dance, const Used& used, const string& board = "") {
    // With the groups two levels apart a point usually hangs between them (the one opposite the last wait). Every tour that passes such a board stands one level apart after its next wait.
    if (up - low != 1) return;
    if (PC(dance) != 30 || (!hopBreaks && F.find(dance, 61, 0, 0) + F.find(dance, 45, 0, 0) + F.find(dance, 52, 0, 0) < -2)) return;
    for (int q = 0; q < 64; q++) if (used[q] && !(dance >> q & 1)) return;
    const string n = nameOf(at, up, low, dance, used) + board;
    if (!names.insert(n).second) return;
    auto p = make_unique<Pattern>();
    memcpy(p->at, at, sizeof p->at), p->dance = dance, p->used = used, p->up = up, p->low = low, p->name = n, p->number = patterns.size();
    if (board.compare(0, 3, " m:") == 0) p->meet = (board[4] - '1') * 8 + board[3] - 'a';
    else if (!board.empty()) { const size_t c = board.rfind(':'); p->fixed = true, p->boardLow = strtoull(board.c_str() + 3, nullptr, 16), p->boardAt = (board[c + 2] - '1') * 8 + board[c + 1] - 'a'; }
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
    int h8 = low;
    while (ss >> x) {
      if (x.substr(0, 2) == "b:" || x.substr(0, 2) == "m:") continue;
      if (x == "h8") h8 = up;
      else if (x.substr(0, 2) == "u:") { used.fill(0); stringstream s2(x.substr(2)); for (string q; getline(s2, q, ',');) used[(q[1] - '1') * 8 + q[0] - 'a']++; }
      else dance = strtoull(x.c_str(), nullptr, 16);
    }
    for (int q = 0; q < 64; q++) at[q] = dance >> q & 1 ? 0 : q == 63 ? h8 : levels[s0.z[q]] == 'U' ? up : low;
    const auto alone = singles(dance, used);
    for (size_t i = 0; i < alone.size() && i < single.size(); i++) at[alone[i]] = single[i] == 'U' ? up : low;   // others go with their level
    return true;
  };
  auto addNamed = [&](const string& n) { int16_t at[64]; int up, low; u64 d; Used used; const size_t b = min(n.find(" b:"), n.find(" m:")); if (parsePattern(n, at, up, low, d, used)) addPattern(at, up, low, d, used, b == string::npos ? "" : n.substr(b)); };
  const int spread = getenv("SPREAD") ? atoi(getenv("SPREAD")) : 0;
  const double spreadFrom = getenv("SPREADFROM") ? atof(getenv("SPREADFROM")) : cut - 20;
  // SPREAD=1 or 2: a pattern with a bound of at least SPREADFROM gets its neighbours looked at too: so many levels (or single points) in the other group
  auto spreadOut = [&](const string& name) {
    if (name.find(" b:") != string::npos || name.find(" m:") != string::npos) return;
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
  if (getenv("PATTERNS") || getenv("PATTERNSFILE")) {   // names, separated by semicolons; the file is for more than the environment can hold
    vector<string> given;
    { stringstream ss(getenv("PATTERNS") ? getenv("PATTERNS") : ""); for (string x; getline(ss, x, ';');) if (x.size() > 20) given.push_back(x); }
    if (getenv("PATTERNSFILE")) { ifstream f(getenv("PATTERNSFILE")); for (string l; getline(f, l);) { stringstream ss(l); for (string x; getline(ss, x, ';');) if (x.size() > 20) given.push_back(x); } }
    for (auto& x : given) addNamed(x);
    auto first3 = [](const string& x) { stringstream ss(x); string a, b2, c; ss >> a >> b2 >> c; return a + " " + b2 + " " + c; };
    if (getenv("SETS")) { ifstream f(getenv("SETS")); for (string l; getline(f, l);) for (auto& x : given) addNamed(first3(x) + " " + l.substr(0, 16)); }
    if (getenv("USED")) { stringstream ss(getenv("USED")); for (string u; getline(ss, u, ';');) for (auto& x : given) addNamed(x + " u:" + u); }
  }
  if (getenv("MEET")) {   // every pattern once for each meeting square
    vector<string> all;
    for (auto& p : patterns) all.push_back(p->name);
    patterns.clear();
    for (auto& x : all) for (int q = 1; q < 63; q++) { stringstream ss(x); string a, b2, c, w; ss >> a >> b2 >> c; u64 dance = USUAL; while (ss >> w) if (w[1] != ':' && w != "h8" && w[0] != 'u') dance = strtoull(w.c_str(), nullptr, 16); if (!(dance >> q & 1)) addNamed(x + " m:" + nm(q)); }
  }
  printf("%zu patterns, %zu climbs\n", patterns.size(), climbs.size()), fflush(stdout);
  auto prepareHops = [&] {   // dances with hops for the sets of all patterns
    if (!hopBreaks) return;
    set<tuple<u64, int, int>> sets;
    for (auto& p : patterns) for (int l : {61, 47, 52, 45, 0, 38, 18, 20, G8}) for (int b = 1; b <= hopBreaks; b++) if (p->at[63] != p->up) { if (l != G8) sets.insert({p->dance, l, b}); } else if (l == G8) sets.insert({p->dance | 1ULL << G8, l, b});
    F.addBreaks({sets.begin(), sets.end()}, threads);
    for (int k = 0; k < (int)F.list.size(); k++) if (const auto& f = F.list[k]; f.breaks && f.pairA < 0 && f.m == 30 + f.lastUp) Solver::hopsOf[f.squares].push_back(k);
    for (auto& x : Solver::hopsOf) printf("%016llx: %zu dances with hops\n", x.first, x.second.size());
    fflush(stdout);
  };
  if (!getenv("SCAN")) prepareHops();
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
            if (two) {
              const string name = nameOf(n.z, up, low, dance, usual);
              u64 l = 0;
              for (u64 t = dance; t; t &= t - 1) if (n.z[__builtin_ctzll(t)] == low) l |= t & -t;
              for (auto& x : {name, name + boardName(l, u.pos), name + " m:" + nm(u.pos)}) if (const auto it = number.find(x); it != number.end() && by[it->second].size() < 600) by[it->second].push_back({m, L});
            }
          }
          u = n, u.b0 = u.b1 = ~0ULL;
        }
      }
    }
    for (auto& p : patterns) if (!by[p->number].empty()) {
      s.begin(p.get());
      for (auto& [m, L] : by[p->number]) { Column a, c; if (s.split(m, L, a, c)) for (auto* x : {&a, &c}) if (p->known.emplace(x->key(), (int)p->columns.size()).second) p->columns.push_back(make_shared<Column>(*x)), halves++; }
      p->given = p->columns;
      if (getenv("CHECK")) p->columns.clear(), p->known.clear(), p->places.clear();
    }
    printf("%d tours read, %d different halves\n", rowsRead, halves), fflush(stdout);
  }
  // prices of earlier runs
  mutex mu;
  map<string, Duals> prices;
  auto readDuals = [&](const string& fn) { ifstream f(fn); for (string l; getline(f, l);) { const size_t bar = l.find('|'); stringstream ss(l); string name; Duals d; if (bar != string::npos) name = l.substr(0, bar - 1), ss.str(l.substr(bar + 1)); else { string a, b2, c; ss >> a >> b2 >> c, name = a + " " + b2 + " " + c; } vector<float> x; for (float y; ss >> y;) x.push_back(y); if (x.size() == 192) for (int q = 0; q < 64; q++) d.setAll(q, x[q]), d.low[q] = x[64 + q], d.at[q] = x[128 + q]; else if (x.size() == 320) { int i = 0; for (auto* v : d.parts()) for (float& y : *v) y = x[i++]; } else continue; prices[name] = d; } };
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
    int h = 0;
    while (x >> w) if (w[0] == 'u') c = w; else if (w == "h8") h++; else if (w[1] == ':') continue; else d = strtoull(w.c_str(), nullptr, 16);
    while (y >> w) if (w[0] == 'u') f = w; else if (w == "h8") h--; else if (w[1] == ':') continue; else e = strtoull(w.c_str(), nullptr, 16);
    return n + 2 * PC(d ^ e) + 2 * (c != f) + 3 * abs(h);
  };
  // JUDGE=WIDTH[,WIDTH..]: the best walks for real ways (those in STORE for each pattern, MANY of them by chance), with only the visits that they leave: how much do wide beams find that narrow ones miss?
  // OUT.judge: minutes for every width, visits left, pattern, way. HOPLISTS=n: n dances with hops for each way too
  if (getenv("JUDGE")) {
    vector<int> widths;
    { stringstream ss(getenv("JUDGE")); for (string x; getline(ss, x, ',');) widths.push_back(atoi(x.c_str())); }
    const int many = getenv("MANY") ? atoi(getenv("MANY")) : 200, hopsToo = getenv("HOPLISTS") ? atoi(getenv("HOPLISTS")) : 0;
    const char* dir = getenv("STORE");
    struct Item { Pattern* p; Col way; vector<int> T; };
    vector<Item> items;
    u64 r = getenv("SEED") ? atoi(getenv("SEED")) * 7919ULL + 5 : 5;
    for (int i = 0; i < 9; i++) rng(r);
    Solver s0b;
    s0b.F = &F;
    for (auto& p : patterns) {
      string name = p->name;
      for (char& c : name) if (c == ' ' || c == '/' || c == ':' || c == ',') c = '_';
      ifstream f(string(dir) + "/" + name + ".txt");
      vector<Col> l;
      for (string row; getline(f, row);) {
        if (row[0] != 'W') continue;
        auto c = make_shared<Column>();
        stringstream ss(row);
        string kind, bar, moves;
        if (!(ss >> kind >> c->T >> hex >> c->low >> dec >> c->square >> c->parts >> c->wait >> c->family >> bar)) continue;
        getline(ss, moves), c->m = parseMoves(moves.substr(1));
        bool ok = !c->m.empty() && visit(c->v, 0);
        for (auto& x : c->m) if (x.q != 63 && !(p->dance >> x.q & 1)) ok = ok && visit(c->v, x.q);
        if (ok) l.push_back(c);
      }
      for (size_t i = 0; i < l.size() && (int)i < many; i++) { swap(l[i], l[i + rng(r) % (l.size() - i)]); items.push_back({p.get(), l[i], {}}); }
    }
    printf("%zu ways of %zu patterns\n", items.size(), patterns.size()), fflush(stdout);
    atomic<size_t> next{0};
    atomic<int> bestT{cut - 1};
    mutex mu2;
    ofstream f(out + ".judge");
    vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
      auto s = make_unique<Solver>();
      s->F = &F, s->r = 99 + t, s->plain = nets[0].get();
      for (int i = 0; i < 9; i++) rng(s->r);
      Pattern* at = nullptr;
      for (size_t i; (i = next++) < items.size();) {
        Item& x = items[i];
        if (at != x.p) s->begin(at = x.p);
        Node n;
        memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~0ULL;
        for (int w : widths) {
          s->load(n), s->best = 0, s->bestTour.clear();
          s->add(x.way, false);
          s->judge(*x.way, n, w, hopsToo);
          x.T.push_back(s->best);
          if (s->best > bestT) {
            lock_guard<mutex> g(mu2);
            if (s->best > bestT) { bestT = s->best; printf("*** %d minutes (width %d): %s\n", s->best, w, movesText(s->bestTour).c_str()), fflush(stdout); ofstream(out + ".legal", ios::app) << s->best << '\t' << movesText(s->bestTour) << '\n'; }
          }
        }
        lock_guard<mutex> g(mu2);
        for (int T : x.T) f << T << '\t';
        f << 96 - PC(x.way->v.a & ~1ULL) - PC(x.way->v.b & ~1ULL) - PC(x.way->v.c & ~1ULL) << '\t' << x.p->name << '\t' << movesText(x.way->m) << " +" << x.way->wait << '\n';
        if (i % 500 == 499) f.flush(), printf("%zu ways, best %d\n", i + 1, (int)bestT), fflush(stdout);
      }
    });
    for (auto& x : th) x.join();
    const int W = widths.size();
    for (int k = 0; k < W; k++) {
      double sum = 0, top = 0; int n = 0, none = 0, more = 0;
      for (auto& x : items) { const int b2 = *max_element(x.T.begin(), x.T.end()); if (!b2) continue; n++; top = max<double>(top, x.T[k]); if (!x.T[k]) { none++; continue; } sum += b2 - x.T[k], more += b2 > x.T[k] + 3; }
      printf("width %6d: %.1f minutes behind the best on average (%d of %d more than 3 minutes, %d without a walk), best tour %.0f\n", widths[k], sum / max(1, n - none), more, n, none, top);
    }
    return 0;
  }
  // BENCH=FILE: how good are the beams at these questions? For each network and width: minutes behind the best answer that any of them gives
  if (getenv("BENCH")) {
    vector<tuple<string, Duals, Node>> list;
    ifstream f(getenv("BENCH"));
    for (string l; getline(f, l);) {
      const size_t a = l.find(" |"), c = l.rfind(" |");
      if (a == string::npos || c == a) continue;
      tuple<string, Duals, Node> x;
      get<0>(x) = l.substr(0, a);
      stringstream s1(l.substr(a + 2, c - a - 2)), s2(l.substr(c + 2));
      bool ok = true;
      for (auto* v : get<1>(x).parts()) for (float& y : *v) ok = ok && (s1 >> y);
      Node& n = get<2>(x);
      ok = ok && (s2 >> hex >> n.forceLow >> n.forceUp >> n.squares >> dec);
      for (int q = 0; q < 64 && ok; q++) { int u, v; ok = (bool)(s2 >> u >> v); n.way[q] = u, n.walk[q] = v; }
      if (getenv("UNIFORM")) for (int q = 0; q < 64; q++) get<1>(x).setAll(q, get<1>(x).mean(q));   // the same price for all visits of a square
      if (ok) list.push_back(x), addNamed(get<0>(x));
    }
    map<string, Pattern*> of;
    for (auto& p : patterns) of[p->name] = p.get();
    printf("%zu questions about %zu patterns\n", list.size(), patterns.size()), fflush(stdout);
    vector<int> widths;
    { stringstream ss(getenv("BENCHWIDTHS") ? getenv("BENCHWIDTHS") : "100,300,1000,5000"); for (string x; getline(ss, x, ',');) widths.push_back(atoi(x.c_str())); }
    // BENCHBEST=FILE: the best answers of all runs so far (way, walk for each question); read before and written after. Without it every run is measured against itself.
    const string bestFile = getenv("BENCHBEST") ? getenv("BENCHBEST") : "";
    vector<array<double, 2>> best(list.size(), {-1e9, -1e9});
    { ifstream g(bestFile); for (auto& x : best) if (!(g >> x[0] >> x[1])) break; }
    const int W = widths.size(), K1 = lines.size() * W, K2 = (nets.size() - 1) * W;
    vector<vector<double>> way(list.size(), vector<double>(K1, -1e9)), walk(list.size(), vector<double>(K2, -1e9));
    atomic<int> next{0};
    vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
      auto s = make_unique<Solver>();
      for (auto& l : lines) s->lines.push_back(l.get());
      s->F = &F, s->r = 77 + t, s->plain = nets[0].get();
      for (size_t i = 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
      for (int i; (i = next++) < (int)list.size();) {
        auto& [name, d, n] = list[i];
        s->begin(of[name]);
        for (int k = 0; k < K1; k++) { s->load(n); s->netWay = k / W; way[i][k] = s->findWays(d, n, widths[k % W], 0); }
        for (int k = 0; k < K2; k++) { s->load(n); s->netWalk = k / W; walk[i][k] = s->findWalks(d, n, widths[k % W], 0); }
      }
    });
    for (auto& x : th) x.join();
    if (getenv("BOUND")) {   // BOUND=ROUNDS: the bound of walkbound.h for these questions, and searches led by it
      const int rounds = atoi(getenv("BOUND"));
      vector<float> shares;
      { stringstream ss(getenv("SHARES") ? getenv("SHARES") : "1,.7,.5,.35"); for (string x; getline(ss, x, ',');) shares.push_back(atof(x.c_str())); }
      vector<vector<double>> led(list.size(), vector<double>(shares.size() * W, -1e9));
      vector<double> bound(list.size(), -1e9);
      double sec = 0, sec2 = 0;
      long runs = 0;
      next = 0;
      mutex mu3;
      vector<thread> th2;
      for (int t = 0; t < threads; t++) th2.emplace_back([&, t] {
        auto s = make_unique<Solver>();
        for (auto& l : lines) s->lines.push_back(l.get());
        s->F = &F, s->r = 77 + t, s->plain = nets[0].get();
        for (size_t i = 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
        for (int i; (i = next++) < (int)list.size();) {
          auto& [name, d, n] = list[i];
          s->begin(of[name]);
          for (int k = 0; k < (int)led[i].size(); k++) {
            s->load(n), s->netWalk = 0, s->boundRounds = rounds, s->guideShare = shares[k / W];
            const double t0 = seconds(), b0 = s->boundSeconds;
            led[i][k] = s->findWalks(d, n, widths[k % W], 0);
            lock_guard<mutex> g(mu3);
            sec += s->boundSeconds - b0, sec2 += seconds() - t0 - (s->boundSeconds - b0), runs++;
            if (s->boundWorth > -1e8) bound[i] = bound[i] < -1e8 ? s->boundWorth : min(bound[i], s->boundWorth);
          }
        }
      });
      for (auto& x : th2) x.join();
      vector<double> gap;
      for (size_t i = 0; i < list.size(); i++) { double top = best[i][1]; for (double x : walk[i]) top = max(top, x); for (double x : led[i]) top = max(top, x); best[i][1] = max(best[i][1], top); if (bound[i] > -1e8) gap.push_back(bound[i] - top); }
      sort(gap.begin(), gap.end());
      if (!gap.empty()) { double sum = 0; for (double x : gap) sum += x; printf("bound after %d rounds: %.1f minutes above the best known walk on average (least %.1f, median %.1f, most %.1f), %.0f ms each; the searches %.0f ms\n", rounds, sum / gap.size(), gap[0], gap[gap.size() / 2], gap.back(), 1000 * sec / runs, 1000 * sec2 / runs); }
      for (int k = 0; k < (int)shares.size() * W; k++) { double sum = 0; int good = 0; for (size_t i = 0; i < list.size(); i++) { const double g = min(300., best[i][1] - led[i][k]); sum += g, good += g <= 3; } printf("  led by the bound (share %.1f), width %4d: %6.1f  (%3.0f%%)\n", shares[k / W], widths[k % W], sum / list.size(), 100. * good / list.size()); }
    }
    for (int kind = 0; kind < 2; kind++) {
      auto& v = kind ? walk : way;
      const int K = kind ? K2 : K1;
      printf("%s: minutes behind the best answer (share of questions within 3 minutes of it; none found)\n", kind ? "walks" : "ways");
      for (int k = 0; k < K; k++) {
        double sum = 0; int good = 0, none = 0, all = 0;
        for (size_t i = 0; i < v.size(); i++) { auto& x = v[i]; const double top = best[i][kind] = max(best[i][kind], *max_element(x.begin(), x.end())); if (top < -1e8) continue; all++; const double gap = min(300., top - x[k]); sum += gap, good += gap <= 3, none += x[k] < -1e8; }
        printf("  network %d, width %4d: %6.1f  (%3.0f%%; %d of %d)\n", k / W, widths[k % W], sum / max(1, all), 100. * good / max(1, all), none, all);
      }
    }
    if (!bestFile.empty()) { ofstream g(bestFile); g << fixed << setprecision(2); for (auto& x : best) g << x[0] << ' ' << x[1] << '\n'; }
    return 0;
  }
  // WALKLAB=test or WALKLAB=NAME (lessons, NAME.walks): the walk search for open groups on tours of every kind (rows with 5 columns in the files BOARDS), with prices and conditions of every kind
  // (LIBRARY=FILE,..: prices of linear programs). TEACHER: width of the beam that looks for something better than the known walk; LABWIDTHS: widths of the test; CASES. One board in 20 is only for tests.
  // The networks before this had learned from the linear programs of a few patterns, and knew nothing else.
  if (const char* lab = getenv("WALKLAB")) {
    const bool test = string(lab) == "test";
    vector<Duals> library;
    { stringstream ss(getenv("LIBRARY") ? getenv("LIBRARY") : ""); for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) {
        const size_t bar = l.rfind('|');
        if (bar == string::npos) continue;
        stringstream s2(l.substr(bar + 1));
        vector<float> x;
        for (float y; s2 >> y;) x.push_back(y);
        Duals d;
        if (x.size() == 64) for (int q = 0; q < 64; q++) d.setAll(q, x[q]);
        else if (x.size() == 192) for (int q = 0; q < 64; q++) d.setAll(q, x[q]), d.low[q] = x[64 + q], d.at[q] = x[128 + q];
        else if (x.size() == 320) { int i = 0; for (auto* v : d.parts()) for (float& y : *v) y = x[i++]; }
        else continue;
        library.push_back(d);
      } } }
    struct Tour { vector<Move> m; int L, kind; u64 dance; int16_t at[64]; int up, low; Used used; };
    vector<Tour> tours;
    vector<int> of[3];
    unordered_set<u64> seen;
    for (int i = 8; i < argc; i++) {
      ifstream f(argv[i]);
      for (string row; getline(f, row);) {
        vector<string> c;
        stringstream ss(row);
        for (string x; getline(ss, x, '\t');) c.push_back(x);
        if (c.size() != 5 || c[4].empty() || c[4][0] != '(') continue;
        Tour t;
        string d = c[2];
        if (const size_t k = d.find_first_of("/+*#~"); k != string::npos) { if (!hopBreaks) continue; d = d.substr(0, k); }
        t.dance = strtoull(d.c_str(), nullptr, 16), t.m = parseMoves(c[4]), t.kind = string(argv[i]).find("stored") != string::npos ? 0 : atoi(c[1].c_str()) ? 2 : 1, t.L = -1, t.used.fill(0);
        u64 way = 7;
        for (auto& x : t.m) way = mixKey(way, x.q + 100, x.w + 7);
        if (PC(t.dance) != 30 || !seen.insert(way).second) continue;
        State u = s0, n;
        for (int L = 0; L < (int)t.m.size() && L < 80; L++) {
          u.b0 = u.b1 = ~0ULL;
          const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
          if (t.m[L].w % g || !step(u, t.m[L].w / g, t.m[L].q, n)) break;
          if (L >= 28 && t.m[L].w && !(t.dance >> u.pos & 1)) {
            const int low = *min_element(n.z, n.z + 64), up = *max_element(n.z, n.z + 64);
            bool two = up - low == 1;
            for (int q = 0; q < 64 && two; q++) two = n.z[q] == up || n.z[q] == low;
            if (two) { memcpy(t.at, n.z, sizeof t.at), t.up = up, t.low = low, t.L = L; break; }
          }
          u = n;
        }
        if (t.L < 0) continue;
        for (int k = 0; k < t.L; k++) if (t.dance >> t.m[k].q & 1) t.used[t.m[k].q]++;
        const u64 key = hashHeights(t.at) ^ t.dance;
        if ((((key ^ key >> 31) * 0x9E3779B97F4A7C15ULL >> 33) % 20 == 0) != test) continue;
        of[t.kind].push_back(tours.size()), tours.push_back(move(t));
      }
    }
    printf("%zu tours (%zu of stored boards, %zu legal, %zu with visits too many), %zu sets of prices\n", tours.size(), of[0].size(), of[1].size(), of[2].size(), library.size()), fflush(stdout);
    if (tours.empty()) return 1;
    for (auto& x : of) if (x.empty()) for (int i = 0; i < (int)tours.size(); i++) x.push_back(i);
    vector<int> widths;
    { stringstream ss(getenv("LABWIDTHS") ? getenv("LABWIDTHS") : "100,300,1000"); for (string x; getline(ss, x, ',');) widths.push_back(atoi(x.c_str())); }
    const long cases = getenv("CASES") ? atol(getenv("CASES")) : 300;
    const int teacher = getenv("TEACHER") ? atoi(getenv("TEACHER")) : 0;
    ofstream file;
    if (!test) file.open(string(lab) + ".walks", ios::binary | ios::app);
    atomic<long> next{0};
    mutex mu;
    struct Sum { long n = 0, none = 0, good = 0; double gap = 0, ms = 0; };
    map<array<int, 4>, Sum> sums;
    long done = 0, made = 0, better = 0, lost = 0, unusable = 0;
    double told = seconds();
    vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
      auto s = make_unique<Solver>();
      s->F = &F, s->cut = cut, s->plain = nets[0].get(), s->hopJobs = 0, s->walksKept = 4;
      for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
      for (auto& l : lines) s->lines.push_back(l.get());
      s->b.net = lines[0].get();
      Pattern p;
      while (seconds() - t0 < hours * 3600 && access((out + ".STOP").c_str(), F_OK)) {
        const long k = next++;
        if (test && k >= cases) break;
        u64 r = test ? 88172645463325252ULL ^ (k + 1) * 0x9E3779B97F4A7C15ULL : (u64)time(nullptr) * 0x9E3779B97F4A7C15ULL ^ (k + 1) * 0xD1B54A32D192ED03ULL ^ (u64)t << 50;
        for (int j = 0; j < 8; j++) rng(r);
        s->r = r;
        const auto& pick = of[rng(r) % 3];
        const Tour& x = tours[pick[rng(r) % pick.size()]];
        memcpy(p.at, x.at, sizeof p.at), p.dance = x.dance, p.used = x.used, p.up = x.up, p.low = x.low;
        for (u64 q = p.dance; q; q &= q - 1) p.at[__builtin_ctzll(q)] = 0;
        p.name = "lab", p.hops.clear(), p.columns.clear(), p.known.clear(), p.places.clear();
        s->begin(&p), s->hopList.clear();
        s->pool.clear(), s->known.clear(), s->places.clear(), s->fresh.clear(), s->lp.start(s->rest, s->dance);
        Column a, c;
        if (s->families.empty() || !s->split(x.m, x.L, a, c) || c.family < 0 || F.list[c.family].breaks) { lock_guard<mutex> g(mu); unusable++; continue; }
        // prices
        auto normal = [&] { return (float)(sqrt(-2 * log(max(1e-12, uniform01(r)))) * cos(6.283185307 * uniform01(r))); };
        Duals d;
        const bool simple = library.empty() || uniform01(r) < .5;
        if (simple) {
          const float level = 45 * uniform01(r), wide = .6 * uniform01(r), groups = uniform01(r) < .7 ? 25 * uniform01(r) : 0, places = uniform01(r) < .7 ? 25 * uniform01(r) : 0;
          const bool flat = uniform01(r) < .6;
          for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const float y = level * exp(wide * normal()); for (auto& b2 : d.by) b2[q] = flat ? y : y * 2 * uniform01(r); d.at[q] = places * normal(); }
          for (int q = 0; q < 64; q++) if (p.dance >> q & 1) d.low[q] = groups * normal();
        } else {
          d = library[rng(r) % library.size()];
          const float level = .5f + (float)uniform01(r), wide = .35 * uniform01(r);
          for (int q = 0; q < 64; q++) { const float y = p.dance >> q & 1 || !q || q == 63 ? 0 : level * exp(wide * normal()); for (auto& b2 : d.by) b2[q] *= y; d.low[q] = p.dance >> q & 1 ? d.low[q] + 4 * normal() : 0, d.at[q] = p.dance >> q & 1 ? 0 : d.at[q] + 4 * normal(); }
          for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) if (const float y = d.mean(q); y < 1 && uniform01(r) < .8) for (auto& b2 : d.by) b2[q] = 30 * level * exp(wide * normal());   // the set of the prices had another dance
        }
        Node n;
        memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p.dance & ~(1ULL << 63) & ~1ULL, n.center = d;
        static const bool fixedBoards = getenv("LABFIXED") != nullptr;   // like the questions of twosides.cpp: one board, no limits
        const bool one = fixedBoards || (!test && uniform01(r) < .3);
        const double forced = one ? 2 : pow(uniform01(r), 1.5), tight = fixedBoards || uniform01(r) < .5 ? 0 : uniform01(r);
        for (u64 q = p.dance; q; q &= q - 1) { const int o = __builtin_ctzll(q); if (uniform01(r) < forced) (c.low >> o & 1 ? n.forceLow : n.forceUp) |= 1ULL << o; }
        for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1) && uniform01(r) < tight) n.walk[q] = min(3, times(c.v, q) + (int)(rng(r) % 4 == 0));
        if (one || uniform01(r) < .5) n.squares = 1ULL << c.square; else for (int q = 1; q < 63; q++) if (q != c.square && uniform01(r) < .15) n.squares &= ~(1ULL << q);
        const double own = s->worth(c, d);
        if (test) {
          double top = own;
          vector<tuple<array<int, 2>, double, double>> got;
          for (int k2 = 0; k2 < (int)s->nets.size(); k2++) for (int w : widths) {
            s->netWalk = k2;
            const double t1 = seconds(), v = s->findWalks(d, n, w, 0);
            got.push_back({{k2, w}, v, (seconds() - t1) * 1000}), top = max(top, v);
            s->pool.clear(), s->known.clear(), s->places.clear(), s->fresh.clear(), s->lp.start(s->rest, s->dance);
          }
          lock_guard<mutex> g(mu);
          for (auto& [id, v, ms] : got) for (const array<int, 4>& key : {array<int, 4>{id[0], id[1], x.kind, 9}, array<int, 4>{id[0], id[1], 3, 9}, array<int, 4>{id[0], id[1], 3, simple}}) {
            auto& y = sums[key];
            y.n++, y.none += v < -1e8, y.good += v > top - 1, y.gap += min(200., top - v), y.ms += ms;
          }
          continue;
        }
        s->add(make_shared<Column>(c), false);
        double found = -1e9;
        if (teacher) found = s->findWalks(d, n, teacher, 0);
        const long before = s->walkLessons.size(), not0 = s->notFollowed;
        s->teach(d, n);
        lock_guard<mutex> g(mu);
        done++, made += s->walkLessons.size() - before, better += found > own + .5, lost += s->notFollowed > not0;
        for (auto& l : s->walkLessons) l.write(file);
        s->walkLessons.clear();
        if (seconds() - told > 60) told = seconds(), printf("%.0f s: %ld walks, a better one found for %.0f%%, %.0f%% cannot be followed; %ld lessons, %ld tours of no use\n", seconds() - t0, done, 100. * better / done, 100. * lost / done, made, unusable), fflush(stdout);
      }
    });
    for (auto& x : th) x.join();
    static const char* const kinds[] = {"stored boards", "legal tours", "tours with visits too many", "all"};
    for (auto& [k, y] : sums) printf("network %d width %5d, %s%s: %ld cases, nothing found %.1f%%, within a minute of the best %.1f%%, minutes behind %.1f, %.0f ms\n", k[0], k[1], kinds[k[2]], k[3] == 9 ? "" : k[3] ? ", simple prices" : ", prices of linear programs", y.n, 100. * y.none / y.n, 100. * y.good / y.n, y.gap / y.n, y.ms / y.n);
    if (!test) printf("%ld walks, a better one found for %.0f%%; %ld lessons\n", done, 100. * better / max(1L, done), made);
    return 0;
  }
  // FITLAB=test or FITLAB=NAME (lessons: NAME.ways, NAME.walks): the questions of fitter.h about near misses. FITPAIRS=FILE,..: files OUT.near of SCAN. The known half is one answer; how often does a
  // beam of so many positions find one as good? One board in 20 is kept for the tests. LABWIDTHS, CASES; FITTEACHER: width of the beam that first looks for a better answer; ONLYKIND: one kind of question
  if (const char* lab = getenv("FITLAB")) {
    const bool test = string(lab) == "test";
    struct Case { Pattern* p; FitPair x; };
    vector<Case> cases;
    {
      Solver s;
      s.F = &F;
      stringstream ss(getenv("FITPAIRS") ? getenv("FITPAIRS") : "");
      long bad = 0;
      map<string, Pattern*> byName;
      unordered_set<u64> had;
      const int leastT = getenv("LEAST") ? atoi(getenv("LEAST")) : 0, mostOver = getenv("MOSTOVER") ? atoi(getenv("MOSTOVER")) : 99;
      for (string fn; getline(ss, fn, ',');) {
        ifstream f(fn);
        for (string l; getline(f, l);) {
          vector<string> c4;
          stringstream s2(l);
          for (string x; getline(s2, x, '\t');) c4.push_back(x);
          if (c4.size() != 6 || atoi(c4[0].c_str()) < leastT || atoi(c4[1].c_str()) > mostOver) continue;
          const size_t slash = c4[5].find(" / "), bar = c4[5].find(" | ");
          if (slash == string::npos || bar == string::npos) continue;
          const u64 low = strtoull(c4[4].c_str(), nullptr, 16);
          const int square = (c4[4][18] - '1') * 8 + c4[4][17] - 'a';
          const u64 key = mixKey(low, square, 5);
          if ((((key ^ key >> 31) * 0x9E3779B97F4A7C15ULL >> 33) % 20 == 0) != test) continue;
          auto it = byName.find(c4[3]);
          if (it == byName.end()) { const size_t before = patterns.size(); addNamed(c4[3]); it = byName.emplace(c4[3], patterns.size() > before ? patterns.back().get() : nullptr).first; if (!it->second) for (auto& q : patterns) if (q->name == c4[3]) it->second = q.get(); }
          if (!it->second) { bad++; continue; }
          Case y;
          y.p = it->second;
          if (s.p != y.p) s.begin(y.p);
          auto a = make_shared<Column>(), c = make_shared<Column>();
          a->m = parseMoves(c4[5].substr(0, slash)), a->wait = atoi(c4[5].c_str() + slash + 3), a->low = c->low = low, a->square = c->square = square, c->walk = true, c->m = parseMoves(c4[5].substr(bar + 3));
          bool ok = !a->m.empty() && !c->m.empty() && visit(a->v, 0);
          State u = startState(), o;
          for (int i = 0; i < (int)a->m.size() && ok; i++) {
            if (!a->parts && u.z[u.pos] == u.z[63]) a->parts = i;
            const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
            ok = a->m[i].w % g == 0 && step(u, a->m[i].w / g, a->m[i].q, o), u = o;
            if (ok && !(y.p->dance >> a->m[i].q & 1)) ok = visit(a->v, a->m[i].q);
          }
          if (ok) a->T = u.T + a->wait * PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
          if (ok) u = s.boardOf(low, square);
          for (auto& x : c->m) { ok = ok && step(u, x.w, x.q, o); if (!ok) break; u = o; if (x.q != 63 && !(y.p->dance >> x.q & 1)) ok = visit(c->v, x.q); }
          c->T = u.T;
          for (int i = 0; i < (int)c->m.size() && !c->parts; i++) if (y.p->dance >> c->m[i].q & 1) { int off = 0; for (int k = i; k < min<int>(i + 12, c->m.size()); k++) off += !(y.p->dance >> c->m[k].q & 1); if (!off) c->parts = i + 1; }
          c->family = s.familyOf(*c);
          if (!ok || !c->parts || a->parts < 15 || c->family < 0 || F.list[c->family].breaks || !had.insert(mixKey(Fitter::keyOf(*a), Fitter::keyOf(*c))).second) { bad++; continue; }
          y.x.way = a, y.x.walk = c, y.x.over = atoi(c4[1].c_str()), y.x.T = a->T + c->T, y.x.dance = y.p->dance;
          cases.push_back(y);
        }
      }
      printf("%zu pairs, %ld rows of no use\n", cases.size(), bad), fflush(stdout);
    }
    if (cases.empty()) return 1;
    vector<int> widths;
    { stringstream ss(getenv("LABWIDTHS") ? getenv("LABWIDTHS") : "15,30,60,120,250,500"); for (string x; getline(ss, x, ',');) widths.push_back(atoi(x.c_str())); }
    const long most = getenv("CASES") ? atol(getenv("CASES")) : 400;
    const int teacher = getenv("FITTEACHER") ? atoi(getenv("FITTEACHER")) : 0, onlyKind = getenv("ONLYKIND") ? atoi(getenv("ONLYKIND")) : -1;
    ofstream wayOut, walkOut;
    if (!test) wayOut.open(string(lab) + ".ways", ios::binary | ios::app), walkOut.open(string(lab) + ".walks", ios::binary | ios::app);
    atomic<long> next{0};
    mutex mu;
    struct Sum { long n = 0, none = 0, good = 0; double gap = 0, ms = 0; };
    map<array<int, 3>, Sum> sums;
    long done = 0, better = 0, made[2] = {};
    atomic<long> goodAll{0}, badAll{0};
    double told = seconds();
    vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] {
      auto s = make_unique<Solver>();
      s->F = &F, s->cut = cut, s->plain = nets[0].get(), s->hopJobs = 0, s->walksKept = 8, s->seedCount = 0, s->starts = getenv("STARTS") ? atoi(getenv("STARTS")) : 0;
      for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
      for (auto& l : lines) s->lines.push_back(l.get());
      s->b.net = lines[0].get();
      Fitter f;
      struct Tell { Solver& s; atomic<long>&g, &b; ~Tell() { g += s.goodWalks, b += s.badWalks; } } atEnd{*s, goodAll, badAll};
      while (seconds() - t0 < hours * 3600 && access((out + ".STOP").c_str(), F_OK)) {
        const long k = next++;
        if (test && k >= most) break;
        u64 r = test ? 88172645463325252ULL ^ (k + 1) * 0x9E3779B97F4A7C15ULL : (u64)time(nullptr) * 0x9E3779B97F4A7C15ULL ^ (k + 1) * 0xD1B54A32D192ED03ULL ^ (u64)t << 50;
        for (int j = 0; j < 8; j++) rng(r);
        s->r = r;
        const Case& y = cases[rng(r) % cases.size()];
        const int kind = onlyKind == 13 ? 1 + 2 * (rng(r) & 1) : onlyKind == 2 ? 2 * (rng(r) & 1) : onlyKind >= 0 ? onlyKind : rng(r) % 4;   // 13: walks, 2: ways
        const bool walks = kind & 1;
        f.p = y.p;
        s->begin(y.p), s->hopList.clear(), Fitter::fresh(*s);
        Duals d;
        Node n;
        f.question(kind, r, y.x, d, n), n.center = d;
        const Col half = walks ? y.x.walk : y.x.way;
        const double own = s->worth(*half, d);
        if (test) {
          double top = own;
          vector<tuple<array<int, 3>, double, double>> got;
          for (int k2 = 0; k2 < (int)(walks ? s->nets.size() : s->lines.size()); k2++) for (int w : widths) {
            (walks ? s->netWalk : s->netWay) = k2;
            const double t1 = threadSeconds(), v = walks ? s->findWalks(d, n, w, 0) : s->findWays(d, n, w, 0);
            got.push_back({{kind, k2, w}, v, (threadSeconds() - t1) * 1000}), top = max(top, v), Fitter::fresh(*s);
          }
          lock_guard<mutex> g(mu);
          if (getenv("FITGAPS")) { string t; double most2 = -1e9; for (auto& [id, v, ms] : got) t += " " + to_string((int)(v - own)), most2 = max(most2, v); if (most2 < own - 3) printf("behind: kind %d, %d minutes, %d too many, %s, board %016llx %s, the own one is better by%s | climb of %d: %s\n", kind, y.x.T, y.x.over, y.p->name.c_str(), (unsigned long long)half->low, nm(half->square).c_str(), t.c_str(), y.x.way->parts, movesText(walks ? y.x.walk->m : y.x.way->m).c_str()); }
          if (getenv("FITFOLLOW") && !walks && top <= own + .5) {   // where does a wide beam lose the known way, and is it a matter of order or of the rules of the beam?
            s->setGoal(d, n);
            State u, o;
            vector<State> aim;
            const Column& way = *y.x.way;
            bool ok = replay(vector<Move>(way.m.begin(), way.m.begin() + way.parts), u);
            for (size_t i = way.parts; ok; i++) { aim.push_back(s->taken(u, n)); if (i == way.m.size()) break; ok = step(u, way.m[i].w / PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos))), way.m[i].q, o), u = o; }
            auto from = s->firstStates(n, 800, 400);
            const bool there = any_of(from.begin(), from.end(), [&](const State& x) { return LineBeam::alike(x, aim[0]); });
            if (!there) from.push_back(aim[0]), from.back().sc = -1e6;
            int lost = -1;
            s->b.run(from, 1500, aim.size() + 1, 1e9, r, 0, 1500, &aim, nullptr, &lost);
            double cheapest = -1e9;
            for (auto& f2 : s->b.found) if (const auto& z2 = f2.second; !(z2.low & n.forceUp) && !(~z2.low & n.forceLow)) cheapest = max(cheapest, z2.T - (double)(z2.cost + z2.gain));
            printf("own %.1f, the test's best %.1f, this beam's best %.1f; ", own, top, cheapest);
            const int j = lost >= 1000 ? lost - 1000 : lost;
            if (lost >= 0) { const State &a = aim[j], &c = aim[min<size_t>(j + 1, aim.size() - 1)]; const u64 g2 = atLevel(a.z, a.z[a.pos]) & ~(1ULL << (63 - a.pos)); const auto jd = judge(s->b.G, c.z, (c.b0 | c.b1) & ~s->b.G.dance & ~(1ULL << 63)); printf("lost %d of %zu, %s, climb %s; %s at %d waits %d levels, group %d, to %s; after it: ok %d groups %d, reach %d\n", j, aim.size(), lost >= 1000 ? "NOT A MOVE OF THE BEAM" : "ranked too low", there ? "known" : "NOT AMONG THE STARTS", nm(a.pos).c_str(), a.z[a.pos], a.z[a.pos] - c.z[a.pos], PC(g2), nm(c.pos).c_str(), jd.ok, jd.groups, reach(s->b.G, c).second); }
            else printf("followed to the end; climb %s; cheapest %.0f\n", there ? "known" : "NOT AMONG THE STARTS", cheapest);
          }
          if (getenv("FITWHY")) { bool any = false; for (auto& [id, v, ms] : got) any |= v > -1e8; if (!any) printf("nothing found: kind %d, %d minutes, %d too many, %s, board %016llx %s, way of %zu jumps, climb of %d: %s\n", kind, y.x.T, y.x.over, y.p->name.c_str(), (unsigned long long)half->low, nm(half->square).c_str(), y.x.way->m.size(), y.x.way->parts, movesText(walks ? y.x.walk->m : y.x.way->m).c_str()); }
          for (auto& [id, v, ms] : got) { auto& z = sums[id]; z.n++, z.none += v < -1e8, z.good += v > top - 1, z.gap += min(100., top - v), z.ms += ms; }
          continue;
        }
        s->add(half, false);
        double found = -1e9;
        if (teacher) for (int k2 = 0; k2 < (int)(walks ? s->nets.size() : s->lines.size()); k2++) (walks ? s->netWalk : s->netWay) = k2, found = max(found, walks ? s->findWalks(d, n, teacher, 0) : s->findWays(d, n, teacher * 2, 0));
        (walks ? s->netWalk : s->netWay) = getenv("PUPIL") ? atoi(getenv("PUPIL")) : -1;   // whose mistakes the lessons are about
        s->teach(d, n);
        lock_guard<mutex> g(mu);
        done++, better += found > own + .5, made[0] += s->wayLessons.size(), made[1] += s->walkLessons.size();
        for (auto& l : s->wayLessons) l.write(wayOut);
        for (auto& l : s->walkLessons) l.write(walkOut);
        s->wayLessons.clear(), s->walkLessons.clear();
        if (seconds() - told > 60) told = seconds(), printf("%.0f s: %ld questions, a better answer found for %.0f%%; %ld and %ld lessons\n", seconds() - t0, done, 100. * better / done, made[0], made[1]), fflush(stdout);
      }
    });
    for (auto& x : th) x.join();
    printf("walks found: %ld could be played, %ld not\n", goodAll.load(), badAll.load());
    static const char* const names4[] = {"way for a walk", "walk for a way", "ways, groups open", "walks, groups open"};
    for (auto& [k, y] : sums) printf("%-20s network %d width %4d: %ld cases, nothing found %.1f%%, as good as the best %.1f%%, minutes behind %.1f, %.0f ms\n", names4[k[0]], k[1], k[2], y.n, 100. * y.none / y.n, 100. * y.good / y.n, y.gap / y.n, y.ms / y.n);
    if (!test) printf("%ld questions, a better answer found for %.0f%%; %ld and %ld lessons\n", done, 100. * better / max(1L, done), made[0], made[1]);
    return 0;
  }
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
  auto fetch = [&](Pattern& p, Solver& s) {
    s.begin(&p);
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
      if (ok && c->walk && c->family < 0) c->family = s.familyOf(*c);   // the numbers of dances with hops differ from run to run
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
      static const size_t most = getenv("KEEP") ? atol(getenv("KEEP")) : 1200;   // columns of each kind that are written
      for (size_t i = 0; i < x.size() && i < most; i++) { const auto& c = *x[i].second; f << (c.walk ? "V " : "W ") << c.T << ' ' << hex << c.low << dec << ' ' << c.square << ' ' << c.parts << ' ' << c.wait << ' ' << (c.family >= 0 && F.list[c.family].breaks ? -1 : c.family) << " | " << movesText(c.m) << '\n'; }
    }
    f.close(), rename((fileOf(p.name) + ".new").c_str(), fileOf(p.name).c_str());
  };
  auto stop = [&] { return seconds() - t0 > hours * 3600 || !access((out + ".STOP").c_str(), F_OK); };
  // SCAN=FILE[,FILE..] (tours: minutes, visits too many, dance squares, last, moves): whole tours for many patterns side by side (fitter.h), most time for the best ones; good ones bring in their
  // neighbours. SCANMOST: so many patterns of the files to begin with; SCANLEAST: minutes - 40 x visits too many of the tours read; SCANBLIND=1: the tours only name the patterns; SPREADMOST: new
  // patterns at most; NEAR: a pattern brings in its neighbours if it is at most so many minutes behind the longest tour; EXPLORE: how much time goes to patterns that had little.
  // OUT.scan: the table; OUT.tours: every longer tour of every pattern from LEAST minutes on; both can be read again.
  if (const char* scanFiles = getenv("SCAN")) {
    // GENERAL=NET (a network of general/): walks by the general search, which knows only the rules. KM5_GIFT and KM5_GIFTS (general/src/rules.h) say what a visit too many costs there
    if (const char* g = getenv("GENERAL")) {
      gen::initRules();
      Fitter::generalNet = make_shared<gen::Net>();
      if (!Fitter::generalNet->load(g)) { printf("cannot read %s\n", g); return 1; }
      printf("walks by the general search, a visit too many costs %d minutes\n", gen::GIFT);
    }
    auto number = [](const char* name, double usual2) { return getenv(name) ? atof(getenv(name)) : usual2; };
    const size_t mostNames = number("SCANMOST", 100000), mostNew = number("SPREADMOST", 0);
    const double leastValue = number("SCANLEAST", 10000), explore = number("EXPLORE", 100), nearBy = number("NEAR", 45), unit = number("UNIT", 8);
    const int leastTour = number("LEAST", 10200), margin = number("MARGIN", 40), wayWide = number("WAYS", 500), walkWide = number("WALKS", 200), room = number("ROOM", 400);
    const float lambda = number("LAMBDA", 0), power = number("POWER", 2.5), tired = number("TIRED", .25);
    const bool blindly = getenv("SCANBLIND") != nullptr;
    struct Row { int T, over, L; vector<Move> m; };
    map<string, vector<Row>> rowsOf;
    map<string, int> valueOf;
    int refused = 0;
    {
      vector<pair<double, string>> all;
      stringstream ss(scanFiles);
      for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l.size() > 100 && isdigit(l[0])) { const size_t tab = l.find('\t'); const double v = atof(l.c_str()) - 40 * atof(l.c_str() + tab + 1); if (v >= leastValue) all.push_back({-v, l}); } }
      stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first < b.first; });
      unordered_set<u64> had;
      for (auto& [v, l] : all) {
        vector<string> c;
        stringstream s2(l);
        for (string x; getline(s2, x, '\t');) c.push_back(x);
        if (c.size() < 5 || c[2].size() != 16) continue;
        const u64 dance = strtoull(c[2].c_str(), nullptr, 16);
        Row row{atoi(c[0].c_str()), atoi(c[1].c_str()), -1, parseMoves(c[4])};
        u64 way = 7;
        for (auto& x : row.m) way = mixKey(way, x.q + 100, x.w + 7);
        if (PC(dance) != 30 || !had.insert(way).second) continue;
        State u = s0, n;
        Used used{};
        int up = 0, low = 0;
        for (int L = 0; L < (int)row.m.size() && L < 80; L++) {
          u.b0 = u.b1 = ~0ULL;
          const int g = PC(atLevel(u.z, u.z[u.pos]) & ~(1ULL << (63 - u.pos)));
          if (row.m[L].w % g || !step(u, row.m[L].w / g, row.m[L].q, n)) break;
          if (L >= 28 && row.m[L].w && !(dance >> u.pos & 1)) {
            low = *min_element(n.z, n.z + 64), up = *max_element(n.z, n.z + 64);
            bool two = up - low == 1;
            for (int q = 0; q < 64 && two; q++) two = n.z[q] == up || n.z[q] == low;
            if (two) { row.L = L; break; }
          }
          if (dance >> row.m[L].q & 1) used[row.m[L].q]++;
          u = n;
        }
        if (row.L < 0) continue;
        const string name = nameOf(n.z, up, low, dance, used);
        if (!rowsOf.count(name)) {
          if (rowsOf.size() >= mostNames) continue;
          const size_t before = patterns.size();
          addPattern(n.z, up, low, dance, used);
          if (patterns.size() == before && !names.count(name)) { refused++; continue; }
          rowsOf[name], valueOf[name] = -v;
        }
        if (rowsOf[name].size() < 40) rowsOf[name].push_back(row);
      }
      printf("%zu tours read, %zu patterns, %d tours of other patterns left out\n", all.size(), rowsOf.size(), refused), fflush(stdout);
    }
    // ALLSETS="NAME;..": these patterns with every set of dance squares there is
    set<u64> sets;
    for (auto& f : F.list) if (!f.breaks && f.pairA < 0 && f.m == 30) sets.insert(f.squares);
    if (getenv("ALLSETS")) {
      stringstream ss(getenv("ALLSETS"));
      const size_t before = patterns.size();
      int without = 0;
      for (string x; getline(ss, x, ';');) {
        stringstream s2(x);
        string a, b2, c;
        s2 >> a >> b2 >> c;
        for (u64 d : sets) {
          // with the fewest visits of dance squares that any climb has
          map<Used, int> n;
          int least = 99;
          for (auto& k : climbs) { Used u{}; int all = 0; for (u64 e = d; e; e &= e - 1) { const int o = __builtin_ctzll(e); all += u[o] = 3 - visitsLeft(k.s, o) + (o == k.s.pos); } if (all <= 2) n[u]++, least = min(least, all); }
          if (n.empty()) { without++; continue; }
          for (auto& [u, k] : n) if (accumulate(u.begin(), u.end(), 0) == least) { string s = a + " " + b2 + " " + c + (d == USUAL ? "" : " " + hexOf(d)); if (u != usual) { s += " u:"; for (int q = 0; q < 64; q++) for (int j = 0; j < u[q]; j++) s += (s.back() == ':' ? "" : ",") + nm(q); } addNamed(s); }
        }
      }
      printf("%zu patterns for %zu sets of dance squares (%d without a climb)\n", patterns.size() - before, sets.size(), without), fflush(stdout);
    }
    prepareHops();
    vector<unique_ptr<Fitter>> fitters;
    atomic<bool> halt{false};
    mutex mu4;
    int top = cut - 1, longestTour = 0;
    long improved = 0;
    ofstream tourFile(out + ".tours", ios::app);
    auto told = [&](Fitter& f) {
      lock_guard<mutex> g(mu4);
      improved++;
      if (f.best >= leastTour) tourFile << (int)f.best << "\t0\t" << hexOf(f.p->dance) << '\t' << nm(f.bestTour[f.bestTour.size() - 2].q) << '\t' << movesText(f.bestTour) << endl;
      if (f.best > longestTour) longestTour = f.best, printf("%d minutes after %.1f of %s\n", longestTour, f.time / 60, f.p->name.c_str()), fflush(stdout);
      if (f.best > top) top = f.best, printf("*** %d minutes: %s\n", top, movesText(f.bestTour).c_str()), fflush(stdout), ofstream(out + ".legal", ios::app) << top << '\t' << movesText(f.bestTour) << '\n';
    };
    // OUT.near: minutes, visits too many, minutes of the processor, pattern, board (groups and square), way | walk
    const int nearMost = (int)number("NEARMOST", -1);
    ofstream nearFile;
    if (nearMost >= 0) nearFile.open(out + ".near", ios::app);
    mutex mu5;
    auto noted = [&](Fitter& f, const FitPair& x) {   // caller holds f.mu
      lock_guard<mutex> g(mu5);
      char head[200];
      snprintf(head, sizeof head, "%d\t%d\t%.2f\t%s\t%016llx %s\t", x.T, x.over, f.time / 60, f.p->name.c_str(), (unsigned long long)x.walk->low, nm(x.walk->square).c_str());
      nearFile << head << movesText(x.way->m) << " / " << x.way->wait << " | " << movesText(x.walk->m) << endl;
    };
    auto newFitter = [&](Pattern* q) -> Fitter& {
      auto f = make_unique<Fitter>();
      f->p = q, f->margin = margin, f->wayWide = wayWide, f->walkWide = walkWide, f->room = room, f->lambda = lambda, f->power = power, f->tired = tired, f->tell = told, f->halt = &halt, f->prior = blindly ? 10300 : 10000;
      if (const auto it = prices.find(q->name); it != prices.end()) f->prices = it->second, f->priced = true;
      f->wayFix = (int)number("WAYFIX", 0), f->walkFix = (int)number("WALKFIX", 0), f->waysPer = (int)number("WAYSPER", 3), f->walksPer = (int)number("WALKSPER", 4);
      f->generalShare = Fitter::generalNet ? number("GENSHARE", 1) : 0, f->generalWide = (int)number("GENWIDE", 200);
      f->cut = (int)number("CUTFROM", 0), f->longest = (int)number("TMAX", 99999);   // only pairs of so many minutes
      if (nearMost >= 0) f->nearMost = nearMost, f->nearPer = (int)number("NEARPER", 1e9), f->nearLeast = (int)number("NEARLEAST", 10383), f->note = noted;
      f->findHops(F);
      fitters.push_back(move(f));
      return *fitters.back();
    };
    {
      Solver s;
      s.F = &F;
      int halves = 0, taken = 0;
      for (auto& p : patterns) {
        Fitter& f = newFitter(p.get());
        const auto it = rowsOf.find(p->name);
        if (it == rowsOf.end()) continue;
        for (auto& x : it->second) if (!x.over) f.known = max(f.known, x.T);
        if (blindly) continue;
        f.prior = valueOf[p->name], s.begin(p.get());
        const int cut0 = f.cut;
        for (auto& x : it->second) {
          Column a, c;
          if (!s.split(x.m, x.L, a, c)) continue;
          FitPair y;
          y.way = make_shared<Column>(a), y.walk = make_shared<Column>(c), y.over = f.excess(a, c), y.T = a.T + c.T;
          if (!y.over && y.T > f.best) f.best = y.T, f.cut = max(cut0, y.T - margin), f.bestTour = x.m;
          halves++, f.first.push_back(y.walk), f.put(y);
        }
        f.asked = 0, taken += !f.first.empty();
      }
      printf("%zu patterns, %d of them with %d halves of tours\n", fitters.size(), taken, halves), fflush(stdout);
    }
    size_t added = 0;
    long noClimb = 0;
    // climbs that visit just these dance squares
    map<pair<u64, Used>, int> climbCount;
    auto climbsFor = [&](u64 dance, const Used& used) {
      auto [it, isNew] = climbCount.emplace(make_pair(dance, used), 0);
      if (isNew) for (auto& c : climbs) { bool ok = true; for (u64 d = dance; d && ok; d &= d - 1) { const int o = __builtin_ctzll(d); ok = 3 - visitsLeft(c.s, o) + (o == c.s.pos) == used[o]; } it->second += ok; }
      return it->second;
    };
    // the ways in which climbs use the squares of a dance
    map<u64, vector<Used>> usesOf;
    auto usesFor = [&](u64 dance) -> const vector<Used>& {
      auto [it, isNew] = usesOf.emplace(dance, vector<Used>());
      if (isNew) {
        map<Used, int> n;
        for (auto& c : climbs) { Used u{}; int all = 0; for (u64 d = dance; d; d &= d - 1) { const int o = __builtin_ctzll(d); all += u[o] = 3 - visitsLeft(c.s, o) + (o == c.s.pos); } if (all <= 3) n[u]++; }
        for (auto& x : n) it->second.push_back(x.first), climbCount[{dance, x.first}] = x.second;
      }
      return it->second;
    };
    auto usesName = [&](const Used& u) { if (u == usual) return string(); string s = " u:"; for (int q = 0; q < 64; q++) for (int k = 0; k < u[q]; k++) s += (s.back() == ':' ? "" : ",") + nm(q); return s; };
    // CUTFROM: a bar that does not move, for example one minute above the record. Then a pattern is worth what its best pair is worth (40 minutes less for every visit too many), whatever legal tours it has.
    const bool bar = number("CUTFROM", 0) > 0, spreadLevels = number("SPREADLEVELS", 1) > 0;
    const double spreadAfter = number("SPREADAFTER", 60), mostTime = 60 * number("MOSTTIME", 1e6);   // seconds of a pattern before it brings in its neighbours; minutes that it gets at most
    double topHope = 0;
    auto worthOf = [&](const Fitter& f) { return bar ? (double)f.hope : (double)max<int>(f.best, f.hope); };
    auto spreadFrom2 = [&](Fitter& f) {   // caller holds mu
      f.spread = true;
      const string name = f.p->name;
      vector<string> l;
      const size_t end = name.find(' ', 16);
      for (size_t i = 0; i < end; i++) if (name[i] == 'U' || name[i] == 'L') { string x = name; x[i] = x[i] == 'U' ? 'L' : 'U'; l.push_back(x); }
      stringstream ss(name);
      string a, b2, c, w, uses, h8, hex2;
      ss >> a >> b2 >> c;
      while (ss >> w) if (w == "h8") h8 = " h8"; else if (w[1] == ':') uses = " " + w; else hex2 = " " + w;
      if (spreadLevels) for (int by : {-1, 1}) l.push_back(a + " " + b2 + " " + to_string(f.p->up + by) + "/" + to_string(f.p->low + by) + hex2 + h8 + uses);
      if (h8.empty()) l.push_back(a + " " + b2 + " " + c + hex2 + " h8" + uses);
      for (auto& u : usesFor(f.p->dance)) if (u != f.p->used) l.push_back(a + " " + b2 + " " + c + hex2 + h8 + usesName(u));
      for (u64 d : sets) if (PC(d ^ f.p->dance) == 2) for (auto& u : usesFor(d)) if (int all = accumulate(u.begin(), u.end(), 0); all <= 1 || u == f.p->used) l.push_back(a + " " + b2 + " " + c + (d == USUAL ? "" : " " + hexOf(d)) + h8 + usesName(u));
      for (auto& x : l) {
        if (added >= mostNew) return;
        const size_t before = patterns.size();
        addNamed(x);
        if (patterns.size() == before) continue;
        if (!climbsFor(patterns.back()->dance, patterns.back()->used)) { patterns.pop_back(); noClimb++; continue; }
        Fitter& g = newFitter(patterns.back().get());
        added++, g.from = name, g.prior = worthOf(f) - 25;
        if (!g.priced && f.priced) g.prices = f.prices, g.priced = true;
        lock_guard<mutex> g2(f.mu);
        for (size_t i = 0; i < f.elite.size() && i < 60; i++) g.foreign.push_back(f.elite[i]);
      }
    };
    // Every third time a pattern that had no time yet (the most promising first), otherwise the one that may still become the best: its longest tour (or its best pair, 40 minutes less for every visit
    // too many) and what a pattern usually gains after so much time. The best pattern from nothing: 15 to 200 minutes behind its end after 6 seconds, 15 to 75 after 30, 15 after one to twenty minutes.
    const double look = number("LOOK", 2), firstShare = number("FIRSTSHARE", 1. / 3);   // seconds of a first look; share of the picks that go to patterns without one
    u64 pickDice = 88172645463325252ULL ^ (u64)time(nullptr) << 8;
    auto pick = [&]() -> Fitter* {   // caller holds mu
      Fitter *b2 = nullptr, *b3 = nullptr;
      double high = -1e9, high3 = -1e9;
      for (auto& f : fitters) {
        const double t = (f->time + (f->time < look ? look : unit) * f->busy) / 60;
        if (f->time < .5) { if (!f->busy && f->prior > high3) high3 = f->prior, b3 = f.get(); continue; }
        if (f->time > mostTime) continue;
        double v = worthOf(*f);
        if (v < 9000) v = 9700;
        v += explore / sqrt(t + .06);
        if (v > high) high = v, b2 = f.get();
      }
      return b3 && (!b2 || uniform01(pickDice) < firstShare) ? b3 : b2 ? b2 : fitters[0].get();
    };
    vector<thread> th;
    for (int id = 0; id < threads; id++) th.emplace_back([&, id] {
      auto s = make_unique<Solver>();
      for (auto& l : lines) s->lines.push_back(l.get());
      s->b.net = lines[0].get(), s->F = &F, s->cut = cut, s->r = 7919ULL * (id + 1) + (u64)time(nullptr) * 1000003, s->plain = nets[0].get(), s->hopJobs = 0, s->walksKept = number("KEPT", 24), s->seedCount = 0, s->starts = number("STARTS", 0);
      for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
      for (int i = 0; i < 9; i++) rng(s->r);
      while (!halt) {
        Fitter* f;
        { lock_guard<mutex> g(mu); f = pick(), f->busy++, f->archiveMost = fitters.size() < 60 || f->best >= longestTour - 30 ? 30000 : 3000; }
        f->work(*s, f->time < look ? look : unit);
        lock_guard<mutex> g(mu);
        f->busy--;
        topHope = max(topHope, (double)f->hope);
        if (added < mostNew && !f->spread && f->time > spreadAfter && (bar ? f->hope >= topHope - nearBy : f->best >= longestTour - nearBy)) spreadFrom2(*f);
      }
      if (Fitter::counting && !id) printf("thread 0: ways %ld runs %.0f s, walks %ld runs %.0f s, %ld of their dances played %.0f s\n", s->wayRuns, s->waySeconds, s->walkRuns, s->walkSeconds, s->dancesPlayed, s->danceSeconds), fflush(stdout);
    });
    auto table = [&](bool last) {   // caller holds mu
      vector<Fitter*> l;
      for (auto& f : fitters) l.push_back(f.get());
      stable_sort(l.begin(), l.end(), [&](auto a, auto b2) { return bar ? a->hope > b2->hope : a->best > b2->best; });
      { ofstream f(out + ".scan"); for (auto x : l) f << (int)x->best << '\t' << x->known << '\t' << fixed << setprecision(1) << x->time / 60 << '\t' << x->bestTime / 60 << '\t' << x->steps << '\t' << x->longestWith(1) << '\t' << x->longestWith(2) << '\t' << (int)x->hope << '\t' << x->hopPairs << '\t' << x->p->name << '\t' << x->from << '\t' << x->fewest << '\t' << x->fewestT << '\t' << x->fewestTime / 60 << '\n'; }
      double all = 0;
      int begun = 0, reached = 0, longer = 0, behind = 0, withKnown = 0;
      double gap = 0;
      for (auto x : l) if (x->time > 0) { begun++, all += x->time / 60; if (x->known) withKnown++, reached += x->best >= x->known, longer += x->best > x->known, behind += x->best < x->known - 20, gap += max(0, x->known - x->best); }
      time_t t3 = time(nullptr);
      char c[32];
      strftime(c, sizeof c, "%H:%M:%S", localtime(&t3));
      printf("%s %zu patterns (%zu new), %d begun, %.0f minutes of the processor; %d with a tour from before: %d as long or longer (%d longer), %d more than 20 minutes shorter, %.1f behind on average; %ld gains; best:", c, l.size(), added, begun, all, withKnown, reached, longer, behind, gap / max(1, withKnown), improved);
      for (size_t i = 0; i < l.size() && i < (last ? 30 : 10); i++) if (bar) printf("%s%d-%d (%.0f) %s", i ? " | " : " ", l[i]->fewestT, l[i]->fewest, l[i]->time / 60, l[i]->p->name.c_str()); else printf("%s%d (%.0f) %s", i ? " | " : " ", (int)l[i]->best, l[i]->time / 60, l[i]->p->name.c_str());
      printf("\n"), fflush(stdout);
    };
    for (double shown = seconds(); !stop();) {
      this_thread::sleep_for(chrono::seconds(1));
      if (mostTime < 1e7) { lock_guard<mutex> g(mu); if (all_of(fitters.begin(), fitters.end(), [&](auto& f) { return f->time > mostTime; })) break; }   // every pattern had its time
      if (seconds() - shown < 60) continue;
      shown = seconds();
      lock_guard<mutex> g(mu);
      table(false);
    }
    halt = true;
    for (auto& x : th) x.join();
    table(true);
    if (Fitter::counting) fitCounts.print();
    return 0;
  }
  // FIT=SEEDS (files OUT.near of COMPLETE with SOFT, or stores): tours of CUT minutes and more with as few visits too many as possible, by renewing one half after the other. For the way at hand a walk
  // is looked for that avoids the squares the way has used up (every visit too many costs some minutes), with some groups of dance squares and perhaps the meeting square left open, so that the board may
  // change; and for every walk found that way the best way to its board, again with a price for visits that are not there. A pair with none too many is a legal tour.
  if (const char* fitFiles = getenv("FIT")) {
    struct Pair { Col way, walk; int over = 99, T = 0, tries = 0; u64 key = 0; };
    const int wayWide = getenv("WAYS") ? atoi(getenv("WAYS")) : 500, walkWide = getenv("WALKS") ? atoi(getenv("WALKS")) : 200, room = getenv("ROOM") ? atoi(getenv("ROOM")) : 1500, longest = getenv("TMAX") ? atoi(getenv("TMAX")) : 99999;   // TMAX: only pairs of at most so many minutes
    for (auto& pp : patterns) {
      Pattern& p = *pp;
      vector<Pair> elite;
      unordered_set<u64> seen;            // walks (with their boards) that had a way looked for
      mutex mu2;
      map<int, long> byOver;
      long steps = 0, asked = 0, gains = 0, dropped = 0, turned = 0, boardsHad = 0, skipped = 0, joined = 0;
      // All halves found so far, by board: every new one is held against all others for the same board. dead: how often no way to the board was found
      struct Known2 { vector<Col> ways, walks; unordered_set<u64> had; int dead = 0; };
      unordered_map<u64, Known2> archive;
      mutex mu3;
      auto boardKey = [](u64 low, int square) { return mixKey(low, square + 77); };
      // Dances with hops (HOPS=1): each turns the groups of other dance squares over, so other waits are needed from the same board. Those that led to pairs with few visits too many are asked more often.
      vector<int> hopIds;
      if (const auto it = Solver::hopsOf.find(p.dance); it != Solver::hopsOf.end()) hopIds = it->second;
      vector<float> hopWins(hopIds.size(), 0), hopTries(hopIds.size(), 0);
      for (size_t i = 0; i < hopIds.size(); i++) { const int k = PC(F.list[hopIds[i]].flip); hopWins[i] = k <= 3 ? 4 : k <= 6 ? 1.5f : k >= 27 ? 1.5f : 0; }   // small changes first
      long hopPairs = 0;
      int top = record;
      auto excess = [&](const Column& a, const Column& c) { int over = 0; for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) over += max(0, times(a.v, q) + times(c.v, q) - 3); return over; };
      vector<Col> first;                  // walks to begin with
      { Solver s; s.F = &F; s.begin(&p);
        stringstream ss(fitFiles);
        for (string fn; getline(ss, fn, ',');) {
          ifstream f(fn);
          for (string l; getline(f, l);) {
            if (l[0] == 'V' || l[0] == 'W') {   // a store
              auto c = make_shared<Column>();
              stringstream s2(l);
              string kind, bar, moves;
              if (!(s2 >> kind >> c->T >> hex >> c->low >> dec >> c->square >> c->parts >> c->wait >> c->family >> bar) || kind != "V") continue;
              c->walk = true, getline(s2, moves), c->m = parseMoves(moves.substr(1));
              bool ok = !c->m.empty();
              for (auto& x : c->m) if (x.q != 63 && !(p.dance >> x.q & 1)) ok = ok && visit(c->v, x.q);
              if (c->family < 0) c->family = s.familyOf(*c);
              float most = s.firstSum + 75;
              const State b = s.boardOf(c->low, c->square);
              for (int q = 0; q < 64; q++) most -= b.z[q];
              if (ok && c->T + most >= cut) first.push_back(c);
            } else if (const size_t a = l.rfind(" | "); a != string::npos) {   // minutes, visits too many, board, way | walk
              vector<string> c4;
              stringstream s2(l);
              for (string x; getline(s2, x, '\t');) c4.push_back(x);
              if (c4.size() != 4) continue;
              auto c = make_shared<Column>();
              c->walk = true, c->low = strtoull(c4[2].c_str(), nullptr, 16);
              const size_t sp = c4[2].find(' ');
              c->square = (c4[2][sp + 2] - '1') * 8 + c4[2][sp + 1] - 'a';
              c->m = parseMoves(c4[3].substr(c4[3].find(" | ") + 3));
              bool ok = !c->m.empty();
              State u = s.boardOf(c->low, c->square), o;
              for (auto& x : c->m) { ok = ok && step(u, x.w, x.q, o); if (!ok) break; u = o; if (x.q != 63 && !(p.dance >> x.q & 1)) ok = visit(c->v, x.q); }
              c->T = u.T;
              for (int i = 0; i < (int)c->m.size() && !c->parts; i++) if (p.dance >> c->m[i].q & 1) { int off = 0; for (int k = i; k < min<int>(i + 12, c->m.size()); k++) off += !(p.dance >> c->m[k].q & 1); if (!off) c->parts = i + 1; }
              c->family = s.familyOf(*c);
              if (ok && c->parts) first.push_back(c);
            }
          }
        } }
      for (auto& c : p.given) if (c->walk) first.push_back(c);   // TOURS=FILE,..
      printf("%s: %zu walks to begin with\n", p.name.c_str(), first.size()), fflush(stdout);
      if (first.empty()) continue;
      atomic<size_t> next{0};
      double told = seconds();
      auto better = [](const Pair& a, const Pair& b) { return a.over != b.over ? a.over < b.over : a.T > b.T; };
      vector<thread> th;
      for (int id = 0; id < threads; id++) th.emplace_back([&, id] {
        auto s = make_unique<Solver>();
        for (auto& l : lines) s->lines.push_back(l.get());
        s->b.net = lines[0].get(), s->F = &F, s->cut = cut, s->r = 7919ULL * (id + 1) + (u64)time(nullptr) * 1000003, s->plain = nets[0].get(), s->hopJobs = 0, s->walksKept = 24;
        for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
        for (int i = 0; i < 9; i++) rng(s->r);
        s->begin(&p);
        u64& r = s->r;
        auto pickHop = [&]() -> int {   // a number in hopIds; -1: none. Caller holds mu2
          if (hopIds.empty()) return -1;
          if (uniform01(r) < .4) return rng(r) % hopIds.size();
          int k = -1;
          float high = -1;
          for (int i = 0; i < 12; i++) { const int j = rng(r) % hopIds.size(); if (const float v = (hopWins[j] + .3f) / (hopTries[j] + 6); v > high) high = v, k = j; }
          return k;
        };
        auto normal = [&] { return (float)(sqrt(-2 * log(max(1e-12, uniform01(r)))) * cos(6.283185307 * uniform01(r))); };
        auto fresh = [&] { s->pool.clear(), s->known.clear(), s->places.clear(), s->fresh.clear(), s->lp.start(s->rest, s->dance); };
        auto openNode = [&] { Node n; memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p.dance & ~(1ULL << 63) & ~1ULL; return n; };
        // new halves for one board: with each other they have been compared already, now with those of before. Returns the pair with the fewest visits too many
        auto join = [&](u64 low, int square, const vector<Col>& halves) {
          Pair x;
          lock_guard<mutex> g(mu3);
          Known2& b = archive[boardKey(low, square)];
          for (auto& c : halves) {
            if (!b.had.insert(mixKey(mixKey(c->v.a, c->v.b, c->v.c), c->T, c->walk)).second) continue;
            for (auto& o : c->walk ? b.ways : b.walks) {
              if (o->T + c->T < cut || o->T + c->T > longest) continue;
              const int k = clash(o->v, c->v);
              joined++;
              if (k > x.over) continue;
              const Col &a = c->walk ? o : c, &w2 = c->walk ? c : o;
              const int e = k ? excess(*a, *w2) : 0;
              if (e < x.over || (e == x.over && o->T + c->T > x.T)) x.over = e, x.T = o->T + c->T, x.way = a, x.walk = w2;
            }
            auto& list = c->walk ? b.walks : b.ways;
            if (list.size() < 600) list.push_back(c); else list[rng(r) % list.size()] = c;
          }
          return x;
        };
        auto isTour = [&](const Pair& x) {
          s->best = max(top, record), s->bestTour.clear(), s->tour(*x.way, *x.walk);
          if (s->bestTour.empty()) return;
          lock_guard<mutex> g(mu2);
          if (s->best <= top) return;
          top = s->best;
          printf("*** %d minutes: %s\n", top, movesText(s->bestTour).c_str()), fflush(stdout);
          ofstream(out + ".legal", ios::app) << top << '\t' << movesText(s->bestTour) << '\n';
        };
        // the way that fits this walk best; into the elite if it is good enough
        auto findWay = [&](const Col& c) {
          { lock_guard<mutex> g(mu3); if (const auto it = archive.find(boardKey(c->low, c->square)); it != archive.end() && it->second.dead >= 3 && it->second.ways.empty()) { skipped++; return Pair(); } }
          fresh();
          Node n = openNode();
          n.squares = 1ULL << c->square, n.forceLow = c->low, n.forceUp = p.dance & ~c->low;
          Duals d;
          const float base = 6 * (float)uniform01(r), soft = 55 + 35 * (float)uniform01(r);
          for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const int k = times(c->v, q); for (int j = 0; j < 3; j++) d.by[j][q] = j >= 3 - k ? soft : base; }
          s->best = max(top, record), s->bestTour.clear();
          s->add(c, false);
          s->findWays(d, n, wayWide, 0);
          Pair x;
          x.walk = c;
          for (auto& a : s->pool) if (!a->walk && a->low == c->low && a->square == c->square && a->T + c->T >= cut && a->T + c->T <= longest) { const int o = excess(*a, *c); if (o < x.over || (o == x.over && a->T + c->T > x.T)) x.over = o, x.T = a->T + c->T, x.way = a; }
          vector<Col> halves{c};
          for (auto& a : s->pool) if (!a->walk && a->low == c->low && a->square == c->square && a->T + c->T >= cut && a->T + c->T <= longest) halves.push_back(a);
          if (!s->bestTour.empty() && s->best > top) {
            lock_guard<mutex> g(mu2);
            if (s->best > top) {
              top = s->best;
              printf("*** %d minutes: %s\n", top, movesText(s->bestTour).c_str()), fflush(stdout);
              ofstream(out + ".legal", ios::app) << top << '\t' << movesText(s->bestTour) << '\n';
            }
          }
          if (halves.size() == 1) { lock_guard<mutex> g(mu3); archive[boardKey(c->low, c->square)].dead++; }
          else if (Pair y = join(c->low, c->square, halves); y.way && better(y, x)) { x = y; if (!y.over) isTour(y); }
          return x;
        };
        auto keyOf = [&](const Column& c) { return mixKey(mixKey(c.v.a, c.v.b, c.v.c), c.low, c.square * 977 + c.T); };
        auto put = [&](Pair& x) {   // caller holds mu2
          asked++, byOver[x.over]++;
          if (!x.way) return;
          x.key = keyOf(*x.walk);
          if ((int)elite.size() >= room && !better(x, elite.back())) return;
          int alike = 0;   // at most twelve of one board
          for (auto& y : elite) alike += y.walk->low == x.walk->low && y.walk->square == x.walk->square && !better(x, y);
          if (alike >= 12) { dropped++; return; }
          elite.insert(upper_bound(elite.begin(), elite.end(), x, better), x), gains++;
          if ((int)elite.size() > room) elite.pop_back();
          if (x.over <= 1) { string t2; for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1) && times(x.way->v, q) + times(x.walk->v, q) > 3) t2 += " " + nm(q); ofstream(out + ".near", ios::app) << x.T << '\t' << x.over << '\t' << hexOf(x.walk->low) << ' ' << nm(x.walk->square) << t2 << '\t' << movesText(x.way->m) << " +" << x.way->wait << " | " << movesText(x.walk->m) << '\n'; }
        };
        while (!stop()) {
          const size_t i = next++;
          if (i < first.size()) {
            { lock_guard<mutex> g(mu2); if (!seen.insert(keyOf(*first[i])).second) continue; }
            Pair x = findWay(first[i]);
            lock_guard<mutex> g(mu2);
            put(x);
            continue;
          }
          Pair x;
          {
            lock_guard<mutex> g(mu2);
            if (elite.empty()) { if (i > first.size() + 200) return; this_thread::sleep_for(chrono::milliseconds(50)); continue; }   // nothing long enough at all
            // rather one of the first, and one that has not been tried often
            size_t k = 0;
            double low = 1e9;
            for (int t2 = 0; t2 < 6; t2++) { const size_t j = (size_t)(pow(uniform01(r), 2.5) * elite.size()); const double v = elite[j].over + .25 * elite[j].tries + .3 * uniform01(r); if (v < low) low = v, k = j; }
            elite[k].tries++, x = elite[k], steps++;
          }
          if (uniform01(r) < .5) {   // the other way round: ways that avoid what the walk uses, to its board and to others like it, and then the best walks from those boards
            fresh();
            Node n = openNode();
            static const double opens2[] = {.04, .1, .25, .6};
            const double open = opens2[rng(r) % 4];
            for (u64 t2 = p.dance; t2; t2 &= t2 - 1) if (const int o = __builtin_ctzll(t2); uniform01(r) >= open) (x.walk->low >> o & 1 ? n.forceLow : n.forceUp) |= 1ULL << o;
            if (uniform01(r) < .4) n.squares = 1ULL << x.walk->square;
            Duals d;
            const float base = 5 * (float)uniform01(r), soft = 40 + 35 * (float)uniform01(r), wide = uniform01(r) < .3 ? 0 : 8 * (float)uniform01(r);
            for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const int k = times(x.walk->v, q); const float z = wide * normal(); for (int j = 0; j < 3; j++) d.by[j][q] = max(0.f, (j >= 3 - k ? soft : base) + z); d.at[q] = 6 * normal(); }
            for (int q = 0; q < 64; q++) if (p.dance >> q & 1) d.low[q] = 5 * normal();
            s->findWays(d, n, wayWide, 0);
            vector<pair<double, Col>> found;
            for (auto& c : s->pool) if (!c->walk) found.push_back({-s->worth(*c, d) + 10 * uniform01(r), c});
            sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
            vector<Col> some;
            set<pair<u64, int>> boards;
            {
              lock_guard<mutex> g(mu2);
              for (auto& y : found) if (some.size() < 5 && boards.insert({y.second->low, y.second->square}).second && seen.insert(keyOf(*y.second) * 31 + 7).second) some.push_back(y.second);
            }
            for (auto& a : some) {
              // the best walk from there
              fresh();
              Node m = openNode();
              m.squares = 1ULL << a->square, m.forceLow = a->low, m.forceUp = p.dance & ~a->low;
              Duals e;
              const float base2 = 3 * (float)uniform01(r), soft2 = 34 + 14 * (float)uniform01(r);
              for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const int k = times(a->v, q); for (int j = 0; j < 3; j++) e.by[j][q] = j < k ? soft2 : base2; }
              s->best = max(top, record), s->bestTour.clear();
              s->add(a, false);
              s->findWalks(e, m, walkWide, 0);
              for (int h = 0; h < 3 && !hopIds.empty(); h++) {
                int k;
                { lock_guard<mutex> g(mu2); k = pickHop(), hopTries[k]++; }
                s->oneHop = hopIds[k], s->findWalks(e, m, walkWide / 2, 0), s->oneHop = -1;
                int least2 = 99;
                for (auto& c : s->pool) if (c->walk && c->family == hopIds[k] && a->T + c->T >= cut && a->T + c->T <= longest) least2 = min(least2, excess(*a, *c));
                if (getenv("FITDEBUG")) { int n2 = 0, T2 = 0, e2 = 99; for (auto& c : s->pool) if (c->walk && c->family == hopIds[k]) { n2++, T2 = max(T2, a->T + c->T); e2 = min(e2, excess(*a, *c)); } lock_guard<mutex> g(mu2); printf("hop %s %s: %d walks, longest %d, least excess %d; playable %d best %.0f, bad %ld good %ld\n", Families::name(F.list[hopIds[k]]).c_str(), nm(F.list[hopIds[k]].last).c_str(), n2, T2, e2, (int)s->w->playable, s->w->best, s->badWalks, s->goodWalks), fflush(stdout); }
                if (least2 <= 2) { lock_guard<mutex> g(mu2); hopWins[k] += least2 == 2 ? 1 : 6, hopPairs++; }
              }
              vector<pair<pair<int, int>, Col>> l;
              for (auto& c : s->pool) if (c->walk && a->T + c->T >= cut && a->T + c->T <= longest) l.push_back({{excess(*a, *c), -a->T - c->T}, c});
              sort(l.begin(), l.end(), [](auto& u, auto& v) { return u.first < v.first; });
              const string legal = s->bestTour.empty() ? "" : movesText(s->bestTour);
              const int T1 = s->best;
              {
                vector<Col> halves{a};
                for (auto& y : l) halves.push_back(y.second);
                if (halves.size() > 1) if (Pair y = join(a->low, a->square, halves); y.way) { if (!y.over) isTour(y); if (y.over <= 2) { lock_guard<mutex> g(mu2); put(y); } }
              }
              vector<Col> next2;
              {
                lock_guard<mutex> g(mu2);
                turned++, boardsHad += !l.empty();
                if (!legal.empty() && T1 > top) { top = T1; printf("*** %d minutes: %s\n", top, legal.c_str()), fflush(stdout); ofstream(out + ".legal", ios::app) << top << '\t' << legal << '\n'; }
                for (auto& y : l) if (next2.size() < 2 && y.first.first <= x.over + 3 && seen.insert(keyOf(*y.second)).second) next2.push_back(y.second);
              }
              for (auto& c : next2) { Pair y = findWay(c); lock_guard<mutex> g(mu2); put(y); }
            }
            continue;
          }
          // a walk that avoids what the way has used up
          fresh();
          Node n = openNode();
          static const double opens[] = {0, .08, .2, .5};
          const double open = opens[rng(r) % 4];
          for (u64 t2 = p.dance; t2; t2 &= t2 - 1) if (const int o = __builtin_ctzll(t2); uniform01(r) >= open) (x.way->low >> o & 1 ? n.forceLow : n.forceUp) |= 1ULL << o;
          const bool stay = uniform01(r) < .6;
          if (stay) n.squares = 1ULL << x.way->square;
          Duals d;
          const float base = 4 * (float)uniform01(r), soft = 34 + 14 * (float)uniform01(r), wide = uniform01(r) < .3 ? 0 : 8 * (float)uniform01(r);
          for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const int k = times(x.way->v, q); const float z = wide * normal(); for (int j = 0; j < 3; j++) d.by[j][q] = max(0.f, (j < k ? soft : base) + z); d.at[q] = stay ? 0 : 6 * normal(); }
          for (int q = 0; q < 64; q++) if (p.dance >> q & 1) d.low[q] = 5 * normal();
          if (!hopIds.empty() && uniform01(r) < .5) { { lock_guard<mutex> g(mu2); s->oneHop = hopIds[pickHop()]; } s->findWalks(d, n, walkWide, 0), s->oneHop = -1; }
          else s->findWalks(d, n, walkWide, 0);
          vector<pair<double, Col>> found;
          for (auto& c : s->pool) if (c->walk) {
            float most = s->firstSum + 75;
            const State b = s->boardOf(c->low, c->square);
            for (int q = 0; q < 64; q++) most -= b.z[q];
            if (c->T + most >= cut) found.push_back({-s->worth(*c, d) + 12 * uniform01(r), c});
          }
          sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
          vector<Col> some;
          {
            lock_guard<mutex> g(mu2);
            for (auto& y : found) if (some.size() < 6 && seen.insert(keyOf(*y.second)).second) some.push_back(y.second);
          }
          for (auto& c : some) {
            Pair y = findWay(c);
            lock_guard<mutex> g(mu2);
            put(y);
          }
          lock_guard<mutex> g(mu2);
          if (seconds() - told > 60) {
            told = seconds();
            map<int, int> now;
            for (auto& y : elite) now[y.over]++;
            time_t t3 = time(nullptr);
            char c[32];
            strftime(c, sizeof c, "%H:%M:%S", localtime(&t3));
            printf("%s %ld steps, %ld walks with their best ways (%ld other boards, %ld of them with a long enough walk; %ld left out, board known to be dead; %ld M pairs; %ld good ones with a hop); visits too many:", c, steps, asked, turned, boardsHad, skipped, joined / 1000000, hopPairs);
            for (auto& y : byOver) if (y.first <= 6 || y.first == 99) printf(" %d: %ld", y.first, y.second);
            if (!hopIds.empty()) { vector<pair<float, int>> l2; for (size_t i2 = 0; i2 < hopIds.size(); i2++) l2.push_back({-(hopWins[i2] + .3f) / (hopTries[i2] + 6), (int)i2}); sort(l2.begin(), l2.end()); printf("; hops"); for (int i2 = 0; i2 < 4; i2++) printf(" %s %s %.0f/%.0f", Families::name(F.list[hopIds[l2[i2].second]]).substr(16).c_str(), nm(F.list[hopIds[l2[i2].second]].last).c_str(), hopWins[l2[i2].second], hopTries[l2[i2].second]); }
            printf("; elite");
            for (auto& y : now) printf(" %d: %d", y.first, y.second);
            set<pair<u64, int>> boards;
            for (auto& y : elite) if (y.over == elite[0].over) boards.insert({y.walk->low, y.walk->square});
            printf("; the first %d minutes, %zu boards with %d; longest legal %d\n", elite.empty() ? 0 : elite[0].T, boards.size(), elite.empty() ? 0 : elite[0].over, top), fflush(stdout);
          }
        }
      });
      for (auto& x : th) x.join();
      if (stop()) break;
    }
    return 0;
  }
  // COMPLETE=WIDTH,WIDTH (beams for ways, for walks): every half in the store of each pattern (KEEP=20000 in a run before) gets the best other half that its visits allow. No linear program, only whole
  // tours: the ways and the walks of a linear program stand on thousands of boards, and hardly any board has both.
  if (const char* e = getenv("COMPLETE")) {
    int wayWide = 500, walkWide = 200;
    sscanf(e, "%d,%d", &wayWide, &walkWide);
    const float price = getenv("PRICE") ? atof(getenv("PRICE")) : 3;   // of a visit while ways are looked for: a little, so that short ones come first
    mutex mu2;
    long tried[2] = {}, had[2] = {}, reached = 0;
    map<int, long> hist[2], tooMany;
    map<string, long> near;
    int top = record;
    for (auto& pp : patterns) {
      Pattern& p = *pp;
      { Solver s; s.F = &F; fetch(p, s); if (const auto it = prices.find(p.name); it != prices.end()) p.center = it->second; else for (int q = 1; q < 63; q++) p.center.setAll(q, p.dance >> q & 1 ? 0 : 25);
        vector<pair<double, Col>> l[2];
        s.p = &p;
        for (auto& c : p.columns) {
          if (c->walk) {   // together with the best way there could be to that board: is it long enough?
            float most = s.firstSum + 75;
            const State b = s.boardOf(c->low, c->square);
            for (int q = 0; q < 64; q++) most -= b.z[q];
            if (c->T + most < cut) continue;
          }
          l[c->walk].push_back({-s.worth(*c, p.center), c});
        }
        p.columns.clear();
        for (auto& x : l) sort(x.begin(), x.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (size_t i = 0; i < max(l[0].size(), l[1].size()); i++) for (auto& x : l) if (i < x.size()) p.columns.push_back(x[i].second);
        printf("%s: %zu ways, %zu walks\n", p.name.c_str(), l[0].size(), l[1].size()), fflush(stdout); }
      atomic<size_t> next{0};
      double told = seconds();
      vector<thread> th;
      for (int id = 0; id < threads; id++) th.emplace_back([&, id] {
        auto s = make_unique<Solver>();
        for (auto& l : lines) s->lines.push_back(l.get());
        s->b.net = lines[0].get(), s->F = &F, s->cut = cut, s->r = 7919ULL * (id + 1) + (u64)time(nullptr) * 1000003, s->plain = nets[0].get();
        for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
        s->begin(&p);
        for (size_t i; (i = next++) < p.columns.size() && !stop();) {
          const Col& c = p.columns[i];
          s->pool.clear(), s->known.clear(), s->places.clear(), s->fresh.clear(), s->lp.start(s->rest, s->dance);
          s->best = 0, s->bestTour.clear(), s->add(c, false);
          Node n;
          memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p.dance & ~(1ULL << 63) & ~1ULL;
          static const bool onlyWalks = getenv("SOFT") != nullptr;
          if (onlyWalks && !c->walk) continue;
          if (!c->walk) s->judge(*c, n, walkWide, 0);
          else {
            for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) n.way[q] = 3 - times(c->v, q);
            n.squares = 1ULL << c->square, n.forceLow = c->low, n.forceUp = p.dance & ~c->low;
            Duals d;
            for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) d.setAll(q, price);
            // SOFT=60: visits that the walk needs itself may be used all the same, for so many minutes each. How many are too many at least?
            static const float soft = getenv("SOFT") ? atof(getenv("SOFT")) : 0;
            if (soft > 0) for (int q = 1; q < 63; q++) if (!(p.dance >> q & 1)) { const int k = times(c->v, q); for (int j = 3 - k; j < 3; j++) d.by[j][q] = soft; n.way[q] = 3; }
            s->findWays(d, n, wayWide, 0);
            if (soft > 0) {
              int least2 = 99, T = 0;
              const Column* w = nullptr;
              for (auto& a : s->pool) if (!a->walk && a->low == c->low && a->square == c->square && a->T + c->T >= cut) { int over = 0; for (int q = 1; q < 63; q++) over += max(0, times(a->v, q) + times(c->v, q) - 3); if (over < least2 || (over == least2 && a->T + c->T > T)) least2 = over, T = a->T + c->T, w = a.get(); }
              lock_guard<mutex> g(mu2);
              tooMany[least2]++;
              if (w && least2 <= 1) { string t2; for (int q = 1; q < 63; q++) if (times(w->v, q) + times(c->v, q) > 3) t2 += " " + nm(q); near[to_string(T) + t2]++; ofstream(out + ".near", ios::app) << T << '\t' << least2 << '\t' << hexOf(c->low) << ' ' << nm(c->square) << t2 << '\t' << movesText(w->m) << " +" << w->wait << " | " << movesText(c->m) << '\n'; }
            }
          }
          lock_guard<mutex> g(mu2);
          tried[c->walk]++, had[c->walk] += s->best > 0, reached += s->best >= cut, hist[c->walk][s->best / 10 * 10]++;
          if (s->best > top) {
            top = s->best;
            printf("*** %d minutes: %s\n", top, movesText(s->bestTour).c_str()), fflush(stdout);
            ofstream(out + ".legal", ios::app) << top << '\t' << movesText(s->bestTour) << '\n';
          }
          if (s->best >= least) ofstream(out + ".tours", ios::app) << s->best << "\t0\t" << hexOf(p.dance) << "\t" << nm(s->bestTour[s->bestTour.size() - 2].q) << '\t' << movesText(s->bestTour) << '\n';
          if (seconds() - told > 60) { told = seconds(); printf("%.0f s: %ld ways (%ld with a walk), %ld walks (%ld with a way), %ld tours of %d or more; longest so far %d\n", seconds() - t0, tried[0], had[0], tried[1], had[1], reached, cut, max(hist[0].empty() ? 0 : hist[0].rbegin()->first, hist[1].empty() ? 0 : hist[1].rbegin()->first)), fflush(stdout); }
        }
      });
      for (auto& x : th) x.join();
      if (stop()) break;
    }
    if (!tooMany.empty()) { printf("walks by the fewest visits too many of a tour of %d or more:", cut); for (auto& x : tooMany) printf(" %d: %ld", x.first, x.second); printf("\n"); for (auto& x : near) printf("  %s: %ld\n", x.first.c_str(), x.second); }
    for (int walk = 0; walk < 2; walk++) { printf("%s: %ld tried, %ld completed; longest tours:", walk ? "walks" : "ways", tried[walk], had[walk]); int n = 0; for (auto it = hist[walk].rbegin(); it != hist[walk].rend() && n < 14; ++it, n++) printf(" %d: %ld", it->first, it->second); printf("\n"); }
    return 0;
  }
  auto worker = [&](int id) {
    this_thread::sleep_for(chrono::milliseconds(200 * id));
    auto s = make_unique<Solver>();
    for (auto& l : lines) s->lines.push_back(l.get());
    s->b.net = lines[0].get(), s->F = &F, s->cut = cut, s->r = 1000003ULL * (id + 1) + 17 + (u64)time(nullptr) * 7, s->plain = nets[0].get(), s->tell = getenv("TELL") != nullptr, s->lessons = lessonFile != nullptr, s->drill = lessonFile && again;
    for (size_t i = nets.size() > 1; i < nets.size(); i++) s->nets.push_back(nets[i].get());
    if (getenv("WAYS")) s->wayWidth = atoi(getenv("WAYS"));
    if (getenv("WALKS")) s->walkWidth = atoi(getenv("WALKS"));
    for (int i = 0; i < 9; i++) rng(s->r);
    static const bool diving = getenv("DIVE") != nullptr;
    static atomic<long> dives{0}, steps{0}, boards{0};
    static atomic<int> diveTop{0};
    if (diving) while (!stop()) {
      Pattern* p = patterns[uniform01(s->r) < .5 ? 0 : rng(s->r) % patterns.size()].get();   // the first one gets half of the time
      {
        unique_lock<mutex> g(mu);
        if (!p->started) {
          p->started = true, p->busy++;
          if (store && p->columns.empty()) fetch(*p, *s), s->p = nullptr;
          if (const auto it = prices.find(p->name); it != prices.end()) p->center = it->second; else for (int q = 1; q < 63; q++) p->center.setAll(q, p->dance >> q & 1 ? 0 : 25);
          g.unlock();
          s->begin(p);
          Node n;
          memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p->dance & ~(1ULL << 63) & ~1ULL, n.center = p->center;
          s->load(n), s->findWays(n.center, n, s->wayWidth, 0), s->findWalks(n.center, n, s->walkWidth, 0);
          if (!Solver::hopsOf.empty()) s->askHops(n.center, n, 60);
          s->store(n), p->busy--, p->rounds = 1;
          continue;
        }
      }
      if (!p->rounds) { this_thread::sleep_for(chrono::milliseconds(300)); continue; }
      if (s->p != p) s->begin(p);
      Node n;
      memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p->dance & ~(1ULL << 63) & ~1ULL;
      n.center = p->center;
      const float level = .8f + .5f * (float)uniform01(s->r), spreadBy = 12 * (float)uniform01(s->r);
      for (int q = 0; q < 64; q++) for (auto& b2 : n.center.by) b2[q] *= level * exp(.6f * (float)(uniform01(s->r) - .5));
      for (int q = 0; q < 64; q++) n.center.low[q] += spreadBy * (float)(uniform01(s->r) - .5), n.center.at[q] += spreadBy * (float)(uniform01(s->r) - .5);
      const double t = seconds();
      s->load(n);
      const long b0 = s->diveBoards;
      s->diveTop = 0;
      steps += s->dive(n, t + 240), dives++, boards += s->diveBoards - b0;
      if (s->diveTop > diveTop) diveTop = s->diveTop;
      s->store(n);
      lock_guard<mutex> g(mu);
      p->nodes++, allNodes++;
      if (s->best > p->best) p->best = s->best, p->bestTour = s->bestTour;
      if (p->best > record) {
        record = p->best;
        printf("*** %d minutes: %s\n", record, movesText(p->bestTour).c_str()), fflush(stdout);
        ofstream(out + ".legal", ios::app) << record << '\t' << movesText(p->bestTour) << '\n';
      }
      if (dives % 20 == 0) printf("%ld dives, %.1f steps each, %ld down to one board (highest mixture there %d), %.1f s each; best tour of %s: %d; %zu columns\n", (long)dives, (double)steps / dives, (long)boards, (int)diveTop, (seconds() - t0) * threads / dives, p->name.c_str(), p->best, p->columns.size()), fflush(stdout);
      if (p->columns.size() > 200000) {   // keep the better half
        vector<pair<double, Col>> l;
        lock_guard<mutex> g2(p->mu);
        for (auto& c : p->columns) l.push_back({-s->worth(*c, p->center) + (c->walk ? 0 : -9000), c});
        for (int walk = 0; walk < 2; walk++) {
          vector<pair<double, Col>> part;
          for (auto& x : l) if (x.second->walk == (bool)walk) part.push_back(x);
          sort(part.begin(), part.end());
          if (!walk) p->columns.clear(), p->known.clear(), p->places.clear();
          for (size_t i = 0; i < part.size() && i < 50000; i++) if (p->known.emplace(part[i].second->key(), (int)p->columns.size()).second) p->columns.push_back(part[i].second);
        }
      }
    }
    while (!stop()) {
      Pattern* p = nullptr;
      Node n;
      bool first = false;
      {
        unique_lock<mutex> g(mu);
        if (s->drill) {   // any pattern, also several threads on one; what they find together makes better teachers
          static const size_t often = getenv("OFTEN") ? atoi(getenv("OFTEN")) : 0;   // the first OFTEN patterns get 40 % of the time
          p = patterns[rng(s->r) % (often && uniform01(s->r) < .4 ? min(often, patterns.size()) : patterns.size())].get(), first = p->started = true;
          if (!p->busy && p->columns.size() > 25000) p->columns = p->given, p->known.clear(), p->places.clear();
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
          if (store && p->columns.empty()) fetch(*p, *s), s->p = nullptr;
        }
        if (!p) {
          if (!active && !waiting) { if (!again) return; for (auto& x : patterns) x->started = x->done = x->quick = false, x->open.clear(), x->columns = x->given, x->known.clear(), x->places.clear(), x->best = 0, x->nodes = 0, x->seconds = 0; continue; }
          g.unlock(), this_thread::sleep_for(chrono::milliseconds(200));
          continue;
        }
        if (first) {
          memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk);
          int d = 999;
          const u64 dance = p->dance;
          n.squares = ~dance & ~(1ULL << 63) & ~1ULL;
          if (p->meet) n.squares = 1ULL << p->meet;
          if (p->fixed) n.squares = 1ULL << p->boardAt, n.forceLow = p->boardLow, n.forceUp = dance & ~p->boardLow;
          for (int q = 1; q < 63; q++) n.center.setAll(q, dance >> q & 1 ? 0 : 25);
          for (auto& x : prices) if (const int k = distance(x.first, p->name); k < d) d = k, n.center = x.second;
          if (p->known0 && d > 0) n.center = p->center;
          vector<pair<int, const Duals*>> like;
          for (auto& x : prices) like.push_back({distance(x.first, p->name), &x.second});
          const size_t some = min<size_t>(like.size(), 4);
          partial_sort(like.begin(), like.begin() + some, like.end());
          s->others.clear();
          for (size_t i = 0; i < some; i++) s->others.push_back(*like[i].second);
          // prices of another set: squares that have changed sides begin with an average
          for (int q = 1; q < 63; q++) if (dance >> q & 1) n.center.setAll(q, 0), n.center.at[q] = 0; else { n.center.low[q] = 0; if (d >= 2 && n.center.mean(q) == 0) n.center.setAll(q, 25); }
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
      static const double nodeTime = getenv("NODETIME") ? atof(getenv("NODETIME")) : 120;
      if (n.bound >= s->goal()) bound = s->work(n, children, t + (s->drill ? each : first ? rootTime : nodeTime), first);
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
      if (s->tell) printf(" %s: node %d (depth %d): %.1f, %zu open (highest %.1f), %zu columns, best tour %d; ways %ld runs %.0f s, walks %ld runs %.0f s, lp %.0f s, choice of the branch %.0f s; %ld rounds, %ld quick checks %.0f s, %ld checks %.0f s (hops %.0f s), walks for given ways %.0f s\n", p->name.c_str(), p->nodes, n.depth, bound, p->open.size(), p->top(), p->columns.size(), p->best, s->wayRuns, s->waySeconds, s->walkRuns, s->walkSeconds, s->lpSeconds, s->branchSeconds, s->rounds, s->quickChecks, s->quickSeconds, s->checks, s->checkSeconds, s->hopSeconds, s->givenSeconds), fflush(stdout);
      if (s->drill) finished++, p->open.clear();
      else if (p->open.empty() && !p->busy && !p->done) {
        p->done = true, finished++, quick += p->quick;
        ofstream(out + ".txt", ios::app) << fixed << setprecision(1) << p->root << '\t' << (p->seconds > each ? p->last : 0.) << '\t' << p->best << '\t' << p->nodes << '\t' << p->seconds << '\t' << p->name << '\t' << p->columns.size() << '\t' << p->mixture << '\n';
        ofstream f(out + ".duals", ios::app);
        f << p->name << " |";
        for (auto* v : p->center.parts()) for (float x : *v) f << ' ' << x;
        f << '\n';
        if (store && p->mixture > cut - 250 && p->columns.size() > 50) keep(*p, *s);
        if (!again) p->columns.clear(), p->columns.shrink_to_fit(), p->known.clear(), p->places.clear();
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
  if (store && getenv("KEEP")) {   // KEEP=n: what is known about unfinished patterns is kept too
    Solver s;
    s.F = &F;
    for (auto& p : patterns) if (p->started && !p->done && p->columns.size() > 500) s.begin(p.get()), keep(*p, s), printf("%zu columns of %s\n", p->columns.size(), p->name.c_str());
  }
}
