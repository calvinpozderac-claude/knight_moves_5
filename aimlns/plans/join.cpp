// join: for one board, thousands of ways to it and thousands of walks from it, made without regard to each other, and then all pairs that fit together.
//   ./build/join OUT THREADS HOURS LINENET WALKNET[,WALKNET] CLIMBS LEAST BOARDS..
// A board here is: the groups of all points, the levels, and the square on which the knight stands. The ways come from linebeam.h, the walks from walk2.h, both with changing prices for the
// visits of the squares, so that they use other squares each time. Two of them fit if no square gets more than three visits; that takes a few operations on bits for a pair.
// BOARDS: rows with a tour or a line of moves up to a board: minutes, dance squares (third or second column), .., moves. LEAST: walks worth less than that many minutes are left out.
// OUT.legal: legal tours above BEST (10382).   OUT.near: pairs with one square too much.   stop: touch OUT.STOP
#include "../src/boardvalue.h"
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
struct Climb { State s; vector<Move> m; };
struct Start { vector<Move> m; u64 dance; int L; u64 key; };   // m up to the board, its last wait included
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
struct Three { u64 a, b, c; };   // squares with at least one, two, three visits
static Three three(const int* n) { Three t{0, 0, 0}; for (int q = 0; q < 63; q++) t.a |= (u64)(n[q] > 0) << q, t.b |= (u64)(n[q] > 1) << q, t.c |= (u64)(n[q] > 2) << q; return t; }
static inline int clash(const Three& x, const Three& y) { return PC((x.a & y.c) | (x.b & y.b) | (x.c & y.a)); }
struct Join {
  string out;
  int threads, least, best = 10382;
  double hours = 1, t0 = seconds();
  LineNet line;
  vector<unique_ptr<WalkNet2>> nets;
  Families F;
  vector<Climb> climbs;
  vector<Start> starts;
  mutex mu;
  atomic<long> boards{0}, wayCount{0}, walkCount{0}, pairs{0}, fits{0}, played{0};
  map<int, long> fewest;          // boards by the fewest squares in conflict for tours of LEAST minutes
  int bestLegal = 0, nearBest = 0;
  bool stop() { return seconds() - t0 > hours * 3600 || access((out + ".STOP").c_str(), F_OK) == 0; }
  void say(const string& s) { char t[32]; time_t now = time(nullptr); strftime(t, sizeof t, "%H:%M:%S ", localtime(&now)); printf("%s%s\n", t, s.c_str()), fflush(stdout); }
  // levels after the wait number L of a line; false if the points do not stand in two groups then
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
  void work(int id) {
    this_thread::sleep_for(chrono::milliseconds(400 * id));
    u64 r = 1234577ULL + id * 7919 + (u64)time(nullptr) * 131;
    for (int i = 0; i < 8; i++) rng(r);
    LineBeam b;
    b.net = &line;
    auto w = make_unique<Walk2>();
    struct Way { Three v; int T; vector<Move> m; };
    struct Later { Three v; float value; int run; Walk2::End e; };
    const State s0 = startState();
    int sum = 0;
    for (int q = 0; q < 64; q++) sum += s0.z[q];
    while (!stop()) {
      const Start& x = starts[(size_t)(starts.size() * pow(uniform01(r), 1.5))];
      int16_t at[64];
      int entry, T, D;
      if (!boardAt(x.m, x.L, x.dance, at, entry, T, D)) continue;
      boards++;
      // ---- ways to the board
      Goal G = Goal();
      G.dance = x.dance, G.rest = ~x.dance, G.spares = 0;
      G.low = *min_element(at, at + 64), G.up = *max_element(at, at + 64);
      for (int q = 0; q < 64; q++) {
        G.end[q] = at[q], G.entry[q] = q == entry ? 0 : 1e9f, G.label[q][0] = G.label[q][1] = 0;
        if (x.dance >> q & 1) G.label[q][at[q] == G.low ? 0 : 1] = 200;
        if (q && q != 63 && !(x.dance >> q & 1) && !(x.dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
      }
      G.perWait = 4, G.alone = 3, G.mend = 3;
      vector<Way> ways;
      unordered_set<u64> known;
      auto findWays = [&](const int* taken, int width) {   // taken: visits of a walk that they should leave (or null)
        for (int q = 0; q < 64; q++) G.price[q] = 1.5f * exp(1.2f * (float)(uniform01(r) - .5)), b.taken[q] = taken ? taken[q] : 0;
        b.G = G, b.gift = taken ? 9 : 0, b.mostGifts = taken ? 4 : 0;
        vector<State> from;
        vector<int> which;
        for (int i = 0; i < (int)climbs.size(); i++) {
          State s = climbs[i].s;
          int extra = 0;
          bool room = true;
          float cost = sum - s.T;
          for (int q = 0; q < 64; q++) cost -= s.z[q];
          for (int q = 1; q < 63 && room; q++) {
            const int used = 3 - visitsLeft(s, q) + (q == s.pos), too = max(0, used + b.taken[q] - 3);
            if (x.dance >> q & 1) room = !too && (q == 61 || !used);
            else extra += too;
            cost += G.price[q] * used;
          }
          if (!room || extra > b.mostGifts) continue;
          s.in = 0, s.pd = 0, s.ex = extra, s.sc = cost + b.gift * extra;
          from.push_back(s), which.push_back(i);
        }
        if (from.empty()) return;
        if (from.size() > 1000) {
          vector<int> id(from.size());
          for (size_t i = 0; i < id.size(); i++) id[i] = i;
          sort(id.begin(), id.end(), [&](int a, int c) { return from[a].sc < from[c].sc; });
          for (size_t i = 600; i < 1000; i++) swap(id[i], id[i + rng(r) % (id.size() - i)]);
          vector<State> s2;
          vector<int> w2;
          for (size_t i = 0; i < 1000; i++) s2.push_back(from[id[i]]), w2.push_back(which[id[i]]);
          from.swap(s2), which.swap(w2);
        }
        b.run(from, width, 40, 1e9, r, uniform01(r) < .5 ? 0 : 2, 1500);
        for (auto& f : b.found) {
          const auto& y = f.second;
          if (!known.insert(mixKey(y.b0, y.b1, y.gain)).second) continue;
          Way n;
          int visits[64] = {};
          for (int q = 0; q < 63; q++) visits[q] = 3 - (int)(y.b0 >> q & 1) - 2 * (int)(y.b1 >> q & 1);
          visits[y.end]++;
          bool legal = true;
          for (int q = 0; q < 63; q++) legal &= visits[q] <= 3;
          if (!legal) continue;
          n.v = three(visits);
          vector<Move> back;
          int i = y.index;
          for (int l = y.level; l > 0; l--) back.push_back({b.hist[l][i].w, b.hist[l][i].q}), i = b.hist[l][i].parent;
          n.m = climbs[which[b.hist[0][i].parent]].m;
          n.m.insert(n.m.end(), back.rbegin(), back.rend());
          n.m.push_back({y.w, -1});   // the last wait, in levels; the walk says where it goes from there
          State s;
          vector<Move> head(n.m.begin(), n.m.end() - 1);
          if (!replay(head, s)) continue;
          n.T = s.T + y.w * PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
          ways.push_back(move(n));
        }
      };
      // ---- walks from the board, for one kind of dance
      const int end[3] = {61, 45, 52};
      const int family = F.find(x.dance, end[rng(r) % 3], 0, 0);
      if (family < 0) continue;
      const auto& f = F.list[family];
      if (f.lastUp != (at[63] == G.low)) {} else continue;   // one exchange must bring h8 to its group
      vector<Later> later;
      vector<vector<vector<pair<int, int>>>> stepsOf;   // by run and walk
      unordered_set<u64> knownWalks;
      float offset = 1e9;
      Board bd;
      State s;
      vector<Move> up(x.m.begin(), x.m.begin() + x.L + 1);
      {   // the position after the first jump of the walk is not fixed yet: walks begin on the square of the last wait
        vector<Move> head(up.begin(), up.end() - 1);
        if (!replay(head, s)) continue;
        memcpy(s.z, at, sizeof s.z);
        s.T = T;
      }
      auto findWalks = [&](const int* used, int width) {   // used: visits of a way that they should leave (or null)
        float price[64];
        const float level = 20 + 18 * uniform01(r), spread = 1.2 * uniform01(r);
        for (int q = 0; q < 64; q++) price[q] = x.dance >> q & 1 ? 0 : level * exp(spread * (float)(uniform01(r) - .5));
        int vis[64];
        for (int q = 0; q < 64; q++) vis[q] = x.dance >> q & 1 ? 3 - (q == 61) : !q ? 0 : max(0, 3 - (used ? used[q] : 0) - (q == entry && !used));
        vector<Walk2::End> ends;
        w->net = nets[rng(r) % nets.size()].get();
        w->visitPrice = price, w->allEnds = &ends, w->within = 45;
        if (w->setup(F, family, s.z, G.up, G.low, entry, vis, 0, 900) && w->run(width, r, 1) > -1e8 && w->playable) {
          sort(ends.begin(), ends.end(), [](const Walk2::End& a, const Walk2::End& b) { return a.value > b.value; });
          stepsOf.push_back({});
          int kept = 0;
          for (auto& e : ends) {
            if (kept >= 700) break;
            int n[64];
            w->visitsOf(e, n);
            float v = e.value;
            for (int q = 0; q < 63; q++) if (!(x.dance >> q & 1)) v += price[q] * n[q];
            for (int q = 0; q < 64; q++) if (x.dance >> q & 1) n[q] = 0;
            const Three t = three(n);
            if (!knownWalks.insert(mixKey(t.a, t.b, t.c)).second) continue;
            w->choose(e);
            stepsOf.back().push_back(w->steps());
            later.push_back({t, v, (int)(stepsOf.size() - 1), e});
            later.back().e.index = stepsOf.back().size() - 1, later.back().e.act = w->first, kept++;
          }
        }
        w->visitPrice = nullptr, w->allEnds = nullptr;
      };
      static const bool tell = getenv("TELL") != nullptr;
      auto report = [&](const char* what) {
        if (!tell) return;
        double a = 0, c = 0;
        int few = 99;
        for (auto& y : ways) a += PC(y.v.a) + PC(y.v.b) + PC(y.v.c);
        for (auto& y : later) c += PC(y.v.a) + PC(y.v.b) + PC(y.v.c);
        for (auto& y : ways) for (auto& z : later) few = min(few, clash(y.v, z.v));
        printf("  %s: %zu ways (%.1f visits), %zu walks (%.1f visits, best %.0f), fewest conflicts %d\n", what, ways.size(), a / max<size_t>(1, ways.size()), later.size(), c / max<size_t>(1, later.size()),
               later.empty() ? 0. : (double)max_element(later.begin(), later.end(), [](const Later& p, const Later& q) { return p.value < q.value; })->value, few), fflush(stdout);
      };
      findWays(nullptr, 400), findWays(nullptr, 400);
      if (tell) printf("board: levels %d/%d, on %s, minute %d, dance ends on %s\n", G.up, G.low, nm(entry).c_str(), T, nm(f.last).c_str());
      report("ways");
      if (ways.empty()) continue;
      for (int k = 0; k < 3; k++) findWalks(nullptr, 250);
      report("walks");
      // with regard to each other: walks for some ways, ways for some walks
      for (int round = 0; round < 3 && !later.empty() && !stop(); round++) {
        for (int k = 0; k < 2; k++) {
          const Way& y = ways[rng(r) % ways.size()];
          int n[64];
          for (int q = 0; q < 64; q++) n[q] = (y.v.a >> q & 1) + (y.v.b >> q & 1) + (y.v.c >> q & 1);
          for (int j = 0; j < 4; j++) if (const int q = rng(r) % 63; n[q] > 0) n[q]--;   // a little more freedom than there is
          findWalks(n, 250);
        }
        report("walks for ways");
        for (int k = 0; k < 2; k++) {
          size_t at2 = rng(r) % later.size();
          for (int j = 0; j < 6; j++) if (const size_t o = rng(r) % later.size(); later[o].value > later[at2].value) at2 = o;
          const Three& v = later[at2].v;
          int n[64];
          for (int q = 0; q < 64; q++) n[q] = (v.a >> q & 1) + (v.b >> q & 1) + (v.c >> q & 1);
          findWays(n, 400);
        }
        report("ways for walks");
      }
      if (later.empty()) continue;
      wayCount += ways.size(), walkCount += later.size();
      // ---- all pairs
      int same = 0;
      const int colour = Families::lowerColour(f);
      for (u64 t = f.squares; t; t &= t - 1) { const int q = __builtin_ctzll(t); same += (((q % 8 + q / 8) & 1) == colour) && s.z[63 - q] == G.up; }
      const float base = DANCE2 - 4 * (same - 7) - (f.end == 4 ? 20 : 12);
      sort(later.begin(), later.end(), [](const Later& a, const Later& b) { return a.value > b.value; });
      int top = 0;
      for (auto& y : ways) top = max(top, y.T);
      int few = 99;
      vector<tuple<float, int, int>> good;
      for (int j = 0; j < (int)later.size(); j++) {
        const auto& l = later[j];
        if (base + l.value + top < least) break;
        for (int i = 0; i < (int)ways.size(); i++) {
          if (base + l.value + ways[i].T < least) continue;
          const int c = clash(ways[i].v, l.v);
          few = min(few, c);
          if (!c) good.push_back({base + l.value + ways[i].T, i, j});
        }
      }
      pairs += (long)ways.size() * later.size(), fits += good.size();
      sort(good.rbegin(), good.rend());
      int here = 0;
      for (size_t k = 0; k < min<size_t>(good.size(), 12); k++) {
        const auto [v, i, j] = good[k];
        if (k > 2 && here > 0 && v + (offset < 1e8 ? offset : 0) < best - 2) break;
        // play it: way, walk, dance
        const auto& st = stepsOf[later[j].run][later[j].e.index];
        vector<Move> m(ways[i].m.begin(), ways[i].m.end() - 1);
        State p, o;
        if (st.empty() || !replay(m, p)) continue;
        bool ok = true;
        for (size_t n = 0; n < st.size() && ok; n++) {
          const int d = st[n].first + (n ? 0 : ways[i].m.back().w), t = p.T;
          ok = step(p, d, st[n].second, o);
          if (ok) m.push_back({o.T - t, st[n].second}), p = o;
        }
        if (!ok) continue;
        // the dance from here
        struct Done { double best = 0; int first; vector<pair<int, int>> steps() { return {}; } } done;
        done.first = later[j].e.act;
        const int T2 = playExact(done, F, p, family, m, 32);
        played++;
        if (T2 <= 0) continue;
        here = max(here, T2), offset = T2 - v;
        lock_guard<mutex> g(mu);
        if (T2 > bestLegal) bestLegal = T2, say("legal: " + to_string(T2) + " minutes on " + nm(f.last) + " (expected " + to_string((int)v) + ")");
        if (T2 > best) {
          best = T2;
          say("*** " + to_string(T2) + " minutes: " + movesText(m));
          ofstream(out + ".legal", ios::app) << T2 << "\t" << movesText(m) << "\n";
          ofstream(out + "." + to_string(T2) + ".txt") << "# " << T2 << " minutes, found by plans/join.cpp\n" << movesText(m) << "\n";
        }
      }
      lock_guard<mutex> g(mu);
      fewest[few]++;
    }
  }
};
int main(int argc, char** argv) {
  initTables(), initDance();
  Join J;
  J.out = argv[1], J.threads = atoi(argv[2]), J.hours = atof(argv[3]), J.least = atoi(argv[7]);
  if (getenv("BEST")) J.best = atoi(getenv("BEST"));
  if (!J.line.load(argv[4])) return printf("no network for the ways\n"), 1;
  { stringstream ss(argv[5]); for (string x; getline(ss, x, ',');) { J.nets.push_back(make_unique<WalkNet2>()); if (!J.nets.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  { stringstream ss(argv[6]); unordered_set<u64> known; for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { Climb c; c.m = parseMoves(l); if (!c.m.empty() && replay(c.m, c.s) && known.insert(hashState(c.s)).second) J.climbs.push_back(c); } } }
  Walk2::gift = 0;
  merge_options(3, nullptr, 12, 6);
  J.F.build();
  unordered_set<u64> known;
  for (int i = 8; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() < 4) continue;
      const string& d = c.size() == 4 ? c[1] : c[2];
      Start x;
      x.dance = strtoull(d.c_str(), nullptr, 16);
      const auto m = parseMoves(c.back());
      for (int L = 28; L < (int)m.size() && L < 66; L++) {
        int16_t at[64];
        int entry, T, D;
        if (!m[L].w || !Join::boardAt(m, L, x.dance, at, entry, T, D)) continue;
        u64 h = entry + 1000;
        for (int q = 0; q < 64; q++) h = mixKey(h, at[q] + 77, q);
        if (!known.insert(h).second) break;
        x.m.assign(m.begin(), m.begin() + L + 1), x.L = L, x.key = h;
        J.starts.push_back(x);
        break;
      }
    }
  }
  J.say(to_string(J.starts.size()) + " boards, " + to_string(J.climbs.size()) + " climbs");
  if (J.starts.empty()) return 1;
  vector<thread> th;
  for (int i = 0; i < J.threads; i++) th.emplace_back([&, i] { J.work(i); });
  double told = seconds();
  while (!J.stop()) {
    this_thread::sleep_for(chrono::seconds(1));
    if (seconds() - told < 60) continue;
    told = seconds();
    lock_guard<mutex> g(J.mu);
    string s = to_string((long)J.boards) + " boards, " + to_string((long)J.wayCount / max(1L, (long)J.boards)) + " ways and " + to_string((long)J.walkCount / max(1L, (long)J.boards)) + " walks each, " + to_string((long)J.pairs / 1000000) + "M pairs, " +
               to_string((long)J.fits) + " fit, best legal " + to_string(J.bestLegal) + "; boards by the fewest squares in conflict:";
    for (auto& [k, n] : J.fewest) s += " " + to_string(k) + ": " + to_string(n);
    J.say(s);
  }
  for (auto& x : th) x.join();
  J.say("end");
}
