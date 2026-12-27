// shortclimb: the shortest climbs to the height of h8, one search per combination of lab/ladders.cpp (squares whose opposites must be raised, with levels).
// Layer by layer all positions after n jumps are kept from which the goal still looks possible within N jumps: the way to the squares that must still get
// levels, in both orders, and the climb from there, where the knight may step down freely and the raised squares have their final height. N grows until a
// climb is found. If no layer was cut the result is exact for this combination (within that model of the way).
//   ./build/shortclimb COMBINATIONS.txt OUT.txt [MOSTJUMPS 24] [LAYER 3000000] [THREADS 12] [EXTRA 0] [OPEN 6]
// EXTRA: after the first find, search this many jumps further. OPEN: longest wait before a jump inside the sinking group.
#include "../src/groups.h"
#include <atomic>
#include <mutex>
struct Pos { int8_t z[64]; u64 b0, b1; int16_t T; int8_t pos; };
struct Back { int par; uint16_t w; uint8_t q; };
struct Child { int par; int16_t T; int8_t D, q; uint8_t h; u64 key; };
static int8_t Z0[64];
struct Goal { int a, k, b, l; };
static int depth = 0;   // DEPTH in the environment: some square must have been that far below 0 (positive number) before the end
static u64 closed = 0;  // CLOSED: squares (hex) that may not be used, except those in ONCE, which may be used once (TWICE: twice)
static int budget = 0;  // BUDGET: so many visits of CLOSED squares are allowed all the same, in total
static u64 once = 0, twiceSet = 0;
static u64 dance = 0; static float price = 75;  // DANCE: squares (hex) whose visits cost PRICE minutes each
// Jumps from square `from` at height `level` to `to`, or to any square at `target` if to < 0; hi: heights that squares can still get. Optimistic: every
// square not higher than the knight has been (`top`) may have been lowered by then to any height; above that a square is reached only at its own height.
// So the knight gains at most 2 levels a jump.
static int way(const int8_t* z, const int8_t* hi, u64 open, int from, int level, int to, int target, int top) {
  if (to < 0 ? level >= target : from == to) return 0;
  int8_t best[64]; memset(best, -100, sizeof best); best[from] = level;
  u64 front = 1ULL << from, freeSet = 0;
  auto setFree = [&] { for (u64 t = open & ~freeSet; t; t &= t - 1) { const int q = __builtin_ctzll(t); if (z[q] <= top) freeSet |= 1ULL << q; } };
  setFree();
  u64 all = front;
  for (int d = 1; d < 30 && front; d++) {
    int8_t old[64]; memcpy(old, best, 64);
    u64 nf = 0; bool done = false; int reached = top;
    auto put = [&](int q, int h) { if (h > best[q]) { best[q] = h, nf |= 1ULL << q, reached = max(reached, h); if (to < 0 ? h >= target : q == to) done = true; } };
    for (u64 t = front; t; t &= t - 1) {
      const int p = __builtin_ctzll(t), A = old[p];
      auto go = [&](u64 s, int step) { for (s &= open; s; s &= s - 1) { const int q = __builtin_ctzll(s); const int h = min<int>(hi[q], A + step); if (h >= z[q] || (freeSet >> q & 1)) put(q, h); } };
      go(STEP1[p], 2), go(STEP2[p], 1), go(KNIGHT[p], 0);
    }
    if (done) return d;
    all |= nf, front = nf;
    if (reached > top) { const u64 before = freeSet; top = reached, setFree(); if (freeSet != before) front = all; }  // more squares are free now, also from where the knight has been
  }
  return 99;
}
static int usedClosed(const Pos& s) { int n = PC(closed & (1ULL << s.pos)); for (u64 t = closed; t; t &= t - 1) { const int q = __builtin_ctzll(t); n += 3 - (int)(s.b0 >> q & 1) - 2 * (int)(s.b1 >> q & 1); } return n; }  // visits so far, with the present one
static int left(const Pos& s, const Goal& g, int cut) {  // least number of further jumps
  int8_t hi[64]; memcpy(hi, s.z, 64);
  const int ra = max(0, g.k - (s.z[63 - g.a] - Z0[63 - g.a])), rb = max(0, g.l - (s.z[63 - g.b] - Z0[63 - g.b])), target = s.z[63];
  hi[63 - g.a] += ra, hi[63 - g.b] += rb;
  const u64 open = (s.b0 | s.b1) & ~(1ULL << 63) & (budget && usedClosed(s) < budget ? ~0ULL : ~closed);
  if (depth) { int low = 100; for (int i = 0; i < 64; i++) low = min<int>(low, s.z[i]); if (low > -depth && (target + depth + 1) / 2 >= cut) return 99; }
  const int top = max<int>(s.z[s.pos], max(ra ? s.z[g.a] : -100, rb ? s.z[g.b] : -100)), here = s.z[s.pos];
  auto climbFrom = [&](int q, int level) { return way(s.z, hi, open, q, level, -1, target, top); };
  if (!ra && !rb) return climbFrom(s.pos, here);
  auto one = [&](int q, int r) { const int d = way(s.z, hi, open, s.pos, here, q, 0, here); return d >= cut ? 99 : d + climbFrom(q, s.z[q] - r); };
  if (!rb) return one(g.a, ra);
  if (!ra) return one(g.b, rb);
  auto two = [&](int p, int rp, int q, int rq) { const int d = way(s.z, hi, open, s.pos, here, p, 0, here); if (d >= cut) return 99; const int e = way(s.z, hi, open, p, s.z[p] - rp, q, 0, max<int>(here, s.z[p])); return d + e >= cut ? 99 : d + e + climbFrom(q, s.z[q] - rq); };
  return min(two(g.a, ra, g.b, rb), two(g.b, rb, g.a, ra));
}
static Pos after(const Pos& s, int D, int q) {
  Pos o = s; const int P = s.pos, A = s.z[P], O = 63 - P; int n = 0;
  if (D) { for (int i = 0; i < 64; i++) if (s.z[i] == A && i != O) o.z[i] -= D, n++; if (s.z[O] != A) o.z[O] += D; }
  useVisit(o.b0, o.b1, P); o.pos = q, o.T = s.T + n * D; return o;
}
int main(int c, char** a) {
  const int most = c > 3 ? atoi(a[3]) : 24; const size_t layer = c > 4 ? atol(a[4]) : 3000000; const int threads = c > 5 ? atoi(a[5]) : 12, extra = c > 6 ? atoi(a[6]) : 0, open = c > 7 ? atoi(a[7]) : 6;
  initTables(); State s0 = startState(); Pos p0; memset(&p0, 0, sizeof p0); for (int i = 0; i < 64; i++) p0.z[i] = Z0[i] = s0.z[i]; p0.b0 = p0.b1 = ~0ULL;
  vector<pair<string, Goal>> goals; ifstream f(a[1]);
  for (string l; getline(f, l);) { if (l.find('|') == string::npos) continue; const string t = l.substr(l.find(':') + 1, l.find('|') - l.find(':') - 1); stringstream ss(t); vector<pair<int, int>> v; for (string x; ss >> x;) v.push_back({(x[1] - '1') * 8 + x[0] - 'a', stoi(x.substr(3))}); if (v.size() == 2) goals.push_back({t, {v[0].first, v[0].second, v[1].first, v[1].second}}); }
  ofstream out(a[2]);
  if (const char* e = getenv("DEPTH")) depth = atoi(e);
  if (const char* e = getenv("ONCE")) once = strtoull(e, nullptr, 16);
  if (const char* e = getenv("TWICE")) twiceSet = strtoull(e, nullptr, 16);
  if (const char* e = getenv("CLOSED")) closed = strtoull(e, nullptr, 16) & ~once & ~twiceSet;
  if (const char* e = getenv("DANCE")) dance = strtoull(e, nullptr, 16);
  if (const char* e = getenv("PRICE")) price = atof(e);
  const char* everyFile = getenv("EVERY");  // EVERY: file for all climbs found (one for every end position), not only the best
  ofstream every; if (everyFile) every.open(everyFile);
  unordered_set<u64> written;
  const double longest = getenv("SECONDS_EACH") ? atof(getenv("SECONDS_EACH")) : 240;
  if (const char* e = getenv("BUDGET")) budget = atoi(e);
  const int first = getenv("FIRST") ? atoi(getenv("FIRST")) : 12;
  for (auto& [text, g] : goals) {
    const double t0 = seconds(); int foundAt = 0; bool cutAny = false;
    if (getenv("SHOW")) printf("%s: at least %d\n", text.c_str(), left(p0, g, 99));
    if (left(p0, g, 99) > most) { printf("%s: needs at least %d\n", text.c_str(), left(p0, g, 99)); continue; }
    for (int N = max(first, left(p0, g, 99)); N <= most && (!foundAt || N <= foundAt + extra); N++) {
      vector<Pos> cur{p0}, nx; vector<vector<Back>> hist(N + 1); bool cut = false; size_t total = 0; int hits = 0; float bestV = -1e9; string bestLine; int bestT = 0, bestLow = 0, bestD = 0;
      for (int j = 1; j <= N && !cur.empty(); j++) {
        vector<vector<Child>> part(threads); vector<thread> th; atomic<size_t> next{0};
        for (int t = 0; t < threads; t++) th.emplace_back([&, t] { for (size_t i0; (i0 = next.fetch_add(256)) < cur.size();) for (size_t ci = i0; ci < min(cur.size(), i0 + 256); ci++) {
            const Pos& s = cur[ci]; const int P = s.pos, A = s.z[P];
            if (A >= s.z[63]) continue;
            for (int q : neighbours[P]) {
              if (q == 63 || !((s.b0 | s.b1) >> q & 1) || ((closed >> q & 1) && !(budget && usedClosed(s) < budget))) continue;
              const int used = 3 - (int)(s.b0 >> q & 1) - 2 * (int)(s.b1 >> q & 1);
              if (((once >> q & 1) && used >= 1) || ((twiceSet >> q & 1) && used >= 2)) continue;
              const int k = jumpType[P][q] == 1 ? 2 : jumpType[P][q] == 2 ? 1 : 0; int ds[24], nd = 0;
              if (s.z[q] == A) { if (k) continue; for (int d = 0; d <= open; d++) ds[nd++] = d; }
              else for (int d : {A + k - s.z[q], A - k - s.z[q]}) if (d >= 0 && d <= 14 && (nd == 0 || k)) ds[nd++] = d;
              for (int y = 0; y < nd; y++) { const Pos o = after(s, ds[y], q); const int h = left(o, g, N - j + 1); if (j + h > N) continue; u64 x = 0; for (int i = 0; i < 64; i++) x = (x ^ (u64)(o.z[i] + 100)) * 0x100000001B3ULL; x ^= ZP[o.pos]; x = (x ^ o.b0 * 0xC2B2AE3D27D4EB4FULL) + (o.b1 << 17 | o.b1 >> 47) * 0x165667B19E3779F9ULL; part[t].push_back({(int)ci, o.T, (int8_t)ds[y], (int8_t)q, (uint8_t)h, x}); }
            } } });
        for (auto& x : th) x.join();
        vector<Child> v; size_t n = 0; for (auto& x : part) n += x.size(); v.reserve(n); for (auto& x : part) { v.insert(v.end(), x.begin(), x.end()); vector<Child>().swap(x); }
        sort(v.begin(), v.end(), [](const Child& x, const Child& y) { return x.key != y.key ? x.key < y.key : x.T > y.T; });
        v.erase(unique(v.begin(), v.end(), [](const Child& x, const Child& y) { return x.key == y.key; }), v.end());
        if (v.size() > layer) { cut = true; nth_element(v.begin(), v.begin() + layer, v.end(), [](const Child& x, const Child& y) { return x.h != y.h ? x.h < y.h : x.T > y.T; }); v.resize(layer); }
        nx.resize(v.size()); hist[j].resize(v.size());
        for (size_t i = 0; i < v.size(); i++) { const Pos& s = cur[v[i].par]; nx[i] = after(s, v[i].D, v[i].q); hist[j][i] = {v[i].par, (uint16_t)(nx[i].T - s.T), (uint8_t)v[i].q}; }
        swap(cur, nx); total += cur.size();
        if (getenv("SHOW")) printf("  N %d jump %d: %zu\n", N, j, cur.size());
        for (int i = 0; i < (int)cur.size(); i++) { const Pos& x = cur[i]; if (x.z[x.pos] != x.z[63]) continue; const int low = *min_element(x.z, x.z + 64); if (depth && low > -depth) continue; hits++; if (everyFile) { u64 h = 0; for (int l = 0; l < 64; l++) h = (h ^ (u64)(x.z[l] + 100)) * 0x100000001B3ULL; h ^= ZP[x.pos]; h = (h ^ x.b0 * 0xC2B2AE3D27D4EB4FULL) + (x.b1 << 17 | x.b1 >> 47) * 0x165667B19E3779F9ULL; if (written.insert(h).second) { vector<Move> m; for (int l = j, y = i; l > 0; l--) m.push_back({hist[l][y].w, hist[l][y].q}), y = hist[l][y].par; reverse(m.begin(), m.end()); every << movesText(m) << '\n'; } } int visits = 0; for (u64 t = dance; t; t &= t - 1) { const int q = __builtin_ctzll(t); visits += 3 - (int)(x.b0 >> q & 1) - 2 * (int)(x.b1 >> q & 1) + (q == x.pos); } const float val = x.T - 19.5f * j - 60 * low - price * visits; if (hits > 1 && val <= bestV) continue; bestV = val, bestT = x.T, bestLow = low, bestD = visits; vector<Move> m; for (int l = j, y = i; l > 0; l--) m.push_back({hist[l][y].w, hist[l][y].q}), y = hist[l][y].par; reverse(m.begin(), m.end()); bestLine = movesText(m); }
      }
      cutAny |= cut;
      if (hits && !foundAt) foundAt = N;
      if (hits) { printf("%s: %d jumps%s, %d climbs, minutes %d, lowest %d, value %.0f, dance visits %d, %zu positions, %.0f s | %s\n", text.c_str(), N, cutAny ? " (or fewer)" : "", hits, bestT, bestLow, bestV, bestD, total, seconds() - t0, bestLine.c_str()); out << "# " << text << " jumps " << N << "\n" << bestLine << endl; fflush(stdout); }
      if (seconds() - t0 > longest) break;
    }
    if (!foundAt) printf("%s: none up to %d jumps%s, %.0f s\n", text.c_str(), most, cutAny ? " (layers cut)" : "", seconds() - t0), fflush(stdout);
  }
}
