// pingpong: tours with one more wait of each group than any legal tour has, and as few visits too many as possible, by renewing one half after the other.
//   ./build/pingpong OUT THREADS HOURS LINENET WALKNET[,WALKNET] CLIMBS LEAST TOURS..
// A tour is a beginning (climb and gathering) and a later part (walk and dance). For a later part, linebeam.h finds beginnings that take as few of its visits as possible; for a
// beginning, walk2.h finds the later part, where a visit that is not there costs GIFT minutes (45). LEAST: only tours of so many minutes are of interest.
// TOURS: minutes, visits too many, dance squares, last square, moves. OUT.tours: the best tours; OUT.legal: legal ones above BEST (10382).     stop: touch OUT.STOP
#include "../src/boardvalue.h"
#include "mergelib.cpp"
#include <atomic>
#include <mutex>
struct Climb { State s; vector<Move> m; };
struct Tour { vector<Move> m; int T = 0, over = 99, family = -1, tries = 0; u64 key = 0, later = 0; };
static vector<Climb> climbs;
static double uniform01(u64& r) { return (rng(r) >> 11) * 0x1p-53; }
static int tooMany(const vector<Move>& m) {
  int n[64] = {}, r = 0;
  n[0] = 1;
  for (auto& x : m) n[x.q]++;
  for (int q = 0; q < 63; q++) r += max(0, n[q] - 3);
  return r;
}
struct Run {
  string out;
  int threads, least, best = 10382;
  float gift = 45;
  LineNet line;
  vector<unique_ptr<WalkNet2>> nets;
  Families F;
  vector<int> dances;   // that the walk search tries
  mutex mu;
  vector<Tour> pool;    // best first
  unordered_set<u64> seen;
  atomic<long> tries{0}, begins{0}, walks{0}, gains{0};
  size_t most = 400;
  double t0 = seconds();
  float worth(const Tour& x) const { return x.T - gift * x.over; }
  void say(const string& s) { char t[32]; time_t now = time(nullptr); strftime(t, sizeof t, "%H:%M:%S ", localtime(&now)); printf("%s%s\n", t, s.c_str()), fflush(stdout); }
  static u64 keyOf(const vector<Move>& m, size_t from = 0) { u64 h = 99; for (size_t i = from; i < m.size(); i++) h = mixKey(h, m[i].q + 100, m[i].w + 7); return h; }
  // callers do not hold mu
  bool add(Tour x) {
    if (x.T < least) return false;
    x.key = keyOf(x.m);
    lock_guard<mutex> g(mu);
    if (!seen.insert(x.key).second) return false;
    if (x.over == 0 && x.T > best) {
      best = x.T;
      say("*** " + to_string(x.T) + " minutes: " + movesText(x.m));
      ofstream(out + ".legal", ios::app) << x.T << "\t" << movesText(x.m) << "\n";
      ofstream(out + "." + to_string(x.T) + ".txt") << "# " << x.T << " minutes, found by plans/pingpong.cpp\n" << movesText(x.m) << "\n";
    }
    // not more than a few with the same later part
    int same = 0;
    size_t worst = pool.size();
    for (size_t i = 0; i < pool.size(); i++) if (pool[i].later == x.later) same++, worst = i;
    const bool first = pool.empty() || worth(x) > worth(pool[0]) + .5f;
    if (same >= 4) { if (worth(pool[worst]) >= worth(x)) return false; pool.erase(pool.begin() + worst); }
    const auto at = upper_bound(pool.begin(), pool.end(), x, [&](const Tour& a, const Tour& b) { return worth(a) > worth(b); });
    if (at == pool.end() && pool.size() >= most) return false;
    pool.insert(at, x);
    if (pool.size() > most) pool.pop_back();
    if (first) say("best now: " + to_string(x.T) + " minutes with " + to_string(x.over) + " too many"), save();
    return true;
  }
  void save() {   // callers hold mu
    ofstream f(out + ".tours.new");
    for (auto& x : pool) f << x.T << '\t' << x.over << '\t' << Families::name(F.list[x.family]) << '\t' << nm(F.list[x.family].last) << '\t' << movesText(x.m) << '\n';
    f.close(), rename((out + ".tours.new").c_str(), (out + ".tours").c_str());
  }
  // where the points of a tour stand in two groups for the first time after a wait, and nothing but the walk follows: number of that move, or -1
  static int boardOf(const vector<Move>& m, u64 dance) {
    int16_t z[64];
    const State s0 = startState();
    memcpy(z, s0.z, sizeof z);
    int p = 0, first = -1;
    for (int i = 0; i < (int)m.size(); i++) {
      const u64 g = atLevel(z, z[p]) & ~(1ULL << (63 - p));
      const int D = m[i].w / PC(g);
      if (z[63 - p] != z[p]) z[63 - p] += D;
      for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
      if (i > 28 && m[i].w && first < 0) {
        const int low = *min_element(z, z + 64), up = *max_element(z, z + 64);
        int between = 0;
        for (int q = 0; q < 64; q++) between += z[q] != low && z[q] != up;
        if (up - low <= 2 && up > low && between <= 4 && !(dance >> p & 1) && p) first = i;
      }
      p = m[i].q;
    }
    return first;
  }
  // The later part from move L on (its wait included in the beginning) as a goal for the beam
  bool goalOf(const vector<Move>& m, int L, u64 dance, LineBeam& b, vector<int>& levels) {
    int16_t z[64], at[64];
    const State s0 = startState();
    memcpy(z, s0.z, sizeof z);
    levels.assign(m.size(), 0);
    int p = 0, entry = -1;
    for (int i = 0; i < (int)m.size(); i++) {
      const u64 g = atLevel(z, z[p]) & ~(1ULL << (63 - p));
      if (m[i].w % PC(g)) return false;
      const int D = levels[i] = m[i].w / PC(g);
      if (z[63 - p] != z[p]) z[63 - p] += D;
      for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
      if (i == L) memcpy(at, z, sizeof at), entry = p;
      p = m[i].q;
    }
    Goal G = Goal();
    G.dance = dance, G.rest = ~dance, G.spares = 0;
    G.low = *min_element(at, at + 64), G.up = *max_element(at, at + 64);
    if (G.up - G.low > 2 || G.up == G.low || dance >> entry & 1 || !entry || (at[63] != G.low && at[63] != G.up)) return false;
    int between = 0;
    for (int q = 0; q < 64; q++) between += at[q] != G.low && at[q] != G.up;
    if (between > 4) return false;
    for (int q = 0; q < 64; q++) {
      G.end[q] = at[q], G.price[q] = 1.5f, G.entry[q] = q == entry ? 0 : 1e9f;
      G.label[q][0] = G.label[q][1] = 0;
      if (dance >> q & 1) G.label[q][at[q] == G.low ? 0 : 1] = 200;
      if (q && q != 63 && !(dance >> q & 1) && !(dance >> (63 - q) & 1)) G.spares |= 1ULL << q;
      b.taken[q] = 0;
    }
    G.perWait = 4, G.alone = 3, G.mend = 3;
    for (int i = L; i < (int)m.size(); i++) if (m[i].q != 63) b.taken[m[i].q]++;
    b.G = G;
    return true;
  }
  // new beginnings for the later part of x
  void begin(const Tour& x, LineBeam& b, u64& r, vector<Tour>& to) {
    const u64 dance = F.list[x.family].squares;
    const int first = boardOf(x.m, dance);
    if (first < 0) return;
    vector<int> waits;
    for (int i = first; i < (int)x.m.size() - 60 && waits.size() < 9; i++) if (x.m[i].w) waits.push_back(i);
    if (waits.empty()) return;
    const int L = waits[min<size_t>(waits.size() - 1, (size_t)(waits.size() * pow(uniform01(r), 2)))];
    vector<int> levels;
    if (!goalOf(x.m, L, dance, b, levels)) return;
    for (int q = 0; q < 64; q++) if (b.G.price[q] > 0) b.G.price[q] = 1.5f * exp(.5f * (float)(uniform01(r) - .5));
    b.gift = 12, b.mostGifts = max(1, min(6, x.over));
    // the climbs, with the visits that they take from the later part
    vector<State> starts;
    vector<int> which;
    const State s0 = startState();
    int sum = 0;
    for (int q = 0; q < 64; q++) sum += s0.z[q];
    for (int i = 0; i < (int)climbs.size(); i++) {
      State s = climbs[i].s;
      int extra = 0;
      bool room = true;
      float cost = sum - s.T;
      for (int q = 0; q < 64; q++) cost -= s.z[q];
      for (int q = 0; q < 63 && room; q++) {
        const int used = 3 - visitsLeft(s, q) + (q == s.pos), too = max(0, used + b.taken[q] - 3);
        if (dance >> q & 1) room = !too;
        else extra += too;
        if (q) cost += b.G.price[q] * used;
      }
      if (!room || extra > b.mostGifts) continue;
      s.in = 0, s.pd = 0, s.ex = extra, s.sc = cost + b.gift * extra;
      starts.push_back(s), which.push_back(i);
    }
    if (starts.empty()) return;
    if (starts.size() > 1500) {   // the cheapest ones and some others
      vector<int> id(starts.size());
      for (size_t i = 0; i < id.size(); i++) id[i] = i;
      sort(id.begin(), id.end(), [&](int a, int c) { return starts[a].sc < starts[c].sc; });
      for (size_t i = 900; i < 1500; i++) swap(id[i], id[i + rng(r) % (id.size() - i)]);
      vector<State> s2;
      vector<int> w2;
      for (size_t i = 0; i < 1500; i++) s2.push_back(starts[id[i]]), w2.push_back(which[id[i]]);
      starts.swap(s2), which.swap(w2);
    }
    const int width = 300 * exp(uniform01(r) * log(12.));
    begins++;
    if (!b.run(starts, width, 40 + 2 * (int)(find(waits.begin(), waits.end(), L) - waits.begin()), 190 + 12 * b.mostGifts, r, uniform01(r) < .5 ? 0 : 3 * uniform01(r), 300)) return;
    vector<pair<float, u64>> order;
    for (auto& y : b.found) order.push_back({y.second.cost + 2 * (float)uniform01(r), y.first});
    sort(order.begin(), order.end());
    unordered_set<u64> kinds;
    for (auto& [c, k] : order) {
      if (to.size() >= 8) break;
      const auto& y = b.found[k];
      if (!kinds.insert(mixKey(y.b0, y.b1, y.low)).second) continue;
      vector<Move> back;
      int at = y.index;
      for (int l = y.level; l > 0; l--) back.push_back({b.hist[l][at].w, b.hist[l][at].q}), at = b.hist[l][at].parent;
      Tour n;
      n.m = climbs[which[b.hist[0][at].parent]].m;
      n.m.insert(n.m.end(), back.rbegin(), back.rend());
      // the old later part after it, in levels
      int16_t z[64];
      memcpy(z, s0.z, sizeof z);
      int p = 0, T = 0;
      bool ok = true;
      const size_t head = n.m.size();
      for (int j = L; j < (int)x.m.size(); j++) n.m.push_back({0, x.m[j].q});
      for (size_t i = 0; i < n.m.size() && ok; i++) {
        const u64 g = atLevel(z, z[p]) & ~(1ULL << (63 - p));
        const int D = i < head ? n.m[i].w / PC(g) : i == head ? y.w : levels[L + i - head], q = n.m[i].q;
        n.m[i].w = D * PC(g), T += n.m[i].w;
        if (z[63 - p] != z[p]) z[63 - p] += D;
        for (u64 t = g; t; t &= t - 1) z[__builtin_ctzll(t)] -= D;
        ok = jumpType[p][q] && abs(z[q] - z[p]) == (jumpType[p][q] == 1 ? 2 : jumpType[p][q] == 2 ? 1 : 0);
        p = q;
      }
      if (!ok || p != 63) continue;
      n.T = T, n.over = tooMany(n.m), n.family = x.family, n.later = keyOf(x.m, L + 1);
      to.push_back(n);
    }
  }
  // the best later parts for the beginning of x
  void later(const Tour& x, WalkAny& w, u64& r, vector<Tour>& to) {
    const u64 dance = F.list[x.family].squares;
    const int first = boardOf(x.m, dance);
    if (first < 0) return;
    vector<Move> m(x.m.begin(), x.m.begin() + first + 1);
    if (tooMany(m)) return;
    State s;
    Board b;
    if (!replay(m, s) || !readBoard(s, b)) return;
    walks++;
    w.net = nets[rng(r) % nets.size()].get();
    vector<pair<float, int>> c;
    for (int k : dances) if (F.list[k].squares == dance && h8Fits(b, F.list[k])) c.push_back({-predict(w, F, s, b, k, 60), k});
    if (c.empty()) return;
    sort(c.begin(), c.end());
    if (c.size() > 4) c.resize(4);
    for (auto& y : c) {
      predict(w, F, s, b, y.second, 300 * exp(uniform01(r) * log(6.)));
      vector<Move> all = m;
      int bought = 0;
      if (playBought(w, F, s, y.second, all, 24, bought) <= 0) continue;
      Tour n;
      n.m = all, n.family = y.second, n.over = tooMany(all);
      for (auto& z : all) n.T += z.w;
      n.later = keyOf(all, first + 1);
      to.push_back(n);
    }
  }
  void work(int id) {
    this_thread::sleep_for(chrono::milliseconds(300 * id));
    u64 r = 987654321ULL + id * 7919 + (u64)time(nullptr) * 31;
    for (int i = 0; i < 8; i++) rng(r);
    LineBeam b;
    b.net = &line;
    auto w = make_unique<WalkAny>();
    while (!stop()) {
      Tour x;
      {
        lock_guard<mutex> g(mu);
        if (pool.empty()) return;
        const size_t k = min<size_t>(pool.size() - 1, -log(1 - uniform01(r)) * pool.size() / 5.);
        pool[k].tries++, x = pool[k];
      }
      tries++;
      vector<Tour> a, c;
      begin(x, b, r, a);
      for (auto& y : a) if (add(y)) gains++;
      sort(a.begin(), a.end(), [&](const Tour& p, const Tour& q) { return worth(p) > worth(q); });
      for (size_t i = 0; i < min<size_t>(3, a.size()); i++) later(a[i], *w, r, c);
      if (a.empty()) later(x, *w, r, c);
      for (auto& y : c) if (add(y)) gains++;
    }
  }
  double hours = 1;
  bool stop() { return seconds() - t0 > hours * 3600 || access((out + ".STOP").c_str(), F_OK) == 0; }
};
int main(int argc, char** argv) {
  initTables(), initDance();
  Run R;
  R.out = argv[1], R.threads = atoi(argv[2]), R.hours = atof(argv[3]), R.least = atoi(argv[7]);
  if (getenv("GIFT")) R.gift = atof(getenv("GIFT"));
  if (getenv("BEST")) R.best = atoi(getenv("BEST"));
  if (!R.line.load(argv[4])) return printf("no network for the beginnings\n"), 1;
  { stringstream ss(argv[5]); for (string x; getline(ss, x, ',');) { R.nets.push_back(make_unique<WalkNet2>()); if (!R.nets.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  { stringstream ss(argv[6]); unordered_set<u64> known; for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { Climb c; c.m = parseMoves(l); if (!c.m.empty() && replay(c.m, c.s) && known.insert(hashState(c.s)).second) climbs.push_back(c); } } }
  Walk2::gift = R.gift, Walk2::mostGifts = 5;
  merge_options(3, nullptr, 40, 6);
  R.F.build();
  vector<Tour> given;
  set<pair<u64, int>> sets;
  vector<vector<string>> rows;
  for (int i = 8; i < argc; i++) { ifstream f(argv[i]); for (string row; getline(f, row);) { vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); if (c.size() == 5 && atoi(c[0].c_str()) >= R.least) rows.push_back(c); } }
  set<tuple<u64, int, int>> broken;
  for (auto& c : rows) if (const size_t k = c[1].size() ? c[2].find_first_of(Families::SIGNS) : string::npos; k != string::npos) broken.insert({strtoull(c[2].c_str(), nullptr, 16), (c[3][1] - '1') * 8 + c[3][0] - 'a', (int)(strchr(Families::SIGNS, c[2][k]) - Families::SIGNS) + 1});
  if (!broken.empty() && getenv("HOPS")) R.F.addBreaks({broken.begin(), broken.end()}, R.threads);
  for (auto& c : rows) {
    Tour x;
    x.m = parseMoves(c[4]), x.T = atoi(c[0].c_str()), x.over = tooMany(x.m), x.family = R.F.find(c[2], c[3]);
    if (x.family < 0) x.family = R.F.find(c[2].substr(0, c[2].find_first_of("/+*#~")), c[3]);
    if (x.family < 0) continue;
    const int first = Run::boardOf(x.m, R.F.list[x.family].squares);
    if (first < 0) continue;
    x.later = Run::keyOf(x.m, first + 1);
    sets.insert({R.F.list[x.family].squares, 0});
    given.push_back(x);
  }
  for (int k = 0; k < (int)R.F.list.size(); k++) if (sets.count({R.F.list[k].squares, 0})) R.dances.push_back(k);
  for (auto& x : given) R.add(x);
  R.say(to_string(given.size()) + " tours, " + to_string(climbs.size()) + " climbs, " + to_string(R.dances.size()) + " dances");
  vector<thread> th;
  for (int i = 0; i < R.threads; i++) th.emplace_back([&, i] { R.work(i); });
  double told = seconds();
  while (!R.stop()) {
    this_thread::sleep_for(chrono::seconds(1));
    if (seconds() - told < 60) continue;
    told = seconds();
    lock_guard<mutex> g(R.mu);
    map<int, pair<int, int>> n;
    for (auto& x : R.pool) n[x.over].first++, n[x.over].second = max(n[x.over].second, x.T);
    string s = to_string((long)R.tries) + " tries, " + to_string((long)R.begins) + " beginnings, " + to_string((long)R.walks) + " walks, " + to_string((long)R.gains) + " new; in the pool by visits too many:";
    for (auto& [k, x] : n) s += " " + to_string(k) + ": " + to_string(x.first) + " (" + to_string(x.second) + ")";
    R.say(s), R.save();
  }
  for (auto& x : th) x.join();
  R.say("end");
}
