// The general search: evolution of whole tours by learned beams, from nothing but the rules.
//
//   evolve --out DIR [--threads 24] [--hours 1] [--start FILE..] [--net FILE] ...
//
// Every thread has an island, a small population of tours that began from nothing. A try takes a tour, cuts it at a random jump and
// lets a beam run from there to h8. The best tours go back into the population. A part of the time goes into lessons: a beam follows
// a good tour, and what the network should have ranked higher is written to DIR/lessons, where train.py (on the graphics card) reads it.
// train.py writes DIR/net.bin, and the search takes every new version. An island that stands still hands its best tours to the main
// population and begins again from nothing. Stop: touch DIR/STOP.
#include <atomic>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include "beam.h"
namespace fs = std::filesystem;

struct Args {
  string out, net;
  vector<string> start;
  int threads = 24, low = 40, high = 400, boot = 300, pool = 60, niche = 4, stall = 1500, first = 24, free = 20;
  double hours = 1, lessons = .25, mainShare = .3, noise = .15, alike = .15, wild = .15, whim = .15, style = .15, slope = 12, wide = 100, strata = 0;
  double ban = 0;      // this share of the islands may not dance on one to three of the dance squares of the best tour
  int below = 99, belowUntil = 0;   // all runs: before so many jumps not higher than this level
  int early = 2500;    // until some tour is that long, every island works for itself and without the network
  int themes = 9000;   // islands get handicaps once a tour is that long
  u64 seed = 1;
  bool frozen = false;
};

struct Population {
  struct Member {
    Line l;
    u64 id, niche;
    int tries = 0;
  };
  vector<Member> all;   // best first
  unordered_set<u64> seen;
  mutex mu;
  int limit, perNiche, first;
  // No tour gets long unless h8 comes down, and it only sinks while the knight waits level with it. Tours that wait near the bottom and never
  // touch h8 have more minutes at first and lead nowhere. So a level that h8 has sunk counts as 60 minutes at first, and less the longer the tour.
  static inline int early = 0;
  double wide = 0;   // how many minutes behind the best a kind of tour still gets a good share of the tries
  static u64 idOf(const Line& l) {
    u64 h = 0x1234567;
    for (auto& x : l.m) h = mum(h ^ (u64)(x.d + 1) << 8 ^ x.q, 0x9E3779B97F4A7C15ULL) + 0x632BE59BD9B4E019ULL;
    return h;
  }
  // true if the tour is new and good enough to stay
  bool add(const Line& l) {
    lock_guard<mutex> g(mu);
    Member x{l, idOf(l), 0};
    if (seen.count(x.id)) return false;
    vector<Pos> s;
    replay(l.m, s);
    // a kind of tour: how it begins, and the squares on which it waits longest
    const Pos& at = s[min<size_t>(first, l.m.size() / 2)];
    int levels[64] = {};
    for (size_t k = l.m.size() / 3; k < l.m.size(); k++) levels[s[k].p] += l.m[k].d;
    u64 squares = 0;
    for (int q = 0; q < 64; q++) if (levels[q] >= 8) squares |= bit(q);
    x.niche = mum(key(at, heightsKey(at)), squares | 1);
    x.l.worth = l.T < early ? l.T + (int)(60. * min<int>(35, s.back().down) * (1 - (double)l.T / early)) : l.T;
    int mine = 0;
    size_t worst = all.size();
    for (size_t i = 0; i < all.size(); i++)
      if (all[i].niche == x.niche) mine++, worst = i;
    if (mine >= perNiche) {
      if (all[worst].l.worth >= x.l.worth) return false;
      all.erase(all.begin() + worst);
    } else if ((int)all.size() >= limit) {
      if (all.back().l.worth >= x.l.worth) return false;
      all.pop_back();
    }
    seen.insert(x.id);
    all.insert(upper_bound(all.begin(), all.end(), x, [](const Member& a, const Member& b) { return a.l.worth > b.l.worth; }), x);
    return true;
  }
  bool pick(u64& r, double slope, Line& l) {
    lock_guard<mutex> g(mu);
    if (all.empty()) return false;
    size_t k = min<size_t>(all.size() - 1, -log(1 - uniform(r)) * slope);
    if (wide > 0 && uniform(r) < .5)   // any kind of tour, good ones more often
      for (int i = 0; i < 40; i++) {
        k = rng(r) % all.size();
        if (uniform(r) < exp((all[k].l.T - all[0].l.T) / wide)) break;
      }
    all[k].tries++;
    l = all[k].l;
    return true;
  }
  int best() { lock_guard<mutex> g(mu); return all.empty() ? 0 : all[0].l.T; }
  int worth() { lock_guard<mutex> g(mu); return all.empty() ? 0 : all[0].l.worth; }
  int size() { lock_guard<mutex> g(mu); return all.size(); }
};

static Args A;
static shared_ptr<Net> net;
static shared_ptr<vector<u64>> known = make_shared<vector<u64>>();   // heights on the ways of the best tours
static shared_mutex netMu;
static atomic<bool> stop{false};
static atomic<long> tries{0}, scored{0}, taught{0}, gains{0}, versions{0}, fresh{0};
// Divides the effort by what has paid: every choice gets a share in proportion to its gains per position scored, a part is shared equally.
struct Shares {
  vector<string> name;
  vector<double> gain, cost, tries, all;
  mutex mu;
  Shares(vector<string> n) : name(n), gain(n.size()), cost(n.size()), tries(n.size()), all(n.size()) {}
  double worth(int i) const {   // gains per cost, with a little credit for all
    const double g = accumulate(gain.begin(), gain.end(), 0.), c = accumulate(cost.begin(), cost.end(), 0.) + 1;
    return (gain[i] + (g + .01) / c * c * .02) / (cost[i] + c * .02);
  }
  int pick(u64& r) {
    lock_guard<mutex> g(mu);
    double sum = 0;
    vector<double> w(name.size());
    for (size_t i = 0; i < w.size(); i++) sum += w[i] = worth(i);
    double x = uniform(r) * sum * 1.25;
    for (size_t i = 0; i < w.size(); i++) if ((x -= w[i]) < 0) return i;
    return rng(r) % w.size();
  }
  void add(int i, double c, double g) {
    lock_guard<mutex> l(mu);
    if (accumulate(cost.begin(), cost.end(), 0.) > 3e10) for (size_t k = 0; k < cost.size(); k++) gain[k] *= .5, cost[k] *= .5;   // forget slowly
    gain[i] += g, cost[i] += c, tries[i]++, all[i] += g;
  }
  string text() {
    lock_guard<mutex> l(mu);
    const double c = accumulate(cost.begin(), cost.end(), 0.) + 1;
    string t;
    char x[80];
    for (size_t i = 0; i < name.size(); i++) snprintf(x, sizeof x, " %s %.0f%%/%.0f", name[i].c_str(), 100 * cost[i] / c, gain[i]), t += x;
    return t;
  }
};
static Shares where({"start", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9"}), how({"net", "keep", "leave", "whim", "whim keep", "off", "off whim", "style", "style keep", "off style"}), wide({"40-100", "100-250", "250-600", "600-1500", "1500-4000"});
static mutex logMu, bestMu;
static Line bestTour;
static double t0;

static void say(const string& s) {
  lock_guard<mutex> g(logMu);
  char t[32];
  time_t now = time(nullptr);
  strftime(t, sizeof t, "%m-%d %H:%M:%S ", localtime(&now));
  ofstream(A.out + "/log.txt", ios::app) << t << s << "\n";
  cout << t << s << endl;
}
static shared_ptr<Net> current() { shared_lock<shared_mutex> g(netMu); return net; }
static void writeText(const string& fn, const string& s) { { ofstream(fn + ".new") << s; } fs::rename(fn + ".new", fn); }

static int giftsOf(const Line& l) { if (!GIFT) return 0; vector<Pos> s; replay(l.m, s); return s.back().gifts; }
// With bought visits (KM5_GIFT, see rules.h) the best line is mostly not legal. So the longest legal tour is kept apart: legal.txt.
static int longestLegal = 0;
static void legalBest(const Line& l, const string& where) {
  if (!GIFT || l.T <= longestLegal || giftsOf(l)) return;
  lock_guard<mutex> g(bestMu);
  if (l.T <= longestLegal) return;
  longestLegal = l.T;
  if (l.T >= 9000) ofstream(A.out + "/legal.txt", ios::app) << "# " << l.T << " minutes, " << l.m.size() << " jumps, no bought visits\n" << text(l) << "\n";
  say("legal " + to_string(l.T) + " " + where);
}
static void newBest(const Line& l, const string& where) {
  legalBest(l, where);
  if (l.T <= bestTour.T) return;
  const int gifts = giftsOf(l);
  lock_guard<mutex> g(bestMu);
  if (l.T <= bestTour.T) return;
  bestTour = l;
  const string head = "# " + to_string(l.T) + " minutes, " + to_string(l.m.size()) + " jumps, found by general/evolve\n";
  writeText(A.out + "/best.txt", head + text(l) + "\n");
  if (l.T >= 9000) writeText(A.out + "/tours/" + to_string(l.T) + ".txt", head + text(l) + "\n");
  say("best " + to_string(l.T) + (gifts ? " = " + to_string(l.T + gifts * GIFT) + " with " + to_string(gifts) + " bought" : "") + " (" + to_string(l.m.size()) + " jumps) " + where + ", after " + to_string((seconds() - t0) / 60).substr(0, 5) + " min");
}

template <class T>
static void hand(vector<T>& x, const string& kind, int thread) {   // to the trainer
  static atomic<int> number{0};
  if (x.empty()) return;
  const string fn = A.out + "/lessons/" + to_string(number++) + "_" + to_string(thread) + "." + kind;
  {
    ofstream f(fn + ".new", ios::binary);
    f.write((const char*)x.data(), x.size() * sizeof(T));
  }
  fs::rename(fn + ".new", fn);
  x.clear();
}

// An island lives with a handicap from birth to end, so that it finds something else than the others: strong likes and dislikes of
// squares, or a stretch of jumps in which it must keep off all ways that were known when it was born.
struct Island {
  unique_ptr<Population> pop;
  int number = 0, since = 0, best = 0;
  double born = 0;
  int kind = 0;             // 0: none, 1: whims, 2: off the known ways, 3: a style
  u64 noDance = 0;          // squares on which it may not dance (--ban)
  u64 whimSeed = 0;
  float whim = 0;
  int offFrom = 0, offTo = 0;
  shared_ptr<vector<u64>> off;
  string text() const {
    char x[80];
    if (kind == 1) snprintf(x, sizeof x, "whims of %.2f", whim);
    else if (kind == 2) snprintf(x, sizeof x, "off the known ways at jumps %d-%d", offFrom, offTo);
    else if (kind == 3) snprintf(x, sizeof x, "style of %.2f at jumps %d-%d", whim, offFrom, offTo);
    else snprintf(x, sizeof x, "free");
    string r = x;
    for (u64 t = noDance; t; t &= t - 1) r += (t == noDance ? ", no dance on " : " ") + nm(__builtin_ctzll(t));
    return r;
  }
};
static vector<Island> islands;
static mutex islandMu;
static unique_ptr<Population> mainPop;
static unique_ptr<Population> freshPopulation() {
  auto p = make_unique<Population>();
  p->limit = A.pool, p->perNiche = A.niche, p->first = A.first;
  return p;
}

// The squares on which a tour waits longest: 8 levels and more after its first third
static u64 danceOf(const Line& l) {
  vector<Pos> s;
  replay(l.m, s);
  int levels[64] = {};
  for (size_t k = l.m.size() / 2; k < l.m.size(); k++) if (l.m[k].d >= 3) levels[s[k].p] += l.m[k].d;
  u64 r = 0;
  for (int q = 0; q < 64; q++) if (levels[q] >= 6) r |= bit(q);
  return r;
}
static void handicap(Island& i, u64& r) {
  i.noDance = 0;
  if (bestTour.T >= A.themes && uniform(r) < A.ban) {   // other dance squares than those of the best tour
    vector<int> l;
    for (u64 t = danceOf(bestTour); t; t &= t - 1) l.push_back(__builtin_ctzll(t));
    for (int k = 1 + rng(r) % 3; k > 0 && !l.empty(); k--) i.noDance |= bit(l[rng(r) % l.size()]);
  }
  i.kind = bestTour.T < A.themes ? 0 : 1 + rng(r) % 3;
  if (i.kind == 1) i.whimSeed = rng(r) | 1, i.whim = .08 * exp(uniform(r) * log(6.));
  if (i.kind == 3) i.whimSeed = rng(r) | 1, i.whim = .05 * exp(uniform(r) * log(8.)), i.offFrom = rng(r) % 165, i.offTo = i.offFrom + 15 + rng(r) % 90;
  if (i.kind == 2) {
    shared_lock<shared_mutex> g(netMu);
    i.off = known, i.offFrom = 4 + rng(r) % 125, i.offTo = i.offFrom + 5 + rng(r) % 45;
    if (i.off->empty()) i.kind = 0;
  }
}

static void work(int id) {
  giftSquares();
  u64 r = (A.seed * 1000003 + id * 7919 + 17) * 0x9E3779B97F4A7C15ULL | 1;
  for (int i = 0; i < 8; i++) rng(r);
  Beam beam;
  vector<Pos> states;
  vector<Lesson> lessons;
  vector<Outcome> outcomes;
  Island& mine = islands[id];
  Line line, none;
  if (id) handicap(mine, r);
  while (!stop) {
    const auto n = current();
    Settings p;
    p.seed = rng(r), p.free = A.free, p.alike = A.alike, p.below = A.below, p.belowUntil = A.belowUntil;
    p.width = A.low * exp(uniform(r) * log((double)A.high / A.low));
    const bool early = bestTour.T < A.early, blind = n->power <= 0;   // early: the network would only make all islands alike
    const bool main = !early && uniform(r) < A.mainShare && mainPop->size() > 0;
    Population& pop = main ? *mainPop : *mine.pop;
    if (!A.frozen && uniform(r) < (early ? A.lessons * .3 : A.lessons) && (!early || mine.pop->size() >= 3)) {   // a lesson
      if (!pop.pick(r, A.slope, line)) continue;
      replay(line.m, states);
      const int cut = rng(r) % max<size_t>(1, line.m.size() - 2);
      p.width = 60 * exp(uniform(r) * log(6.)), p.plain = early || blind;
      p.last = min(MOST, cut + 24 + (int)(rng(r) % 60));
      beam.run(*n, p, line, states, cut, &lessons);
      if (lessons.size() >= 1500) taught += lessons.size(), hand(lessons, "lessons", id);
    } else {
      int cut = 0, at = where.pick(r), as = how.pick(r), size = wide.pick(r);
      const bool nothing = mine.pop->size() < 3 && !main;
      static const int WIDTH[6] = {40, 100, 250, 600, 1500, 4000};
      p.width = WIDTH[size] * exp(uniform(r) * log((double)WIDTH[size + 1] / WIDTH[size]));
      if (as == 3 || as == 4 || as == 6) p.whim = A.whim * 2 * uniform(r);
      if (as >= 7) p.style = A.style * 2 * uniform(r), p.styleFrom = rng(r) % 175, p.styleTo = p.styleFrom + 10 + rng(r) % 90;
      shared_ptr<vector<u64>> off;
      if (as == 5 || as == 6 || as == 9) {   // keep off all known ways for a while
        shared_lock<shared_mutex> g(netMu);
        off = known, p.known = off.get();
        p.offFrom = 4 + rng(r) % 130, p.offTo = p.offFrom + 3 + rng(r) % 30;
      }
      if (!main) p.noDance = mine.noDance;
      if (!main && mine.kind == 1) p.whim = mine.whim, p.whimSeed = mine.whimSeed;
      if (!main && mine.kind == 3) p.style = mine.whim, p.whimSeed = mine.whimSeed, p.styleFrom = mine.offFrom, p.styleTo = mine.offTo;
      if (!main && mine.kind == 2) p.known = mine.off.get(), p.offFrom = mine.offFrom, p.offTo = mine.offTo;
      if (uniform(r) < .5) p.noise = A.noise * uniform(r);
      if (uniform(r) < A.strata) p.strata = .2 + .7 * uniform(r);
      if (nothing || (at == 0 && !early && !blind) || (early && uniform(r) < .1)) {   // from the very start
        line = none, states.assign(1, startPos()), at = 0;
        if (early || blind) p.plain = true, p.noise = 2 + 4 * uniform(r), p.width = A.boot, p.minutes = .1, p.gap = .5, p.whim = 0;
        fresh++;
      } else {
        if (!pop.pick(r, A.slope, line)) continue;
        replay(line.m, states);
        const int len = line.m.size();
        if (at == 0) at = 1 + rng(r) % 10;
        cut = min(len - 2, (int)((at - 1 + uniform(r)) * len / 10));
        p.keep = as == 1 || as == 4 || as == 8, p.leave = as == 2;
        if (early || blind || uniform(r) < A.wild * max(.02, 1 - bestTour.T / 6000.)) {   // a plain score with random weights, for other ideas than the network's
          p.plain = true, p.minutes = 1, p.whim = 0;
          p.gap = .03 * exp(uniform(r) * log(30.)), p.noise = .2 * exp(uniform(r) * log(20.));
          p.width = 300 * exp(uniform(r) * log(15.));
          if (early) p.deep = uniform(r) < .3 ? 0 : .1 * exp(uniform(r) * log(20.));
        }
      }
      beam.run(*n, p, line, states, cut, nullptr, A.frozen ? nullptr : &outcomes);
      if (outcomes.size() >= 4000) hand(outcomes, "outcomes", id);
      tries++;
      const int before = main ? 0 : mine.pop->worth();
      double gained = 0;
      for (size_t k = 0; k < min<size_t>(3, beam.found.size()); k++) {
        const Line l = beam.tour(beam.found[k], line);
        if (l.T > bestTour.T || (GIFT && l.T > longestLegal)) newBest(l, main ? "main population" : "island " + to_string(mine.number));
        const int top = main ? mainPop->best() : mine.best;
        if (pop.add(l)) gained += l.T > top ? 1 : .2 * exp((l.T - top) / 5.);   // new tours close to the best count a little
      }
      if (!p.plain) where.add(at, beam.scored, gained), how.add(as, beam.scored, gained), wide.add(size, beam.scored, gained);
      if (!main) {
        mine.best = mine.pop->best();
        mine.since = mine.pop->worth() > before ? 0 : mine.since + 1;
        if (mine.since > (early ? 600 : A.stall)) {   // the island stands still
          say("island " + to_string(mine.number) + " ends at " + to_string(mine.best) + " after " + to_string((int)((seconds() - mine.born) / 60)) + " min, " + mine.text() + [&] { char x[60]; if (mine.pop->all.empty()) return string(); snprintf(x, sizeof x, "; dance %016llx, %d bought", (unsigned long long)danceOf(mine.pop->all[0].l), giftsOf(mine.pop->all[0].l)); return string(x); }());
          if (!early) for (auto& x : mine.pop->all) mainPop->add(x.l);
          static atomic<int> count{0};
          lock_guard<mutex> g(islandMu);
          mine.pop = freshPopulation(), mine.number = A.threads + ++count, mine.since = mine.best = 0, mine.born = seconds();
          handicap(mine, r);
        }
      }
    }
    scored += beam.scored, beam.scored = 0;
  }
  hand(lessons, "lessons", id), hand(outcomes, "outcomes", id);
}

static void learnWays() {
  auto k = make_shared<vector<u64>>();
  vector<Line> lines;
  const auto take = [&](Population& p) {
    lock_guard<mutex> g(p.mu);
    for (auto& x : p.all) if (x.l.T >= bestTour.T - 150) lines.push_back(x.l);
  };
  take(*mainPop);
  {
    lock_guard<mutex> g(islandMu);
    for (auto& i : islands) take(*i.pop);
  }
  vector<Pos> s;
  for (auto& l : lines) {
    replay(l.m, s);
    for (auto& x : s) k->push_back(heightsKey(x));
  }
  sort(k->begin(), k->end());
  k->erase(unique(k->begin(), k->end()), k->end());
  unique_lock<shared_mutex> g(netMu);
  known = k;
}

static void save() {
  string s;
  vector<Line> all;
  {
    lock_guard<mutex> g(mainPop->mu);
    for (auto& x : mainPop->all) all.push_back(x.l);
  }
  lock_guard<mutex> g(islandMu);
  for (auto& i : islands) {
    lock_guard<mutex> g(i.pop->mu);
    for (size_t k = 0; k < min<size_t>(10, i.pop->all.size()); k++) all.push_back(i.pop->all[k].l);
  }
  sort(all.begin(), all.end(), [](const Line& a, const Line& b) { return a.T > b.T; });
  for (auto& l : all) s += text(l) + "\n";
  writeText(A.out + "/tours.txt", s);
}

int main(int argc, char** argv) {
  initRules();
  for (int i = 1; i < argc; i++) {
    const string a = argv[i];
    const auto val = [&]() -> string { if (i + 1 >= argc) { cerr << a << " needs a value\n"; exit(1); } return argv[++i]; };
    if (a == "--out") A.out = val();
    else if (a == "--net") A.net = val();
    else if (a == "--threads") A.threads = stoi(val());
    else if (a == "--hours") A.hours = stod(val());
    else if (a == "--seed") A.seed = stoull(val());
    else if (a == "--width") A.low = stoi(val()), A.high = stoi(val());
    else if (a == "--lessons") A.lessons = stod(val());
    else if (a == "--main") A.mainShare = stod(val());
    else if (a == "--noise") A.noise = stod(val());
    else if (a == "--alike") A.alike = stod(val());
    else if (a == "--wild") A.wild = stod(val());
    else if (a == "--whim") A.whim = stod(val());
    else if (a == "--style") A.style = stod(val());
    else if (a == "--strata") A.strata = stod(val());
    else if (a == "--below") A.below = stoi(val());
    else if (a == "--early") A.early = stoi(val());
    else if (a == "--until") A.belowUntil = stoi(val());
    else if (a == "--slope") A.slope = stod(val());
    else if (a == "--wide") A.wide = stod(val());
    else if (a == "--themes") A.themes = stoi(val());
    else if (a == "--stall") A.stall = stoi(val());
    else if (a == "--pool") A.pool = stoi(val());
    else if (a == "--niche") A.niche = stoi(val());
    else if (a == "--first") A.first = stoi(val());
    else if (a == "--ban") A.ban = stod(val());
    else if (a == "--free") A.free = stoi(val());
    else if (a == "--frozen") A.frozen = true;
    else if (a == "--start") while (i + 1 < argc && argv[i + 1][0] != '-') A.start.push_back(argv[++i]);
    else { cerr << "unknown option " << a << "\n"; return 1; }
  }
  if (A.out.empty()) { cerr << "usage: evolve --out DIR [options], see the head of evolve.cpp\n"; return 1; }
  fs::create_directories(A.out + "/lessons");
  fs::create_directories(A.out + "/tours");
  t0 = seconds();
  net = make_shared<Net>();
  net->power = 0;
  const string netFile = A.out + "/net.bin";
  fs::file_time_type seen{};
  const auto reload = [&](const string& fn) {
    auto n = make_shared<Net>();
    if (!n->load(fn)) return false;
    unique_lock<shared_mutex> g(netMu);
    net = n;
    versions++;
    return true;
  };
  if (!A.net.empty() && !reload(A.net)) { cerr << "cannot read " << A.net << "\n"; return 1; }
  Population::early = A.early;
  mainPop = freshPopulation();
  mainPop->limit = A.pool * 10, mainPop->wide = A.wide;
  for (auto& f : A.start)
    for (auto& l : readTours(f)) { if (mainPop->add(l) && l.T > bestTour.T) bestTour = l; if (!l.gifts) longestLegal = max(longestLegal, l.T); }
  if (bestTour.T) learnWays();
  islands.resize(A.threads);
  for (int i = 0; i < A.threads; i++) islands[i].pop = freshPopulation(), islands[i].number = i, islands[i].born = t0;
  say("start: " + to_string(A.threads) + " threads, " + to_string(mainPop->size()) + " tours given, best " + to_string(bestTour.T));
  vector<thread> th;
  for (int i = 0; i < A.threads; i++) th.emplace_back([i] { this_thread::sleep_for(chrono::seconds(2 * i)); work(i); });   // a sudden full load overheats the processor
  double told = seconds(), saved = told;
  long s0 = 0, n0 = 0;
  while (seconds() - t0 < A.hours * 3600 && !fs::exists(A.out + "/STOP")) {
    this_thread::sleep_for(chrono::seconds(2));
    error_code e;
    const auto when = fs::last_write_time(netFile, e);
    if (!e && when != seen && reload(netFile)) seen = when;
    // before there is a network: lessons from the first tours, so that training can begin
    if (seconds() - told > 60) {
      const double dt = seconds() - told;
      vector<int> b;
      for (auto& i : islands) b.push_back(i.best);
      sort(b.rbegin(), b.rend());
      string t;
      for (size_t k = 0; k < b.size(); k += max<size_t>(1, b.size() / 8)) t += " " + to_string(b[k]);
      char x[400];
      snprintf(x, sizeof x, "%.1f min | best %d | main %d (%d tours) | islands%s | %.0f tries/s, %.1fM positions/s | %ld lessons, network %ld", (seconds() - t0) / 60, bestTour.T, mainPop->best(), mainPop->size(), t.c_str(),
               (tries - n0) / dt, (scored - s0) / dt * 1e-6, taught.load(), versions.load());
      say(x);
      if (static int k = 0; ++k % 5 == 0) say("effort and gains: cut" + where.text() + " | " + how.text() + " | width" + wide.text());
      told = seconds(), s0 = scored, n0 = tries;
    }
    if (seconds() - saved > 120) save(), learnWays(), saved = seconds();
  }
  stop = true;
  for (auto& t : th) t.join();
  save();
  say("end: best " + to_string(bestTour.T) + ", " + to_string(tries) + " tries");
}
