// Large-neighbourhood search / simulated annealing over whole Knight Moves 5 tours.
// A tour is a sequence of (target square, dz) moves; dz = alt[q]-alt[p] right after the jump.
// The wait of each move is implied (pinned): delta = dz - (alt[q]-alt[p]) must be >= 0.
// Destroy+repair: from the state before move i, DFS up to D pinned moves; at every DFS node whose square
// equals the square before move j of a source tour Y (j in a window), replay Y[j..] re-deriving waits.
// When the replay breaks, a small "patch" DFS tries to re-sync further down Y (recursively).
// Every state passed is checked for a finishing jump into h8 (tour truncated there).
// rplns (2026-12-15): plns + the exact rule probes of src/rulelns.cpp (--rule gt|ceil): a tour or prefix with free
// sinks (--free N) is recorded only if every free sink passes the rule; for a prefix the breaking move must lie in
// the prefix itself (sufficient for the full tour under both rules).
// usage: lns --tours f1 f2 ... --time SEC --out FILE [--seed N] [--t0 30] [--t1 1]
// dlns2 (family search v2): --graft K0 K1 = crossover only from a donor's prefix (k in [K0,K1], at least 4 moves past
// the first move where donor and start differ) resynced into the --start tour; the SA then starts from the best such
// child and the elite pool holds only children, so it cannot fall back to the start or the donor.
#include "eng.h"
#include <array>
#include <unordered_map>
#include <chrono>
#include <unordered_set>

struct M { uint8_t q; int8_t dz; uint8_t key = 0; uint8_t fr = 255; int32_t fd = 0; };  // fd: free sink in stored units (target in the knight's group); dz in height units
#define DZU(x) ((int8_t)((x) / HS))  // stored altitude difference of a legal jump -> height units
static int FREEMAX = 0;  // fr: square the move leaves (255 unknown)  // key: waits in the tour it came from (or final move)
static int TYP[64][64];
static inline bool operator==(const M& a, const M& b) { return a.q == b.q && a.dz == b.dz && a.fd == b.fd; }

// apply move m to s; false if illegal (s may be garbage then)
static inline bool stepM(S& s, M m) {
  int p = s.pos, q = m.q, t = TYP[p][q];
  if (t < 0) return false;
  if (q != H8 && s.vis[q] >= 3) return false;
  if (!legal_dzU(t, m.dz)) return false;
  int a = s.alt[p];
  if (s.alt[q] == a && q != 63 - p) { if (m.dz != 0) return false; if (HS > 1 && m.fd && !whole_wait(group_n(s, p), m.fd)) return false; apply_move(s, m.fd, q); return true; }
  if (m.fd) return false;
  int delta = m.dz * HS - (s.alt[q] - a);
  if (delta < 0) return false;
  if (HS > 1 && delta && !whole_wait(group_n(s, p), delta)) return false;
  apply_move(s, delta, q);
  return true;
}

static vector<M> parse_tour(const string& line, long long* Tout) {
  vector<M> out; S s = start_state();
  size_t k = 0;
  while ((k = line.find('(', k)) != string::npos) {
    int w; char sq[3];
    if (sscanf(line.c_str() + k, "(%d, %2s)", &w, sq) != 2) break;
    k++;
    int q = (sq[0] - 'a') + 8 * (sq[1] - '1');
    int p = s.pos; int n = group_n(s, p);
    vector<pair<int, int>> mv; pinned_moves(s, 3, true, mv);
    bool found = false;
    for (auto& [d, qq] : mv) if (qq == q && (long long)d * n == (long long)w * HS) {
      apply_move(s, d, q); out.push_back({(uint8_t)q, DZU(s.alt[q] - s.alt[p]), (uint8_t)(d > 0 || q == H8), (uint8_t)p}); found = true; break;
    }
    if (!found && w > 0 && TYP[p][q] == 0 && s.alt[q] == s.alt[p] && q != 63 - p && ((long long)w * HS) % n == 0) {
      int d = (int)((long long)w * HS / n); apply_move(s, d, q); M m{(uint8_t)q, 0, 1, (uint8_t)p, d}; out.push_back(m); found = true; }
    if (!found) { fprintf(stderr, "parse: move %zu (%d,%s) not pinned\n", out.size() + 1, w, sq); exit(1); }
  }
  if (Tout) *Tout = s.T;
  return out;
}

static string fmt_tour(const vector<M>& X, long long* Tout) {
  S s = start_state(); string o;
  for (size_t i = 0; i < X.size(); i++) {
    long long T0 = s.T;
    if (!stepM(s, X[i])) { fprintf(stderr, "fmt: illegal at %zu\n", i); exit(1); }
    char b[32]; snprintf(b, sizeof b, "%s(%lld, %s)", i ? ", " : "", s.T - T0, nm(X[i].q).c_str()); o += b;
  }
  if (Tout) *Tout = s.T;
  return o;
}

// plns (prefix LNS): the objective of a path is V = max over its states of T + pot3(state) (an idealised two-group
// leapfrog dance from that state, see pot3), or T at an h8 finish. Paths need not reach h8.
static bool PREFIX = false, PEVAL_ALL = false; static size_t PTAIL = 4; static int MINALIVE = 40; static int POTMODE = 0;
static double pot3(const S& s, int* nsits = nullptr);
static double potT(const S& s);
static long long score_tour(const vector<M>& X);
static long long scoreV(const vector<M>& X, int* arg = nullptr) {
  S s = start_state(); long long best = -1; int bi = -1;
  for (size_t i = 0; i < X.size(); i++) {
    if (X[i].q == H8 && i + 1 != X.size()) return -1;
    if (!stepM(s, X[i])) return -1;
    long long v;
    if (s.pos == H8) v = s.T; else { double p = POTMODE == 1 ? potT(s) : pot3(s); v = p > -1e8 ? (long long)p : -1; }
    if (v > best) { best = v; bi = (int)i + 1; }
  }
  if (arg) *arg = bi;
  return best;
}
static vector<M> truncV(const vector<M>& X) { int a = -1; scoreV(X, &a); if (a < 0) return X; return vector<M>(X.begin(), X.begin() + a); }
static long long score_full(const vector<M>& X) { return PREFIX ? scoreV(X) : score_tour(X); }
// full replay from a1; returns T or -1 if illegal / not ending on h8 / h8 early
static long long score_tour(const vector<M>& X) {
  S s = start_state();
  for (size_t i = 0; i < X.size(); i++) {
    if (X[i].q == H8 && i + 1 != X.size()) return -1;
    if (!stepM(s, X[i])) return -1;
  }
  return (s.pos == H8) ? s.T : -1;
}

static void mark_keys(vector<M>& X) {
  S s = start_state();
  for (auto& m : X) { long long T0 = s.T; m.fr = s.pos; stepM(s, m); m.key = (s.T > T0 || m.q == H8); }
}
static std::mt19937_64 rng;
static int FRACK = 0, FRACU = 4;  // HS > 1: per in-group move, FRACK random whole-minute free waits of at most FRACU units that leave fractional heights
static int FMERGE = 0, FMERGEMAX = 40;  // --fmerge K: free sinks that land the knight's group exactly on one of the K nearest lower levels (merge), up to FMERGEMAX units
static inline void add_free(const S& s, vector<pair<int, int>>& mv) {
  if (!FREEMAX && !FRACK && !FMERGE) return; size_t n0 = mv.size(); int n = -1;
  int lv[8], nlv = 0;  // merge targets: the FMERGE nearest distinct levels below the knight's group (not its opposite)
  if (FMERGE) { int a = s.alt[s.pos], O = 63 - s.pos;
    for (int c = 0; c < FMERGE && c < 8; c++) { int best = INT32_MIN;
      for (int i = 0; i < 64; i++) { if (i == O || i == H8) continue; int h = s.alt[i]; if (h >= a || a - h > FMERGEMAX * HS) continue;
        bool dup = false; for (int j = 0; j < nlv; j++) if (lv[j] == h) dup = true; if (!dup && h > best) best = h; }
      if (best == INT32_MIN) break; lv[nlv++] = best; } }
  int lo = s.alt[0];
  for (int i = 1; i < 64; i++) if (s.alt[i] < lo) lo = s.alt[i];
  for (size_t k = 0; k < n0; k++) { int q = mv[k].second;
    if (mv[k].first == 0 && q != H8 && s.alt[q] == s.alt[s.pos]) {
      for (int d = 1; d <= FREEMAX; d++) { if (s.alt[s.pos] - d * HS < lo - 2 * HS) break; mv.push_back({-d * HS, q}); }
      for (int j = 0; j < nlv; j++) { int d = s.alt[s.pos] - lv[j]; if (d > FREEMAX * HS && s.alt[s.pos] - d >= lo - 2 * HS) mv.push_back({-d, q}); }
#if HS > 1
      if (FRACK) { if (n < 0) n = group_n(s, s.pos); int tmax = n * FRACU, got = 0;
        for (int tries = 0; tries < 6 * FRACK && got < FRACK; tries++) { int t = 1 + (int)(rng() % (uint64_t)tmax);
          if (t % n == 0 || ((long long)t * HS) % n) continue; mv.push_back({-(int)((long long)t * HS / n), q}); got++; } }
#endif
    } }
}
static double SKELP = 0, PENV = 4;
static double U() { return std::uniform_real_distribution<double>(0, 1)(rng); }
static int RI(int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); }

static int H8NB[16], H8NBN = 0;

// ---- sfl: exact necessity check of free sinks
typedef __int128 LL;
static long long NEC_CALLS = 0, NEC_FAIL = 0, NEC_UNK = 0, NEC_PROBES = 0;
static inline LL gcdL(LL a, LL b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { LL t = a % b; a = b; b = t; } return a; }
// replay moves j >= i from st[i] with wait tn/td minutes at move i and W[j] minutes later (exact rationals as
// integers over a common denominator D). 1: some jump becomes illegal; 0: all legal; -1: overflow (unknown).
static int probe(const vector<M>& X, const vector<int>& W, const vector<S>& st, int i, long long tn, long long td) {
  NEC_PROBES++;
  LL alt[64], D = HS, Mf = 1; for (int k = 0; k < 64; k++) alt[k] = st[i].alt[k];  // D: one height unit; Mf: extra scale vs st[]
  int pos = st[i].pos;
  for (int j = i; j < (int)X.size(); j++) {
    LL a = alt[pos]; int O = 63 - pos;
    LL num = (j == i) ? tn : W[j], den = (j == i) ? td : 1;
    if (num > 0) {
      bool rise = alt[O] != a; int n = 0;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) n++;
      LL need = den * n, g = gcdL(num * D, need), f = need / g;
      if (f > 1) { if (D > ((LL)1 << 90) / f) return -1; D *= f; Mf *= f; for (int k = 0; k < 64; k++) alt[k] *= f; a = alt[pos]; }
      LL d = num * D / need;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) alt[k] -= d;
      if (rise) alt[O] += d;
    }
    int q = X[j].q, t = TYP[pos][q]; if (t < 0) return 1;
    LL dz = alt[q] - alt[pos];
    bool ok = t == 0 ? dz == 0 : t == 1 ? (dz == 2 * D || dz == -2 * D) : (dz == D || dz == -D);
    if (!ok) return 1;
    pos = q;
    bool same = true; for (int k = 0; k < 64; k++) if (alt[k] != (LL)st[j + 1].alt[k] * Mf) { same = false; break; }
    if (same) return 0;  // back on the unperturbed trajectory: every later jump is legal
  }
  return 0;
}
// true iff every free sink of X (fd > 0) is necessary (some probe t' breaks a jump); X must be legal
static int RULE = 0;  // 0: old probes (t'=0, t+-1/997, t+1, 2t), 1: gt, 2: ceil
static bool STRICTREC = false;
static bool nec_ok(const vector<M>& X, int* badIdx = nullptr) {
  bool any = false; for (auto& m : X) if (m.fd) { any = true; break; }
  if (!any) return true;
  NEC_CALLS++;
  vector<S> st(X.size() + 1); vector<int> W(X.size()); S s = start_state(); st[0] = s;
  for (size_t i = 0; i < X.size(); i++) { long long T0 = s.T; if (!stepM(s, X[i])) return false; W[i] = (int)(s.T - T0); st[i + 1] = s; }
  for (size_t i = 0; i < X.size(); i++) {
    if (!X[i].fd || W[i] <= 0) continue;
    long long t = W[i]; bool broken = false, unk = false;
    if (RULE == 0) {
      const long long P[5][2] = {{0, 1}, {997 * t + 1, 997}, {997 * t - 1, 997}, {t + 1, 1}, {2 * t, 1}};
      for (auto& pr : P) { int r = probe(X, W, st, (int)i, pr[0], pr[1]); if (r == 1) { broken = true; break; } if (r < 0) unk = true; }
    } else {
      auto pb = [&](long long tn, long long td) { int r = probe(X, W, st, (int)i, tn, td); if (r < 0) unk = true; return r == 1; };
      if (RULE == 1 && pb(997 * t + 1, 997)) broken = true;  // a hair longer
      else {
        bool ceil_ok = pb(997 * t + 997LL * 100000 + 1, 997) && pb(7 * t + 7LL * 1000000 + 3, 7);  // t + 10^5 + 1/997, t + 10^6 + 3/7
        if (ceil_ok) broken = true;
        else if (RULE == 1) {  // special longer lengths: at a later wait the knight's level meets a square that moves
          // differently with this wait (group G sinks t'/n, a non-level opposite O rises t'/n): its group changes there
          const S& s0 = st[i]; int A = s0.alt[s0.pos], O = 63 - s0.pos, n = group_n(s0, s0.pos); bool rise = s0.alt[O] != A;
          int c[64]; for (int k = 0; k < 64; k++) c[k] = (s0.alt[k] == A && k != O) ? -1 : (k == O && rise) ? 1 : 0;
          vector<long long> cand;  // t' = cand / 2
          for (size_t j = i + 1; j < X.size(); j++) {
            if (W[j] <= 0) continue;
            int kp = st[j].pos;
            for (int x = 0; x < 64; x++) {
              int dc = c[kp] - c[x]; if (!dc) continue;
              long long d = (long long)st[j].alt[x] - st[j].alt[kp];   // delta = n * d / dc must be > 0
              long long num = 2LL * n * d, den = (long long)dc * HS; if (num % den) continue; long long del2 = num / den;
              if (del2 > 0) cand.push_back(2 * t + del2);
            }
          }
          std::sort(cand.begin(), cand.end()); cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
          for (size_t k = 0; k < cand.size() && k < 96 && !broken; k++) if (pb(cand[k], 2)) broken = true;
        }
      }
    }
    if (!broken) { NEC_FAIL++; if (unk) NEC_UNK++; if (badIdx) *badIdx = (int)i; return false; }
  }
  return true;
}
static inline bool has_fd(const vector<M>& X) { for (auto& m : X) if (m.fd) return true; return false; }

struct Search {
  const vector<M>* Y; vector<int> P0;  // source tour and square before each move
  const vector<M>* X;                    // tour to avoid reproducing exactly
  vector<M> path; long long bestT = -1; vector<M> best;
  long long nodes = 0, budget = 200000;
  int PD = 2, R = 4;                     // patch depth and resync range
  std::unordered_set<uint64_t> memo;
  vector<pair<int, int>> mvbuf[16];

  void setY(const vector<M>& y) {
    Y = &y; P0.assign(y.size() + 1, 0); P0[0] = A1;
    for (size_t i = 0; i < y.size(); i++) P0[i + 1] = y[i].q;
  }
  void record(long long T, M fin) {
    if (T <= bestT) return;
    path.push_back(fin);
    if (has_fd(path) && !nec_ok(path)) { path.pop_back(); return; }
    if (!(path.size() == X->size() && std::equal(path.begin(), path.end(), X->begin()))) { bestT = T; best = path; }
    path.pop_back();
  }
  void recordV(long long V) {
    if (V <= bestT) return;
    if (path.size() <= X->size() && std::equal(path.begin(), path.end(), X->begin())) return;
    if (has_fd(path) && !nec_ok(path)) return;
    bestT = V; best = path;
  }
  void norm() { if (PREFIX && bestT >= 0) { best = truncV(best); bestT = score_full(best); } }
  void potcheck(const S& s) { if (!PREFIX) return; double v = POTMODE == 1 ? potT(s) : pot3(s); if (v > -1e8) recordV((long long)v); }
  void finish_check(const S& s) {
    if (PREFIX && PEVAL_ALL) potcheck(s);
    int p = s.pos;
    if (TYP[p][H8] < 0) return;
    int t = TYP[p][H8], a = s.alt[p];
    if (s.alt[H8] == a) { if (t == 0) record(s.T, {(uint8_t)H8, 0}); return; }
    int diff = s.alt[H8] - a, n = -1;
    for (int dz : {-2, -1, 0, 1, 2}) {
      if (!legal_dzU(t, dz)) continue;
      long long d = (long long)dz * HS - diff; if (d < 0) continue;
      if (d > 0 && n < 0) n = group_n(s, p);
      if (d > 0 && !whole_wait(n, d)) continue;
      record(s.T + (d > 0 ? d * n / HS : 0), {(uint8_t)H8, (int8_t)dz});
    }
  }
  // replay Y[j..] from s; on break, patch with depth pd
  void replay(S s, int j, int pd) {
    uint64_t key = hashS(s) ^ ((uint64_t)j * 0x9E3779B97F4A7C15ULL) ^ ((uint64_t)s.T << 20) ^ (uint64_t)pd;
    if (!memo.insert(key).second) return;
    size_t base = path.size();
    const vector<M>& y = *Y;
    int k = j;
    for (; k < (int)y.size(); k++) {
      nodes++;
      finish_check(s);
      if (y[k].q == H8) break;
      S s2 = s;
      if (!stepM(s2, y[k])) { if (SKELP > 0 && U() < SKELP) skel_replay(s, k, 0, (float)PENV); if (pd > 0) patch(s, k, pd - 1); break; }
      path.push_back(y[k]); s = s2;
    }
    if (PREFIX) potcheck(s);
    path.resize(base);
  }
  // polish-style repair: keep the key moves of Y[k..] (square + dz, either sign), re-route every zero-wait
  // stretch by a min-cost zero-wait path when it no longer fits (mode 0), or always (mode 1)
  bool route(const S& s, int target, const int* res, const float* pen, vector<int>& out) {
    if (s.pos == target) return true;
    float dist[64]; int prev[64]; bool done[64];
    for (int i = 0; i < 64; i++) { dist[i] = 1e30f; prev[i] = -1; done[i] = false; }
    dist[s.pos] = 0;
    for (int it = 0; it < 64; it++) {
      int u = -1; float bu = 1e30f;
      for (int i = 0; i < 64; i++) if (!done[i] && dist[i] < bu) { bu = dist[i]; u = i; }
      if (u < 0) return false;
      if (u == target) break;
      done[u] = true;
      for (int k = 0; k < NBN[u]; k++) {
        int v = NBQ[u][k]; if (v == H8 || done[v]) continue;
        if (!legal_dz(NBT[u][k], s.alt[v] - s.alt[u])) continue;
        if (s.vis[v] + 1 + res[v] > 3) continue;
        float c = bu + 1.f + pen[v];
        if (c < dist[v]) { dist[v] = c; prev[v] = u; }
      }
    }
    if (dist[target] >= 1e29f) return false;
    int buf[64], n = 0; for (int v = target; v != s.pos; v = prev[v]) buf[n++] = v;
    for (int i = n - 1; i >= 0; i--) out.push_back(buf[i]);
    return true;
  }
  long long skel_calls = 0;
  void skel_replay(S s, int k, int mode, float PEN) {
    const vector<M>& y = *Y; skel_calls++;
    int res[64]; float pen[64]; bool isFrom[64]; memset(res, 0, sizeof res); memset(isFrom, 0, sizeof isFrom);
    auto KF = [&](int m) { return y[m].fr < 64 ? (int)y[m].fr : P0[m]; };
    for (int m = k; m < (int)y.size(); m++) if (y[m].key) { if (y[m].q != H8) res[y[m].q]++; isFrom[KF(m)] = true; }
    for (int i = 0; i < 64; i++) pen[i] = (res[i] > 0 || isFrom[i]) ? PEN : 0.f;
    size_t base = path.size(); vector<int> rt;
    int m = k;
    while (m < (int)y.size()) {
      int e = m; while (e < (int)y.size() && !y[e].key) e++;   // stretch y[m..e), key y[e]
      if (e >= (int)y.size()) break;
      nodes += e - m + 1;
      bool done = false;
      if (mode == 0 && s.pos == P0[m]) {
        S c = s; bool ok = true;
        for (int t = m; t < e; t++) { int p = c.pos, q = y[t].q;
          if (TYP[p][q] < 0 || !legal_dz(TYP[p][q], c.alt[q] - c.alt[p]) || c.vis[q] + 1 + res[q] > 3) { ok = false; break; }
          c.vis[q]++; c.pos = q; }
        if (ok && c.pos == KF(e)) { int p = s.pos; for (int t = m; t < e; t++) { int q = y[t].q; path.push_back({(uint8_t)q, DZU(s.alt[q] - s.alt[p]), 0}); p = q; } s = c; done = true; }
      }
      if (!done) {
        rt.clear(); if (!route(s, KF(e), res, pen, rt)) break;
        for (int q : rt) { path.push_back({(uint8_t)q, DZU(s.alt[q] - s.alt[s.pos]), 0}); s.vis[q]++; s.pos = q; }
      }
      finish_check(s);
      int p = s.pos, q = y[e].q, t = TYP[p][q]; if (t < 0) break;
      int a = s.alt[p], delta, dz = y[e].dz;
      if (s.alt[q] == a && q != 63 - p) { if (t != 0) break; delta = y[e].fd; dz = 0; }
      else { int diff = s.alt[q] - a; delta = dz * HS - diff;
        if (delta < 0) { if (t == 0) break; dz = -dz; delta = dz * HS - diff; if (delta < 0) break; } }
      if (!legal_dzU(t, dz)) break;
      if (HS > 1 && delta && !whole_wait(group_n(s, p), delta)) break;
      if (q != H8) { if (s.vis[q] + res[q] > 3) break; res[q]--; }
      else if (e + 1 != (int)y.size()) break;
      if (q == H8) { long long T = s.T + (delta ? (long long)delta * group_n(s, p) / HS : 0); record(T, {(uint8_t)H8, (int8_t)dz, 1}); break; }
      bool sg = s.alt[q] == a && q != 63 - p;
      apply_move(s, delta, q); path.push_back({(uint8_t)q, (int8_t)dz, 1, (uint8_t)p, sg ? delta : 0});
      m = e + 1;
    }
    path.resize(base);
  }
  void patch_dfs(S& s, int k, int d, int pd) {
    if (nodes > budget) return;
    if (d > 0) {
      for (int m = k; m <= min<int>(k + R, (int)Y->size() - 1); m++) if (P0[m] == s.pos) replay(s, m, pd);
    }
    if (d >= PD) return;
    auto& mv = mvbuf[8 + d]; pinned_moves(s, 3, false, mv);
    auto local = mv; add_free(s, local); std::shuffle(local.begin(), local.end(), rng);
    for (auto& [dl, q] : local) {
      S s2 = s; int p = s.pos; apply_move(s2, abs(dl), q);
      path.push_back({(uint8_t)q, DZU(s2.alt[q] - s2.alt[p]), (uint8_t)(dl != 0), (uint8_t)p, dl < 0 ? -dl : 0});
      nodes++; finish_check(s2);
      patch_dfs(s2, k, d + 1, pd);
      path.pop_back();
    }
  }
  void patch(const S& s, int k, int pd) { S c = s; patch_dfs(c, k, 0, pd); }

  // window DFS from s (state before X-move i), resync with Y at j in [jlo, jhi]
  // onX: path so far equals Y[i..i+d) (Y==X case) -> skip identity
  int D, jlo, jhi, i0; bool sameXY;
  void win_dfs(S& s, int d, bool onX, int pd) {
    if (nodes > budget) return;
    if (d > 0) { finish_check(s); if (PREFIX && !PEVAL_ALL && path.size() + PTAIL >= Y->size()) potcheck(s); }
    for (int j = max(jlo, 0); j <= min<int>(jhi, (int)Y->size() - 1); j++) {
      if (P0[j] != s.pos) continue;
      if (sameXY && onX && j == i0 + d) continue;
      replay(s, j, pd);
    }
    if (d >= D) return;
    vector<pair<int, int>> mv; pinned_moves(s, 3, false, mv); add_free(s, mv); std::shuffle(mv.begin(), mv.end(), rng);
    for (auto& [dl, q] : mv) {
      S s2 = s; int p = s.pos; apply_move(s2, abs(dl), q);
      M m{(uint8_t)q, DZU(s2.alt[q] - s2.alt[p]), (uint8_t)(dl != 0), (uint8_t)p, dl < 0 ? -dl : 0};
      bool on2 = onX && sameXY && i0 + d < (int)Y->size() && (*Y)[i0 + d] == m;
      path.push_back(m); nodes++;
      win_dfs(s2, d + 1, on2, pd);
      path.pop_back();
    }
  }
};

static vector<S> states_of(const vector<M>& X) {
  vector<S> st(X.size() + 1); S s = start_state(); st[0] = s;
  for (size_t i = 0; i < X.size(); i++) { stepM(s, X[i]); st[i + 1] = s; }
  return st;
}


// ---- idealised dance potential (after nrpa.cpp's dance_pot), knight may be in either group
static double dance_pot2(const S& s) {
  int a = s.alt[s.pos], up;
  int cm2 = 0, cp2 = 0;
  for (int i = 0; i < 64; i++) { if (s.alt[i] == a - 2) cm2++; else if (s.alt[i] == a + 2) cp2++; }
  if (cm2 >= cp2 && cm2 > 0) up = a; else if (cp2 > 0) up = a + 2; else return -1e9;
  int ah = s.alt[H8]; if (ah != up && ah != up - 2) return -1e9;
  int grp[64], cap[64]; bool alive[64], open_[64]; int nG[2] = {0, 0};
  for (int i = 0; i < 64; i++) {
    alive[i] = s.alt[i] == up || s.alt[i] == up - 2; grp[i] = s.alt[i] == up ? 0 : 1;
    if (alive[i]) nG[grp[i]]++;
    cap[i] = alive[i] ? 3 - s.vis[i] + (i == s.pos && grp[i] == 0) : 0;
  }
  cap[H8] = cap[A1] = 0;
  for (int i = 0; i < 64; i++) open_[i] = alive[i] && !alive[63 - i];
  if (alive[s.pos] && grp[s.pos] == 0) open_[s.pos] = true;  // the knight's own sit already happened logically
  double fut = 0; int g = 0;
  for (int step = 0; step < 200; step++) {
    int best = -1, bc = 0;
    if (step == 0 && alive[s.pos] && grp[s.pos] == 0 && cap[s.pos] > 0) best = s.pos;
    else {
      for (int i = 0; i < 64; i++) if (alive[i] && grp[i] == g && open_[i] && cap[i] > bc) { best = i; bc = cap[i]; }
      if (best < 0) for (int i = 0; i < 64; i++) if (alive[i] && grp[i] == g && cap[i] > bc) { best = i; bc = cap[i]; }
    }
    if (best < 0 || cap[best] <= 0) break;
    int n = nG[g], p = 63 - best;
    if (!open_[best]) {
      if (alive[p]) { if (grp[p] == g) n--; nG[grp[p]]--; alive[p] = false; cap[p] = 0; }
      open_[best] = true;
    }
    fut += 4.0 * n; cap[best]--; g ^= 1;
  }
  return s.T + fut;
}


// pot3: idealised two-group leapfrog from s. The knight's group (altitude a) and a partner group at a-2, a-1, a+1 or
// a+2 (the most populous) hold >= MINALIVE points and h8. The upper group sits first (d = 2 + gap, then d = 4 per sit);
// groups alternate; each sit takes a square of the sitting group with visits left (3 - vis, the knight's own square
// +1); a square's first sit expels its opposite from the groups. Greedy: squares whose opposite is already out first,
// then the most visits left. Adjacency, transitions (d = 3) and the final jump are ignored (optimistic).
static long long POTCALLS = 0, POTFULL = 0;
static const int PCB = 21; static uint64_t* PCK = nullptr; static float* PCV = nullptr;  // pot3 cache (direct mapped)
static double pot3_raw(const S& s, int* nsits);
static double pot3(const S& s, int* nsits) {
  POTCALLS++;
  if (nsits) return pot3_raw(s, nsits);
  int a = s.alt[s.pos]; int c[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 64; i++) { int d = s.alt[i] - a; if ((unsigned)(d + 2) <= 4u) c[d + 2]++; }
  int bc = max(max(c[0], c[1]), max(c[3], c[4]));
  if (c[2] + bc < MINALIVE) return -1e9;
  if (!PCK) { PCK = new uint64_t[1 << PCB](); PCV = new float[1 << PCB]; }
  uint64_t h = hashS(s) | 1; uint32_t i = (uint32_t)(h >> (64 - PCB));
  if (PCK[i] == h) return s.T + (double)PCV[i];
  double v = pot3_raw(s, nullptr);
  PCK[i] = h; PCV[i] = (float)(v < -1e8 ? -1e9 : v - s.T);
  return v;
}
// pot3: idealised two-group leapfrog from s. The knight's group (altitude a) and a partner group at a-2, a-1, a+1 or
// a+2 (the most populous) hold >= MINALIVE points and h8. The upper group sits first (d = 2 + gap, then d = 4 per sit);
// groups alternate; each sit takes a square of the sitting group with visits left (3 - vis, the knight's own square
// +1); a square's first sit expels its opposite from the groups. Greedy: squares whose opposite is already out first,
// then the most visits left. Adjacency, transitions (d = 3) and the final jump are ignored (optimistic).
static double pot3_raw(const S& s, int* nsits) {
  int a = s.alt[s.pos]; int c[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 64; i++) { int d = s.alt[i] - a; if (d >= -2 && d <= 2) c[d + 2]++; }
  int bk = -1, bc = 0; for (int k : {0, 1, 3, 4}) if (c[k] > bc) { bc = c[k]; bk = k; }
  if (bk < 0 || c[2] + bc < MINALIVE) return -1e9;
  int b = a + bk - 2, up = max(a, b), lo = min(a, b), gap = up - lo; POTFULL++;
  if (s.alt[H8] != up && s.alt[H8] != lo) return -1e9;
  int grp[64], cap[64]; bool alive[64], open_[64]; int nG[2] = {0, 0};
  int L[2][64], nl[2] = {0, 0};
  for (int i = 0; i < 64; i++) {
    alive[i] = s.alt[i] == up || s.alt[i] == lo; grp[i] = s.alt[i] == up ? 0 : 1;
    if (alive[i]) { nG[grp[i]]++; L[grp[i]][nl[grp[i]]++] = i; }
    cap[i] = alive[i] ? 3 - s.vis[i] + (i == s.pos ? 1 : 0) : 0;
    if (cap[i] < 0) cap[i] = 0;
  }
  cap[H8] = cap[A1] = 0;
  for (int i = 0; i < 64; i++) open_[i] = alive[i] && !alive[63 - i];
  bool knightUp = s.alt[s.pos] == up;
  if (!knightUp) cap[s.pos] = max(0, cap[s.pos] - 1);  // it must leave its square first (zero-wait jump up)
  double fut = 0; int g = 0, sits = 0;
  for (int step = 0; step < 200; step++) {
    int best = -1, bc2 = 0, bestU = -1, bcU = 0;
    if (step == 0 && knightUp && cap[s.pos] > 0) best = s.pos;
    else {
      for (int k = 0; k < nl[g]; k++) { int i = L[g][k]; if (!alive[i] || cap[i] <= 0) continue;
        if (open_[i]) { if (cap[i] > bc2) { best = i; bc2 = cap[i]; } } else if (cap[i] > bcU) { bestU = i; bcU = cap[i]; } }
      if (best < 0) best = bestU;
    }
    if (best < 0 || cap[best] <= 0) break;
    int n = nG[g], p = 63 - best;
    if (!open_[best]) {
      if (alive[p]) { if (grp[p] == g) n--; nG[grp[p]]--; alive[p] = false; cap[p] = 0; }
      open_[best] = true;
    }
    fut += (step == 0 ? 2 + gap : 4) * (double)n; cap[best]--; g ^= 1; sits++;
  }
  if (nsits) *nsits = sits;
  return s.T + fut;
}

// pot4: greedy dance rollouts from s (real moves: sits into the other two-group level, Warnsdorff-style choice:
// longest sink first, then continue the current dimer, then squares whose opposite is already out, most visits left,
// fewest onward options). Value = best h8 finish seen along the walk (a real tour value), -1e9 if none.
static int ROLL = 4;
static double pot4(const S& s0, std::mt19937_64& rg) {
  int a = s0.alt[s0.pos]; int c[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 64; i++) { int d = s0.alt[i] - a; if (d >= -2 && d <= 2) c[d + 2]++; }
  int bc = max(max(c[0], c[1]), max(c[3], c[4]));
  if (c[2] + bc < MINALIVE) return -1e9;
  double best = -1e9;
  vector<pair<int, int>> mv; mv.reserve(32);
  for (int r = 0; r < ROLL; r++) {
    S s = s0; int prev = -1;
    for (int step = 0; step < 120; step++) {
      int p = s.pos; int ap = s.alt[p];
      // finishing now
      if (TYP[p][H8] >= 0) { int t = TYP[p][H8], diff = s.alt[H8] - ap;
        if (diff == 0) { if (t == 0 && s.T > best) best = s.T; }
        else { int n = -1; for (int dz : {-2, -1, 0, 1, 2}) { if (!legal_dz(t, dz)) continue; int d = dz - diff; if (d < 0) continue;
          if (d > 0 && n < 0) n = group_n(s, p); double T = s.T + (double)d * (d > 0 ? n : 0); if (T > best) best = T; } } }
      pinned_moves(s, 3, false, mv);
      int bq = -1, bd = 0; double bsc = -1e18;
      for (auto& [d, q] : mv) {
        if (d <= 0) continue;
        int aq = s.alt[q]; if (aq < ap - d + 1 - 2 || aq > ap - d + 2) continue;  // lands within 2 above the sunk group
        // onward options from q (rough): neighbours with visits left at altitude aq-2..aq+2 other than the sunk group
        int opt = 0; for (int k = 0; k < NBN[q]; k++) { int v = NBQ[q][k]; if (v != H8 && s.vis[v] < 3 && v != p) opt++; }
        double sc = d * 1000.0 + (q == prev ? 500.0 : 0) + (s.alt[63 - q] != aq ? 200.0 : 0) + (3 - s.vis[q]) * 50.0 - opt * 10.0 + (double)(rg() % 64) * 0.5;
        if (sc > bsc) { bsc = sc; bq = q; bd = d; }
      }
      if (bq < 0) break;
      prev = p; apply_move(s, bd, bq);
    }
  }
  return best;
}

// ---- template dance (POTMODE 1): a reference tour's dance replayed move by move (pinned: a sit's sink is the template
// jump's dz minus the altitude difference; zero-wait moves must be legal as they are), with two repairs: insert an extra
// back-and-forth (y -> x -> y) after a sit x -> y when visits allow (uses freed visits), or skip a template pair that
// leaves the current square and comes back (too few visits). Small beam (TW per template index); value = best h8 finish.
struct TMove { uint8_t q; int8_t dz; bool sit; };
struct TPLT { int start; vector<TMove> mv; vector<array<uint8_t, 64>> need; };
static vector<TPLT> TPL;
static int TW = 6;
static void add_template(const vector<M>& X, int cut) {
  S s = start_state(); for (int i = 0; i < cut; i++) stepM(s, X[i]);
  TPLT t; t.start = s.pos;
  for (int i = cut; i < (int)X.size(); i++) { long long T0 = s.T; stepM(s, X[i]); t.mv.push_back({X[i].q, X[i].dz, s.T > T0}); }
  int L = (int)t.mv.size(); t.need.assign(L + 3, {});
  for (int k = L - 1; k >= 0; k--) { t.need[k] = t.need[k + 1]; if (t.mv[k].q != H8) t.need[k][t.mv[k].q]++; }
  TPL.push_back(t);
}
static inline bool tstep(S& s, const TMove& m) {
  int p = s.pos, q = m.q, t = TYP[p][q]; if (t < 0) return false;
  if (q != H8 && s.vis[q] >= 3) return false;
  int a = s.alt[p], diff = s.alt[q] - a;
  if (!m.sit) { if (!legal_dz(t, diff)) return false; apply_move(s, 0, q); return true; }
  if (s.alt[q] == a) return false;  // same group: a free wait
  int delta = m.dz - diff; if (delta <= 0) return false;
  apply_move(s, delta, q); return true;
}
static inline bool sit_into(S& s, int q) {  // largest legal sink > 0 from s.pos into q
  int p = s.pos, t = TYP[p][q]; if (t < 0) return false;
  if (q != H8 && s.vis[q] >= 3) return false;
  int a = s.alt[p]; if (s.alt[q] == a) return false;
  int diff = s.alt[q] - a, bd = -1;
  if (t == 0) bd = -diff; else if (t == 1) bd = 2 - diff; else bd = 1 - diff;
  if (bd <= 0) return false;
  apply_move(s, bd, q); return true;
}
static long long FLOOR_W = 0;
static inline int floor_of_state(const S& s) {
  int lo = s.alt[0];
  for (int k = 1; k < 64; k++) if (s.alt[k] < lo) lo = s.alt[k];
  return -lo / HS;
}
static inline long long finish_T(const S& s, int* dzOut = nullptr, int* fOut = nullptr) {
  int p = s.pos; if (TYP[p][H8] < 0) return -1;
  int t = TYP[p][H8], diff = s.alt[H8] - s.alt[p]; long long best = -1, bestSc = -1; int bestF = 0;
  if (diff == 0) { if (t == 0) { if (dzOut) *dzOut = 0; if (fOut) *fOut = floor_of_state(s); return s.T; } return -1; }
  int n = group_n(s, p);
  int lo0 = s.alt[0]; for (int k = 1; k < 64; k++) if (s.alt[k] < lo0) lo0 = s.alt[k];
  for (int dz : {-2, -1, 0, 1, 2}) {
    if (!legal_dz(t, dz)) continue;
    int d = dz - diff; if (d < 0) continue;
    long long T = s.T + (long long)d * (d > 0 ? n : 0);
    int lo = lo0; if (d > 0 && s.alt[p] - d < lo) lo = s.alt[p] - d;
    int F = -lo / HS;
    long long sc = T + FLOOR_W * F;
    if (sc > bestSc) { bestSc = sc; best = T; bestF = F; if (dzOut) *dzOut = dz; }
  }
  if (fOut) *fOut = bestF;
  return best;
}
static double tdance(const S& s0, vector<M>* outMv = nullptr) {
  double best = -1e9;
  struct Cand { S s; int prev; vector<M> mv; bool pure; };
  for (auto& tp : TPL) {
    if (s0.pos != tp.start) continue;
    int L = (int)tp.mv.size();
    vector<vector<Cand>> bucket(L + 3);
    bucket[0].push_back({s0, -1, {}, true});
    auto rec = [&](const Cand& c) {
      int dz = 0, finF = 0; long long f = finish_T(c.s, &dz, &finF);
      if (f >= 0) {
        double sc = (double)f + (double)FLOOR_W * finF;
        if (sc > best) { best = sc; if (outMv) { *outMv = c.mv; outMv->push_back({(uint8_t)H8, (int8_t)dz}); } }
      }
    };
    for (int k = 0; k <= L; k++) {
      auto& cur = bucket[k]; if (cur.empty()) continue;
      // closure under inserts (y -> x -> y)
      for (size_t i = 0; i < cur.size() && cur.size() < 64; i++) {
        if (cur[i].prev < 0) continue;
        Cand c = cur[i]; int x = c.prev, y = c.s.pos;
        if (!sit_into(c.s, x)) continue; c.mv.push_back({(uint8_t)x, (int8_t)(c.s.alt[x] - 0)});
        if (!sit_into(c.s, y)) continue; c.mv.push_back({(uint8_t)y, 0});
        c.prev = x; c.pure = false; cur.push_back(std::move(c));
      }
      if ((int)cur.size() > TW) {
        const auto& nd = tp.need[k];
        auto sc = [&](const Cand& c) { int def = 0; for (int q = 0; q < 64; q++) { int av = 3 - c.s.vis[q]; if (nd[q] > av) def += nd[q] - av; } return (double)c.s.T - 70.0 * def; };
        vector<pair<double, int>> o; for (int i = 0; i < (int)cur.size(); i++) o.push_back({-sc(cur[i]), i});
        std::partial_sort(o.begin(), o.begin() + TW, o.end());
        vector<Cand> keep; bool hasPure = false; for (int i = 0; i < TW; i++) { if (cur[o[i].second].pure) hasPure = true; keep.push_back(std::move(cur[o[i].second])); }
        if (!hasPure) for (int i = TW; i < (int)o.size(); i++) if (cur[o[i].second].pure) { keep.push_back(std::move(cur[o[i].second])); break; }
        cur.swap(keep);
      }
      for (auto& c : cur) {
        rec(c);
        if (k >= L) continue;
        const TMove& m = tp.mv[k];
        if (m.q == H8) continue;
        { Cand d = c; int p = d.s.pos; if (tstep(d.s, m)) { d.mv.push_back({m.q, m.dz}); d.prev = m.sit ? p : -1; bucket[k + 1].push_back(std::move(d)); } }
        if (k + 1 < L && tp.mv[k + 1].q == c.s.pos) { Cand d = c; d.pure = false; bucket[k + 2].push_back(std::move(d)); }  // skip a there-and-back pair
      }
      vector<Cand>().swap(cur);
    }
  }
  return best;
}
static uint64_t* TCK = nullptr; static float* TCV = nullptr;
static double potT(const S& s) {
  int a = s.alt[s.pos]; int c[5] = {0, 0, 0, 0, 0};
  for (int i = 0; i < 64; i++) { int d = s.alt[i] - a; if ((unsigned)(d + 2) <= 4u) c[d + 2]++; }
  int bc = max(max(c[0], c[1]), max(c[3], c[4]));
  if (c[2] + bc < MINALIVE) return -1e9;
  bool ok = false; for (auto& tp : TPL) if (s.pos == tp.start) ok = true;
  if (!ok) return -1e9;
  if (!TCK) { TCK = new uint64_t[1 << PCB](); TCV = new float[1 << PCB]; }
  uint64_t h = hashS(s) | 1; uint32_t i = (uint32_t)(h >> (64 - PCB));
  if (TCK[i] == h) return TCV[i] < -1e8 ? -1e9 : s.T + (double)TCV[i];
  POTFULL++;
  double v = tdance(s);
  TCK[i] = h; TCV[i] = (float)(v < -1e8 ? -1e9 : v - s.T);
  return v;
}
// full tour from a prefix whose last state is the best template-dance start
static vector<M> realizeT(const vector<M>& X, long long* Tout) {
  int a = -1; scoreV(X, &a); if (a < 0) a = (int)X.size();
  vector<M> pre(X.begin(), X.begin() + a); S s = start_state(); for (auto& m : pre) stepM(s, m);
  vector<M> mv; double v = tdance(s, &mv); if (v < -1e8) { *Tout = -1; return {}; }
  // re-derive dz of every dance move from a replay (inserted moves carry placeholders): sits use the largest sink,
  // template moves their own dz
  vector<M> out = pre; S z = s;
  for (size_t i = 0; i + 1 < mv.size(); i++) {
    int p = z.pos, q = mv[i].q; long long T0 = z.T; S z2 = z; M m = mv[i];
    if (stepM(z2, m) && !(z2.T == T0 && false)) { z = z2; out.push_back(m); continue; }
    sit_into(z, q); out.push_back({(uint8_t)q, (int8_t)(z.alt[q] - z.alt[p])}); (void)T0;
  }
  out.push_back(mv.back());
  *Tout = score_tour(out); return out;
}
struct BNode { S s; int par; M m; double h; };
// beam search from s (path = moves leading to s); records finishes into SR via finish_check
static void beam_tail(Search& SR, const S& s0, int W, double noise, int maxDepth = 200) {
  struct Rec { int par; M m; };
  vector<vector<Rec>> layers; vector<BNode> curL{{s0, -1, {0, 0}, 0}}, nxt;
  size_t base = SR.path.size();
  vector<pair<int, int>> mv; std::unordered_set<uint64_t> seen;
  auto rebuild = [&](int L, int idx) {  // set SR.path = base + moves to node idx of layer L
    vector<M> tail; for (int l = L; l >= 1; l--) { tail.push_back(layers[l - 1][idx].m); idx = layers[l - 1][idx].par; }
    SR.path.resize(base); for (int k = (int)tail.size() - 1; k >= 0; k--) SR.path.push_back(tail[k]);
  };
  for (int depth = 0; depth < maxDepth && !curL.empty(); depth++) {
    // finishes from this layer
    for (size_t k = 0; k < curL.size(); k++) {
      const S& s = curL[k].s;
      if (TYP[s.pos][H8] < 0) continue;
      long long before = SR.bestT; rebuild(depth, (int)k);
      SR.finish_check(s); (void)before;
    }
    nxt.clear(); seen.clear();
    for (size_t k = 0; k < curL.size(); k++) {
      const S& s = curL[k].s; pinned_moves(s, 3, false, mv);
      for (auto& [d, q] : mv) {
        BNode b; b.s = s; int p = s.pos; apply_move(b.s, d, q);
        uint64_t h = hashS(b.s); if (!seen.insert(h).second) continue;
        b.par = (int)k; b.m = {(uint8_t)q, (int8_t)(b.s.alt[q] - b.s.alt[p])};
        b.h = dance_pot2(b.s) + noise * U();
        if (b.h < -1e8) continue;
        nxt.push_back(b);
      }
    }
    if ((int)nxt.size() > W) { std::nth_element(nxt.begin(), nxt.begin() + W, nxt.end(), [](const BNode& x, const BNode& y) { return x.h > y.h; }); nxt.resize(W); }
    vector<Rec> lay; lay.reserve(nxt.size()); for (auto& b : nxt) lay.push_back({b.par, b.m});
    layers.push_back(std::move(lay)); curL.swap(nxt);
  }
  SR.path.resize(base);
}


// realize: beam over the dance from s0 (moves = sits, or zero-wait jumps if ZW), ranked by T + pot3 (+ noise);
// returns the best h8 finish found (moves appended to pre)
static long long beam_real(const vector<M>& pre, const S& s0, int W, double noise, bool ZW, vector<M>& out) {
  struct Rec { int par; M m; };
  int mal = MINALIVE; MINALIVE = 1;
  vector<vector<Rec>> layers; vector<BNode> curL{{s0, -1, {0, 0}, 0}}, nxt;
  vector<pair<int, int>> mv; std::unordered_set<uint64_t> seen;
  long long bestT = -1; int bestL = -1, bestI = -1; M bestFin{0, 0};
  for (int depth = 0; depth < 120 && !curL.empty(); depth++) {
    nxt.clear(); seen.clear();
    for (size_t k = 0; k < curL.size(); k++) {
      const S& s = curL[k].s; int p = s.pos;
      if (TYP[p][H8] >= 0) {  // finishes
        int t = TYP[p][H8], a = s.alt[p];
        if (s.alt[H8] == a) { if (t == 0 && s.T > bestT) { bestT = s.T; bestL = depth; bestI = (int)k; bestFin = {(uint8_t)H8, 0}; } }
        else { int diff = s.alt[H8] - a; int n = group_n(s, p);
          for (int dz : {-2, -1, 0, 1, 2}) { if (!legal_dz(t, dz)) continue; int d = dz - diff; if (d < 0) continue;
            long long T = s.T + (long long)d * (d > 0 ? n : 0); if (T > bestT) { bestT = T; bestL = depth; bestI = (int)k; bestFin = {(uint8_t)H8, (int8_t)dz}; } } }
      }
      pinned_moves(s, 3, false, mv);
      for (auto& [d, q] : mv) {
        if (d == 0 && !ZW) continue;
        BNode b; b.s = s; apply_move(b.s, d, q);
        uint64_t h = hashS(b.s); if (!seen.insert(h).second) continue;
        b.par = (int)k; b.m = {(uint8_t)q, (int8_t)(b.s.alt[q] - b.s.alt[p])};
        double v = pot3(b.s); if (v < -1e8) v = b.s.T;  // no two-group structure left: T only
        b.h = v + noise * U();
        nxt.push_back(b);
      }
    }
    if ((int)nxt.size() > W) { std::nth_element(nxt.begin(), nxt.begin() + W, nxt.end(), [](const BNode& x, const BNode& y) { return x.h > y.h; }); nxt.resize(W); }
    vector<Rec> lay; lay.reserve(nxt.size()); for (auto& b : nxt) lay.push_back({b.par, b.m});
    layers.push_back(std::move(lay)); curL.swap(nxt);
  }
  MINALIVE = mal;
  if (bestT < 0) return -1;
  vector<M> tail; int idx = bestI; for (int l = bestL; l >= 1; l--) { tail.push_back(layers[l - 1][idx].m); idx = layers[l - 1][idx].par; }
  out = pre; for (int k = (int)tail.size() - 1; k >= 0; k--) out.push_back(tail[k]); out.push_back(bestFin);
  return bestT;
}
static void dbg_fail(const vector<M>& X) {
  S z = start_state();
  for (size_t k = 0; k < X.size(); k++) { S z2 = z; if (!stepM(z2, X[k])) { printf("  fail at %zu: %s->%s dz %d fd %d altdiff %d vis %d samegrp %d\n", k, nm(z.pos).c_str(), nm(X[k].q).c_str(), X[k].dz, X[k].fd, z.alt[X[k].q]-z.alt[z.pos], z.vis[X[k].q], z.alt[X[k].q]==z.alt[z.pos]); return; } z = z2; }
  printf("  final pos %s T %d\n", nm(z.pos).c_str(), z.T);
}
struct Elite { long long T; vector<M> X; };


// ---- families: diversity penalty. A sit (wait >= SITMIN) leaving a square of a rule's mask at move index in
// [from, to) costs PEN. --forbid/--ffrom make rule 0 (to = inf); --rule "a1,b2:FROM:TO" adds more rules.
struct Rule { uint64_t m; int lo, hi; };
static vector<Rule> RULES; static uint64_t FMASK = 0; static int SITMIN = 40, FFROM = 0; static double PEN = 0;
static uint64_t parse_sqs(const string& v) { uint64_t m = 0; for (size_t k = 0; k + 1 < v.size(); k += 3) m |= 1ULL << ((v[k] - 'a') + 8 * (v[k + 1] - '1')); return m; }
static int fcount(const vector<M>& X) {
  if (RULES.empty()) return 0;
  S s = start_state(); int c = 0;
  for (size_t i = 0; i < X.size(); i++) { int p = s.pos; long long T0 = s.T; if (!stepM(s, X[i])) return 999;
    if (s.T - T0 >= SITMIN) for (auto& r : RULES) if ((int)i >= r.lo && (int)i < r.hi && (r.m >> p & 1)) c++; }
  return c;
}
static inline double EFF(long long T, const vector<M>& X) { return (double)T - PEN * fcount(X); }
int main(int argc, char** argv) {
  init_board();
  for (int i = 0; i < 64; i++) for (int j = 0; j < 64; j++) TYP[i][j] = -1;
  for (int i = 0; i < 64; i++) for (int k = 0; k < NBN[i]; k++) TYP[i][NBQ[i][k]] = NBT[i][k];
  vector<string> files; double TIME = 60, T0 = 30, T1 = 1; string out = "best_lns.txt"; uint64_t seed = 1; string startf;
  int GK0 = -1, GK1 = -1; vector<string> tplf; vector<int> tplc;
  long long BUDGET = 200000, ITERS = 0; int PDMAX = 3, RMAX = 6, WIDE = 0; double P9 = 0; int DMAX = 5, XOVER = 1, FLO = 20, FHI = 70; double FOCP = 0;
  for (int a = 1; a < argc; a++) {
    string s = argv[a];
    if (s == "--tours") { while (a + 1 < argc && argv[a + 1][0] != '-') files.push_back(argv[++a]); }
    else if (s == "--time") TIME = atof(argv[++a]);
    else if (s == "--iters") ITERS = atoll(argv[++a]);
    else if (s == "--pdmax") PDMAX = atoi(argv[++a]);
    else if (s == "--free") FREEMAX = atoi(argv[++a]);
    else if (s == "--frac") { FRACK = atoi(argv[++a]); if (HS == 1 && FRACK) { printf("--frac needs a build with -DHS=720720\n"); return 1; } }
    else if (s == "--fracu") FRACU = atoi(argv[++a]);
    else if (s == "--fmerge") FMERGE = atoi(argv[++a]);
    else if (s == "--fmergemax") FMERGEMAX = atoi(argv[++a]);
    else if (s == "--rule" && a + 1 < argc && !strchr(argv[a + 1], ':')) { string r = argv[++a]; RULE = r == "gt" ? 1 : r == "ceil" ? 2 : r == "old" ? 0 : -1; if (RULE < 0) { printf("bad --rule\n"); return 1; } }  // probe rule; SQUARES:LO:HI = a penalty rule (below)
    else if (s == "--rmax") RMAX = atoi(argv[++a]);
    else if (s == "--wide") WIDE = atoi(argv[++a]);
    else if (s == "--skel") SKELP = atof(argv[++a]);
    else if (s == "--reroute") P9 = atof(argv[++a]);
    else if (s == "--t0") T0 = atof(argv[++a]);
    else if (s == "--t1") T1 = atof(argv[++a]);
    else if (s == "--out") out = argv[++a];
    else if (s == "--start") startf = argv[++a];  // lns84 r6: start tour (others are donors only)
    else if (s == "--seed") seed = atoll(argv[++a]);
    else if (s == "--budget") BUDGET = atoll(argv[++a]);
    else if (s == "--dmax") DMAX = atoi(argv[++a]);
    else if (s == "--xover") XOVER = atoi(argv[++a]);
    else if (s == "--graft") { GK0 = atoi(argv[++a]); GK1 = atoi(argv[++a]); }
    else if (s == "--forbid") FMASK = parse_sqs(argv[++a]);
    else if (s == "--rule") { string v = argv[++a]; size_t c1 = v.find(':'), c2 = v.find(':', c1 + 1);
      RULES.push_back({parse_sqs(v.substr(0, c1)), atoi(v.substr(c1 + 1, c2 - c1 - 1).c_str()), atoi(v.substr(c2 + 1).c_str())}); }
    else if (s == "--pen") PEN = atof(argv[++a]);
    else if (s == "--sitmin") SITMIN = atoi(argv[++a]);
    else if (s == "--ffrom") FFROM = atoi(argv[++a]);
    else if (s == "--prefix") PREFIX = true;
    else if (s == "--peval-all") PEVAL_ALL = true;
    else if (s == "--template") { tplf.push_back(argv[++a]); tplc.push_back(atoi(argv[++a])); POTMODE = 1; }
    else if (s == "--tw") TW = atoi(argv[++a]);
    else if (s == "--ptail") PTAIL = atoi(argv[++a]);
    else if (s == "--minalive") MINALIVE = atoi(argv[++a]);
    else if (s == "--floor-w") FLOOR_W = atoll(argv[++a]);
    else if (s == "--focus") { FLO = atoi(argv[++a]); FHI = atoi(argv[++a]); FOCP = atof(argv[++a]); }
  }
  if (FMASK) RULES.push_back({FMASK, FFROM, 1 << 20});
  if (HS > 1 && (PREFIX || POTMODE || getenv("GOEXP") || getenv("RELINK") || getenv("REALIZE") || getenv("BEAMTEST") || getenv("TDTEST") || getenv("POT4TEST"))) {
    printf("HS build: only the whole-tour SA is converted to fractional heights (no --prefix/--template/env modes)\n"); return 1; }
  if (HS > 1) printf("fractional heights: 1/%d units; --frac %d (free waits up to %d units)\n", HS, FRACK, FRACU);
  for (auto& r : RULES) printf("rule mask %016llx moves [%d,%d)\n", (unsigned long long)r.m, r.lo, r.hi);
  rng.seed(seed);
  for (size_t k = 0; k < tplf.size(); k++) { std::ifstream in(tplf[k]); string l; while (getline(in, l)) if (l.find('(') != string::npos) {
      long long T; auto X = parse_tour(l, &T); int cut = tplc[k];
      if (cut < 0) {  // auto: earliest cut from which this tour's own dance template reproduces it
        auto st = states_of(X); int found = -1;
        long long savedFW = FLOOR_W; FLOOR_W = 0;
        for (int c = 40; c < (int)X.size() - 4 && found < 0; c++) {
          if (pot3(st[c]) < -1e8) continue;  // not merged yet (MINALIVE points in two adjacent levels, h8 among them)
          size_t n0 = TPL.size(); add_template(X, c); double v = tdance(st[c]); TPL.resize(n0); if ((long long)v == T) found = c; }
        FLOOR_W = savedFW;
        cut = found;
      }
      if (cut >= 0) { add_template(X, cut); printf("template %s: cut %d, %zu moves, T %lld\n", tplf[k].c_str(), cut, TPL.back().mv.size(), T); } else printf("template %s: no cut reproduces it\n", tplf[k].c_str());
      break; } }
  vector<Elite> recs;
  for (auto& f : files) {
    std::ifstream in(f); string l; int cnt = 0;
    while (getline(in, l)) if (l.find('(') != string::npos) {
      long long T; auto X = parse_tour(l, &T);
      long long T2 = score_full(X);
      if (cnt++ < 3) printf("%s: %zu moves, %lld minutes (replay %lld)\n", f.c_str(), X.size(), T, T2);
      if (T2 > 0 || (getenv("GOEXP") && X.size() > 0)) recs.push_back({T2 > 0 ? T2 : 0, X});
      if (cnt >= (getenv("GOEXP") ? 400 : 12)) break;
    }
  }
  std::sort(recs.begin(), recs.end(), [](const Elite& a, const Elite& b) { return a.T > b.T; });
  auto t0 = std::chrono::steady_clock::now();
  auto el = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  long long itg = 0;
  Elite gbest = recs[0];
  if (!startf.empty()) {  // lns84 r6: start from this tour even if a donor scores higher
    std::ifstream in(startf); string l; bool got = false;
    while (getline(in, l)) if (l.find('(') != string::npos) { long long T; auto X = parse_tour(l, &T); long long T2 = score_full(X);
      if (T2 > 0) { gbest = {T2, X}; got = true; printf("start %s: %zu moves, %lld minutes\n", startf.c_str(), X.size(), T2); } break; }
    if (!got) { printf("bad --start\n"); return 1; }
  }
  long long fbestT = -1;
  auto save = [&](const Elite& e, const char* why) {
    long long T; string s = fmt_tour(e.X, &T);
    int fc = fcount(e.X);
    if (fc == 0 && T > fbestT) { fbestT = T; string ff = out + ".feas_best.txt"; FILE* g = fopen(ff.c_str(), "w"); fprintf(g, "%lld\n%s\n", T, s.c_str()); fclose(g); printf("  feasible best %lld\n", T); }
    printf("  eff %.0f forbidden sits %d\n", EFF(T, e.X), fc);
    FILE* f = fopen(out.c_str(), "w"); fprintf(f, "%lld\n%s\n", PREFIX ? e.T : T, s.c_str()); fclose(f);
    if (PREFIX && POTMODE == 1) { long long TF; auto Fv = realizeT(e.X, &TF);
      if (TF > 0) {
        S z = start_state(); for (auto& m : Fv) stepM(z, m); int fl = floor_of_state(z);
        bool ok = nec_ok(Fv);
        long long T2; string s2 = fmt_tour(Fv, &T2);
        string ff = out + ".full.txt"; FILE* g = fopen(ff.c_str(), "w"); fprintf(g, "%lld\n%s\n", TF, s2.c_str()); fclose(g);
        if (ok && fl >= 183) {
          string ffl = out + ".F" + std::to_string(fl) + ".txt"; FILE* g2 = fopen(ffl.c_str(), "w"); fprintf(g2, "%lld\n%s\n", TF, s2.c_str()); fclose(g2);
          printf("  *** FLOOR RECORD F=%d T=%lld -> %s ***\n", fl, TF, ffl.c_str());
        }
        if (ok && TF > 9499) {
          string ffr = out + ".REC" + std::to_string(TF) + ".txt"; FILE* g3 = fopen(ffr.c_str(), "w"); fprintf(g3, "%lld\n%s\n", TF, s2.c_str()); fclose(g3);
          printf("  *** NEW RECORD T=%lld F=%d -> %s ***\n", TF, fl, ffr.c_str());
        }
        printf("  realized full tour T=%lld F=%d rule_ok=%d\n", TF, fl, (int)ok);
      } else printf("  realized full tour %lld\n", TF);
    }
    printf("[%.0fs it %lld] NEW BEST %lld (%s) len %zu prefixT %lld\n", el(), itg, e.T, why, e.X.size(), T); fflush(stdout);
  };
  auto chkfeas = [&](const Elite& e) {
    if (e.T <= fbestT || fcount(e.X) != 0) return;
    long long T; string s = fmt_tour(e.X, &T); fbestT = T;
    string ff = out + ".feas_best.txt"; FILE* g = fopen(ff.c_str(), "w"); fprintf(g, "%lld\n%s\n", T, s.c_str()); fclose(g);
    printf("  [it %lld] feasible best %lld\n", itg, T); fflush(stdout);
  };
  vector<Elite> elite = recs;  // pool
  auto add_elite = [&](const Elite& e) {
    for (auto& x : elite) if (x.T == e.T && x.X.size() == e.X.size() && std::equal(x.X.begin(), x.X.end(), e.X.begin())) return;
    elite.push_back(e);
    std::sort(elite.begin(), elite.end(), [](const Elite& a, const Elite& b) { return a.T > b.T; });
    if (elite.size() > 40) elite.resize(40);
  };

  // ---- crossovers: prefix of A (k moves) + small DFS + resync anywhere in B
  if (GK0 >= 0) {  // dlns2 graft: donor prefix + resync into the start tour; SA starts from the best child
    Elite best{-1, {}}; const vector<M>& B = gbest.X;
    for (size_t a = 0; a < recs.size(); a++) {
      const vector<M>& A = recs[a].X;
      if (A.size() == B.size() && std::equal(A.begin(), A.end(), B.begin())) continue;
      size_t div = 0; while (div < A.size() && div < B.size() && A[div] == B[div]) div++;
      auto stA = states_of(A);
      Search S1; S1.setY(B); S1.X = &B; S1.budget = 2000000;
      long long bt = -1; vector<M> bs; int bk = -1;
      int k0 = max<int>(GK0, (int)div + 4), k1 = min<int>(GK1, (int)A.size() - 2);
      for (int k = k0; k <= k1; k++) {
        S1.path.assign(A.begin(), A.begin() + k);
        S1.bestT = -1; S1.best.clear(); S1.nodes = 0; S1.memo.clear();
        S1.D = 2; S1.jlo = 1; S1.jhi = (int)B.size() - 1; S1.i0 = -100; S1.sameXY = false; S1.PD = 2;
        S st = stA[k]; S1.win_dfs(st, 0, false, 1);
        if (S1.bestT > bt && score_full(S1.best) == S1.bestT) { bt = S1.bestT; bs = S1.best; bk = k; }
      }
      printf("graft donor %lld (div %zu, k %d-%d) into %lld: best %lld at k %d\n", recs[a].T, div, k0, k1, gbest.T, bt, bk); fflush(stdout);
      if (bt > best.T) best = {bt, bs};
    }
    if (best.T < 0) { printf("graft: no child\n"); return 2; }
    mark_keys(best.X);
    gbest = best; elite.clear(); elite.push_back(best);
    save(gbest, "graft child");
  }
  if (XOVER) {
    for (size_t a = 0; a < recs.size(); a++) for (size_t b = 0; b < recs.size(); b++) {
      auto stA = states_of(recs[a].X);
      Search S1; S1.setY(recs[b].X); S1.X = &recs[b].X; S1.budget = 2000000;
      long long bt = -1; vector<M> bs;
      for (size_t k = 1; k < recs[a].X.size(); k++) {
        S1.path.assign(recs[a].X.begin(), recs[a].X.begin() + k);
        S1.bestT = -1; S1.best.clear(); S1.nodes = 0; S1.memo.clear();
        S1.D = 2; S1.jlo = 1; S1.jhi = (int)recs[b].X.size() - 1; S1.i0 = -100; S1.sameXY = false; S1.PD = 2;
        S st = stA[k]; S1.win_dfs(st, 0, false, 1);
        if (S1.bestT > bt) { bt = S1.bestT; bs = S1.best; }
      }
      printf("xover %lld x %lld: best %lld\n", recs[a].T, recs[b].T, bt); fflush(stdout);
      if (bt > 0) { Elite e{bt, bs}; if (score_full(bs) != bt) printf("  MISMATCH %lld\n", score_full(bs)); else { add_elite(e); if (bt > gbest.T) { gbest = e; save(gbest, "xover"); } } }
    }
  }

  if (getenv("RELINK")) {  // beam from the start tour's state at move A that tries to rejoin its trajectory later
    // (literal replay of the rest from any move where the knight stands where the tour stood), scored by the template
    // dance (exact). Heuristic: stay close to the tour's state at the aligned move, few protected visits, high T.
    int A = atoi(getenv("RELINK")); int W = getenv("RW") ? atoi(getenv("RW")) : 20000; int DEP = getenv("RDEPTH") ? atoi(getenv("RDEPTH")) : 40;
    double RPC = getenv("RPC") ? atof(getenv("RPC")) : 20; uint64_t PM = getenv("RPROT") ? parse_sqs(getenv("RPROT")) : 0;
    double MU = getenv("RMU") ? atof(getenv("RMU")) : 10; double NZ = getenv("RNZ") ? atof(getenv("RNZ")) : 2;
    const vector<M>& X = gbest.X; auto st = states_of(X); int N = (int)X.size();
    int dstart = -1; { int a2 = -1; scoreV(X, &a2); dstart = a2; }  // prefix end (template start) of X
    printf("RELINK from move %d, prefix end %d, V %lld, W %d depth %d\n", A, dstart, gbest.T, W, DEP); fflush(stdout);
    struct RN { S s; int par; M m; int prot; double h; };
    vector<vector<RN>> L; L.push_back({{st[A], -1, {0, 0}, 0, 0}});
    long long bestV = gbest.T; vector<M> bestX; long long tries = 0;
    vector<pair<int, int>> mv; std::unordered_set<uint64_t> seen;
    auto pathOf = [&](int l, int k) { vector<M> p; while (l > 0) { p.push_back(L[l][k].m); k = L[l][k].par; l--; } std::reverse(p.begin(), p.end()); return p; };
    for (int d = 1; d <= DEP; d++) {
      vector<RN> nx; seen.clear();
      auto& cur = L.back();
      for (int k = 0; k < (int)cur.size(); k++) {
        pinned_moves(cur[k].s, 3, false, mv);
        for (auto& [dl, q] : mv) {
          RN c; c.s = cur[k].s; int p = c.s.pos; apply_move(c.s, dl, q);
          uint64_t h = hashS(c.s); if (!seen.insert(h).second) continue;
          c.par = k; c.m = {(uint8_t)q, (int8_t)(c.s.alt[q] - c.s.alt[p]), (uint8_t)(dl > 0), (uint8_t)p}; c.prot = cur[k].prot + (int)((PM >> q) & 1);
          // distance to the tour's states around the aligned move
          double bd = 1e18; int j0 = max(A + 1, A + d - 15), j1 = min(dstart, A + d + 15);
          for (int j = j0; j <= j1; j++) { const S& t = st[j]; int dist = 0;
            for (int i = 0; i < 64; i++) { int z = c.s.alt[i] - t.alt[i]; dist += z < 0 ? -z : z; int v = (int)c.s.vis[i] - (int)t.vis[i]; if (v > 0) dist += 2 * v; }
            if (c.s.pos != t.pos) dist += 3; double sc = dist - (double)(c.s.T - t.T) / MU; if (sc < bd) bd = sc; }
          c.h = -bd - RPC * c.prot + NZ * U();
          nx.push_back(c);
        }
      }
      if ((int)nx.size() > W) { std::nth_element(nx.begin(), nx.begin() + W, nx.end(), [](const RN& x, const RN& y) { return x.h > y.h; }); nx.resize(W); }
      L.push_back(std::move(nx));
      // resync: literal replay of X from every move j where the tour stood on the knight's square
      auto& lay = L.back(); int found = 0;
      for (int k = 0; k < (int)lay.size(); k++) {
        const S& z = lay[k].s;
        for (int j = max(A + 1, A + d - 15); j <= min(dstart, A + d + 15); j++) {
          if (st[j].pos != z.pos) continue;
          S y = z; bool ok = true; int jj = j;
          for (; jj < dstart; jj++) { if (!stepM(y, X[jj])) { ok = false; break; } }
          tries++;
          if (!ok) continue;
          double v = potT(y); if (v < -1e8) continue; found++;
          if ((long long)v > bestV) {
            vector<M> P(X.begin(), X.begin() + A); auto pp = pathOf((int)L.size() - 1, k); P.insert(P.end(), pp.begin(), pp.end()); P.insert(P.end(), X.begin() + j, X.begin() + dstart);
            long long TF; auto F = realizeT(P, &TF);
            if (TF > bestV) { bestV = TF; bestX = F;
              long long T2; string s2 = fmt_tour(F, &T2); string ff = out + ".full.txt"; FILE* g = fopen(ff.c_str(), "w"); fprintf(g, "%lld\n%s\n", TF, s2.c_str()); fclose(g);
              printf("[%.0fs] RELINK NEW BEST %lld (depth %d, rejoin at %d, prot %d)\n  realized full tour %lld\n", el(), TF, d, j, lay[k].prot, TF); fflush(stdout); }
          }
        }
      }
      double hb = -1e18; int pb = 0; for (auto& r : lay) if (r.h > hb) { hb = r.h; pb = r.prot; }
      printf("[%.0fs] depth %d layer %zu best h %.1f (prot %d) rejoins %d tries %lld best %lld\n", el(), d, lay.size(), hb, pb, found, tries, bestV); fflush(stdout);
    }
    return 0;
  }
  if (getenv("GOEXP")) {  // Go-Explore around the start tours' prefixes, scored by the template dance (exact)
    double GT = TIME; int WALK = getenv("GWALK") ? atoi(getenv("GWALK")) : 10; double VW = getenv("GVW") ? atof(getenv("GVW")) : 15;
    double ZWP = getenv("GZWP") ? atof(getenv("GZWP")) : 0.6; long long MAXC = getenv("GMAXC") ? atoll(getenv("GMAXC")) : 2000000;
    uint64_t dmask = 0; for (auto& tp : TPL) for (auto& m : tp.mv) if (m.q != H8) dmask |= 1ULL << m.q;  // dance squares
    struct GE { S s; vector<M> path; double q; uint32_t chosen; };
    std::unordered_map<uint64_t, int> gidx; vector<GE> arc;
    auto keyf = [&](const S& z, int len, int& pv) {
      int m = 1 << 30; for (int i = 0; i < 64; i++) m = min(m, (int)z.alt[i]);
      int cnt[48] = {0}; for (int i = 0; i < 64; i++) { int r = z.alt[i] - m; if (r < 48) cnt[r]++; }
      int g2 = 0; for (int r = 0; r < 46; r++) g2 = max(g2, cnt[r] + max(cnt[r + 1], cnt[r + 2]));
      pv = 0; for (int i = 0; i < 64; i++) if (dmask >> i & 1) pv += z.vis[i];
      auto cl = [](int v, int hi) { return v < 0 ? 0 : (v > hi ? hi : v); };
      uint64_t k = z.pos; k = k * 32 + cl(z.alt[H8] - m, 31); k = k * 16 + cl((z.alt[z.pos] - m) / 2, 15);
      k = k * 17 + cl(g2 / 4, 16); k = k * 64 + cl(pv, 63); k = k * 32 + cl(len / 6, 31); return k; };
    long long bestV = gbest.T; vector<M> bestP; long long nrec = 0;
    auto file = [&](const S& z, const vector<M>& path) {
      int pv; uint64_t k = keyf(z, (int)path.size(), pv);
      double q = z.T - VW * path.size();
      auto it = gidx.find(k);
      if (it == gidx.end()) { if ((long long)arc.size() < MAXC) { gidx[k] = (int)arc.size(); arc.push_back({z, path, q, 0}); } }
      else if (q > arc[it->second].q) { arc[it->second].s = z; arc[it->second].path = path; arc[it->second].q = q; }
      double v = potT(z);
      if (v > bestV) { bestV = (long long)v; bestP = path; nrec++;
        long long TF; auto F = realizeT(path, &TF);
        printf("[%.0fs] GOEXP NEW BEST %lld (realized %lld) prefix len %zu cells %zu\n", el(), bestV, TF, path.size(), arc.size()); fflush(stdout);
        if (TF > 0) { long long T2; string s2 = fmt_tour(F, &T2); string ff = out + ".full.txt"; FILE* g = fopen(ff.c_str(), "w"); fprintf(g, "%lld\n%s\n", TF, s2.c_str()); fclose(g);
          printf("  realized full tour %lld\n", TF); fflush(stdout); }
      }
    };
    for (auto& e : recs) { S z = start_state(); vector<M> path; for (auto& m : e.X) { if (m.q == H8) break; if (!stepM(z, m)) break; path.push_back(m); file(z, path); } }
    printf("GOEXP seeded %zu cells from %zu tours; start best %lld\n", arc.size(), recs.size(), bestV); fflush(stdout);
    vector<pair<int, int>> mv; long long it2 = 0; double lastRep = el();
    while (el() < GT) {
      it2++;
      int bi = -1; double bw = -1;
      for (int t = 0; t < 24; t++) { int i = (int)(rng() % arc.size()); double w = (1.0 + 0.004 * max(0.0, arc[i].q - 500)) / sqrt(1.0 + arc[i].chosen); if (w > bw) { bw = w; bi = i; } }
      arc[bi].chosen++;
      S z = arc[bi].s; vector<M> path = arc[bi].path;
      for (int k = 0; k < WALK; k++) {
        pinned_moves(z, 3, false, mv); if (mv.empty()) break;
        double tot = 0; for (auto& pr : mv) tot += pr.first == 0 ? ZWP : 1.0;
        double r = U() * tot; size_t j = 0; while (j + 1 < mv.size() && r >= (mv[j].first == 0 ? ZWP : 1.0)) { r -= (mv[j].first == 0 ? ZWP : 1.0); j++; }
        int p = z.pos, q = mv[j].second; apply_move(z, mv[j].first, q);
        path.push_back({(uint8_t)q, (int8_t)(z.alt[q] - z.alt[p]), (uint8_t)(mv[j].first > 0), (uint8_t)p});
        file(z, path);
      }
      if (el() - lastRep > 30) { lastRep = el(); printf("[%.0fs] goexp it %lld cells %zu best %lld\n", el(), it2, arc.size(), bestV); fflush(stdout); }
    }
    printf("GOEXP done: best %lld, %lld improvements, %zu cells\n", bestV, nrec, arc.size());
    return 0;
  }
  if (getenv("TDTEST")) {
    auto st0 = states_of(gbest.X);
    if (getenv("TDPURE")) { int c = atoi(getenv("TDPURE")); S z = st0[c]; auto& tp = TPL[0];
      for (size_t k = 0; k < tp.mv.size(); k++) { if (tp.mv[k].q == H8) { printf("pure reached h8 move %zu T %d fin %lld\n", k, z.T, finish_T(z)); break; }
        S z2 = z; if (!tstep(z2, tp.mv[k])) { int p = z.pos, q = tp.mv[k].q; printf("pure fails at template %zu (tour move %zu): %s->%s sit %d dz %d diff %d vis %d T %d\n", k, c + k + 1, nm(p).c_str(), nm(q).c_str(), tp.mv[k].sit, tp.mv[k].dz, z.alt[q] - z.alt[p], z.vis[q], z.T); break; } z = z2; } }
    if (getenv("TDFREE")) { uint64_t m = parse_sqs(getenv("TDFREE")); for (auto& z : st0) for (int q = 0; q < 64; q++) if ((m >> q & 1) && z.vis[q] > 0) z.vis[q]--; }
    for (int i = 90; i <= (int)gbest.X.size() && i <= 110; i++) { auto tb = el(); vector<M> sq; double v = tdance(st0[i], &sq);
      if (v > -1e8) printf("tdance cut %d (%s): %.0f (%zu moves, %.1f us)\n", i, nm(st0[i].pos).c_str(), v, sq.size(), (el() - tb) * 1e6); }
    return 0;
  }
  if (getenv("POT4TEST")) {
    std::mt19937_64 rg(seed); ROLL = atoi(getenv("POT4TEST"));
    auto st0 = states_of(gbest.X);
    for (int i : {90, 95, 98, 99, 100, 104, 120, 150}) { if (i > (int)gbest.X.size()) continue; auto tb = el(); double v = pot4(st0[i], rg);
      printf("pot4 cut %d: %.0f  pot3 %.0f (%.1f us)\n", i, v, pot3(st0[i]), (el() - tb) * 1e6); }
    return 0;
  }
  if (getenv("REALIZE")) {  // REALIZE=W[,noise[,zw]]: complete the start tour's best prefix with a dance beam
    int W = atoi(getenv("REALIZE")); double noise = getenv("RNOISE") ? atof(getenv("RNOISE")) : 0; bool ZW = getenv("RZW") != nullptr;
    int a = -1; long long V = scoreV(gbest.X, &a);
    vector<int> cuts; if (getenv("RCUTS")) { string c = getenv("RCUTS"); size_t k = 0; while (k < c.size()) { cuts.push_back(atoi(c.c_str() + k)); k = c.find(',', k); if (k == string::npos) break; k++; } } else cuts.push_back(a);
    long long overall = -1; vector<M> ob;
    for (int cut : cuts) {
      vector<M> pre(gbest.X.begin(), gbest.X.begin() + cut); auto st0 = states_of(pre);
      vector<M> outX; auto tb = el(); long long T = beam_real(pre, st0[cut], W, noise, ZW, outX);
      long long chk = T > 0 ? score_tour(outX) : -1;
      printf("realize W %d cut %d (V %lld, argmax %d, pot %.0f): finish %lld check %lld len %zu (%.1fs)\n", W, cut, V, a, pot3(st0[cut]), T, chk, outX.size(), el() - tb); fflush(stdout);
      if (chk > overall) { overall = chk; ob = outX; }
    }
    if (overall > 0) { long long T; string s = fmt_tour(ob, &T); FILE* f = fopen(out.c_str(), "w"); fprintf(f, "%lld\n%s\n", T, s.c_str()); fclose(f); }
    return 0;
  }
  if (getenv("BEAMTEST")) {
    int W = atoi(getenv("BEAMTEST"));
    auto st0 = states_of(gbest.X);
    for (int i : {36, 40, 45, 50, 60, 80, 100, 115}) {
      Search SR; SR.setY(gbest.X); SR.X = &gbest.X; SR.path.assign(gbest.X.begin(), gbest.X.begin() + i);
      auto tb = el(); beam_tail(SR, st0[i], W, 0.0);
      printf("beam W %d from %d: %lld (%.2fs) pot at start %.0f\n", W, i, SR.bestT, el() - tb, dance_pot2(st0[i])); fflush(stdout);
    }
    return 0;
  }
  // ---- SA
  Elite cur = gbest; long long it = 0, acc = 0, impr = 0;
  long long stat_gain[10] = {0}, stat_cnt[10] = {0};
  double lastImpr = el(); int restarts = 0;
  vector<S> st = states_of(cur.X);
  long long lastImprIt = 0;
  while (el() < TIME && (ITERS == 0 || it < ITERS)) {
    it++; itg = it;
    double frac = ITERS ? (double)it / ITERS : el() / TIME;  // --iters: deterministic schedule
    double temp = T0 * pow(T1 / T0, fmod(frac * 4, 1.0));  // 4 annealing cycles
    int N = (int)cur.X.size();
    Search SR; SR.setY(cur.X); SR.X = &cur.X; SR.budget = BUDGET;
    int op = RI(0, 7);
    if (P9 > 0 && U() < P9) {  // op 9: polish-style re-route of every zero-wait stretch after move i (same keys)
      int i = (U() < FOCP) ? RI(max(0, FLO), min(N - 2, FHI)) : RI(0, N - 2);
      SR.path.assign(cur.X.begin(), cur.X.begin() + i);
      SR.skel_replay(st[i], i, RI(0, 1), (float)(U() * 8)); SR.norm();
      if (EFF(SR.bestT, SR.best) >= EFF(cur.T, cur.X) && score_full(SR.best) == SR.bestT && (SR.bestT > cur.T || SR.best.size() <= cur.X.size())) {
        long long dT = SR.bestT - cur.T; acc++; stat_cnt[9]++; if (dT > 0) stat_gain[9] += dT;
        cur = {SR.bestT, SR.best}; mark_keys(cur.X); st = states_of(cur.X); chkfeas(cur);
        if (EFF(cur.T, cur.X) > EFF(gbest.T, gbest.X)) { gbest = cur; impr++; lastImpr = el(); lastImprIt = it; save(gbest, "op 9 reroute"); }
        add_elite(cur);
      }
      continue;
    }
    if (op == 5 && U() < 0.7) op = RI(1, 2);  // reversal is mostly invalid: give its share to ops 1/2
    if (op == 7) {  // two-point crossover: X[0..a) + Z[c..d) + X[b..] with Z another elite/record tour
      const vector<M>& Z = (U() < 0.5 ? recs[RI(0, (int)recs.size() - 1)] : elite[RI(0, (int)elite.size() - 1)]).X;
      int a = RI(1, N - 2); int pa = cur.X[a - 1].q;
      vector<int> cs; for (int c = 1; c < (int)Z.size() - 1; c++) if (Z[c - 1].q == pa) cs.push_back(c);
      if (cs.empty()) continue;
      int c = cs[RI(0, (int)cs.size() - 1)];
      int d = RI(c + 1, min<int>((int)Z.size() - 1, c + 30));
      int pd_ = Z[d - 1].q;
      vector<int> bs; for (int b = a; b < N; b++) if (cur.X[b - 1].q == pd_) bs.push_back(b);
      int b = bs.empty() ? RI(a, N - 1) : bs[RI(0, (int)bs.size() - 1)];
      vector<M> Y2(cur.X.begin(), cur.X.begin() + a); Y2.insert(Y2.end(), Z.begin() + c, Z.begin() + d); Y2.insert(Y2.end(), cur.X.begin() + b, cur.X.end());
      SR.setY(Y2); SR.PD = RI(1, PDMAX); SR.R = RI(2, RMAX + 2);
      SR.path.assign(cur.X.begin(), cur.X.begin() + a);
      S s0 = st[a]; SR.replay(s0, a, RI(2, 4));
      if (SR.bestT < 0) continue;
      SR.norm(); if (SR.bestT < 0) continue;
      double dT = EFF(SR.bestT, SR.best) - EFF(cur.T, cur.X);
      if (dT >= 0 || U() < exp(dT / temp)) {
        if (score_full(SR.best) != SR.bestT) { printf("MISMATCH op %d skel %lld full %lld best %lld len %zu\n", op, SR.skel_calls, score_full(SR.best), SR.bestT, SR.best.size());
          { S z = start_state(); for (size_t k = 0; k < SR.best.size(); k++) { S z2 = z; if (!stepM(z2, SR.best[k])) { printf("  fail at %zu: %s->%s dz %d altdiff %d vis %d\n", k, nm(z.pos).c_str(), nm(SR.best[k].q).c_str(), SR.best[k].dz, z.alt[SR.best[k].q]-z.alt[z.pos], z.vis[SR.best[k].q]); break; } z = z2; } printf("  final pos %s T %d\n", nm(z.pos).c_str(), z.T); }
          continue; }
        acc++; stat_cnt[op]++; if (dT > 0) stat_gain[op] += dT;
        cur = {SR.bestT, SR.best}; mark_keys(cur.X); st = states_of(cur.X); chkfeas(cur);
        if (EFF(cur.T, cur.X) > EFF(gbest.T, gbest.X)) { gbest = cur; impr++; lastImpr = el(); lastImprIt = it; char w[64]; snprintf(w, 64, "op 7 a %d c %d d %d b %d", a, c, d, b); save(gbest, w); }
        if (EFF(cur.T, cur.X) >= EFF(gbest.T, gbest.X) - 30) add_elite(cur);
      }
      continue;
    }
    if (op >= 4) {  // segment ops on the whole tour, then replay with patching at the seams
      int lo = RI(0, 1) ? 34 : 1;
      if (N - 2 - lo < 6) continue;
      int a = RI(lo, N - 4), len = RI(1, min(24, N - 2 - a)), b = a + len;
      vector<M> Y2;
      int from = a;
      if (op == 4) {  // move segment [a,b) to position c (after b or before a)
        int c = RI(lo, N - 2);
        if (c >= a && c <= b) continue;
        if (c > b) { Y2.assign(cur.X.begin(), cur.X.begin() + a); Y2.insert(Y2.end(), cur.X.begin() + b, cur.X.begin() + c);
          Y2.insert(Y2.end(), cur.X.begin() + a, cur.X.begin() + b); Y2.insert(Y2.end(), cur.X.begin() + c, cur.X.end()); }
        else { Y2.assign(cur.X.begin(), cur.X.begin() + c); Y2.insert(Y2.end(), cur.X.begin() + a, cur.X.begin() + b);
          Y2.insert(Y2.end(), cur.X.begin() + c, cur.X.begin() + a); Y2.insert(Y2.end(), cur.X.begin() + b, cur.X.end()); from = c; }
      } else if (op == 5) {  // reverse segment [a,b): moves go back along the same squares, dz kept
        Y2 = cur.X;
        for (int k = a; k < b; k++) { int src = a + b - 1 - k; bool sit = st[src + 1].T > st[src].T; Y2[k] = {(uint8_t)(src == 0 ? A1 : cur.X[src - 1].q), (int8_t)(sit ? cur.X[src].dz : -cur.X[src].dz)}; }
        // the move into position b-1's target must lead to cur.X[b-1].q's original start: fix the last one
        Y2[b - 1].q = (a == 0 ? A1 : cur.X[a - 1].q);
        // reversed walk: start at P(a) = X[a-1].q, then visit X[b-2].q ... X[a-1].q? (patching repairs the seams)
      } else {  // duplicate segment [a,b) right after itself (repeat a dance block)
        Y2.assign(cur.X.begin(), cur.X.begin() + b); Y2.insert(Y2.end(), cur.X.begin() + a, cur.X.begin() + b);
        Y2.insert(Y2.end(), cur.X.begin() + b, cur.X.end()); from = b;
      }
      if (from >= (int)Y2.size()) continue;
      SR.setY(Y2); SR.PD = RI(1, PDMAX); SR.R = RI(2, RMAX + 2);
      SR.path.assign(cur.X.begin(), cur.X.begin() + from);
      S s0 = st[from]; SR.replay(s0, from, RI(2, 4));
      if (SR.bestT < 0) continue;
      SR.norm(); if (SR.bestT < 0) continue;
      double dT = EFF(SR.bestT, SR.best) - EFF(cur.T, cur.X);
      if (dT >= 0 || U() < exp(dT / temp)) {
        if (score_full(SR.best) != SR.bestT) { printf("MISMATCH op %d skel %lld full %lld best %lld len %zu\n", op, SR.skel_calls, score_full(SR.best), SR.bestT, SR.best.size());
          { S z = start_state(); for (size_t k = 0; k < SR.best.size(); k++) { S z2 = z; if (!stepM(z2, SR.best[k])) { printf("  fail at %zu: %s->%s dz %d altdiff %d vis %d\n", k, nm(z.pos).c_str(), nm(SR.best[k].q).c_str(), SR.best[k].dz, z.alt[SR.best[k].q]-z.alt[z.pos], z.vis[SR.best[k].q]); break; } z = z2; } printf("  final pos %s T %d\n", nm(z.pos).c_str(), z.T); }
          continue; }
        acc++; stat_cnt[op]++; if (dT > 0) stat_gain[op] += dT;
        cur = {SR.bestT, SR.best}; mark_keys(cur.X); st = states_of(cur.X); chkfeas(cur);
        if (EFF(cur.T, cur.X) > EFF(gbest.T, gbest.X)) { gbest = cur; impr++; lastImpr = el(); lastImprIt = it; char w[64]; snprintf(w, 64, "op %d a %d len %d", op, a, len); save(gbest, w); }
        if (EFF(cur.T, cur.X) >= EFF(gbest.T, gbest.X) - 30) add_elite(cur);
      }
      continue;
    }
    int i = (U() < FOCP) ? RI(max(0, FLO), min(N - 2, FHI)) : RI(0, N - 2);
    SR.path.assign(cur.X.begin(), cur.X.begin() + i);
    SR.i0 = i; SR.sameXY = true; SR.PD = RI(1, PDMAX); SR.R = RI(2, RMAX);
    int pd = RI(0, 2);
    if (op == 0) { SR.D = RI(1, DMAX); SR.jlo = i; SR.jhi = i + SR.D + 2 + WIDE; }        // window replace / delete / insert
    else if (op == 1) { SR.D = RI(1, 3); SR.jlo = i + 1; SR.jhi = i + 12 + WIDE; }       // skip up to 12 moves
    else if (op == 2) { SR.D = RI(2, DMAX + 1); SR.jlo = i - 4 - WIDE / 2; SR.jhi = i + 4 + WIDE; } // detours, repeat
    else { SR.D = RI(1, 2); SR.jlo = 0; SR.jhi = N - 1; }                         // jump anywhere in own tour
    S s0 = st[i];
    bool walked = false;
    if (op == 3 && U() < 0.5) {  // op 3b: random walk of r moves first, then DFS + resync further down
      op = 8; int r = RI(1, 6); vector<pair<int, int>> mv;
      for (int k = 0; k < r; k++) {
        pinned_moves(s0, 3, false, mv); if (mv.empty()) break;
        auto [dl, q] = mv[RI(0, (int)mv.size() - 1)]; int p = s0.pos; apply_move(s0, dl, q);
        SR.path.push_back({(uint8_t)q, DZU(s0.alt[q] - s0.alt[p])});
      }
      walked = true; SR.D = RI(1, 3); SR.jlo = i; SR.jhi = i + r + 10 + WIDE;
    }
    SR.win_dfs(s0, 0, !walked, pd);
    SR.norm();
    if (SR.bestT < 0) continue;
      SR.norm(); if (SR.bestT < 0) continue;
    double dT = EFF(SR.bestT, SR.best) - EFF(cur.T, cur.X);
    if (dT >= 0 || U() < exp(dT / temp)) {
      if (score_full(SR.best) != SR.bestT) { printf("MISMATCH op %d\n", op); dbg_fail(SR.best); continue; }
      acc++; stat_cnt[op]++;
      if (dT > 0) stat_gain[op] += dT;
      cur = {SR.bestT, SR.best}; mark_keys(cur.X); st = states_of(cur.X); chkfeas(cur);
      if (EFF(cur.T, cur.X) > EFF(gbest.T, gbest.X)) { gbest = cur; impr++; lastImpr = el(); lastImprIt = it; char w[64]; snprintf(w, 64, "op %d i %d D %d", op, i, SR.D); save(gbest, w); }
      if (EFF(cur.T, cur.X) >= EFF(gbest.T, gbest.X) - 30) add_elite(cur);
    }
    if (it % 2000 == 0) {
      printf("[%.0fs] it %lld acc %lld cur %lld best %lld temp %.1f elite %zu gains %lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld acc %lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld/%lld\n", el(), it, acc, cur.T, gbest.T, temp,
             elite.size(), stat_gain[0], stat_gain[1], stat_gain[2], stat_gain[3], stat_gain[4], stat_gain[5], stat_gain[6], stat_gain[7], stat_gain[8], stat_gain[9],
             stat_cnt[0], stat_cnt[1], stat_cnt[2], stat_cnt[3], stat_cnt[4], stat_cnt[5], stat_cnt[6], stat_cnt[7], stat_cnt[8], stat_cnt[9]);
      fflush(stdout);
    }
    // restart from elite if stuck far below best
    if (EFF(cur.T, cur.X) < EFF(gbest.T, gbest.X) - 400 || ((ITERS ? (it - lastImprIt > 12000) : (el() - lastImpr > 120)) && U() < 0.001)) {
      lastImprIt = it;
      cur = elite[RI(0, (int)elite.size() - 1)]; st = states_of(cur.X); restarts++; lastImpr = el();
    }
  }
  printf("done it %lld acc %lld best %lld restarts %d potcalls %lld full %lld\n", it, acc, gbest.T, restarts, POTCALLS, POTFULL);
  printf("elite:"); for (auto& e : elite) printf(" %lld", e.T); printf("\n");
  // dump elite
  string ef = out + ".elite";
  FILE* f = fopen(ef.c_str(), "w");
  for (auto& e : elite) { long long T; string s = fmt_tour(e.X, &T); fprintf(f, "%lld\n%s\n", PREFIX ? e.T : T, s.c_str()); }
  fclose(f);
}
