// boards: search for the best position at the end of the merge, the moment when all points stand on two levels.
//
//   ./build/boards --out DIR [--threads N] [--hours H] [--seed S] [files ...]
//       [--archive-share .3] [--focus 8] [--main-share .25] [--stall 3000] [--learn .12] [--new .3] [--breaks 8]
//
// The files hold tours or lines; the first board of each one goes to the main pool and to the archive.
//
// From such a board the rest of the tour can be found almost exactly: the walk (walk.h) and the dance (families.h). So
// the search only has to change the first 50 or so jumps, and it judges every board by the length of the whole tour.
// Each try
//   1. takes a good line, cuts it at a random jump and runs a small beam from there, aimed at one family of dance
//      paths. Two trained networks and the look ahead rank its positions (mergebeam.h). A few tries use the older,
//      wider beam with its hand-made score (beam.h),
//   2. lets a small network pick 15 to 90 of the two-level boards the beam meets, for several families,
//   3. finds the best walk for those (narrow beam), then again with a wider beam for the best dozen,
//   4. plays the good ones to the end with the real rules. Only that length counts.
// `learn` of the computing time goes into lessons for the two networks of the beam (mergetrain.h). `new` of the beams
// must leave all heights of the points that good lines are known to go through, so that they find something else.
//
// A search that works on one pool of lines soon keeps to one opening and one family. So there are three kinds of pools:
//   - The archive gets `archive-share` of the tries. It keeps the best lines for every kind of board, that is for every
//     climb, family and range of minutes. For a while all tries go to the kinds of a few families (`focus`), then to
//     those of others, and every fourth time to all kinds.
//   - The main pool gets `main-share` of the other tries: the best lines of all, in niches with the same first jumps.
//   - Every thread has an island: its own pool, begun from a few similar openings and nothing else. It ends after
//     `stall` tries without a longer tour and hands its best lines to the main pool, then the thread begins a new one.
//     `--main-share 1` switches the islands off.
// Dance paths with breaks are allowed for the `breaks` best sets of dance squares and their neighbours. `--only` limits
// the archive to a list of families, for example 3f3f0f0f0f0f0300:f8,3f3f0f0f0f0f0300/4040000:f8.
//
// DIR keeps everything needed to continue: niches.tsv, archive.tsv, net.bin, merge1.bin, merge2.bin, samples2.bin,
// best.txt, tours/, log.txt. archive.txt shows the best tour of every kind. Stop with `touch DIR/STOP`.
#include <sys/stat.h>

#include "beam.h"
#include "boardvalue.h"
#include "mergebeam.h"
#include "mergetrain.h"
#include "reroute.h"
#include "valuenet.h"

struct Line {  // moves up to a board
  float value;
  int family;
  bool played;  // value is the length of a tour that was played, not a prediction
  vector<Move> moves;
  u64 board = 0, climb = 0;  // only in the archive: hash of the board, and of the climb (see climbOf)
  float bonus = 0;           // part of `value` that is not length but hope (--relax)
};
struct Niche {  // lines with the same first 32 jumps
  vector<Line> lines;
  float tries = 0;
};
struct Pool {  // lines that are searched together: the main pool, or the island of one thread
  map<u64, Niche> niches;
  unordered_set<u64> seen;  // boards that had a walk search
  int number = 0;
  float best = 0;              // longest tour played from this pool
  long tries = 0, gainAt = 0;  // tries so far, tries at the last gain
  double since = seconds();
  vector<int> openings, families;  // families: the most promising ones for these openings, best first
  vector<int> fitting;             // families that lose few dance visits by these openings
};

// Boards of one kind: the same climb, the same dance family, and about the same minutes for their number of jumps.
static u64 kindOf(u64 climb, int family, int T, int jumps) {
  return climb << 24 | (u64)(family * 16 + max(0, min(15, (T - 28 * (jumps - 47) - 660) / 30)));
}
static int familyOf(u64 kind) { return (kind & 0xFFFFFF) / 16; }
// The climb of a line: a number made from the heights when the knight reaches level 6 for the first time. `text` gets
// the waits up to then.
static u64 climbOf(const vector<Move>& moves, string* text = nullptr) {
  State s = startState(), t;
  for (auto& m : moves) {
    const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = m.w / n;
    if (text && D) *text += (text->empty() ? "" : " ") + nm(s.pos) + "-" + to_string(D);
    if (!step(s, D, m.q, t)) return 0;
    s = t;
    if (s.z[s.pos] >= 6) return hashHeights(s.z) >> 24 | 1;
  }
  return 0;
}

struct Search {
  string out, data = "data";
  int threads = thread::hardware_concurrency();
  double hours = 1e9, started = seconds();
  bool logTries = false;
  u64 seed = time(nullptr);
  float temperature = 45, mutate = .15f, openingShare = .04f;
  float mainShare = .25f;  // share of the tries that go to the main pool, the others to the thread's own island
  float steeredShare = .99f;
  int stall = 3000;  // an island ends after so many tries without a gain
  int narrow = 90, wide = 18, keepNiches = 800;
  float archiveShare = .3f;  // share of the tries that go to the archive
  float earlyShare = .04f;   // share of the tries that cut a line in its first 14 jumps, the climb
  int keepKinds = 800;
  int focusSize = 8;           // families that the archive works on at a time; 0: all
  unordered_set<int> focus;    // these families; empty: all. Guarded by mu
  map<int, double> attention;  // thread minutes spent on a family so far
  int focusRound = 0;
  unordered_set<u64> avoidLike;  // climbs with the same heights as those of the tours in a file
  vector<string> avoidClimbs;  // parts of climbs (waits as in archive.txt) that the pools do not take
  int breaks = 8;              // for so many sets of dance squares, paths with breaks are allowed too
  int maxBreaks = 2;
  int neighbours = 2;  // one break also for sets that differ from the best ones in up to so many pairs
  bool onlyBreaks = false;  // the archive keeps only lines whose dance has a break
  string only;              // the same for a list of families, for example 3f3f0f0f0f0f0300/4040000:f8,...
  unordered_set<int> onlyFamilies;
  string without;       // sets of dance squares that no pool takes, with all their breaks, to see what else there is: 3f3f3f0f0f030300,...
  // Share of the time for fair lessons: boards that the beams met, picked at random and played with width 300. Then the network that judges boards learns
  // from these and from other searches of that width, no more from the narrow ones, which are 100 to 250 minutes too low for unusual boards. Measured on
  // 18,000 boards of all ranks: error 84 minutes instead of 168, and 97 % instead of 71 % of the best boards come out on top.
  float fairShare = 0;
  int openMost = 3;      // longest wait of the merge before a jump inside the sinking group
  string pairSets;       // dances with a pair played early (families.h, addPairs) for these sets: 3f3f3f0f0f030300:f8,...
  bool onlyPairs = false;  // no other dances
  string just;           // nothing but these sets of dance squares, for example 7f3f3f070f030300:g8,...
  int leastSquares = 0, mostSquares = 31;  // families with fewer or more dance squares are left out too
  bool noPlain = false;  // only dances with breaks, in all pools
  string freePair;       // squares, for example d4,d5: only families whose dance uses neither one of them nor its opposite; d4+b1: neither pair
  vector<char> banned;  // by family
  bool isBanned(int family) const { return !banned.empty() && family < (int)banned.size() && banned[family]; }
  float leastMinutes = -1e9, mostMinutes = 1e9;  // the same for the minutes of a board, as if it had come at jump 47
  string onlyLast;  // the same for the last square of the dance, for example f7,g6
  bool allowed(int family) const {  // in the archive
    const auto& f = F.list[family];
    if (onlyBreaks && !f.breaks) return false;
    if (!onlyFamilies.empty() && !onlyFamilies.count(family)) return false;
    return onlyLast.empty() || onlyLast.find(nm(f.last)) != string::npos;
  }
  float newShare = .3f;     // share of the beams that must leave the lines known already
  float learnShare = .12f;  // share of the computing time for training the two networks that steer the beam
  string openingFile;
  float rerouteFrom = 1e9;  // new lines worth so much are tried with other ways between their waits (reroute.h)
  int rerouteWalks = 300, rerouteKeep = 3000, rerouteExtra = 1;
  float rerouteBelow = 140;  // and only if they are not further below the line they come from
  unordered_set<u64> rerouted;  // guarded by mu
  atomic<long> reroutes{0}, rerouteGains{0};
  atomic<double> spent[6] = {};  // thread seconds: beam, narrow walks, wide walks, second opinion, other ways, everything
  bool fast = false;  // --fast: fewer walk searches per beam and narrower beams; 1.8 times more gain per second (lab/beamvar.cpp)
  void spend(int k, double since) {
    const double d = seconds() - since;
    double x = spent[k];
    while (!spent[k].compare_exchange_weak(x, x + d)) {}
  }
  float relaxShare = 0;  // --relax: the value of a line is not its length alone, but moves so far towards what its groups would be worth
                         // with one more visit on every square off the dance. Finds good groups first and the visits for them later.
  float floor = 9150;  // lines worth less are not kept; a new kind of tour needs a low one to begin with

  Families F;
  vector<vector<Move>> openings;
  mutex mu;  // guards the pools, best*, net, saved
  Pool mainPool;
  Pool
      archive;  // the best lines for every kind of board (see kindOf), so that the search does not only follow the best
  vector<Pool> islands;  // one per thread
  atomic<int> islandCount{0}, islandsEnded{0};
  shared_ptr<ValueNet> net;
  AnyNet walkNet;
  bool learnedWalk = false;
#ifdef GENERAL
  AnyNet walkNet2b;  // a second network, for a second opinion on good boards
  bool secondWalk = false;
#endif
  shared_ptr<const MergeNet> merge1, merge2;  // steer the beam; guarded by mu
  unique_ptr<MergeTrainer> teacher;
  shared_ptr<const unordered_map<u64, float>> charted;  // heights of the known good lines, see chart(); guarded by mu
  atomic<long> lessons{0}, lessonsKept{0};
  bool steered = false;
  int bestTour = 0;
  set<u64> saved;
  mutex dataMu;  // guards samples
  vector<Sample> samples;
  size_t sampled = 0;
  atomic<long> tries{0}, walks{0}, guesses{0};
  atomic<double> netError{0};
  atomic<bool> stop{false};
  ofstream logFile, tryFile;
  mutex logMu;

  void say(const string& s) {
    time_t now = time(nullptr);
    char t[32];
    strftime(t, sizeof t, "%m-%d %H:%M:%S ", localtime(&now));
    lock_guard<mutex> g(logMu);
    cout << t << s << endl;
    logFile << t << s << endl;
  }
  float bestBought = 0;  // see play()
  static u64 prefixHash(const vector<Move>& m, int n) {
    u64 h = 1469598103934665603ULL;
    for (int i = 0; i < min<int>(n, m.size()); i++) h = (h ^ (m[i].w * 64 + m[i].q)) * 1099511628211ULL;
    return h;
  }

  // ---- judging ----
  float judge(AnyWalk& w, const State& s, const Board& b, int family, int width) {
    walks++;
    w.bonus = 0;
    if (relaxShare <= 0) return predict(w, F, s, b, family, width);
    Board x = b;  // the same groups with one more visit on every square off the dance
    for (int q = 1; q < 63; q++)
      if (!((F.list[family].squares | b.out) >> q & 1)) x.visits[q] = min(3, x.visits[q] + 1), x.missing[q] = max(0, x.missing[q] - 1);
    const float more = predict(w, F, s, x, family, width), v = predict(w, F, s, b, family, width);
    if (more > v && v > 0) w.bonus = relaxShare * (more - v);
    return v + w.bonus;
  }
  void learn(const Board& b, int family, float value) {
    Sample x;
    memcpy(x.code, b.code, 64);
    x.squares = F.list[family].squares;
    x.flip = F.list[family].flip;
    x.last = F.list[family].last;
    x.pos = b.pos;
    x.offset = b.up - b.low;
    x.breaks = F.list[family].breaks;
    if (F.list[family].pairA >= 0) x.breaks = Sample::PAIRS + 1 + (F.list[family].flip != 0), x.flip = 1ULL << F.list[family].pairA | 1ULL << F.list[family].pairB;
    x.y = max(-1500.f, value - b.minute - DANCE) / 300;
    lock_guard<mutex> g(dataMu);
    const size_t most = 2000000;
    if (samples.size() < most)
      samples.push_back(x);
    else
      samples[sampled % most] = x;
    sampled++;
  }
  // plays the walk that w holds; the value of the line becomes the true length of the tour
  void play(AnyWalk& w, const State& s, Line& x, const string& origin = "") {
    vector<Move> m = x.moves;
    if (flipH8) {  // an experiment, see boardvalue.h: the length that the tour would have, never a legal one
      State u = s;
      Board b;
      if (!readBoard(s, b)) return;
      u.z[63] = s.z[63] == b.low ? b.up : b.low;
      const int T = playExact(w, F, u, x.family, m);
      if (T <= 0) { x.value = min(x.value, 9900.f) - 40; return; }
      x.value = T, x.played = true;
      lock_guard<mutex> g(mu);
      if (T <= bestTour) return;
      bestTour = T;
      writeTour(out + "/pretend.txt", m, to_string(T) + " minutes if h8 stood in the other group: not a legal tour");
      say("pretend: " + to_string(T) + " minutes (board at jump " + to_string(x.moves.size()) + ", minute " + to_string(s.T) + ")" + (origin.empty() ? "" : " from " + origin));
      return;
    }
#ifdef GENERAL
    if (Walk2::gift > 0) {  // the walk may use visits that are not there: exact minutes with these visits, less what they cost
      int bought = 0;
      const float worth = playBought(w, F, s, x.family, m, 16, bought);
      if (worth <= 0) { x.value = min(x.value, 9900.f) - 40; return; }
      const int T = worth + Walk2::gift * bought + .5f;
      if (bought) {
        x.value = T - Walk2::gift * bought, x.played = true;
        lock_guard<mutex> g(mu);
        if (x.value > bestBought) {
          bestBought = x.value;
          writeTour(out + "/bought.txt", m, to_string(T) + " minutes with " + to_string(bought) + " visits too many: not a legal tour");
          say("bought: " + to_string(T) + " minutes with " + to_string(bought) + " visits too many" + (origin.empty() ? "" : " from " + origin));
        }
        return;
      }
      m = x.moves;  // nothing bought: a tour like any other
    }
#endif
    int T = playExact(w, F, s, x.family, m);
    State end;
    if (T > 0 && !(replay(m, end) && end.pos == 63 && end.T == T)) {
      say("error: a tour does not replay");
      T = -1;
    }
    if (T <= 0) {  // some dance square is still in the wrong group
      x.value = min(x.value, 9900.f) - 40;
      return;
    }
    x.value = T + w.bonus;
    x.bonus = w.bonus;
    x.played = true;
    lock_guard<mutex> g(mu);
    if (T < bestTour) return;
    string note = to_string(T) + " minutes";
    u64 h = prefixHash(m, 999);
    if (T >= 9500 && saved.size() < 5000 && saved.insert(h).second)
      writeTour(out + "/tours/" + to_string(T) + "_" + to_string((h ^ h >> 32) % 100000000) + ".txt", m, note);
    if (T == bestTour) return;
    bestTour = T;
    writeTour(out + "/best.txt", m, note);
    say("*** " + note + " (board at jump " + to_string(x.moves.size()) + ", minute " + to_string(s.T) + ")" +
        (origin.empty() ? "" : " from " + origin));
  }

  // ---- pools; callers hold mu ----
  bool isAvoided(const Line& x) const {  // begins with a climb that the search shall leave out
    if (!avoidLike.empty() && avoidLike.count(x.climb ? x.climb : climbOf(x.moves))) return true;
    if (avoidClimbs.empty()) return false;
    string waits;
    climbOf(x.moves, &waits);
    for (auto& c : avoidClimbs)
      if (waits.find(c) != string::npos) return true;
    return false;
  }
  void add(Pool& pool, const Line& x) {
    if (isAvoided(x) || isBanned(x.family)) return;
    if (&pool == &archive) return addToArchive(x);
    auto& niches = pool.niches;
    auto& n = niches[prefixHash(x.moves, 32)];
    // two lines are the same one up to different boards if one is the beginning of the other: keep the earlier board
    // and the better value
    Line z = x;
    for (auto y = n.lines.begin(); y != n.lines.end();) {
      if (memcmp(z.moves.data(), y->moves.data(), sizeof(Move) * min(z.moves.size(), y->moves.size()))) {
        ++y;
        continue;
      }
      if (y->value > z.value) z.value = y->value, z.family = y->family, z.played = y->played;
      if (y->moves.size() < z.moves.size()) z.moves = y->moves;
      y = n.lines.erase(y);
    }
    n.lines.push_back(z);
    sort(n.lines.begin(), n.lines.end(), [](const Line& a, const Line& b) { return a.value > b.value; });
    if (n.lines.size() > 12) n.lines.resize(12);
    if ((int)niches.size() > keepNiches) {
      auto worst = niches.begin();
      for (auto i = niches.begin(); i != niches.end(); ++i)
        if (i->second.lines[0].value < worst->second.lines[0].value) worst = i;
      niches.erase(worst);
    }
  }
  void addToArchive(Line x) {
    auto& kinds = archive.niches;
    if (!allowed(x.family)) return;
    // the board counts where all points stand on two levels for the first time and nothing but the walk follows
    State s = startState(), t, at;
    Board b;
    size_t first = 0;
    for (size_t i = 0; i < x.moves.size(); i++) {
      const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = x.moves[i].w / n;
      if (!step(s, D, x.moves[i].q, t)) return;
      if (D > 1) first = 0;
      s = t;
      if (!first && i > 35 && readBoard(s, b) && !aboveLevel(s.z, b.up)) first = i + 1, at = s;
    }
    if (first) x.moves.resize(first), s = at;
    if (!readBoard(s, b)) return;
    const float minutes = s.T - 28.f * ((int)x.moves.size() - 47);
    if (minutes < leastMinutes || minutes > mostMinutes) return;
    x.climb = climbOf(x.moves);
    auto& lines = kinds[kindOf(x.climb, x.family, s.T, x.moves.size())].lines;
    // not twice the same board, and at most three lines with the same first 32 jumps
    const u64 h = prefixHash(x.moves, 32), board = hashState(s);
    vector<int> alike;
    for (int i = 0; i < (int)lines.size(); i++) {
      if (lines[i].board == board) {
        if (lines[i].value >= x.value) return;
        lines.erase(lines.begin() + i--);
      } else if (prefixHash(lines[i].moves, 32) == h)
        alike.push_back(i);
    }
    if (alike.size() >= 3) {
      if (lines[alike.back()].value >= x.value) return;
      lines.erase(lines.begin() + alike.back());
    }
    x.board = board;
    lines.push_back(x);
    sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.value > b.value; });
    if (lines.size() > 40) lines.pop_back();
    if ((int)kinds.size() > keepKinds) {  // the climb with the most kinds loses its worst one
      unordered_map<u64, int> count;
      u64 most = 0;
      for (auto& k : kinds)
        if (++count[k.first >> 24] > count[most]) most = k.first >> 24;
      auto worst = kinds.end();
      for (auto i = kinds.begin(); i != kinds.end(); ++i)
        if (i->first >> 24 == most && (worst == kinds.end() || i->second.lines[0].value < worst->second.lines[0].value))
          worst = i;
      kinds.erase(worst);
    }
  }
  // better niches more often, but not those tried in vain many times
  map<u64, Niche>::iterator choose(map<u64, Niche>& niches, double u) {
    const bool some = &niches == &archive.niches && !focus.empty();
    const double part = &niches == &archive.niches ? .3 : 1;  // the kinds in the archive get similar shares
    auto priority = [&](const Niche& n) { return part * n.lines[0].value - .3 * min(400.f, n.tries); };
    auto open = [&](const pair<const u64, Niche>& n) { return !some || focus.count(familyOf(n.first)); };
    double top = -1e9, sum = 0;
    for (auto& n : niches)
      if (open(n)) top = max(top, priority(n.second));
    for (auto& n : niches)
      if (open(n)) sum += exp((priority(n.second) - top) / temperature);
    u *= sum;
    for (auto i = niches.begin(); i != niches.end(); ++i)
      if (open(*i) && (u -= exp((priority(i->second) - top) / temperature)) <= 0) return i;
    return niches.begin();
  }
  // Chooses the families that the archive works on next: the best ones, and those that had little time so far.
  void refocus(double threadMinutes) {
    lock_guard<mutex> g(mu);
    for (int f : focus) attention[f] += threadMinutes;
    focus.clear();
    if (focusSize <= 0 || ++focusRound % 4 == 0) return;
    map<int, float> best;
    for (auto& n : archive.niches) {
      float& v = best[familyOf(n.first)];
      v = max(v, n.second.lines[0].value);
    }
    vector<pair<double, int>> order;
    for (auto& x : best)
      order.push_back(
          {-x.second - 70 / sqrt(1 + attention[x.first] / 40) - (F.list[x.first].breaks ? 20 : 0), x.first});
    sort(order.begin(), order.end());
    for (int k = 0; k < min<int>(focusSize, order.size()); k++) focus.insert(order[k].second);
  }
  void save() {
    for (const Pool* pool : {&mainPool, &archive}) {
      const string file = out + (pool == &archive ? "/archive" : "/niches");
      ofstream f(file + ".tmp");
      f << "# value, dance squares, last square, moves up to the board\n";
      {
        lock_guard<mutex> g(mu);
        for (auto& n : pool->niches)
          for (auto& x : n.second.lines)
            f << (int)x.value << '\t' << Families::name(F.list[x.family]) << '\t' << nm(F.list[x.family].last) << '\t'
              << movesText(x.moves) << '\n';
      }
      f.close();
      rename((file + ".tmp").c_str(), (file + ".tsv").c_str());
    }
  }

  // Collects the heights that the good lines of both pools go through, for beams that must find something else.
  void chart() {
    vector<pair<float, vector<Move>>> lines;
    {
      lock_guard<mutex> g(mu);
      for (const Pool* pool : {&mainPool, &archive})
        for (auto& n : pool->niches)
          for (auto& x : n.second.lines)
            if (x.value >= 9900) lines.push_back({x.value, x.moves});
    }
    auto heights = make_shared<unordered_map<u64, float>>();
    heights->reserve(lines.size() * 20);
    for (auto& x : lines) {
      State s = startState(), t;
      int j = 0;
      for (auto& m : x.second) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        if (!step(s, m.w / n, m.q, t)) break;
        s = t;
        if (++j < 14 || m.w == 0) continue;
        float& v = (*heights)[hashHeights(s.z)];
        v = max(v, x.first);
      }
    }
    lock_guard<mutex> g(mu);
    charted = heights;
  }

  void newIsland(Pool& p, u64& r) {
    const int number = ++islandCount;
    p = Pool();
    p.number = number;
    // Openings that use nearly the same visits as a random one. With all openings on every island, the same climb would
    // win everywhere.
    auto used = [&](int i) {
      array<int8_t, 64> n{};
      for (auto& x : openings[i]) n[x.q]++;
      return n;
    };
    const auto middle = used(rng(r) % openings.size());
    vector<pair<int, int>> near;
    for (int i = 0; i < (int)openings.size(); i++) {
      const auto n = used(i);
      int d = 0;
      for (int q = 0; q < 64; q++) d += abs(n[q] - middle[q]);
      near.push_back({d * 16 + (int)(rng(r) % 16), i});
    }
    sort(near.begin(), near.end());
    const size_t most = 10 << rng(r) % 4;  // 10 to 80
    for (size_t i = 0; i < min(most, near.size()); i++) p.openings.push_back(near[i].second);
  }
  void endIsland(Pool& p) {  // its best lines go to the main pool
    vector<const Line*> x;
    for (auto& n : p.niches)
      for (auto& y : n.second.lines)
        if (y.value >= p.best - 40) x.push_back(&y);
    sort(x.begin(), x.end(), [](const Line* a, const Line* b) { return a->value > b->value; });
    if (x.size() > 100) x.resize(100);
    for (auto y : x) add(mainPool, *y);
    islandsEnded++;
    if (x.empty()) return;
    char t[300];
    snprintf(t, sizeof t,
             "island %d ends at %.0f after %ld tries and %.0f minutes, last gain at try %ld, %zu openings, dance "
             "squares %s %s, opening",
             p.number, p.best, p.tries, (seconds() - p.since) / 60, p.gainAt, p.openings.size(),
             Families::name(F.list[x[0]->family]).c_str(), nm(F.list[x[0]->family].last).c_str());
    string line = t;
    for (int i = 0; i < min<int>(24, x[0]->moves.size()); i++) line += " " + nm(x[0]->moves[i].q);
    say(line);
  }

  // the families that lose the fewest dance visits by what a position has used already
  vector<pair<float, int>> fittingFamilies(const State& s, size_t count) const {
    u64 b0 = s.b0, b1 = s.b1;
    useVisit(b0, b1, s.pos);
    vector<pair<float, int>> v(F.list.size());
    for (int k = 0; k < (int)v.size(); k++) {
      const u64 d = F.list[k].squares;
      v[k] = {80.f * (3 * PC(d) - PC(b0 & d) - 2 * PC(b1 & d)) - F.list[k].bonus, k};
    }
    count = min(count, v.size());
    partial_sort(v.begin(), v.begin() + count, v.end());
    v.resize(count);
    return v;
  }
  // The families that the look ahead likes best for a position. It looks at some families, then at those that fit the
  // best boards it imagined, and so on.
  vector<pair<float, int>> bestFamilies(const ValueNet& n, const State& s, size_t count, u64& r,
                                        const vector<int>& among) const {
    LookAhead look;
    u64 b0 = s.b0, b1 = s.b1;
    useVisit(b0, b1, s.pos);
    struct Seen {
      float value;
      int family;
      u64 up;
    };
    vector<Seen> seen;
    unordered_set<int> tried;
    auto judge = [&](int f, u64 up, bool fresh) {
      if (!tried.insert(f).second) return;
      look.set(n, F.list[f]);
      if (fresh) up = look.fresh(s.z, b0, b1);
      int levels;
      LookAhead::Sum sum;
      const float v = s.T + look.eval(s.z, b0, b1, up, levels, sum, 3);
      seen.push_back({v, f, up});
    };
    for (int k = 0; k < 12; k++) judge(among[rng(r) % among.size()], 0, true);
    ValueNet::Table table;
    for (int round = 0; round < 3; round++) {
      sort(seen.begin(), seen.end(), [](const Seen& x, const Seen& y) { return x.value > y.value; });
      vector<u64> boards;
      for (auto& x : seen) {
        if (boards.size() >= 4) break;
        if (!count_if(boards.begin(), boards.end(), [&](u64 u) { return u == x.up; })) boards.push_back(x.up);
      }
      for (u64 up : boards) {
        uint8_t code[64];
        for (int i = 0; i < 64; i++) code[i] = (up >> i & 1 ? 0 : 4) + (b0 >> i & 1) + 2 * (b1 >> i & 1);
        vector<pair<float, int>> v;
        for (int side = 0; side < 2; side++) {
          n.prepare(code, side, s.pos, 2, table);
          for (int f : among)
            if (ValueNet::sideOf(F.list[f].last) == side)
              v.push_back({-n.eval(table, F.list[f].choice, F.list[f].last), f});
        }
        const size_t most = min<size_t>(12, v.size());
        partial_sort(v.begin(), v.begin() + most, v.end());
        for (size_t k = 0; k < most; k++) judge(v[k].second, up, false);
      }
    }
    sort(seen.begin(), seen.end(), [](const Seen& x, const Seen& y) { return x.value > y.value; });
    vector<pair<float, int>> best;
    for (size_t k = 0; k < min(count, seen.size()); k++) best.push_back({seen[k].value, seen[k].family});
    return best;
  }
  void saveSamples() {  // the latest ones, for the next start and for walklab
    ofstream f(out + "/samples2.tmp", ios::binary);
    {
      lock_guard<mutex> g(dataMu);
      const size_t n = min<size_t>(300000, samples.size());
      for (size_t i = 0; i < n; i++) f.write((const char*)&samples[(sampled - n + i) % samples.size()], sizeof(Sample));
    }
    f.close();
    rename((out + "/samples2.tmp").c_str(), (out + "/samples2.bin").c_str());
  }

  // Dance paths with a break, for the square sets of the best lines in the files and of all lines that use a break.
  // There are far too many to have them for all sets.
  void addBreaks(const vector<string>& files) {
    vector<tuple<float, u64, int>> order;  // sets whose lines use breaks first, then the best ones
    for (auto& x : Families::dancesOf(files))
      order.push_back({-x.second.first - 1e5f * x.second.second, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    std::set<pair<u64, int>> known;
    int n = 0;
    for (auto& [value, squares, last] : order) {
      if (n++ >= breaks && value > -1e5f) break;
      known.insert({squares, last});
      for (int k = 1; k <= maxBreaks; k++) sets.push_back({squares, last, k});
    }
    // one break also for the sets that differ from the best ones in one or two pairs
    for (int i = 0; i < min<int>(breaks, order.size()); i++) {
      const u64 h = get<1>(order[i]);
      const int last = get<2>(order[i]);
      auto used = [&](int k) { return ((h >> k | h >> (63 - k)) & 1) && k != last && 63 - k != last; };
      for (int k = 1; k < 32; k++)
        for (int l = k; l < 32; l++) {
          if (!used(k) || !used(l) || neighbours < 1 + (l > k)) continue;
          const u64 g = h ^ (1ULL << k | 1ULL << (63 - k)) ^ (l > k ? 1ULL << l | 1ULL << (63 - l) : 0);
          if (known.insert({g, last}).second) sets.push_back({g, last, 1});
        }
    }
    say(to_string(F.addBreaks(sets, threads)) + " families of dance paths with a break");
  }

  // ---- start: the first two-level board of every tour or line in the files ----
  struct Start {
    State s;
    vector<Move> moves;
    int family;
    float value;  // known value, or 0
  };
  void readStarts(const string& file, vector<Start>& starts, set<u64>& known) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      string text = *max_element(c.begin(), c.end(), [](const string& a, const string& b) {
        return count(a.begin(), a.end(), '(') < count(b.begin(), b.end(), '(');
      });
      int family = -1;
      if (c.size() == 4) {
        family = F.find(c[1], c[2]);
        if (family < 0 && c[1].find_first_of(Families::SIGNS) != string::npos) continue;  // without breaks: not a start
      }
      auto all = parseMoves(text);
      State s = startState(), t;
      vector<Move> m;
      for (auto& x : all) {
        int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), up, low;
        if (x.w % n || !step(s, x.w / n, x.q, t)) break;
        s = t;
        m.push_back(x);
        if (m.size() > 80) break;
        if (s.in || !twoLevels(s.z, up, low) || (family >= 0 && m.size() < all.size())) continue;
        if (known.insert(hashState(s) ^ (u64)(family + 1) * 0x9E3779B97F4A7C15ULL).second)
          starts.push_back({s, m, family, family >= 0 ? stof(c[0]) : 0});
        break;
      }
    }
  }
  void judgeStart(AnyWalk& w, const Start& x, float trusted) {
    Board b;
    if (!readBoard(x.s, b)) return;
    if (x.value > 0 && x.value < trusted) {  // only the best known lines are played again
      lock_guard<mutex> g(mu);
      add(mainPool, {x.value, x.family, true, x.moves});
      if (archiveShare > 0) add(archive, {x.value, x.family, true, x.moves});
      return;
    }
    vector<pair<float, int>> list;
    if (x.family >= 0)
      list.push_back({0, x.family});
    else {
      for (int k = 0; k < (int)F.list.size(); k++) {
        float r = roughLoss(b, F.list[k]) - F.list[k].bonus;
        if (r < 500 && !isBanned(k) && h8Fits(b, F.list[k]) && (onlyLast.empty() || allowed(k))) list.push_back({r, k});
      }
      sort(list.begin(), list.end());
      if (list.size() > 100) list.resize(100);
      w.weights = AnyWalk::Weights();
      for (auto& y : list) {
        float v = judge(w, x.s, b, y.second, 100);
        learn(b, y.second, v);
        y.first = -v;
      }
      sort(list.begin(), list.end());
      if (list.size() > 6) list.resize(6);
    }
    Line best{-1e9, 0, false, x.moves};
    for (auto& y : list)
      for (int k = 0; k < 2; k++) {
        w.weights = k ? AnyWalk::plain() : AnyWalk::Weights();
        Line z{0, y.second, false, x.moves};
        z.value = judge(w, x.s, b, y.second, k ? 500 : 1000);
        if (z.value > floor + 150) play(w, x.s, z);
        if (z.value > best.value) best = z;
      }
    if (x.value > best.value) best = {x.value, x.family, true, x.moves};
    if (best.value < floor - 200) return;
    lock_guard<mutex> g(mu);
    add(mainPool, best);
    if (archiveShare > 0) add(archive, best);
  }

  // ---- network: trained on the walk searches while the search runs ----
  void train() {
    Trainer t;
    if (net)
      t.net = *net;
    else
      t.net.init(3);
    u64 r = seed * 77 + 5;
    const size_t before = sampled;
    const long first = net ? 0 : min<long>(4000, before / 5);
    double published = seconds(), savedAt = published, samplesAt = published, sum = 0;
    long n = 0;
    while (!stop) {
      if (seconds() - savedAt > 120) {
        savedAt = seconds();
        save();
      }
      if (seconds() - samplesAt > 900) {
        samplesAt = seconds();
        saveSamples();
      }
      size_t have, all;
      {
        lock_guard<mutex> g(dataMu);
        have = samples.size();
        all = sampled;
      }
      bool work = have >= 2000 && t.steps < first + (long)(10 * (all - before) / 64);
      if (work) {
        Sample batch[64];
        {
          lock_guard<mutex> g(dataMu);
          for (auto& x : batch) {  // half of them from everything, half mostly from the latest ones
            size_t k = rng(r) % have;
            if (rng(r) & 1) k = have - 1 - (size_t)((have - 1) * pow((rng(r) >> 11) * 0x1.0p-53, 2));
            x = samples[k];
          }
        }
        sum += t.batch(batch, 64, 7e-4f);
        n += 64;
      } else
        this_thread::sleep_for(chrono::milliseconds(50));
      if (n && (seconds() - published > 15 || (!work && seconds() - published > 5))) {
        published = seconds();
        netError = 300 * sqrt(sum / n);
        sum = n = 0;
        auto copy = make_shared<ValueNet>(t.net);
        copy->finish();
        {
          lock_guard<mutex> g(mu);
          net = copy;
        }
        if (copy->save(out + "/net.tmp")) rename((out + "/net.tmp").c_str(), (out + "/net.bin").c_str());
      }
    }
  }

  // ---- the two networks of the beam: they learn from good lines of the archive while the search runs ----
  // `load`: share of the time this thread may work. The first thread also trains, the others only make lessons.
  void teach(int number, double load) {
    u64 r = seed * 131 + number * 7 + 3;
    for (int i = 0; i < 5; i++) rng(r);
    Work beam;
    LookAhead look;
    double published = seconds(), busy = 0, began = published;
    while (!stop) {
      if (busy > load * (seconds() - began) + .5) {
        this_thread::sleep_for(chrono::milliseconds(30));
        continue;
      }
      const double t0 = seconds();
      if (number == 0 && teacher->due()) {
        teacher->step(r);
        if (seconds() - published > 60) {
          published = seconds();
          auto a = make_shared<MergeNet>(*merge1), b = make_shared<MergeNet>(*merge2);
          teacher->net1.copyTo(*a);
          teacher->net2.copyTo(*b);
          {
            lock_guard<mutex> g(mu);
            merge1 = a, merge2 = b;
          }
          for (auto& x : {make_pair(a, "/merge1"), make_pair(b, "/merge2")})
            if (x.first->save(out + x.second + ".tmp"))
              rename((out + x.second + ".tmp").c_str(), (out + x.second + ".bin").c_str());
        }
      } else {
        MergeBeam::Follow f;
        shared_ptr<const MergeNet> first, second;
        shared_ptr<ValueNet> guess;
        int family = -1;
        {
          lock_guard<mutex> g(mu);
          first = merge1, second = merge2, guess = net;
          if (!archive.niches.empty()) {
            const auto& lines = choose(archive.niches, (rng(r) >> 11) * 0x1.0p-53)->second.lines;
            const Line& x = lines[min<int>(lines.size() - 1, (int)(-log(1 - (rng(r) >> 11) * 0x1.0p-53) * 9))];
            f.line = x.moves;
            family = x.family;
          }
        }
        if (family < 0 || !guess || f.line.size() < 40) {
          this_thread::sleep_for(chrono::milliseconds(200));
          continue;
        }
        State s = startState(), t;
        for (auto& m : f.line) {
          const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
          f.depth.push_back(m.w / n);
          step(s, m.w / n, m.q, t);
          s = t;
        }
        MergeBeam::Settings p;
        const int widths[] = {60, 100, 200, 400}, keeps[] = {2, 3, 4};
        const float noises[] = {.1f, .3f, 1};
        p.width = widths[rng(r) % 4];
        p.keep = keeps[rng(r) % 3];
        p.noise = noises[rng(r) % 3];
        p.seed = rng(r) >> 20;
        p.lastJump = f.line.size();
        f.samples = 32;
        f.r = rng(r);
        vector<vector<Move>> start;
        for (size_t k = rng(r) % 10 < 3 ? rng(r) % 14 : 14 + rng(r) % 20; k < f.line.size(); k++)
          start.push_back(vector<Move>(f.line.begin(), f.line.begin() + k));
        look.set(*guess, F.list[family]);
        MergeBeam::run(p, *first, *second, look, F.list[family].squares, start, beam, &f);
        int roles[64];
        MergeNet::roles(F.list[family].squares, look.wanted, roles);
        teacher->add(f, roles);
        bool kept = true;
        for (size_t j = start[0].size() + 1; j <= f.line.size(); j++) kept &= f.rank2[j] >= 0 && f.rank2[j] < 100;
        lessons++;
        lessonsKept += kept;
      }
      busy += seconds() - t0;
    }
  }

  // ---- one search thread ----
  void work(int thread) {
    u64 r = seed * 1000003 + thread * 7919 + 1;
    for (int i = 0; i < 5; i++) rng(r);
    auto U = [&] { return (rng(r) >> 11) * 0x1.0p-53; };
    auto pick = [&](initializer_list<float> v) { return *(v.begin() + rng(r) % v.size()); };
    Work beam;
    Result unused;
    auto walk = make_unique<AnyWalk>();
    vector<ValueNet::Table> tables(2);
    LookAhead look;
    Reroute reroute;
    const AnyNet* const learned = learnedWalk ? &walkNet : nullptr;
    walk->net = learned;
#ifdef GENERAL
    walk->second = secondWalk ? &walkNet2b : nullptr;
#endif
    // widths of the walk searches; BOARD_WIDTHS=40,200,1500 in the environment for other ones
    static const vector<int> widths = [] { vector<int> r; stringstream ss(getenv("BOARD_WIDTHS") ? getenv("BOARD_WIDTHS") : ""); for (string x; getline(ss, x, ',');) r.push_back(stoi(x)); return r; }();
    const bool given = widths.size() == 3;
    const int w1 = given ? widths[0] : learned ? 25 : 100, w2 = given ? widths[1] : learned ? 70 : 500, w3 = given ? widths[2] : learned ? 300 : 1500;
    auto neighbour = [&](int family) {  // a family with nearly the same dance squares
      const auto& f = F.list[family];
      vector<int> id;
      vector<double> sum;
      for (int k = 0; k < (int)F.list.size(); k++) {
        const auto& g = F.list[k];
        const int d =
            PC(g.squares ^ f.squares) + PC((g.flip ^ f.flip) & g.squares & f.squares) + (g.breaks != f.breaks) + (g.pairA != f.pairA || g.pairB != f.pairB ? 1 + (g.pairA < 0) + (f.pairA < 0) : 0);
        if (d > 14 || k == family) continue;
        id.push_back(k);
        sum.push_back((sum.empty() ? 0 : sum.back()) + exp(-d / 2.5) * (F.list[k].last == f.last ? 1 : .4));
      }
      if (id.empty()) return family;
      return id[min<size_t>(id.size() - 1, lower_bound(sum.begin(), sum.end(), U() * sum.back()) - sum.begin())];
    };
    // For a start from openings: the family that the look ahead likes best among 40 random ones.
    auto promising = [&](const ValueNet& n, const vector<vector<Move>>& start, const vector<int>& among) {
      vector<State> ends(min<size_t>(3, start.size()));
      for (auto& s : ends) replay(start[rng(r) % start.size()], s);
      int best = rng(r) % F.list.size();
      float top = -1e9;
      for (int k = 0; k < 40; k++) {
        const int f = among.empty() ? rng(r) % F.list.size() : among[rng(r) % among.size()];
        look.set(n, F.list[f]);
        for (auto& s : ends) {
          u64 b0 = s.b0, b1 = s.b1;
          useVisit(b0, b1, s.pos);
          u64 up = look.fresh(s.z, b0, b1);
          int levels;
          LookAhead::Sum sum;
          const float v = s.T + look.eval(s.z, b0, b1, up, levels, sum, 1);
          if (v > top) top = v, best = f;
        }
      }
      return best;
    };
    Pool* pool = nullptr;
    auto isNew = [&](const Board& b, int family) {
      lock_guard<mutex> g(mu);
      auto& seen = pool->seen;
      if (seen.size() > 4000000) seen.clear();
      return seen.insert(b.hash ^ (u64)b.minute ^ ((u64)family * 0x9E3779B97F4A7C15ULL)).second;
    };

    if (mainShare < 1) {
      lock_guard<mutex> g(mu);
      newIsland(islands[thread], r);
    }
    while (!stop) {
      pool = &mainPool;
      if (U() < archiveShare && !archive.niches.empty())
        pool = &archive;
      else if (mainShare < 1 && (U() >= mainShare || mainPool.niches.empty())) {
        pool = &islands[thread];
        // also if nothing was found at all, or if it stays far behind
        const bool hopeless = pool->tries > 80 && pool->niches.empty();
        const bool behind = pool->tries > stall / 3 && pool->best < bestTour - 500;
        if (pool->tries - pool->gainAt > stall || hopeless || behind) {
          lock_guard<mutex> g(mu);
          endIsland(*pool);
          newIsland(*pool, r);
        }
      }
      const bool kinds = pool == &archive, island = !kinds && pool != &mainPool;
      // settings of the beam: the hand-made weights, each changed at random
      Params p;
      p.wrongLow = 25, p.wrongHigh = 30, p.wrongStuck = 180, p.offLevel = 42, p.usedVisit = 90, p.outOfPlay = 60;
      p.below = 2.1, p.lateSpare = 40;
      for (float* x : {&p.wrongLow, &p.wrongHigh, &p.wrongStuck, &p.offLevel, &p.usedVisit, &p.outOfPlay, &p.below,
                       &p.openShare, &p.lateGain, &p.lateSpare, &p.sparePairs})
        *x *= pick({.5f, .7f, 1, 1, 1.4f, 2.f});
      p.openShare = min(.7f, p.openShare);
      p.freeUses = pick({0, 1, 2, 4});
      p.perShape = pick({14, 20, 30});
      p.openDepth = pick({1, 2, 2, 3, 3});
      p.noise = pick({5, 20, 40, 80});
      p.width = pick({1000, 3000, 6000, 12000});
      const bool ahead = U() < .92;
      // the beam with the learned scores is far more efficient; the older one stays in for variety
      MergeBeam::Settings mb;
      mb.width = U() < .01 ? 1000 : fast ? pick({30, 30, 40, 40, 60, 60, 100, 200}) : pick({30, 40, 60, 60, 100, 100, 200, 300});
      mb.keep = pick({2, 3, 4});
      mb.noise = pick({.1f, .3f, 1});
      mb.perShape = p.perShape;
      mb.openDepth = openMost > 3 ? pick({3, (3 + openMost) / 2, openMost, openMost}) : pick({2, 3, 3});
      mb.openTotal = max(4, mb.openDepth + 2);
      bool small = steered && ahead && U() < steeredShare;
      if (ahead) {
        p.width = pick({700, 1400, 2500, 4000});
        p.lookShare = pick({.4f, .7f, 1, 1.5f});
        p.levelCost = pick({10, 20, 40, 60});
        p.lookNoise = pick({5, 15, 30});
      }
      p.parityLow = pick({0, 0, 4, 8, 16});
      p.parityHigh = p.parityLow * pick({.5f, 1});
      p.seed = rng(r) >> 20;
      p.firstEval = 999;
      p.collectFrom = 36;

      // what a board must beat: in the archive the best line of its kind
      unordered_map<u64, float> known;
      float newKind = floor + 450;
      u64 climb = 0;  // of the source line, if the try keeps it
      auto toBeat = [&](int family, const State& s, int jumps) {
        if (!climb) return 0.f;
        auto i = known.find(kindOf(climb, family, s.T, jumps));
        return i == known.end() ? newKind : max(newKind, i->second);
      };

      // the line to change, the place to cut it, and the dance to aim at
      vector<vector<Move>> start;
      vector<int> families;
      u64 key = 0;
      int family = rng(r) % F.list.size(), jump = 49;
      float source = -1e9;
      shared_ptr<ValueNet> guess;
      shared_ptr<const MergeNet> first, second;
      shared_ptr<const unordered_map<u64, float>> heights;
      bool empty, early = false;  // early: cut in the climb, which needs a wider beam
      {
        lock_guard<mutex> g(mu);
        guess = net;
        first = merge1, second = merge2;
        heights = charted;
        auto& niches = pool->niches;
        pool->tries++;
        empty = niches.empty();
        if (!empty) {
          auto i = choose(niches, U());
          Niche& n = i->second;
          const Line& x = n.lines[min<int>(n.lines.size() - 1, (int)(-log(1 - U()) * (kinds ? 9 : 2.5)))];
          n.tries++;
          key = i->first;
          source = x.value;
          family = x.family;
          jump = x.moves.size();
          int from = pick({12, 20, 26, 32}), cut = min<int>(jump - 1, from + rng(r) % max(1, jump - 1 - from));
          if (U() < earlyShare) cut = rng(r) % 14, early = true;
          if (kinds && cut > 15) {
            climb = x.climb;
            float worst = 1e9;
            for (auto& n : niches) worst = min(worst, known[n.first] = n.second.lines[0].value);
            if ((int)niches.size() >= keepKinds) newKind = max(newKind, worst);
          }
          start.push_back(vector<Move>(x.moves.begin(), x.moves.begin() + cut));
          for (int k = 0; k < 2; k++)
            families.push_back(next(niches.begin(), rng(r) % niches.size())->second.lines[0].family);
        }
      }
      if (early) mb.width = pick({60, 100, 200, 400});
      int aim = U() < mutate ? neighbour(family) : family;
      if (start.empty() || U() < (island ? max(.15f, openingShare) : openingShare)) {  // from scratch
        start.clear();
        for (int k = pick({20, 60, 120}); k > 0; k--)
          start.push_back(openings[island ? pool->openings[rng(r) % pool->openings.size()] : rng(r) % openings.size()]);
        p.perStart = pick({.05f, .1f, .3f});
        p.width = ahead ? 4000 : 12000;
        mb.perStart = p.perStart;
        mb.width = pick({100, 200, 400, 800});
        key = 0;
        source = -1e9;
        jump = 49;
        if (island && pool->openings.size() < 5) mb.perStart = p.perStart = 1;
        if (U() < .5 || empty) {
          if (island && guess && pool->families.empty()) {
            State s;
            set<int> fit;
            for (int k = 0; k < 6; k++) {
              replay(start[rng(r) % start.size()], s);
              for (auto& x : fittingFamilies(s, 200)) fit.insert(x.second);
            }
            pool->fitting.assign(fit.begin(), fit.end());
            for (int k = 0; k < 2; k++) {
              replay(start[rng(r) % start.size()], s);
              for (auto& x : bestFamilies(*guess, s, 24, r, pool->fitting)) pool->families.push_back(x.second);
              if (pool->openings.size() == 1) break;
            }
          }
          if (island && guess && U() < .6)
            family = pool->families[min<int>(pool->families.size() - 1, -log(1 - U()) * 7)];
          else
            family = guess && U() < .8       ? promising(*guess, start, pool->fitting)
                     : pool->fitting.empty() ? rng(r) % F.list.size()
                                             : pool->fitting[rng(r) % pool->fitting.size()];
          aim = family;
        }
      }
      families.push_back(aim);
      families.push_back(family);
      for (int k = 0; k < 4; k++) families.push_back(neighbour(aim));
      sort(families.begin(), families.end());
      families.erase(unique(families.begin(), families.end()), families.end());
      if (!banned.empty()) {
        families.erase(remove_if(families.begin(), families.end(), [&](int f) { return isBanned(f); }), families.end());
        for (int k = 0; k < 50 && (families.empty() || isBanned(aim)); k++) {
          aim = neighbour(aim);
          if (!isBanned(aim)) families.push_back(aim);
        }
        if (families.empty()) continue;
        if (isBanned(aim)) aim = families[0];
      }
      p.lastJump = min(64, jump + (int)pick({2, 4, 6}));
      Plan target;
      memset(&target, 0, sizeof target);
      target.H = F.list[aim].squares;
      target.m = F.list[aim].m;
      Order order{};
      order.m = order.k[0] = 1;
      const double began = seconds();
      const int cutAt = start.size() == 1 ? (int)start[0].size() : 0;
      if (F.list[aim].breaks) small = steered;  // the older beam does not know about breaks
      if ((ahead || small) && guess) {
        look.set(*guess, F.list[aim]);
        p.look = &look;
      }
      small = small && p.look;
      if (small) {
        mb.lastJump = p.lastJump;
        mb.seed = p.seed;
        p.width = mb.width;
        if (heights && U() < newShare) {
          mb.known = heights.get();
          mb.newFrom = max(16, cutAt + 1 + (int)(rng(r) % 12));
          mb.newLimit = pick({9900, 10000, 10100});
        }
        MergeBeam::run(mb, *first, *second, look, F.list[aim].squares, start, beam);
      } else
        aimedBeam(p, target, {order}, start, beam, unused);
      // as many walk searches as the beam deserves
      const int narrow = !small ? this->narrow : fast ? max(8, min(this->narrow, mb.width / 14 + 5)) : max(14, min(this->narrow, mb.width / 8 + 10));
      const int wide = !small ? this->wide : fast ? max(3, narrow / 4) : max(5, narrow / 5);
      if (p.look) {  // what are the boards worth that the look ahead imagined?
        Board b;
        const double share = small ? 6. / max<size_t>(6, beam.imagined.size()) : 1;  // a small beam must not wait long
        for (auto& s : beam.imagined)
          if (fairShare <= 0 && U() < share && readBoard(s, b)) learn(b, aim, judge(*walk, s, b, aim, w1));
      }
      tries++;
      const double beamTime = seconds() - began;
      spend(0, began);
      double clock = seconds();
      const auto& found = beam.boards;
      if (fairShare > 0) {
        const double t0 = seconds();
        static thread_local double spentFair = 0, began0 = t0;
        for (int k = 0; k < 12 && spentFair < fairShare * (t0 - began0) + .2; k++) {
          const bool imagined = p.look && !beam.imagined.empty() && U() < .3;
          if (!imagined && found.empty()) break;
          const State& s = imagined ? beam.imagined[rng(r) % beam.imagined.size()] : found[rng(r) % found.size()].s;
          Board b;
          const int f = U() < .7 ? aim : families[rng(r) % families.size()];
          const double t1 = seconds();
          if (readBoard(s, b) && h8Fits(b, F.list[f]) && roughLoss(b, F.list[f]) <= mostLoss(b)) learn(b, f, judge(*walk, s, b, f, w3));
          spentFair += seconds() - t1;
        }
        spend(2, t0);
      }

      // the network picks the boards worth a walk search
      struct Guess {
        float value;
        int board, family;
      };
      vector<Guess> g;
      Board b;
      unordered_set<u64> met;
      for (int i = 0; i < (int)found.size(); i++) {
        if (!readBoard(found[i].s, b) || !met.insert(b.hash ^ (u64)b.minute * 0x9E3779B97F4A7C15ULL).second) continue;
        // BOARD_LOWS=-8,-9 in the environment: only boards whose lower group stands there, so that one kind of board does not take over
        static const vector<int> lows = [] { vector<int> r; stringstream ss(getenv("BOARD_LOWS") ? getenv("BOARD_LOWS") : ""); for (string x; getline(ss, x, ',');) r.push_back(stoi(x)); return r; }();
        if (!lows.empty() && !count(lows.begin(), lows.end(), b.low)) continue;
        float sum[ValueNet::D1];
        int have = -1;  // family that `sum` belongs to
        for (int f : families) {
          const auto& x = F.list[f];
          if (!h8Fits(b, x) || roughLoss(b, x) > mostLoss(b)) continue;
          if (guess) {
            if (have >= 0 && ValueNet::sideOf(F.list[have].last) == ValueNet::sideOf(x.last))
              guess->change(sum, b.code, ValueNet::sideOf(x.last), F.list[have].choice, x.choice, F.list[have].last,
                            x.last);
            else
              guess->firstLayer(b.code, Families::toldSquares(x), x.flip, x.last, b.pos, b.up - b.low, sum);
            have = f;
          }
          float v = guess ? DANCE + b.minute + guess->rest(sum) : found[i].sc + 20 * (float)U();
          g.push_back({v - toBeat(f, found[i].s, found[i].j), i, f});
        }
      }
      if (g.empty()) continue;
      guesses += g.size();
      size_t top = min<size_t>(g.size(), narrow * 6);
      partial_sort(g.begin(), g.begin() + top, g.end(),
                   [](const Guess& x, const Guess& y) { return x.value > y.value; });
      vector<Guess> chosen;
      unordered_map<u64, vector<int>> perBoard;
      for (size_t k = 0; k < top && (int)chosen.size() < narrow; k++) {
        readBoard(found[g[k].board].s, b);
        auto& f = perBoard[b.hash];
        if (f.size() >= 3 || count(f.begin(), f.end(), g[k].family)) continue;
        f.push_back(g[k].family);
        chosen.push_back(g[k]);
      }
      for (int k = guess ? narrow / 7 : narrow; k > 0; k--) chosen.push_back(g[(size_t)(pow(U(), 2) * g.size())]);

      // narrow walk search for all of them; for the best three boards also with other families
      struct Candidate {
        float value, guess;
        int board, family;
      };
      vector<Candidate> c;
      auto better = [&](const Candidate& x, const Candidate& y) {
        if (!climb) return x.value > y.value;
        return x.value - toBeat(x.family, found[x.board].s, found[x.board].j) >
               y.value - toBeat(y.family, found[y.board].s, found[y.board].j);
      };
      walk->weights = AnyWalk::Weights();
      for (auto& x : chosen) {
        const State& s = found[x.board].s;
        if (readBoard(s, b) && isNew(b, x.family))
          c.push_back(
              {judge(*walk, s, b, x.family, w1), x.value + toBeat(x.family, s, found[x.board].j), x.board, x.family});
      }
      sort(c.begin(), c.end(), better);
      if (guess) {
        vector<Candidate> more;
        set<u64> done;
        for (size_t k = 0; k < c.size() && done.size() < (small ? 1 : 3); k++) {
          const State& s = found[c[k].board].s;
          readBoard(s, b);
          if (!done.insert(b.hash).second) continue;
          vector<pair<float, int>> f;
          tables[0].side = tables[1].side = -1;
          auto table = [&](int side) -> const ValueNet::Table& {
            if (tables[side].side < 0) guess->prepare(b.code, side, b.pos, b.up - b.low, tables[side]);
            return tables[side];
          };
          for (int i = 0; i < (int)F.list.size(); i++) {
            const auto& x = F.list[i];
            if (!isBanned(i) && h8Fits(b, x) && roughLoss(b, x) <= mostLoss(b))
              f.push_back({-guess->eval(table(ValueNet::sideOf(x.last)), x.choice, x.last), i});
          }
          guesses += f.size();
          size_t n = min<size_t>(5, f.size());
          partial_sort(f.begin(), f.begin() + n, f.end());
          for (size_t i = 0; i < n; i++)
            if (isNew(b, f[i].second))
              more.push_back(
                  {judge(*walk, s, b, f[i].second, w1), DANCE + b.minute - f[i].first, c[k].board, f[i].second});
        }
        c.insert(c.end(), more.begin(), more.end());
        sort(c.begin(), c.end(), better);
      }

      spend(1, clock), clock = seconds();
      // wider search for the best, and for those that came out far below the network's guess
      vector<char> again(c.size());
      for (int k = 0; k < min<int>(c.size(), wide * 2 / 3); k++) again[k] = 1;
      vector<pair<float, int>> doubtful;
      for (int k = 0; k < (int)c.size(); k++)
        if (!again[k] && c[k].guess > c[k].value + 100) doubtful.push_back({-c[k].guess, k});
      sort(doubtful.begin(), doubtful.end());
      for (int k = 0; k < min<int>(doubtful.size(), wide / 3); k++) again[doubtful[k].second] = 1;
      vector<Line> good;
      char origin[200];
      snprintf(origin, sizeof origin, "%.0f cut at %d, width %d%s", source, cutAt, p.width,
               mb.known ? ", new ways only" : "");
      for (size_t k = 0; k < c.size(); k++) {
        auto& x = c[k];
        const State& s = found[x.board].s;
        readBoard(s, b);
        bool fair = false;  // played with width w3 at least
        if (again[k]) {
          float v = judge(*walk, s, b, x.family, w2);
          const float rival = climb ? toBeat(x.family, s, found[x.board].j) : source;
          if (v > rival - 60 && (kinds || v < bestTour - 100)) v = max(v, judge(*walk, s, b, x.family, w3)), fair = true;
          if (v >= floor) {
            Line y{v, x.family, false, movesTo(beam, start, found[x.board].j, found[x.board].i)};
            if (v > floor + 150) play(*walk, s, y, origin);
#ifdef GENERAL
            if (v > floor + 150 && v > rival - 70 && walk->second) {  // the same search with the other network
              const double c2 = seconds();
              swap(walk->net, walk->second);
              Line z = y;
              z.value = judge(*walk, s, b, x.family, w3);
              if (z.value > y.value + 3) play(*walk, s, z, origin);
              if (z.value > y.value) y = z;
              swap(walk->net, walk->second);
              spend(3, c2);
            }
#endif
            if (v > floor + 150 && !y.played && v > rival - 80) {  // second opinion
#ifdef GENERAL
              walk->weights = AnyWalk::plain();
#else
              walk->net = nullptr;
              if (!learned) walk->weights = AnyWalk::plain();
#endif
              Line z = y;
              z.value = judge(*walk, s, b, x.family, 700);
              if (z.value > floor + 150) play(*walk, s, z, origin);
              if (z.value > y.value) y = z;
              walk->weights = AnyWalk::Weights();
              walk->net = learned;
            }
            good.push_back(y);
            v = max(v, y.value);
          }
          x.value = max(x.value, v);
        }
        if (fairShare <= 0 || fair) learn(b, x.family, x.value);
      }
      spend(2, clock), clock = seconds();
      // the same waits with other ways between them
      if (rerouteFrom < 1e8 && guess) {
        vector<Line> more;
        for (auto& x : good) {
          const float rival = source > 0 ? source : (float)bestTour;
          if (x.value < rerouteFrom || x.value < rival - rerouteBelow) continue;
          const u64 key = Reroute::keyOf(x.moves, x.family);
          {
            lock_guard<mutex> g(mu);
            if (!rerouted.insert(key).second) continue;
          }
          reroute.walks = rerouteWalks, reroute.keep = rerouteKeep, reroute.extra = rerouteExtra;
          walk->net = learned;
          walk->weights = AnyWalk::Weights();
          reroute.run(F, *walk, *guess, x.moves, x.family, x.value - x.bonus, r);
          walk->bonus = x.bonus;
          reroutes++;
          if (reroute.value <= x.value - x.bonus + .5) continue;
          rerouteGains++;
          State s;
          if (!replay(reroute.moves, s) || !readBoard(s, b)) continue;
          Line y{reroute.value, x.family, false, reroute.moves};
          predict(*walk, F, s, b, x.family, 3000);
          walk->bonus = x.bonus;
          play(*walk, s, y, string("other ways of a line of ") + to_string((int)x.value));
          if (y.played) more.push_back(y);
        }
        good.insert(good.end(), more.begin(), more.end());
      }
      spend(4, clock), spend(5, began);
      if (logTries) {
        float top = 0;
        int close = 0, high = 0;
        for (auto& x : good) {
          top = max(top, x.value);
          close += x.value >= source - 40;
          high += x.value >= bestTour - 60;
        }
        char t[300];
        snprintf(t, sizeof t, "%.0f,%.0f,%d,%d,%d,%d,%d,%.1f,%.0f,%.0f,%.0f,%d,%d,%d,%.3f,%.3f,%zu,%d\n", source, top,
                 close, high, cutAt, jump, p.width, p.look ? p.lookShare : 0, p.levelCost, p.lookNoise, p.noise,
                 p.perShape, p.openDepth, aim != family, beamTime, seconds() - began, found.size(),
                 mb.known != nullptr);
        lock_guard<mutex> g(logMu);
        tryFile << t;
      }
      lock_guard<mutex> lock(mu);
      for (auto& x : good) {
        if (x.value > source + .5 && key && pool->niches.count(key)) pool->niches[key].tries = 0;
        if (x.played && x.value > pool->best + .5) {
          pool->best = x.value;
          pool->gainAt = pool->tries;
        }
        add(*pool, x);
        if (!kinds && archiveShare > 0) add(archive, x);
      }
    }
  }

  void status() {
    lock_guard<mutex> g(mu);
    vector<float> v;
    set<u64> squares;
    auto& niches = mainPool.niches;
    for (auto& n : niches) {
      v.push_back(n.second.lines[0].value);
      squares.insert(F.list[n.second.lines[0].family].squares);
    }
    sort(v.rbegin(), v.rend());
    char t[400];
    snprintf(
        t, sizeof t,
        "best %d | %.1f min, %ld tries, %ld walks, %.0fM guesses, network error %.0f | %zu niches, %zu dances, top",
        bestTour, (seconds() - started) / 60, (long)tries, (long)walks, guesses / 1e6, (double)netError, niches.size(),
        squares.size());
    string s = t;
    for (size_t i = 0; i < min<size_t>(12, v.size()); i++) s += " " + to_string((int)v[i]);
    if (mainShare < 1) {
      s += " | " + to_string(islandsEnded) + " islands ended, now at";
      for (auto& p : islands) s += " " + to_string((int)p.best);
    }
    if (reroutes > 0) s += " | " + to_string((long)rerouteGains) + " of " + to_string((long)reroutes) + " lines gained by other ways";
    if (spent[5] > 0) {
      snprintf(t, sizeof t, " | time: beam %.0f%%, narrow %.0f%%, wide %.0f%% (other network %.0f%%), other ways %.0f%%", 100 * spent[0] / spent[5], 100 * spent[1] / spent[5], 100 * spent[2] / spent[5], 100 * spent[3] / spent[5], 100 * spent[4] / spent[5]);
      s += t;
    }
    if (archiveShare > 0) s += " | archive: " + to_string(archive.niches.size()) + " kinds of boards";
    if (lessons > 0) {
      snprintf(t, sizeof t, ", %ld lessons for the beam, %.0f%% of the good lines kept", (long)lessons,
               100. * lessonsKept / lessons);
      s += t;
      lessons = lessonsKept = 0;
    }
    say(s);
    if (archiveShare > 0) {
      map<int, array<float, 16>> table;  // by family
      unordered_map<u64, pair<const Line*, int>> climbs;
      for (auto& n : archive.niches) {
        auto& row = table[familyOf(n.first)];
        row[n.first % 16] = max(row[n.first % 16], n.second.lines[0].value);
        auto& x = climbs[n.first >> 24];
        if (!x.first || x.first->value < n.second.lines[0].value) x.first = &n.second.lines[0];
        x.second++;
      }
      vector<pair<float, int>> rows;
      for (auto& r : table) rows.push_back({-*max_element(r.second.begin(), r.second.end()), r.first});
      sort(rows.begin(), rows.end());
      string t = "best tour per kind of board; columns: minutes at jump 47, from 660 in steps of 30; *: in focus now";
      for (auto& r : rows) {
        char c[60];
        snprintf(c, sizeof c, "\n%31s %s", Families::name(F.list[r.second]).c_str(), nm(F.list[r.second].last).c_str());
        t += c;
        if (focus.count(r.second))
          t += " *";
        else
          t += "  ";
        for (float v : table[r.second]) {
          snprintf(c, sizeof c, v > 0 ? " %6.0f" : "      -", v);
          t += c;
        }
      }
      vector<pair<float, string>> list;
      for (auto& c : climbs) {
        string waits;
        climbOf(c.second.first->moves, &waits);
        list.push_back({-c.second.first->value, to_string((int)c.second.first->value) + ", " +
                                                    to_string(c.second.second) + " kinds: " + waits});
      }
      sort(list.begin(), list.end());
      t += "\nbest tour per climb (waits as square-levels)";
      for (auto& x : list) t += "\n" + x.second;
      ofstream(out + "/archive.txt") << t << "\n";
    }
  }

  int run(const vector<string>& files) {
    initTables();
    initDance();
    F.build();
    mkdir(out.c_str(), 0755);
    mkdir((out + "/tours").c_str(), 0755);
    remove((out + "/STOP").c_str());
    logFile.open(out + "/log.txt", ios::app);
    if (logTries) {
      const bool isNew = !ifstream(out + "/tries.csv").good();
      tryFile.open(out + "/tries.csv", ios::app);
      if (isNew)
        tryFile << "source,best,boards within 40 of source,boards within 60 of record,cut,board jump,width,look "
                   "share,level "
                   "cost,look noise,noise,per shape,open depth,other family,beam seconds,seconds,boards,new ways\n";
    }
    ifstream f(openingFile.empty() ? data + "/openings.txt" : openingFile);
    for (string row; getline(f, row);) {
      State s;
      auto m = row.empty() || row[0] == '#' ? vector<Move>() : parseMoves(row);
      if (!m.empty() && replay(m, s)) openings.push_back(m);
    }
    if (openings.empty()) {
      say("no openings in " + data + "/openings.txt (use --data)");
      return 1;
    }
    auto n = make_shared<ValueNet>();
    if (n->load(out + "/net.bin")) net = n;
    learnedWalk = walkNet.load(data + WALKNET);
#ifdef GENERAL
    secondWalk = walkNet2b.load(data + "/walknet2b.bin");
#endif
    for (const string& dir : {out, data}) {  // those of an earlier run in this folder have learned more
      auto a = make_shared<MergeNet>(), b = make_shared<MergeNet>();
      if (steered || !a->load(dir + "/merge1.bin") || !b->load(dir + "/merge2.bin")) continue;
      merge1 = a, merge2 = b;
      steered = true;
    }
    if (!steered) say("no " + data + "/merge1.bin and merge2.bin: only the older beam is used");
    if (!learnedWalk)
      say("no " + data + WALKNET + ": the walk search uses its hand-made score, which is much weaker");
    ifstream old(out + "/samples2.bin", ios::binary);
    for (Sample x; old.read((char*)&x, sizeof x);) samples.push_back(x);
    sampled = samples.size();
    State end;
    const auto tour = readTour(out + "/best.txt");  // of an earlier run in this folder
    if (!tour.empty() && replay(tour, end) && end.pos == 63) bestTour = end.T;
    vector<Start> starts;
    set<u64> known;
    vector<string> all{out + "/niches.tsv", out + "/archive.tsv"};
    all.insert(all.end(), files.begin(), files.end());
    if (breaks > 0 && steered) addBreaks(all);
    stringstream names(only);
    for (string x; getline(names, x, ',');) {
      const int family = x.size() > 3 ? F.find(x.substr(0, x.size() - 3), x.substr(x.size() - 2)) : -1;
      if (family < 0) say("unknown family " + x);
      if (family >= 0) onlyFamilies.insert(family);
    }
    if (!pairSets.empty()) {
      vector<pair<u64, int>> sets;
      stringstream names(pairSets);
      for (string x; getline(names, x, ',');) if (x.size() > 3) sets.push_back({strtoull(x.c_str(), nullptr, 16), (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a'});
      say(to_string(F.addPairs(sets, threads)) + " dances with a pair that is played early");
    }
    if (!without.empty() || leastSquares || mostSquares < 31 || !freePair.empty() || !just.empty() || noPlain || onlyPairs) {
      stringstream sets(without);
      banned.assign(F.list.size(), 0);
      int n = 0;
      for (size_t k = 0; k < F.list.size(); k++) if (F.list[k].m < leastSquares) n++, banned[k] = 1;
      if (onlyPairs) for (size_t k = 0; k < F.list.size(); k++) if (F.list[k].pairA < 0 && !banned[k]) n++, banned[k] = 1;
      if (noPlain) for (size_t k = 0; k < F.list.size(); k++) if (!F.list[k].breaks && !banned[k]) n++, banned[k] = 1;
      for (size_t k = 0; k < F.list.size(); k++) if (F.list[k].m > mostSquares && !banned[k]) n++, banned[k] = 1;
      if (!just.empty()) {  // sets of squares with the last square, all breaks allowed
        set<pair<u64, int>> keep;
        stringstream names(just);
        for (string x; getline(names, x, ',');) if (x.size() > 3) keep.insert({strtoull(x.c_str(), nullptr, 16), (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a'});
        for (size_t k = 0; k < F.list.size(); k++) if (!keep.count({F.list[k].squares, F.list[k].last}) && !banned[k]) n++, banned[k] = 1;
      }
      if (!freePair.empty())
        for (size_t k = 0; k < F.list.size(); k++) {
          int hits = 0;
          for (size_t i = 0; i + 1 < freePair.size(); i += 3) { const int q = (freePair[i + 1] - '1') * 8 + freePair[i] - 'a'; hits += !(F.list[k].squares >> q & 1) && !(F.list[k].squares >> (63 - q) & 1); }
          const int need = freePair.find('+') == string::npos ? 1 : (freePair.size() + 1) / 3;  // d5,d4: one of them; d5+b1: both
          if (hits < need && !banned[k]) n++, banned[k] = 1;
        }
      for (string x; getline(sets, x, ',');)
        for (size_t k = 0; k < F.list.size(); k++) if (F.list[k].squares == strtoull(x.c_str(), nullptr, 16)) n += !banned[k], banned[k] = 1;
      say(to_string(n) + " families are left out");
    }
    for (auto& x : all) readStarts(x, starts, known);
    vector<float> known5;
    for (auto& x : starts) known5.push_back(x.value);
    sort(known5.rbegin(), known5.rend());
    const float trusted = known5.empty() ? 1e9 : known5[min<size_t>(known5.size() - 1, 9)];
    vector<thread> th;
    atomic<size_t> nextStart{0};
    for (int t = 0; t < threads; t++)
      th.emplace_back([&] {
        auto w = make_unique<AnyWalk>();
        w->net = learnedWalk ? &walkNet : nullptr;
        for (size_t i; (i = nextStart++) < starts.size();) judgeStart(*w, starts[i], trusted);
      });
    for (auto& x : th) x.join();
    say(to_string(F.list.size()) + " families of dance paths, " + to_string(starts.size()) + " start boards");
    islands.resize(threads);
    status();
    th.clear();
    th.emplace_back([&] { train(); });
    if (steered && learnShare > 0 && archiveShare > 0) {
      teacher = make_unique<MergeTrainer>(min(60000, 12000 + 1500 * threads), *merge1, *merge2);
      const double load = learnShare * threads;  // of one processor thread
      const int teachers = ceil(load);
      for (int t = 0; t < teachers; t++) th.emplace_back([&, t, load, teachers] { teach(t, load / teachers); });
    }
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] { work(t); });
    double last = seconds(), lastChart = 0, lastFocus = 0;
    while (!stop) {
      this_thread::sleep_for(chrono::milliseconds(500));
      if (seconds() - started > hours * 3600 || ifstream(out + "/STOP").good()) stop = true;
      if (archiveShare > 0 && seconds() - lastFocus > 2400. / threads) {
        refocus(lastFocus ? 40 : 0);
        lastFocus = seconds();
      }
      if (newShare > 0 && seconds() - lastChart > 60) {
        chart();
        lastChart = seconds();
      }
      if (seconds() - last > (seconds() - started < 1200 ? 60 : 300)) {
        last = seconds();
        status();
      }
    }
    for (auto& x : th) x.join();
    if (mainShare < 1)
      for (auto& p : islands) endIsland(p);
    save();
    saveSamples();
    status();
    return 0;
  }
};

int main(int argc, char** argv) {
  auto s = make_unique<Search>();
  vector<string> files;
  for (int i = 1; i < argc; i++) {
    string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a.compare(0, 2, "--")) {
      files.push_back(a);
      continue;
    }
    i++;
    if (a == "--out")
      s->out = v;
    else if (a == "--data")
      s->data = v;
    else if (a == "--threads")
      s->threads = stoi(v);
    else if (a == "--hours")
      s->hours = stod(v);
    else if (a == "--seed")
      s->seed = stoull(v);
    else if (a == "--temperature")
      s->temperature = stof(v);
    else if (a == "--mutate")
      s->mutate = stof(v);
    else if (a == "--openings-share")
      s->openingShare = stof(v);
    else if (a == "--niches")
      s->keepNiches = stoi(v);
    else if (a == "--main-share")
      s->mainShare = stof(v);
    else if (a == "--stall")
      s->stall = stoi(v);
    else if (a == "--archive-share")
      s->archiveShare = stof(v);
    else if (a == "--early")
      s->earlyShare = stof(v);
    else if (a == "--new")
      s->newShare = stof(v);
    else if (a == "--learn")
      s->learnShare = stof(v);
    else if (a == "--breaks")
      s->breaks = stoi(v);
    else if (a == "--most-breaks")
      s->maxBreaks = stoi(v);
    else if (a == "--only-breaks")
      s->onlyBreaks = stoi(v);
    else if (a == "--neighbours")
      s->neighbours = stoi(v);
    else if (a == "--no-plain")
      s->noPlain = stoi(v);
    else if (a == "--only")
      s->only = v;
    else if (a == "--avoid-like") {
      initTables();
      ifstream f(v);
      for (string row; getline(f, row);) if (!row.empty() && row[0] != '#') if (const u64 c = climbOf(parseMoves(row))) s->avoidLike.insert(c);
    } else if (a == "--avoid-climb")
      s->avoidClimbs.push_back(v);
    else if (a == "--focus")
      s->focusSize = stoi(v);
    else if (a == "--kinds")
      s->keepKinds = stoi(v);
    else if (a == "--openings")
      s->openingFile = v;
    else if (a == "--steered")
      s->steeredShare = stof(v);
    else if (a == "--reroute")
      s->rerouteFrom = stof(v);
    else if (a == "--reroute-walks")
      s->rerouteWalks = stoi(v);
    else if (a == "--reroute-keep")
      s->rerouteKeep = stoi(v);
    else if (a == "--reroute-extra")
      s->rerouteExtra = stoi(v);
    else if (a == "--reroute-below")
      s->rerouteBelow = stof(v);
    else if (a == "--least-minutes")
      s->leastMinutes = stof(v);
    else if (a == "--most-minutes")
      s->mostMinutes = stof(v);
    else if (a == "--only-last")
      s->onlyLast = v;
    else if (a == "--without")
      s->without = v;
    else if (a == "--least-squares")
      s->leastSquares = stoi(v);
    else if (a == "--most-squares")
      s->mostSquares = stoi(v);
    else if (a == "--just")
      s->just = v;
    else if (a == "--pairs")
      s->pairSets = v;
    else if (a == "--only-pairs")
      s->onlyPairs = stoi(v);
    else if (a == "--free-pair")
      s->freePair = v;
    else if (a == "--open")
      s->openMost = stoi(v);
    else if (a == "--fair")
      s->fairShare = stof(v);
    else if (a == "--fast")
      s->fast = stoi(v);
    else if (a == "--relax")
      s->relaxShare = stof(v);
    else if (a == "--floor")
      s->floor = stof(v);
    else if (a == "--knight-ends")
      s->F.knightEnds = stoi(v);
    else if (a == "--log-tries")
      s->logTries = stoi(v);
    else {
      cerr << "unknown option " << a << "\n";
      return 1;
    }
  }
  if (s->out.empty()) {
    cerr << "usage: boards --out DIR [--threads N] [--hours H] [--seed S] [--data data] [files with tours or lines "
            "...]\n";
    return 1;
  }
  return s->run(files);
}
