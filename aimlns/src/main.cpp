// aimlns: improvement loop for Knight Moves 5. Read HANDOFF.md first.
//
//   aimlns improve  [options]                      search for longer tours (the main program)
//   aimlns finish   TOUR FROM TO [EFFORT] [OUT]    best dance after each of the first FROM..TO jumps of a tour
//   aimlns trace    TOUR                           minutes, ideal value and visits left after every jump
//   aimlns selftest                                internal consistency checks
//
// How `improve` works. The main pool holds "lines": a prefix of a tour up to the start of its dance, plus the dance
// order. Every try picks a line, cuts it at a random jump, and searches from there with aimedBeam for a better prefix
// toward the same dance or toward the dance of another line. playDance then plays the dance move by move, so a line's
// value is always the length of a real tour. Lines are grouped into niches (same first 50 jumps) and families (same
// first 20 jumps), so one good line cannot crowd out the rest. New lines, started from an opening, first grow in the
// nursery, each on its own, and join the main pool when they stop improving close enough to the best.
#include <sys/stat.h>

#include <csignal>

#include "beam.h"

struct Line {
  float v;          // length of the tour made from this prefix and this order
  vector<Move> mv;  // moves up to the start of the dance
  Order o;
  bool hasOrder;
};
struct Niche {
  vector<Line> e;  // best first
  float fails = 0, tries = 0;
  u64 family = 0;
  int id = 0;
};
static void insertLine(vector<Line>& e, const Line& l, int cap) {
  e.push_back(l);
  sort(e.begin(), e.end(), [](const Line& a, const Line& b) { return a.v > b.v; });
  if ((int)e.size() > cap) e.pop_back();
}

struct Population {
  unordered_map<u64, Niche> N;
  int nicheKey = 50, familyKey = 20, maxNiches = 450, perNiche = 12, familyCap = 60;
  float bonus = 250, bonusTries = 60;  // extra priority of a young niche, fading over about this many tries
  static u64 prefixHash(const vector<Move>& m, int k) {
    u64 h = 1469598103934665603ULL;
    for (int i = 0; i < k && i < (int)m.size(); i++) {
      h = (h ^ (m[i].w * 64 + m[i].q + 1)) * 1099511628211ULL;
      h ^= h >> 29;
    }
    return h;
  }
  float priority(const Niche& g) const { return g.e[0].v + bonus * exp(-g.tries / bonusTries); }
  // removes the weakest niche (of one family, or of all) if the newcomer deserves its place
  bool makeRoom(float v, bool one, u64 family) {
    u64 wk = 0;
    float wv = 1e9;
    for (auto& x : N)
      if (!one || x.second.family == family) {
        float y = priority(x.second);
        if (y < wv) {
          wv = y;
          wk = x.first;
        }
      }
    if (wv >= v + bonus) return false;
    N.erase(wk);
    return true;
  }
  bool add(const Line& l, bool& nicheBest) {
    nicheBest = false;
    u64 k = prefixHash(l.mv, nicheKey);
    auto it = N.find(k);
    if (it == N.end()) {
      u64 fam = prefixHash(l.mv, familyKey);
      int same = 0;
      for (auto& x : N) same += x.second.family == fam;
      if (same >= familyCap && !makeRoom(l.v, true, fam)) return false;
      if ((int)N.size() >= maxNiches && !makeRoom(l.v, false, 0)) return false;
      Niche g;
      g.family = fam;
      static int ids = 0;
      g.id = ids++;
      it = N.emplace(k, g).first;
    }
    auto& g = it->second;
    for (auto& x : g.e)
      if (sameMoves(x.mv, l.mv)) return false;
    float old = g.e.empty() ? -1e9f : g.e[0].v;
    if ((int)g.e.size() >= perNiche && l.v <= g.e.back().v) return false;
    insertLine(g.e, l, perNiche);
    if (l.v > old + .5) {
      g.fails = 0;
      nicheBest = true;
    }
    return true;
  }
};

struct Seedling {  // a line growing in the nursery
  vector<Line> e;
  float tries = 0, fails = 0, first = 0;
  int id = 0;
};

// ---------------------------------------------------------------- options
struct Options {
  map<string, string> v;
  double num(const string& k, double d) const {
    auto i = v.find(k);
    return i == v.end() ? d : atof(i->second.c_str());
  }
  string str(const string& k, const string& d) const {
    auto i = v.find(k);
    return i == v.end() ? d : i->second;
  }
};
static const char* HELP = R"(aimlns improve [options]
  --out DIR           run folder (default runs/aimlns): log.txt, best.txt, tours/, pool.txt, tries.csv
                      If DIR/pool.txt exists, the run resumes from it. Create DIR/STOP, or press Ctrl-C, to end a run.
  --pool FILE         lines to start from (default data/pool.txt)
  --pool-max V        leave out every family that has a line above V: a run that is independent of the best lines.
                      Set --best to about V as well, because new lines are kept or dropped relative to it.
  --strict 1          search for tours without free sinks (every wait fixed by its own jump). Starts from the lines in
                      data/pool_strict.txt; lines with free sinks only serve as targets. Set --best to the strict record.
  --openings FILE     openings for new lines, one per row (default data/openings.txt)
  --best T            current record; longer tours are announced and written to best.txt (default 10002, or the
                      length of DIR/best.txt if that is longer)
  --threads N         default: all hardware threads
  --hours H           default 1
  --seed N            different seeds give different runs (default 1)
  --nursery N         new lines growing side by side (default: 3/4 of the threads, at least 6)
  --nursery-share F   share of tries spent on them (default 0.4)
  --patience F        multiplies the failed tries a nursery line may have before it retires (default 1)
  --promote M         a retiring line joins the main pool if it is within M minutes of the best (default 230)
  --early-share F     share of tries that cut before jump 50, the ones that find new structure (default 0.4)
  --cut-min N         earliest jump to cut at (default 28)
  --niches N          size of the main pool (default 450)
  --family-cap N      most niches that may share their first 20 jumps (default 60)
  --width F           multiplies the beam width of main-pool tries (default 1)
  --keep-lines 1      also append every played line to DIR/lines.tsv (minutes, cut, source, moves up to the dance), as
                      training data for a scoring network; about 1 KB per line
  --log-every S       seconds between status lines (default 300)
  --tries N           stop after N tries (for tests)
)";

static atomic<bool> stopRun(false);
static void onSignal(int) { stopRun = true; }
static string clockTime() {
  time_t t = time(0);
  char b[32];
  strftime(b, 32, "%H:%M:%S", localtime(&t));
  return b;
}

// pool file: value <tab> tries <tab> fails <tab> moves <tab> dance order
static vector<Line> readPool(const string& fn) {
  vector<Line> r;
  ifstream f(fn);
  string l;
  while (getline(f, l)) {
    if (l.empty() || l[0] == '#') continue;
    vector<string> c;
    stringstream ss(l);
    string x;
    while (getline(ss, x, '\t')) c.push_back(x);
    if (c.size() < 4) continue;
    Line n;
    n.v = atof(c[0].c_str());
    n.mv = parseMoves(c[3]);
    n.o.m = 0;
    if (c.size() > 4) {
      stringstream os(c[4]);
      int k;
      while (os >> k && n.o.m < 31) n.o.k[n.o.m++] = k;
    }
    n.hasOrder = n.o.m > 0;
    if (!n.mv.empty()) r.push_back(n);
  }
  return r;
}
static void writePool(const string& fn, const Population& P, const vector<Seedling>& S) {
  string tmp = fn + ".tmp";
  {
    ofstream f(tmp);
    f << "# value, tries, fails, moves up to the dance, dance order\n";
    auto put = [&](const Line& l, float tries, float fails) {
      f << l.v << "\t" << tries << "\t" << fails << "\t" << movesText(l.mv) << "\t";
      for (int i = 0; i < l.o.m; i++) f << (i ? " " : "") << (int)l.o.k[i];
      f << "\n";
    };
    for (auto& x : P.N)
      for (auto& l : x.second.e) put(l, x.second.tries, x.second.fails);
    for (auto& s : S)
      for (auto& l : s.e) put(l, 0, 0);
  }
  rename(tmp.c_str(), fn.c_str());
}

// a wait before a jump inside the sinking group is a free sink: only a later jump fixes its length
static int freeSinks(const vector<Move>& m) {
  State s = startState(), o;
  int k = 0;
  for (auto& x : m) {
    const u64 g = atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos));
    k += x.w > 0 && (g >> x.q & 1);
    if (!step(s, x.w / PC(g), x.q, o)) return -1;
    s = o;
  }
  return k;
}

static Groups groupsOf(const State& s) {
  Groups q;
  readGroups(s.z, s.b0, s.b1, s.pos, q);
  return q;
}
static PlanCtx danceContext(const State& s) {
  Groups q = groupsOf(s);
  keepTwoGroups(s, q);
  PlanCtx x;
  x.build(s, q, 0, true, 0, true);
  return x;
}
// makes sure a line from a file is legal and has a dance order; sets its value
static bool prepare(Line& x, u64 seed) {
  State s;
  if (!replay(x.mv, s) || s.in) return false;
  Groups q = groupsOf(s);
  u64 r = seed * 7919 + 3;
  for (int e = 0; e < 5; e++) rng(r);
  if (x.hasOrder) {
    x.v = danceValue(s, q, x.o);
    if (x.v > 9000) return true;
  }
  XTH = 9000;
  PlanCtx c = danceContext(s);
  vector<pair<float, Order>> L;
  auto better = [](const pair<float, Order>& a, const pair<float, Order>& b) { return a.first > b.first; };
  for (int k = 0; k < 8; k++) {
    Order d;
    planOrder(c, k ? 120 : 500, &d, k ? rng(r) | 1 : 0);
    L.push_back({danceValue(s, q, d), d});
  }
  sort(L.begin(), L.end(), better);
  L.resize(4);
  for (auto& d : L) d.first = improveOrder(s, q, d.second, d.first, 4000, r);
  sort(L.begin(), L.end(), better);
  x.v = L[0].first;
  x.o = L[0].second;
  x.hasOrder = true;
  vector<Move> mv;
  int T = playDance(s, x.o, mv);
  if (T > 0) x.v = min(x.v, (float)T);
  return true;
}

// ---------------------------------------------------------------- the improvement loop
static int improve(const Options& o) {
  const string out = o.str("out", "runs/aimlns");
  const int threads = max(1, (int)o.num("threads", max(1u, thread::hardware_concurrency())));
  const double hours = o.num("hours", 1);
  const u64 seed0 = (u64)o.num("seed", 1);
  const long maxTries = (long)o.num("tries", 1e18);
  const float earlyShare = o.num("early-share", .4), nurseryShare = o.num("nursery-share", .4),
              patience = o.num("patience", 1), promote = o.num("promote", 230), widthScale = o.num("width", 1);
  const int nurseryMax = o.num("nursery", max(6, threads * 3 / 4)), cutMin = o.num("cut-min", 28);
  const float temperature = 30, failCost = .4;  // how sharply tries go to the best niches, and what a failure costs
  const bool strict = o.num("strict", 0) > 0;
  Population P, targets;  // targets: lines whose dances are aimed at; only used in strict runs, otherwise P serves
  P.maxNiches = o.num("niches", 450);
  P.familyCap = o.num("family-cap", 60);
  int bestT = o.num("best", 10002);
  {  // a resumed run keeps its own best
    State s;
    auto m = readTour(out + "/best.txt");
    if (!m.empty() && replay(m, s) && s.pos == 63) bestT = max(bestT, (int)s.T);
  }
  const int record = bestT;

  for (size_t i = 1; i <= out.size(); i++)
    if (i == out.size() || out[i] == '/') mkdir(out.substr(0, i).c_str(), 0755);
  mkdir((out + "/tours").c_str(), 0755);
  remove((out + "/STOP").c_str());
  FILE* logf = fopen((out + "/log.txt").c_str(), "a");
  FILE* csv = fopen((out + "/tries.csv").c_str(), "a");
  if (!logf || !csv) {
    fprintf(stderr, "cannot write to %s\n", out.c_str());
    return 1;
  }
  if (ftell(csv) == 0)
    fprintf(csv,
            "kind,cut,width,crossTarget,idealPlan,source,result,seconds,wrongLow,wrongHigh,wrongStuck,offLevel,"
            "usedVisit,outOfPlay,below,lateGain,lateSpare,spareBalance,sparePairs,spareOut,earlySit,freeUses,perShape,"
            "openDepth,evalQuarter,openShare,noise,parityLow,parityHigh\n");
  FILE* linesf = o.num("keep-lines", 0) > 0 ? fopen((out + "/lines.tsv").c_str(), "a") : nullptr;
  auto say = [&](const string& s) {
    string l = clockTime() + " " + s + "\n";
    fputs(l.c_str(), stdout);
    fflush(stdout);
    fputs(l.c_str(), logf);
    fflush(logf);
  };

  // ---- load ----
  vector<vector<Move>> openings;
  {
    ifstream f(o.str("openings", "data/openings.txt"));
    string l;
    State s;
    while (getline(f, l)) {
      if (l.empty() || l[0] == '#') continue;
      auto m = parseMoves(l);
      if (!m.empty() && replay(m, s)) openings.push_back(m);
    }
  }
  const string own = out + "/pool.txt";
  const bool resume = ifstream(own).good();
  vector<Line> init = readPool(resume && !strict ? own : o.str("pool", "data/pool.txt"));
  if (strict)  // the pool file gives the targets; these are the lines to improve
    for (auto& l : readPool(resume ? own : "data/pool_strict.txt")) init.push_back(l);
  if (!resume && o.v.count("pool-max")) {
    const float most = o.num("pool-max", 0);
    unordered_map<u64, float> top;
    auto family = [&](const Line& l) { return Population::prefixHash(l.mv, P.familyKey); };
    for (auto& l : init) top[family(l)] = max(top[family(l)], l.v);
    init.erase(remove_if(init.begin(), init.end(), [&](const Line& l) { return top[family(l)] > most; }), init.end());
  }
  {
    atomic<int> ix(0);
    vector<char> ok(init.size());
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        int i;
        while ((i = ix++) < (int)init.size()) ok[i] = prepare(init[i], i + 1);
      });
    for (auto& x : th) x.join();
    bool z;
    for (size_t i = 0; i < init.size(); i++) {
      if (!ok[i]) continue;
      if (!strict || freeSinks(init[i].mv) == 0) P.add(init[i], z);
      if (strict) targets.add(init[i], z);
    }
  }
  if (strict ? targets.N.empty() || openings.empty() : P.N.empty()) {
    fprintf(stderr, "no usable lines in the pool file\n");
    return 1;
  }
  say((resume ? "resumed: " : "start: ") + to_string(init.size()) + " lines in " + to_string(P.N.size()) +
      " niches, " + to_string(openings.size()) + " openings, " + to_string(threads) + " threads, seed " +
      to_string(seed0) + ", record to beat " + to_string(record));

  // ---- shared state, all guarded by mu ----
  mutex mu;
  vector<Seedling> nursery;
  int seedlingIds = 0, sprouting = 0, retired = 0;
  vector<int> retiredAt;
  set<int> savedT;
  long nicheBests = 0;
  atomic<long> tries(0), fresh_(0);
  const double t0 = seconds(), tEnd = t0 + hours * 3600;

  auto work = [&](int tid) {
    u64 r = (seed0 * 131 + tid + 1) * 0x9E3779B97F4A7C15ULL;
    for (int e = 0; e < 8; e++) rng(r);
    auto U = [&] { return (rng(r) >> 11) * (1.0 / 9007199254740992.0); };
    auto pick = [&](initializer_list<float> v) { return *(v.begin() + rng(r) % v.size()); };
    auto someOpenings = [&](int k) {
      vector<vector<Move>> s;
      for (int i = 0; i < k; i++) s.push_back(openings[rng(r) % openings.size()]);
      return s;
    };
    Work w;
    Result res;
    while (!stopRun && seconds() < tEnd && tries < maxTries) {
      // ---- weights: early cuts and late cuts want different ones; every try varies them a little ----
      Params p;
      const bool early = U() < earlyShare;
      if (early) {
        p.wrongLow = 25;
        p.wrongHigh = 30;
        p.wrongStuck = 180;
        p.offLevel = 42;
        p.usedVisit = 60;
        p.outOfPlay = 43;
        p.below = 2.1;
        p.lateSpare = 40;
      } else {
        p.offLevel = 52;
        p.outOfPlay = 33;
        p.usedVisit = 55;
      }
      for (float* x : {&p.wrongLow, &p.wrongHigh, &p.wrongStuck, &p.offLevel, &p.usedVisit, &p.outOfPlay, &p.below,
                       &p.openShare, &p.lateGain, &p.lateSpare, &p.sparePairs})
        *x *= pick({.7f, .85f, 1, 1, 1, 1.2f, 1.45f});
      p.freeUses = (int)(8 * pick({.5f, .75f, 1, 1, 1.25f, 1.5f}));
      p.perShape = pick({14, 20, 20, 30});
      p.spareOut += pick({-1, 0, 0, 1});
      p.spareBalance += pick({-1, 0, 0, 1});
      p.openDepth = early ? pick({2, 2, 3}) : pick({2, 3, 4});
      p.openShare = min(.7f, p.openShare);
      p.earlySit = early ? pick({0, 0, 0, 0, 7}) : pick({0, 0, 0, 7, 14});
      if (strict) p.openDepth = 0;
      p.noise = pick({2, 5, 10, 20});
      p.seed = rng(r) >> 20;

      // ---- what to work on: a new line, a nursery line, or a line of the main pool ----
      bool fresh = false;
      int seedling = -1;
      const bool forNursery = !openings.empty() && U() < nurseryShare;
      if (forNursery && early) {
        lock_guard<mutex> g(mu);
        if ((int)nursery.size() + sprouting < nurseryMax) {
          fresh = true;
          sprouting++;
        }
      }
      auto abandon = [&] {
        if (fresh) {
          lock_guard<mutex> g(mu);
          sprouting--;
        }
      };
      p.evalQuarter = pick({25, 50, 100});
      {
        float a = early ? pick({0, 0, 0, 0, 0, 0, 0, 4}) : pick({0, 0, 0, 0, 0, 6, 9, 12});
        if (a > 0) {
          p.parityLow = a;
          p.parityHigh = a * pick({.5f, 1.f});
        }
      }
      Line L, other;       // the line to improve, and maybe another line whose dance to aim at
      bool cross = false;
      vector<Order> bank;  // dance orders used to judge positions
      {
        lock_guard<mutex> g(mu);
        vector<pair<u64, float>> sc;
        float mx = -1e9;
        Population& D = strict ? targets : P;
        for (auto& x : D.N) {
          float y = D.priority(x.second) - failCost * min(600.f, x.second.fails);
          sc.push_back({x.first, y});
          mx = max(mx, y);
        }
        auto draw = [&] {
          double tot = 0;
          for (auto& x : sc) tot += exp((x.second - mx) / temperature);
          double u = U() * tot;
          for (auto& x : sc) {
            u -= exp((x.second - mx) / temperature);
            if (u <= 0) return x.first;
          }
          return sc.back().first;
        };
        auto fromTop = [&](const vector<Line>& e) { return min<int>(e.size() - 1, (int)(-log(1 - U()) / .28)); };
        if (forNursery && !fresh && !nursery.empty()) {
          auto& g1 = nursery[rng(r) % nursery.size()];
          seedling = g1.id;
          g1.tries += 1;
          g1.fails += 1;
          L = g1.e[fromTop(g1.e)];
        } else if (!strict) {
          auto& g1 = P.N[draw()];
          if (!fresh) {
            g1.tries += 1;
            g1.fails += 1;
          }
          L = g1.e[fromTop(g1.e)];
        } else if (fresh) {
          L = D.N[draw()].e[0];
        } else {  // strict run: a strict line of the main pool, if there is one yet
          Niche* best = nullptr;
          float top = -1e9;
          for (auto& x : P.N) {
            float y = P.priority(x.second) - failCost * min(600.f, x.second.fails) - temperature * log(-log(U() + 1e-12) + 1e-12);
            if (y > top) {
              top = y;
              best = &x.second;
            }
          }
          if (!best) continue;
          best->tries += 1;
          best->fails += 1;
          L = best->e[fromTop(best->e)];
        }
        double u = U();
        if (u < .3 || fresh) {
          u64 k2 = U() < .5 ? draw() : sc[rng(r) % sc.size()].first;
          other = D.N[k2].e[0];
          cross = true;
        }
        bank.push_back(cross ? other.o : L.o);
        if (cross && !fresh) bank.push_back(L.o);
        for (int k = 0; k < 3; k++) {
          auto& g2 = D.N[draw()];
          bank.push_back(g2.e[rng(r) % g2.e.size()].o);
        }
        if (early) {
          // Early cuts change the groups a lot, so judge them with many different dances. This matters: with only a
          // few, most good new lines go unnoticed.
          for (int k = 0; k < 24 && (int)bank.size() < 12; k++) {
            auto it = D.N.begin();
            advance(it, rng(r) % D.N.size());
            const Order& a = it->second.e[rng(r) % it->second.e.size()].o;
            bool dup = false;
            for (auto& b : bank)
              if (b.m == a.m && !memcmp(b.k, a.k, a.m)) dup = true;
            if (!dup) bank.push_back(a);
          }
          p.polishTop = 50;
          p.polish1 = 1800;
        }
      }
      const float source = L.v;
      XTH = max(9000.f, source - 450);

      // ---- target plan: the exact dance of the line, or the ideal one from its position ----
      Plan pt;
      pt.m = 0;
      bool idealPlan = false;
      {
        State s;
        if (!replay(cross ? other.mv : L.mv, s)) {
          abandon();
          continue;
        }
        if (U() < .65) {
          tracePlan(danceContext(s), cross ? other.o : L.o, pt);
        } else {
          Groups q = groupsOf(s);
          PlanCtx x;
          x.build(s, q, 0, true, 0, true);
          Order od;
          planOrder(x, U() < .5 ? 1000 : 200, &od, U() < .5 ? 0 : rng(r) | 1);
          tracePlan(x, od, pt);
          bank.push_back(od);
          idealPlan = true;
        }
        if (early) {
          PlanCtx x = danceContext(s);
          for (int k = 0; k < 4; k++) {
            Order od;
            planOrder(x, 120, &od, rng(r) | 1);
            bank.push_back(od);
          }
        }
        if (pt.m < 5) {
          abandon();
          continue;
        }
      }

      // ---- where to cut, how wide to search ----
      vector<vector<Move>> st;
      int cut = 0;
      if (fresh) {
        st = someOpenings(pick({20, 60, 120}));
        p.width = pick({15000, 30000});
        p.perStart = pick({.05f, .1f, .3f});
        p.evalQuarter = 100;
        fresh_++;
      } else {
        const int n = L.mv.size();
        if (early) {
          int k = rng(r) % 3;
          int lo = k == 0 ? cutMin : k == 1 ? 34 : 38;
          cut = lo + rng(r) % max(1, P.nicheKey - lo);
        } else {
          double u = U() * 10;
          int lo = u < 2.5 ? P.nicheKey : u < 6.2 ? 62 : 71;
          int hi = u < 2.5 ? 64 : u < 6.2 ? 74 : max(72, min(88, n - 4));
          cut = lo + rng(r) % max(1, hi - lo + 1);
        }
        cut = min(cut, n - 1);
        st.push_back(vector<Move>(L.mv.begin(), L.mv.begin() + cut));
        p.width = (int)((early ? pick({6000, 12000, 12000, 20000}) : pick({1000, 2000, 3000, 5000})) * widthScale);
        if (seedling >= 0) p.width = early ? pick({6000, 12000, 20000}) : pick({3000, 6000, 10000});
      }
      p.giveUpBelow = fresh ? -1e9 : source - (early ? 650 : seedling >= 0 ? 400 : 280);

      const double c0 = seconds();
      aimedBeam(p, pt, bank, st, w, res);
      const double used = seconds() - c0;
      const long nr = ++tries;

      {
        lock_guard<mutex> g(mu);
        // a nursery line that has stopped improving retires; good ones join the main pool
        if (seedling >= 0)
          for (size_t i = 0; i < nursery.size(); i++) {
            auto& g1 = nursery[i];
            float b = g1.e[0].v;
            float lim = (b >= bestT - 60 ? 320 : b >= bestT - promote ? 200 : b >= bestT - 250 ? 110 : 70) * patience;
            if (g1.fails < lim) continue;
            retiredAt.push_back((int)b);
            retired++;
            bool z;
            if (b >= bestT - promote)
              for (auto& x : g1.e) P.add(x, z);
            nursery.erase(nursery.begin() + i);
            break;
          }
        fprintf(csv, "%s,%d,%d,%d,%d,%.0f,%.0f,%.3f,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%d,%d,%d,%d,%g,%g,%g,%g\n",
                fresh ? "fresh" : early ? "early" : "late", cut, p.width, cross, idealPlan, source, res.best, used,
                p.wrongLow, p.wrongHigh, p.wrongStuck, p.offLevel, p.usedVisit, p.outOfPlay, p.below, p.lateGain,
                p.lateSpare, p.spareBalance, p.sparePairs, p.spareOut, p.earlySit, p.freeUses, p.perShape, p.openDepth,
                p.evalQuarter, p.openShare, p.noise, p.parityLow, p.parityHigh);
      }
      if (fresh) {  // best of three searches from different openings
        for (int k = 0; k < 2; k++) {
          Result r2;
          p.seed = rng(r) >> 20;
          st = someOpenings(pick({40, 80, 120}));
          p.width = pick({20000, 30000});
          aimedBeam(p, pt, bank, st, w, r2);
          if (r2.best > res.best) res = r2;
        }
        abandon();
      }
      if (res.best < 8800 || res.skip) continue;

      // ---- play the dance for real ----
      vector<Move> tail;
      const int T = playDance(res.s, res.o, tail);
      if (linesf && T > 0) {
        const string text = movesText(res.mv);
        lock_guard<mutex> g(mu);
        fprintf(linesf, "%d\t%d\t%.0f\t%s\n", T, cut, source, text.c_str());
      }
      Line l;
      l.v = T > 0 ? min(res.best, (float)T) : res.best - 60;
      if (l.v < 8900) continue;
      l.mv = res.mv;
      l.o = res.o;
      l.hasOrder = true;
      vector<Move> full = res.mv;
      full.insert(full.end(), tail.begin(), tail.end());
      State end;
      const bool legal = T > 0 && replay(full, end) && end.pos == 63 && end.T == T;
      if (strict && (!legal || freeSinks(full) != 0)) continue;
      string news;
      {
        lock_guard<mutex> g(mu);
        if (fresh) {
          Seedling g1;
          g1.id = ++seedlingIds;
          g1.first = l.v;
          g1.e.push_back(l);
          nursery.push_back(g1);
        } else if (seedling >= 0) {
          for (auto& g1 : nursery)
            if (g1.id == seedling) {
              bool dup = false;
              for (auto& x : g1.e) dup |= sameMoves(x.mv, l.mv);
              if (!dup && ((int)g1.e.size() < 12 || l.v > g1.e.back().v)) {
                if (l.v > g1.e[0].v + .5) g1.fails = 0;
                insertLine(g1.e, l, 12);
              }
            }
        } else {
          bool nb = false;
          P.add(l, nb);
          nicheBests += nb;
        }
        if (legal) {
          const string how = string(fresh ? "new line" : early ? "early cut" : "late cut") +
                             (fresh ? "" : " at " + to_string(cut)) + ", seed " + to_string(seed0) + ", try " +
                             to_string(nr);
          const string note = to_string(T) + " minutes, " + to_string(full.size()) + " jumps; aimlns, " + how;
          if (T > bestT) {
            bestT = T;
            writeTour(out + "/best.txt", full, note);
            news = "*** NEW BEST " + to_string(T) + " (" + how + ", from a line at " + to_string((int)source) + ")";
          }
          if (T >= bestT - 40 && savedT.insert(T).second)
            writeTour(out + "/tours/" + to_string(T) + "_s" + to_string(seed0) + "_" + to_string(nr) + ".txt", full,
                      note);
        }
        if (!news.empty()) say(news);
      }
    }
  };

  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back(work, t);
  const double every = o.num("log-every", 300);
  double lastLog = seconds(), lastSave = lastLog;
  long lastTries = 0;
  auto status = [&] {
    vector<const Niche*> v;
    map<u64, pair<int, float>> fam;
    for (auto& x : P.N) {
      v.push_back(&x.second);
      auto& f = fam[x.second.family];
      f.first++;
      f.second = max(f.second, x.second.e[0].v);
    }
    sort(v.begin(), v.end(), [](const Niche* a, const Niche* b) { return a->e[0].v > b->e[0].v; });
    vector<pair<float, int>> fv;
    for (auto& x : fam) fv.push_back({x.second.second, x.second.first});
    sort(fv.rbegin(), fv.rend());
    char b[64];
    stringstream s;
    const double now = seconds();
    snprintf(b, 64, "%.2f", (tries - lastTries) / max(1e-9, now - lastLog));
    s << "tries " << tries << " (" << b << "/s), new lines " << fresh_ << ", niche bests " << nicheBests << " | best tour "
      << bestT << " | main pool";
    for (size_t i = 0; i < min<size_t>(10, v.size()); i++)
      s << " " << (int)v[i]->e[0].v << "(" << (int)v[i]->tries << ")";
    s << " | families";
    for (size_t i = 0; i < min<size_t>(8, fv.size()); i++) s << " " << (int)fv[i].first << "x" << fv[i].second;
    s << " | nursery";
    for (auto& x : nursery) s << " " << (int)x.e[0].v << "(" << (int)x.tries << ")";
    s << " | retired " << retired;
    if (!retiredAt.empty()) s << ", best " << *max_element(retiredAt.begin(), retiredAt.end());
    lastLog = now;
    lastTries = tries;
    say(s.str());
  };
  signal(SIGINT, onSignal);
  signal(SIGTERM, onSignal);
  while (!stopRun && seconds() < tEnd && tries < maxTries) {
    this_thread::sleep_for(chrono::milliseconds(maxTries < 1000000 ? 200 : 2000));
    if (ifstream(out + "/STOP").good()) stopRun = true;
    lock_guard<mutex> g(mu);
    if (seconds() - lastLog >= every) status();
    if (seconds() - lastSave >= 300) {
      writePool(own, P, nursery);
      fflush(csv);
      lastSave = seconds();
    }
  }
  stopRun = true;
  for (auto& x : th) x.join();
  status();
  writePool(own, P, nursery);
  char b[64];
  snprintf(b, 64, "%.1f minutes", (seconds() - t0) / 60);
  say("end after " + string(b) + ", " + to_string(tries) + " tries, best tour " + to_string(bestT) +
      (bestT > record ? ", a new record: see best.txt and check it with tools/check.py" : ", no new record"));
  fclose(csv);
  fclose(logf);
  if (linesf) fclose(linesf);
  return 0;
}

// ---------------------------------------------------------------- smaller tools
// order in which a finished tour first uses each pair during its dance
static bool orderFromTour(const vector<Move>& m, int cut, Order& o) {
  if ((int)m.size() <= cut) return false;
  vector<int> sq{cut ? m[cut - 1].q : 0}, wt;
  for (int i = cut; i < (int)m.size(); i++) {
    wt.push_back(m[i].w);
    sq.push_back(m[i].q);
  }
  u32 in = 1;
  o.m = 0;
  int lastMain = -1;
  vector<pair<int, int>> fv;
  for (int i = 0; i + 1 < (int)sq.size(); i++) {
    int q = sq[i], k = orb(q);
    if (q == 63) break;
    if (k == 0 || wt[i] <= 4 || (in >> k & 1)) continue;
    in |= 1u << k;
    fv.push_back({q, i ? sq[i - 1] : -1});
  }
  for (int i = 0; i < (int)fv.size() && o.m < 31; i++) {
    bool leaf = i + 1 < (int)fv.size() && i > 0 && fv[i + 1].second != fv[i].first && lastMain >= 0 &&
                fv[i + 1].second == lastMain;
    o.k[o.m++] = orb(fv[i].first) | (leaf ? 128 : 0);
    if (!leaf) lastMain = fv[i].first;
  }
  return o.m > 5;
}
static int finishTour(const vector<Move>& tour, int lo, int hi, int effort, const string& out, bool verbose) {
  int bestT = -1;
  u64 r = 7919 + 13;
  for (int i = 0; i < 5; i++) rng(r);
  const int threads = max(1u, thread::hardware_concurrency());
  for (int cut = lo; cut <= hi && cut < (int)tour.size(); cut++) {
    vector<Move> m(tour.begin(), tour.begin() + cut);
    State s;
    if (!replay(m, s) || s.in) continue;
    Groups q = groupsOf(s);
    PlanCtx c = danceContext(s);
    vector<pair<float, Order>> L;
    for (int k = 0; k < 14; k++) {
      Order d;
      planOrder(c, k ? 120 : 600, &d, k ? rng(r) | 1 : 0);
      L.push_back({danceValue(s, q, d), d});
    }
    Order own;
    if (orderFromTour(tour, cut, own)) L.push_back({danceValue(s, q, own), own});
    auto better = [](const pair<float, Order>& a, const pair<float, Order>& b) { return a.first > b.first; };
    sort(L.begin(), L.end(), better);
    if (L.size() > 8) L.resize(8);
    vector<u64> sd(L.size());
    for (auto& x : sd) x = rng(r) | 1;
    atomic<int> ix(0);
    vector<thread> th;
    for (int t = 0; t < min(8, threads); t++)
      th.emplace_back([&] {
        int i;
        while ((i = ix++) < (int)L.size()) L[i].first = improveOrder(s, q, L[i].second, L[i].first, effort, sd[i]);
      });
    for (auto& x : th) x.join();
    sort(L.begin(), L.end(), better);
    for (auto& e : L) {
      vector<Move> t;
      int T = playDance(s, e.second, t);
      if (T > bestT) {
        bestT = T;
        auto f = m;
        f.insert(f.end(), t.begin(), t.end());
        if (!out.empty()) writeTour(out, f, to_string(T) + " minutes; aimlns finish from jump " + to_string(cut));
      }
    }
    if (verbose) printf("dance from jump %d: predicted %.0f, best played so far %d\n", cut, L[0].first, bestT);
  }
  return bestT;
}
static int trace(const vector<Move>& m) {
  State s = startState();
  printf("jump square minutes ideal dance-visits spare-visits in-play groups\n");
  int j = 0;
  for (auto& x : m) {
    State o;
    int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
    if (x.w % n || !step(s, x.w / n, x.q, o)) {
      printf("illegal at move %d\n", j + 1);
      return 1;
    }
    s = o;
    j++;
    if (s.pos == 63) break;
    Groups q = groupsOf(s);
    printf("%4d %s %6d %6.0f %3d %3d %3d  %d@%d %d@%d\n", j, nm(s.pos).c_str(), s.T, s.T + q.V, q.U, q.J, q.N, q.n1,
           q.l1, q.n2, q.l2);
  }
  printf("%d minutes\n", s.T);
  return 0;
}
static int selftest() {
  // 1. readGroupsFast against readGroups along random walks
  u64 r = 5;
  long bad = 0, tot = 0;
  State s = startState();
  for (int it = 0; it < 200000; it++) {
    if (it % 60 == 0) s = startState();
    int P = s.pos, A = s.z[P], O = 63 - P;
    u64 g = atLevel(s.z, A) & ~(1ULL << O);
    bool og = s.z[O] == A;
    if (!visitsLeft(s, P)) {
      s = startState();
      continue;
    }
    u64 b0 = s.b0, b1 = s.b1;
    useVisit(b0, b1, P);
    ParentLevels pv;
    pv.init(s.z, A, b0, b1);
    vector<pair<int, int>> op;
    for (int q : neighbours[P]) {
      if (q == 63 || !visitsLeft(s, q)) continue;
      int t = jumpType[P][q], k = t == 1 ? 2 : t == 2 ? 1 : 0;
      vector<int> ds;
      if (g >> q & 1) {
        if (t != 3) continue;
        ds = {0, 1, 2, 3};
      } else {
        for (int d : {A + k - s.z[q], A - k - s.z[q]})
          if (d >= 0) ds.push_back(d);
      }
      for (int D : ds) {
        if (D > 9) continue;
        op.push_back({D, q});
        alignas(64) int16_t z2[64];
        memcpy(z2, s.z, sizeof z2);
        for (u64 t2 = g; t2; t2 &= t2 - 1) z2[__builtin_ctzll(t2)] -= D;
        if (!og) z2[O] += D;
        Groups a, b;
        memset(&a, 0, sizeof a);
        memset(&b, 0, sizeof b);
        readGroups(z2, b0, b1, q, a);
        readGroupsFast(pv, s.z, b0, b1, A, D, g, og, O, q, b);
        tot++;
        bad += a.X != b.X || a.Y != b.Y || a.Z3 != b.Z3 || a.act != b.act || a.e0 != b.e0 || a.e1 != b.e1 ||
               a.rv != b.rv || a.N != b.N || a.U != b.U || a.J != b.J || a.V != b.V || a.l1 != b.l1 || a.l2 != b.l2 ||
               a.l3 != b.l3 || a.n1 != b.n1 || a.n2 != b.n2 || a.n3 != b.n3 || a.zq != b.zq;
      }
    }
    if (op.empty()) {
      s = startState();
      continue;
    }
    auto e = op[rng(r) % op.size()];
    State n;
    if (!step(s, e.first, e.second, n)) {
      s = startState();
      continue;
    }
    s = n;
  }
  printf("group reader: %ld cases, %ld differences\n", tot, bad);
  // 2. the record: replays to its length, and its dance is found again from jump 90
  auto m = readTour("data/tours/rules_10002.txt");
  State e;
  bool ok = !m.empty() && replay(m, e) && e.pos == 63;
  printf("record tour: %s, %d minutes\n", ok ? "legal" : "NOT legal", ok ? e.T : 0);
  int T = ok ? finishTour(m, 90, 90, 20000, "", false) : 0;
  printf("dance found again from jump 90: %d minutes\n", T);
  // 3. what danceValue predicts is what playDance plays
  int same = 0, lines = 0;
  auto pool = readPool("data/pool.txt");
  for (size_t i = 0; i < pool.size() && lines < 300; i += 3) {
    State q;
    if (!pool[i].hasOrder || !replay(pool[i].mv, q) || q.in) continue;
    vector<Move> t;
    lines++;
    XTH = 9000;
    same += abs(playDance(q, pool[i].o, t) - danceValue(q, groupsOf(q), pool[i].o)) < .5;
  }
  printf("predicted length = played length: %d of %d lines\n", same, lines);
  bool good = !bad && ok && e.T == 10002 && T >= 10002 && same >= lines * 95 / 100;
  printf("%s\n", good ? "selftest OK" : "selftest FAILED");
  return good ? 0 : 1;
}

int main(int c, char** a) {
  const string mode = c > 1 ? a[1] : "";
  Options o;
  if (mode == "improve")
    for (int i = 2; i < c; i++) {
      string k = a[i];
      const string known =
          " out pool openings best threads hours seed nursery nursery-share patience promote early-share cut-min niches "
          "family-cap width log-every tries keep-lines pool-max strict ";
      if (k.rfind("--", 0) || known.find(" " + k.substr(2) + " ") == string::npos || i + 1 >= c) {
        fprintf(stderr, "bad option %s\n\n%s", a[i], HELP);
        return 1;
      }
      o.v[k.substr(2)] = a[++i];
    }
  initTables();
  initDance();
  if (mode == "improve") return improve(o);
  if (mode == "selftest") return selftest();
  if ((mode == "trace" && c > 2) || (mode == "finish" && c > 4)) {
    auto m = readTour(a[2]);
    if (m.empty()) {
      fprintf(stderr, "no tour in %s\n", a[2]);
      return 1;
    }
    if (mode == "trace") return trace(m);
    int T = finishTour(m, atoi(a[3]), atoi(a[4]), c > 5 ? atoi(a[5]) : 20000, c > 6 ? a[6] : "", true);
    printf("best: %d minutes\n", T);
    return 0;
  }
  fputs(HELP, stderr);
  fputs("\naimlns finish TOUR FROM TO [EFFORT] [OUT]\naimlns trace TOUR\naimlns selftest\n", stderr);
  return 1;
}
