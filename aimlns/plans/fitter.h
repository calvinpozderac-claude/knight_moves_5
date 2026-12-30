// fitter.h: whole tours of one pattern, put together from halves that are renewed in turn (SCAN in patterns.cpp, for many patterns side by side; FIT there is the first version, for one pattern).
//
// A pair is a way and a walk that meet on the same board, with `over` visits too many (none: a legal tour). For the way at hand walks are looked for that avoid the squares the way has used up,
// with some groups of dance squares left open, so that the board may change; for the walk at hand ways likewise; and every new half gets the other half that fits it best. The pairs with the
// fewest visits too many go on, the longest first. Their tours are at most `margin` minutes shorter than the longest legal one so far, so that the bar rises with every success.
// Control of 2026-12-30: from tours of 10,290 to 10,319 minutes FIT was back at 10,382 in one minute.
#pragma once
#include <functional>
#include <time.h>
static double threadSeconds() { timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + 1e-9 * t.tv_nsec; }

struct FitPair { Col way, walk; int over = 99, T = 0, tries = 0; u64 dance = 0; };

// How often does each kind of question lead to a pair that is better than the one it began with, and what does it cost? kind: 0 ways, 1 walks, 2 from nothing; then the share of open groups and noise
struct FitCounts {
  struct One { double time = 0; long n = 0, fewer = 0, worthier = 0; };
  mutex mu;
  map<string, One> of;
  void add(const string& name, double time, bool fewer, bool worthier) { lock_guard<mutex> g(mu); auto& x = of[name]; x.time += time, x.n++, x.fewer += fewer, x.worthier += worthier; }
  void print() { lock_guard<mutex> g(mu); for (auto& [name, x] : of) printf("  %-34s %7ld times, %5.0f ms each; closer %.2f%%, better by minutes %.2f%%; per minute %.2f, %.2f\n", name.c_str(), x.n, 1000 * x.time / x.n, 100. * x.fewer / x.n, 100. * x.worthier / x.n, 60 * x.fewer / x.time, 60 * x.worthier / x.time); fflush(stdout); }
};
static FitCounts fitCounts;

struct Fitter {
  static inline thread_local FitPair child;   // the best pair that the last question led to
  static inline thread_local vector<string> how;   // what was asked: every part of it is counted alone
  static inline thread_local int childRank = 0, rank = 0;
  static string bin(const char* name, float x, float width) { char s[60]; snprintf(s, sizeof s, "%s %3.0f-%.0f", name, floor(x / width) * width, floor(x / width) * width + width); return s; }
  Pattern* p = nullptr;
  mutex mu;                      // for all that follows
  vector<FitPair> elite, foreign;   // foreign: pairs of a pattern like this one, to begin with
  vector<Col> first;             // walks to begin with
  size_t next = 0;
  unordered_set<u64> seen;       // walks that had their best way looked for, ways that had their walk
  struct Halves { vector<Col> ways, walks; unordered_set<u64> had; };
  unordered_map<u64, Halves> archive;   // all halves by board: every new one is held against all others for the same board
  unordered_map<u64, int> dead;  // boards: how often no way was found there that was long enough
  size_t archived = 0, archiveMost = 40000;
  atomic<int> best{0}, cut{0};
  int prior = 0, known = 0;      // prior: what is expected of it before it had any time; known: the longest tour of this pattern in the files
  int margin = 40, longest = 99999, room = 400, wayWide = 500, walkWide = 200;
  vector<Move> bestTour;
  double time = 0, bestTime = 0; // seconds of the processor; when the best tour came
  int busy = 0;
  bool spread = false;           // its neighbours are known
  long steps = 0, asked = 0, skipped = 0;
  Duals prices;                  // of a linear program for this pattern or one like it
  bool priced = false;
  string from;                   // the pattern it comes from
  static inline const bool counting = getenv("COUNTS") != nullptr;
  function<void(Fitter&)> tell;  // called with every longer legal tour
  const atomic<bool>* halt = nullptr;

  static u64 boardKey(u64 low, int square) { return mixKey(low, square + 77); }
  static u64 keyOf(const Column& c) { return mixKey(mixKey(c.v.a, c.v.b, c.v.c), c.low, c.square * 977 + c.T); }
  // lambda > 0: a visit too many counts as so many minutes. 0: the fewest visits too many come first, whatever the minutes are
  float lambda = 0, power = 2.5, tired = .25;
  float value(const FitPair& x) const { return x.T - lambda * x.over; }
  static bool closer(const FitPair& a, const FitPair& b) { return a.over != b.over ? a.over < b.over : a.T > b.T; }
  bool better(const FitPair& a, const FitPair& b) const { return lambda > 0 ? value(a) != value(b) ? value(a) > value(b) : a.over < b.over : closer(a, b); }
  static float normal(u64& r) { return (float)(sqrt(-2 * log(max(1e-12, uniform01(r)))) * cos(6.283185307 * uniform01(r))); }
  int excess(const Column& a, const Column& c) const { int over = 0; for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) over += max(0, times(a.v, q) + times(c.v, q) - 3); return over; }
  atomic<int> hope{0};           // minutes of the best pair so far, 40 less for every visit too many
  int longestWith(int over) { lock_guard<mutex> g(mu); int T = 0; for (auto& x : elite) if (x.over == over) T = max(T, x.T); return T; }   // the longest near miss with so many visits too many
  bool fits(int T) const { return T >= cut && T <= longest; }
  static void fresh(Solver& s) { s.pool.clear(), s.known.clear(), s.places.clear(), s.fresh.clear(), s.lp.start(s.rest, s.dance); }
  Node openNode() const { Node n; memset(n.way, 3, sizeof n.way), memset(n.walk, 3, sizeof n.walk), n.squares = ~p->dance & ~(1ULL << 63) & ~1ULL; return n; }
  Node boardNode(u64 low, int square) const { Node n = openNode(); n.squares = 1ULL << square, n.forceLow = low & p->dance, n.forceUp = p->dance & ~low; return n; }
  void begin(Solver& s) const { s.best = best, s.bestTour.clear(); }

  // Dances with hops (HOPS=1): each turns the groups of other dance squares over, so other waits are needed from the same board. Those that led to good pairs are asked more often.
  vector<int> hopIds;
  vector<float> hopWins, hopTries;
  long hopPairs = 0;
  void findHops(const Families& F) {   // once, before the first step
    const auto it = Solver::hopsOf.find(p->dance | (p->at[63] == p->up ? 1ULL << G8 : 0));
    if (it == Solver::hopsOf.end()) return;
    hopIds = it->second, hopTries.assign(hopIds.size(), 0), hopWins.assign(hopIds.size(), 0);
    for (size_t i = 0; i < hopIds.size(); i++) { const int k = PC(F.list[hopIds[i]].flip); hopWins[i] = k <= 3 ? 4 : k <= 6 ? 1.5f : k >= 27 ? 1.5f : 0; }   // small changes first
  }
  int pickHop(u64& r) {   // a number in hopIds; caller holds mu
    if (uniform01(r) < .4) return rng(r) % hopIds.size();
    int k = 0;
    float high = -1;
    for (int i = 0; i < 12; i++) { const int j = rng(r) % hopIds.size(); if (const float v = (hopWins[j] + .3f) / (hopTries[j] + 6); v > high) high = v, k = j; }
    return k;
  }
  // has the solver put a longer legal tour together?
  void harvest(Solver& s) {
    if (s.bestTour.empty() || s.best <= best) { s.bestTour.clear(); return; }
    lock_guard<mutex> g(mu);
    if (s.best > best) {
      best = s.best, bestTour = s.bestTour, bestTime = time;
      if (best - margin > cut) { cut = best - margin; elite.erase(remove_if(elite.begin(), elite.end(), [&](const FitPair& x) { return x.T < cut; }), elite.end()); }
      if (tell) tell(*this);
    }
    s.bestTour.clear();
  }
  // new halves for one board against each other and those of before; returns the pair with the fewest visits too many
  FitPair join(Solver& s, u64 low, int square, const vector<Col>& halves) {
    FitPair x;
    {
      lock_guard<mutex> g(mu);
      if (archived > archiveMost) archive.clear(), archived = 0;
      Halves& b = archive[boardKey(low, square)];
      for (auto& c : halves) {
        if (!b.had.insert(mixKey(mixKey(c->v.a, c->v.b, c->v.c), c->T, c->walk)).second) continue;
        for (auto& o : c->walk ? b.ways : b.walks) {
          if (!fits(o->T + c->T)) continue;
          const int k = clash(o->v, c->v);
          if (k > x.over) continue;
          const Col &a = c->walk ? o : c, &w = c->walk ? c : o;
          const int e = k ? excess(*a, *w) : 0;
          if (e < x.over || (e == x.over && o->T + c->T > x.T)) x.over = e, x.T = o->T + c->T, x.way = a, x.walk = w;
        }
        auto& l = c->walk ? b.walks : b.ways;
        if (l.size() < 300) l.push_back(c), archived++; else l[rng(s.r) % l.size()] = c;
      }
    }
    if (x.way && !x.over && x.T > best) begin(s), s.tour(*x.way, *x.walk), harvest(s);
    return x;
  }
  void put(FitPair& x) {   // caller holds mu
    asked++;
    if (x.way && (!child.way || closer(x, child))) child = x, childRank = rank;
    if (x.way && x.T - 40 * x.over > hope) hope = x.T - 40 * x.over;
    if (!x.way || x.T < cut || ((int)elite.size() >= room && !better(x, elite.back()))) return;
    x.dance = p->dance;
    int alike = 0;   // at most twelve of one board
    for (auto& y : elite) if (y.walk->low == x.walk->low && y.walk->square == x.walk->square) { if (y.T == x.T && y.over == x.over && y.walk->v == x.walk->v && y.way->v == x.way->v) return; alike += !better(x, y); }
    if (alike >= 12) return;
    elite.insert(upper_bound(elite.begin(), elite.end(), x, [this](const FitPair& a, const FitPair& b) { return better(a, b); }), x);
    if ((int)elite.size() > room) elite.pop_back();
  }
  // the way that fits this walk best
  FitPair findWay(Solver& s, const Col& c) {
    u64& r = s.r;
    const u64 key = boardKey(c->low, c->square);
    FitPair x;
    { lock_guard<mutex> g(mu); if (const auto it = dead.find(key); it != dead.end() && it->second >= 3) { skipped++; return x; } }
    fresh(s);
    const Node n = boardNode(c->low, c->square);
    Duals d;
    const float base = 6 * (float)uniform01(r), soft = 55 + 35 * (float)uniform01(r);
    for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) { const int k = times(c->v, q); for (int j = 0; j < 3; j++) d.by[j][q] = j >= 3 - k ? soft : base; }
    begin(s), s.add(c, false), s.findWays(d, n, wayWide, 0), harvest(s);
    x.walk = c;
    vector<Col> halves{c};
    for (auto& a : s.pool) if (!a->walk && a->low == c->low && a->square == c->square && fits(a->T + c->T)) {
      const int o = excess(*a, *c);
      if (o < x.over || (o == x.over && a->T + c->T > x.T)) x.over = o, x.T = a->T + c->T, x.way = a;
      halves.push_back(a);
    }
    if (halves.size() == 1) { lock_guard<mutex> g(mu); dead[key]++; return x; }
    if (FitPair y = join(s, c->low, c->square, halves); y.way && closer(y, x)) x = y;
    return x;
  }
  float mostOf(const Solver& s, const Column& c) const { float most = s.firstSum + 75; const State b = s.boardOf(c.low, c.square); for (int q = 0; q < 64; q++) most -= b.z[q]; return most; }   // no way to its board is longer
  // the ways in the pool: from the best few boards the walks that fit, and for the best of these the way again
  void followWays(Solver& s, const Duals& d, int over) {
    u64& r = s.r;
    vector<pair<double, Col>> found;
    for (auto& c : s.pool) if (!c->walk) found.push_back({-s.worth(*c, d) + 10 * uniform01(r), c});
    sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    vector<Col> some;
    set<pair<u64, int>> boards;
    { lock_guard<mutex> g(mu); for (auto& y : found) if (some.size() < 3 && boards.insert({y.second->low, y.second->square}).second && seen.insert(keyOf(*y.second) * 31 + 7).second) some.push_back(y.second); }
    rank = 0;
    for (auto& a : some) {
      rank++;
      fresh(s);
      const Node m = boardNode(a->low, a->square);
      Duals e;
      const float base = 3 * (float)uniform01(r), soft = 34 + 14 * (float)uniform01(r);
      for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) { const int k = times(a->v, q); for (int j = 0; j < 3; j++) e.by[j][q] = j < k ? soft : base; }
      begin(s), s.add(a, false), s.findWalks(e, m, walkWide, 0);
      for (int h = 0; h < 2 && !hopIds.empty(); h++) {
        int k;
        { lock_guard<mutex> g(mu); k = pickHop(r), hopTries[k]++; }
        s.oneHop = hopIds[k], s.findWalks(e, m, walkWide, 0), s.oneHop = -1;
        int least = 99;
        for (auto& c : s.pool) if (c->walk && c->family == hopIds[k] && fits(a->T + c->T)) least = min(least, excess(*a, *c));
        if (least <= max(1, min(over, 6))) { lock_guard<mutex> g(mu); hopWins[k] += least < over ? 4 : 1, hopPairs++; }
      }
      harvest(s);
      vector<pair<pair<int, int>, Col>> l;
      for (auto& c : s.pool) if (c->walk && fits(a->T + c->T)) l.push_back({{excess(*a, *c), -a->T - c->T}, c});
      if (l.empty()) continue;
      sort(l.begin(), l.end(), [](auto& u, auto& v) { return u.first < v.first; });
      vector<Col> halves{a};
      for (auto& y : l) halves.push_back(y.second);
      if (FitPair y = join(s, a->low, a->square, halves); y.way && y.over <= over + 1) { lock_guard<mutex> g(mu); put(y); }
      vector<Col> next2;
      { lock_guard<mutex> g(mu); for (auto& y : l) if (next2.size() < 2 && y.first.first <= over + 3 && seen.insert(keyOf(*y.second)).second) next2.push_back(y.second); }
      for (auto& c : next2) { FitPair y = findWay(s, c); lock_guard<mutex> g(mu); put(y); }
      if (halt && *halt) return;
    }
  }
  // the walks in the pool: for the best few the way that fits
  void followWalks(Solver& s, const Duals& d) {
    u64& r = s.r;
    vector<pair<double, Col>> found;
    for (auto& c : s.pool) if (c->walk && c->T + mostOf(s, *c) >= cut) found.push_back({-s.worth(*c, d) + 12 * uniform01(r), c});
    sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    vector<Col> some;
    { lock_guard<mutex> g(mu); for (auto& y : found) if (some.size() < 4 && seen.insert(keyOf(*y.second)).second) some.push_back(y.second); }
    rank = 0;
    for (auto& c : some) { rank++; FitPair y = findWay(s, c); { lock_guard<mutex> g(mu); put(y); } if (halt && *halt) return; }
  }
  void forceSome(Node& n, u64 low, u64 dance, double open, u64& r) const { for (u64 t = p->dance & dance; t; t &= t - 1) if (const int o = __builtin_ctzll(t); uniform01(r) >= open) (low >> o & 1 ? n.forceLow : n.forceUp) |= 1ULL << o; }
  // ways that avoid what the walk uses, to its board and others like it
  void waysFrom(Solver& s, const FitPair& x) {
    u64& r = s.r;
    fresh(s);
    Node n = openNode();
    static const double opens[] = {.04, .1, .25, .6};
    const double u0 = uniform01(r);
    const int open = u0 < .4 ? 0 : u0 < .75 ? 1 : u0 < .9 ? 2 : 3;
    forceSome(n, x.walk->low, x.dance, opens[open], r);
    if (uniform01(r) < .4 && !(p->dance >> x.walk->square & 1)) n.squares = 1ULL << x.walk->square;
    Duals d;
    const float base = 5 * (float)uniform01(r), soft = 25 + 75 * (float)uniform01(r), wide = uniform01(r) < .3 ? 0 : 8 * (float)uniform01(r);
    if (counting) how = {"ways", bin("ways, open", 100 * opens[open], 1), PC(n.squares) == 1 ? "ways, same square" : "ways, any square", wide ? wide > 4 ? "ways, much noise" : "ways, noise" : "ways, no noise", bin("ways, soft", soft, 10), bin("ways, base", base, 1)};
    for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) { const int k = times(x.walk->v, q); const float z = wide * normal(r); for (int j = 0; j < 3; j++) d.by[j][q] = max(0.f, (j >= 3 - k ? soft : base) + z); d.at[q] = 6 * normal(r); }
    for (int q = 0; q < 64; q++) if (p->dance >> q & 1) d.low[q] = 5 * normal(r);
    s.findWays(d, n, wayWide, 0), followWays(s, d, x.over);
  }
  // walks that avoid what the way has used up
  void walksFrom(Solver& s, const FitPair& x) {
    u64& r = s.r;
    fresh(s);
    Node n = openNode();
    static const double opens[] = {0, .08, .2, .5};
    const double u0 = uniform01(r);
    const int open = u0 < .5 ? 0 : u0 < .83 ? 1 : u0 < .97 ? 2 : 3;
    forceSome(n, x.way->low, x.dance, opens[open], r);
    const bool stay = uniform01(r) < .97 && !(p->dance >> x.way->square & 1);   // the same groups with the knight elsewhere: hardly any way leads there
    if (stay) n.squares = 1ULL << x.way->square;
    Duals d;
    const float base = 4 * (float)uniform01(r), soft = 35 + 35 * (float)uniform01(r), wide = uniform01(r) < .3 ? 0 : 8 * (float)uniform01(r);
    if (counting) how = {"walks", bin("walks, open", 100 * opens[open], 1), stay ? "walks, same square" : "walks, any square", wide ? wide > 4 ? "walks, much noise" : "walks, noise" : "walks, no noise", bin("walks, soft", soft, 5), bin("walks, base", base, 1)};
    for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) { const int k = times(x.way->v, q); const float z = wide * normal(r); for (int j = 0; j < 3; j++) d.by[j][q] = max(0.f, (j < k ? soft : base) + z); d.at[q] = stay ? 0 : 6 * normal(r); }
    for (int q = 0; q < 64; q++) if (p->dance >> q & 1) d.low[q] = 5 * normal(r);
    if (!hopIds.empty() && uniform01(r) < .5) { { lock_guard<mutex> g(mu); s.oneHop = hopIds[pickHop(r)]; } s.findWalks(d, n, walkWide, 0), s.oneHop = -1; }
    else s.findWalks(d, n, walkWide, 0);
    followWalks(s, d);
  }
  // no pairs to go on with: halves at the prices of a linear program, or at flat ones
  void blind(Solver& s) {
    u64& r = s.r;
    fresh(s);
    const Node n = openNode();
    Duals d;
    const float level = .6f + .8f * (float)uniform01(r), flat = 6 + 16 * (float)uniform01(r), wide = 10 * (float)uniform01(r);
    const bool use = priced && uniform01(r) < .8;
    for (int q = 1; q < 63; q++) if (!(p->dance >> q & 1)) { const float z = wide * normal(r); for (int j = 0; j < 3; j++) d.by[j][q] = max(0.f, (use ? level * prices.by[j][q] : flat) + z); d.at[q] = (use ? prices.at[q] : 0) + 6 * normal(r); }
    for (int q = 0; q < 64; q++) if (p->dance >> q & 1) d.low[q] = (use ? prices.low[q] : 0) + 5 * normal(r);
    if (rng(r) & 1) s.findWays(d, n, wayWide, 0), followWays(s, d, 99);
    else s.findWalks(d, n, walkWide, 0), followWalks(s, d);
  }
  void step(Solver& s) {
    u64& r = s.r;
    Col c;
    FitPair x;
    int what = 2;
    {
      lock_guard<mutex> g(mu);
      if (next < first.size()) { c = first[next++]; if (!seen.insert(keyOf(*c)).second) return; }
      else {
        steps++;
        if (!foreign.empty() && uniform01(r) < (steps < 25 ? .9 : elite.size() < 40 ? .5 : .02)) x = foreign[(size_t)(pow(uniform01(r), 1.5) * foreign.size())];
        else if (elite.size() < 12 || uniform01(r) < (steps < 60 ? .3 : .02)) what = 0;
        else {   // rather one of the first, and one that has not been tried often
          size_t k = 0;
          double low = 1e9;
          for (int t = 0; t < 6; t++) { const size_t j = (size_t)(pow(uniform01(r), power) * elite.size()); const double v = (lambda > 0 ? -value(elite[j]) / lambda : elite[j].over) + tired * elite[j].tries + .3 * uniform01(r); if (v < low) low = v, k = j; }
          elite[k].tries++, x = elite[k];
        }
      }
    }
    const double t0 = threadSeconds();
    child = FitPair(), childRank = rank = 0, how.clear();
    if (c) { FitPair y = findWay(s, c); lock_guard<mutex> g(mu); put(y); }
    else if (!what) blind(s), how = {"from nothing"};
    else if (rng(r) & 1) waysFrom(s, x);
    else walksFrom(s, x);
    if (counting && what && !how.empty()) {
      const double t1 = threadSeconds() - t0;
      const bool fewer = child.way && closer(child, x), worthier = child.way && child.T - 40 * child.over > x.T - 40 * x.over;
      if (fewer) how.push_back(how[0] + ", number " + to_string(childRank));
      how.push_back(how[0] + (x.over > 5 ? ", many too many" : x.over ? ", " + to_string(x.over) + " too many" : ", legal"));
      for (auto& h : how) fitCounts.add(h, t1, fewer, worthier);
    }
  }
  // for so many seconds of the processor
  void work(Solver& s, double most) {
    if (s.p != p) s.begin(p);
    double t = threadSeconds();
    const double t0 = t;
    while (t - t0 < most && !(halt && *halt)) {
      step(s);
      const double now = threadSeconds();
      lock_guard<mutex> g(mu);
      time += now - t, t = now;
    }
  }
};
