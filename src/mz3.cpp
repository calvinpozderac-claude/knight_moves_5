// AlphaZero-style search on ONE shared tree that keeps learning (build/libmz2.so, driven by nnastar/azloop.py).
//
// src/mz1.cpp's shared tree (games are cursors in one tree from a1, forks, LRU pruning, virtual visits), plus:
//  - Network versions: every node remembers the version of the network that evaluated it (Node::ver). After the
//    driver trains and bumps the version, a descent that passes an expanded node from an older version stops there and
//    sends it to the network again (priors and value replaced; its children, visits and verified values kept). So the
//    tree is never thrown away, and the parts that are still being searched pick up the new network.
//  - Verified values: floor = best finished tour found at or below a node (a real tour, so a lower bound on the best
//    tour through that position); a node that is solved with floor 0 is proven dead (no legal move, dead_lookahead, or
//    every move leads to a dead node). mz2_harvest samples training rows from the live tree: value labels ONLY from
//    those (floor, or 0 for proven dead), never from the network's own backed-up values; policy targets from visit counts.
//  - Pruning keeps promising branches longer: the age of a node is shortened by a bonus that grows with its verified
//    floor (relative to the best tour), so branches holding good finishes outlive empty ones. A pruned child is only
//    unlinked: its parent keeps its priors and the max of the verified values, and the move can be searched again
//    (re-created, evaluated by the current network) whenever the search returns there.
//  - Exploration: each game draws its own PUCT constant (CPUCT x lognormal(CPUCT_SIGMA)), so some games search wide
//    and some deep.
//  - mz2_corpus builds pretraining rows from tour files: every position of every tour (value = best tour through it,
//    policy = its move), plus random branch-offs from the tours that get stuck, labelled 0 only where dead_lookahead
//    proves the position dead.
//
// Frontier push (2026-12-13):
//  - mz2_sites: diverse good tours from the tree: for every DSTEP-th depth up to DMAX, the nodes there whose floor is
//    within MARGIN of the root's, best first (PER_LEVEL each), each written as the tour that holds its floor; tours that
//    share a prefix of that depth with a better one are dropped, so the set spans different early decisions.
//  - mz2_sites_load + p_site: a game that ends restarts (share P_SITE) at a random site: a random one of those tours cut at
//    a random depth in [KMIN, KMAX] (AlphaZero search from the sites).
//  - mz2_import: real tours (e.g. NRPA completions from the sites) put into the tree: missing nodes created, the floor of
//    every node on the line raised to the tour's minutes (verified), the best tour updated. An unevaluated child that
//    holds a floor is scored at that floor in the selection, so the search finds the imported lines at once.
//
// From mz1.cpp:
// The search of src/mz.cpp (PUCT on min-max normalised values, Bellman-max backups, completed-Q move choice sampled
// with temperature, root noise, root_all), but nothing is thrown away after a move:
//  - All games walk the same tree from a1. A game is a cursor: its simulations start at its cursor, and after SIMS
//    of them it plays a move (chosen as in mz.cpp) and the cursor steps to that child. The statistics stay for every
//    later game that passes there.
//  - Branching: when a game plays a move, every other searched move whose value is within FORK_MARGIN minutes of the
//    best becomes a fork (its moves from a1, keyed by that value) in a bounded max-queue. A game that ends restarts
//    at the best fork (share P_FORK) or at a1. A fork whose value has since dropped by more than FORK_STALE is put back
//    with its new value instead.
//  - Values above a cursor stay current: a backup carries on up the game's path for as long as the max changes.
//    Visit counts only count simulations that passed through a node.
//  - Memory: 56-byte nodes in one preallocated array (priors of up to 16 legal moves inline, quantised to a byte as
//    -16 ln p; more in a 32-byte overflow block: ~7% of positions in the tree). Every visit stamps a node with the step number; a game's path is
//    stamped when it ends and before each prune, so no node is older than its children. When PRUNE_AT of the array
//    is in use, the oldest nodes are freed (whole subtrees, by that ordering) down to PRUNE_TO and their slots reused.
//  - Games meet in the tree (several can share a cursor): child creation takes a per-node spin lock, a leaf is claimed
//    for evaluation (PEND), visits are counted on the way down (virtual visits, so simulations in flight spread out),
//    and a descent that runs into leaves other games are evaluating backs off that subtree and tries again.
// mz3 (2026-12-15) = mz2 for the user's rules of 2026-12-14 (every sink necessary: some LONGER wait breaks the tour,
// and no wait may be lengthened without limit). 56 actions: mz2's 24 strict moves (each with the one wait that makes
// its jump legal) + 32 free sinks: wait k = 1..4 units (k x the group size in minutes), then a knight hop in one of
// 8 directions to a level square of the knight's group (the wait leaves that jump legal, so only a LATER move can make
// it necessary). Masks are 64-bit (Node 64 B, overflow priors 64 B). Every finish that holds a free sink is checked
// exactly (rule_ok_mv: the "ceil" form, stricter than "gt", as src/rulelns.cpp --rule ceil): a finish that fails is a
// dead end (value 0), never a best tour or a floor. Dead-position proofs search the extended moves (sound). Rows: legal
// is 64-bit (row 448 bytes). Free sinks of 5+ units are not actions: tours with them are dropped on import / corpus.
#include "eng.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <sys/mman.h>
#include <thread>
#include <array>
#include <unordered_map>
#include <unordered_set>

static const int NA = 56;  // 24 strict moves + 32 free sinks (a = 24 + 8 (k - 1) + knight direction)
typedef uint64_t AM;       // action masks
static int ADX[NA], ADY[NA], ADZ[NA];
static void init_typ();
static void init_actions() {
  init_typ();
  int k = 0;
  int kn[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
  for (auto& d : kn) { ADX[k] = d[0]; ADY[k] = d[1]; ADZ[k] = 0; k++; }
  int ad[4][2] = {{1,0},{0,1},{-1,0},{0,-1}};
  for (auto& d : ad) for (int z : {2, -2}) { ADX[k] = d[0]; ADY[k] = d[1]; ADZ[k] = z; k++; }
  for (auto& d : ad) for (int z : {1, -1}) { ADX[k] = 2 * d[0]; ADY[k] = 2 * d[1]; ADZ[k] = z; k++; }
}
// returns the sink delta, or -1 if action a is illegal; sets q
static inline int act_legal(const S& s, int a, int& q) {
  int p = s.pos;
  if (a >= 24) {  // free sink: wait k units, then a knight hop to a level square of the knight's group
    int d = (a - 24) & 7, k = (a - 24) / 8 + 1, x = p % 8 + ADX[d], y = p / 8 + ADY[d];
    if (x < 0 || x > 7 || y < 0 || y > 7) return -1;
    q = x + 8 * y;
    if (q == H8 || s.vis[q] >= 3 || q == 63 - p || s.alt[q] != s.alt[p]) return -1;
    return k;
  }
  int x = p % 8 + ADX[a], y = p / 8 + ADY[a];
  if (x < 0 || x > 7 || y < 0 || y > 7) return -1;
  q = x + 8 * y;
  if (q != H8 && s.vis[q] >= 3) return -1;
  int O = 63 - p;
  if (s.alt[q] == s.alt[p] && q != O) return ADZ[a] == 0 ? 0 : -1;  // same group: only a flat knight move
  int delta = ADZ[a] - (s.alt[q] - s.alt[p]);
  return delta >= 0 ? delta : -1;
}
static inline AM legal_mask(const S& s) {
  AM m = 0; int q;
  for (int a = 0; a < NA; a++) if (act_legal(s, a, q) >= 0) m |= 1ULL << a;
  return m;
}
static inline void step_state(S& s, int a) { int q, d = act_legal(s, a, q); apply_move(s, d, q); }

#pragma pack(push, 1)
struct Sample {  // same layout as nnastar's (nnastar/model.py unpack)
  int16_t alt[64]; uint8_t vis[64]; uint8_t pos; uint8_t src; uint16_t depth; int32_t T; float label;
};
#pragma pack(pop)
static_assert(sizeof(Sample) == 204, "Sample");
static inline void to_sample(const S& s, int depth, Sample& o) {
  memcpy(o.alt, s.alt, sizeof o.alt); memcpy(o.vis, s.vis, sizeof o.vis);
  o.pos = s.pos; o.src = 0; o.depth = (uint16_t)depth; o.T = s.T; o.label = 0;
}
static string tour_text(const vector<uint8_t>& acts) {
  string out; S s = start_state(); char buf[64];
  for (size_t i = 0; i < acts.size(); i++) {
    int q, d = act_legal(s, acts[i], q); int w = apply_move(s, d, q);
    snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(q).c_str()); out += buf;
  }
  return out;
}

// ---------------------------------------------------------------------------------------------------------------
// settings
static int SIMS = 2048, DEAD_BUDGET = 200, THREADS = 24, ROOT_ALL = 1;
static double CPUCT = 3, C_VISIT = 50, C_SCALE = 0.1, TAU = 2, GREEDY = 0.05, DIR_ALPHA = 0.3, DIR_EPS = 0.25;
static double PI_TEMP = 50, PI_PRIOR = 0;
static double P_SITE = 0;
// Q_CAP > 0: no search value above the best tour + Q_CAP unless a verified floor says so. A node's value is the max of
// its children's, so with many noisy network values the max creeps up (winner's curse); azl1 and azl4 collapsed
// after ~4 h with the root value 900-1,600 above the best tour and games following it into dead ends.
static double Q_CAP = 0;
static std::atomic<long long> BEST{0};
static inline float qcap(float q, float floor) {
  if (Q_CAP <= 0) return q;
  long long b = BEST.load(); if (b <= 0) return q;
  float c = (float)(b + Q_CAP);
  return q > c ? max(c, floor) : q;
}
static double P_FORK = 0.5, FORK_MARGIN = 50, FORK_STALE = 10, PRUNE_AT = 0.92, PRUNE_TO = 0.6;
static size_t FORK_CAP = 250000;
static double CPUCT_SIGMA = 0.6, BONUS_MULT = 2.0, BONUS_WIDTH = 1500;
static int REEVAL = 1, STUCK_BUDGET = 0;
static uint8_t NET_VER = 0;

// ---------------------------------------------------------------------------------------------------------------
// The user's rule, "ceil" form: every free sink (a wait before a jump to a level square: the jump stays legal at any
// wait) must make the tour illegal at every long enough wait. As in src/rulelns.cpp --rule ceil: the tour is replayed
// on exact rational altitudes with that one wait replaced by t + 10^5 + 1/997 and by t + 10^6 + 3/7 (legality is
// constant past the last special length; two lengths guard against a coincidence); both must break a later jump.
// Waits before jumps to squares that are not level are pinned (any other wait breaks that jump) and pass.
struct Mv { int delta, q; };
typedef __int128 LL;
static int TYP[64][64];
static void init_typ() {
  for (int p = 0; p < 64; p++) { for (int q = 0; q < 64; q++) TYP[p][q] = -1; for (int k = 0; k < NBN[p]; k++) TYP[p][NBQ[p][k]] = NBT[p][k]; }
}
static inline LL gcdL(LL a, LL b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { LL t = a % b; a = b; b = t; } return a; }
// 1: the tour breaks with wait i replaced by tn/td minutes; 0: still legal; -1: numbers too big (counts as legal)
static int probe_mv(const vector<Mv>& X, const vector<int>& W, const vector<S>& st, int i, long long tn, long long td) {
  LL alt[64], D = 1; for (int k = 0; k < 64; k++) alt[k] = st[i].alt[k];
  int pos = st[i].pos;
  for (int j = i; j < (int)X.size(); j++) {
    LL a = alt[pos]; int O = 63 - pos;
    LL num = (j == i) ? tn : W[j], den = (j == i) ? td : 1;
    if (num > 0) {
      bool rise = alt[O] != a; int n = 0;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) n++;
      LL need = den * n, g = gcdL(num * D, need), f = need / g;
      if (f > 1) { if (D > ((LL)1 << 90) / f) return -1; D *= f; for (int k = 0; k < 64; k++) alt[k] *= f; a = alt[pos]; }
      LL d = num * D / need;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) alt[k] -= d;
      if (rise) alt[O] += d;
    }
    int q = X[j].q, t = TYP[pos][q]; if (t < 0) return 1;
    LL dz = alt[q] - alt[pos];
    bool ok = t == 0 ? dz == 0 : t == 1 ? (dz == 2 * D || dz == -2 * D) : (dz == D || dz == -D);
    if (!ok) return 1;
    pos = q;
    bool same = true; for (int k = 0; k < 64; k++) if (alt[k] != (LL)st[j + 1].alt[k] * D) { same = false; break; }
    if (same) return 0;  // back on the unperturbed trajectory: every later jump is legal
  }
  return 0;
}
static std::atomic<long long> ST_RULEOK{0}, ST_RULEBAD{0};
// X: a legal tour as (units, square) moves. True iff every free sink passes the rule.
static bool rule_ok_mv(const vector<Mv>& X) {
  size_t m = X.size(); vector<S> st(m + 1); vector<int> W(m); vector<char> fr(m, 0); bool any = false;
  S s = start_state(); st[0] = s;
  for (size_t i = 0; i < m; i++) {
    int p = s.pos, q = X[i].q;
    if (X[i].delta > 0 && q != 63 - p && s.alt[q] == s.alt[p]) { fr[i] = 1; any = true; }
    long long T0 = s.T; apply_move(s, X[i].delta, q); W[i] = (int)(s.T - T0); st[i + 1] = s;
  }
  if (!any) return true;
  for (size_t i = 0; i < m; i++) {
    if (!fr[i]) continue;
    long long t = W[i];
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 || probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1) {
      ST_RULEBAD++; return false;
    }
  }
  ST_RULEOK++; return true;
}
static bool rule_ok_acts(const vector<uint8_t>& acts) {
  bool any = false; for (uint8_t a : acts) any |= a >= 24;
  if (!any) return true;
  vector<Mv> X; X.reserve(acts.size()); S s = start_state();
  for (uint8_t a : acts) { int q, d = act_legal(s, a, q); if (d < 0) return false; X.push_back({d, q}); apply_move(s, d, q); }
  return rule_ok_mv(X);
}
// the value of a finish reached by pre + mid + a: its minutes if it passes the rule, else 0 (a dead end)
static float h8_value(const vector<uint8_t>& pre, const vector<uint8_t>& mid, int a, long long T) {
  bool any = a >= 24; for (uint8_t x : pre) any |= x >= 24; for (uint8_t x : mid) any |= x >= 24;
  if (!any) return (float)T;
  vector<uint8_t> t = pre; t.insert(t.end(), mid.begin(), mid.end()); t.push_back((uint8_t)a);
  return rule_ok_acts(t) ? (float)T : 0.f;
}
static const vector<uint8_t> NOACTS;

// eng.h's dead_lookahead over the extended moves (free sinks too, so a proof stays sound): 1 proven dead, 0 a move
// reaches h8, 2 unknown (budget)
static int dead_x(const S& s0, int budget, int LG, vector<uint64_t>& key, vector<uint32_t>& gen, uint32_t& G, vector<S>& stk) {
  const size_t SZ = (size_t)1 << LG;
  if (key.size() != SZ) { key.assign(SZ, 0); gen.assign(SZ, 0); }
  if (++G == 0) { std::fill(gen.begin(), gen.end(), 0); G = 1; }
  int nodes = 0; size_t stored = 0; stk.clear(); stk.push_back(s0);
  while (!stk.empty()) {
    S c = stk.back(); stk.pop_back();
    if (++nodes > budget) return 2;
    int q;
    for (int a = 0; a < NA; a++) if (act_legal(c, a, q) >= 0 && q == H8) return 0;
    for (int a = 0; a < NA; a++) {
      int d = act_legal(c, a, q); if (d < 0) continue;
      S n = c; apply_move(n, d, q); n.T = 0;
      uint64_t h = hashS(n, true); if (!h) h = 1;
      uint32_t i = (uint32_t)(h >> (64 - LG));
      bool fresh = true;
      while (gen[i] == G) { if (key[i] == h) { fresh = false; break; } i = (i + 1) & (SZ - 1); }
      if (!fresh) continue;
      if (++stored > SZ / 2) return 2;
      gen[i] = G; key[i] = h; stk.push_back(n);
    }
  }
  return 1;
}
static int dead_lookahead3(const S& s0, int budget) {
  static thread_local vector<uint64_t> key; static thread_local vector<uint32_t> gen; static thread_local uint32_t G = 0;
  static thread_local vector<S> stk;
  return dead_x(s0, budget, 14, key, gen, G, stk);
}

// ---------------------------------------------------------------------------------------------------------------
// nodes
enum : uint8_t { F_LIVE = 1, F_EXP = 2, F_SOLVED = 4, F_PEND = 8, F_LOCK = 16, F_OVF = 32, F_DEADP = 64 };  // DEADP: proven dead by a stuck-game proof
struct Node {
  int32_t child, sib;     // first child, next sibling (-1: none); a child is published by a release store of `child`
  float V, Q, floor;      // network value, backed-up value, best exact finish at or below (0: none)
  int32_t N;              // simulations through this node
  AM legal;               // legal actions
  uint32_t last;          // step of the last visit
  uint8_t act, flags, nl; // action from the parent; F_*; legal actions with priors (0: created solved)
  uint8_t pr[16];         // nl <= 16: quantised priors in legal-action order; else pr[0..3] = overflow block
  uint8_t ver;            // network version that evaluated it (mod 256)
  AM dead;                // actions whose child was proven dead and then freed by a prune (never tried again)
};
static_assert(sizeof(Node) == 64, "Node");
static const int INLINE = 16;
static const int OVF_SZ = 64, OVF_USE = 56;  // up to 56 priors; byte 56 = in use

static float PDEC[256];
static inline uint8_t penc(float p) {
  if (!(p > 0)) return 255;
  float c = -16.f * logf(p);
  return c >= 254.5f ? 255 : c <= 0 ? 0 : (uint8_t)(c + 0.5f);
}

// fixed-size slots in one mapping (pages are only committed when touched). Slots below the high-water mark that were
// freed by the last prune are listed in a bitmap; threads take them a 64-slot word at a time, then bump the mark.
struct Slab {
  uint8_t* mem = nullptr; size_t esz = 0, cap = 0;
  std::atomic<size_t> hw{0}, scan{0}; std::atomic<long long> live{0}; std::atomic<uint32_t> gen{1};
  uint64_t* freebits = nullptr; size_t nwords = 0;
  void init(size_t esz_, size_t cap_) {
    esz = esz_; cap = (cap_ + 63) / 64 * 64;
    void* m = mmap(nullptr, esz * cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) { fprintf(stderr, "mz1: mmap of %zu bytes failed\n", esz * cap); abort(); }
    mem = (uint8_t*)m; freebits = (uint64_t*)calloc(cap / 64, 8);
  }
  size_t high() const { return min(hw.load(), cap); }
};
struct TLC { uint32_t gen = 0; uint64_t bits = 0; size_t base = 0; };
static thread_local TLC TL[2];
static Slab NODES, OVF;
static Node* ND = nullptr;
static long long slab_alloc(Slab& s, int id) {
  TLC& c = TL[id];
  uint32_t g = s.gen.load(std::memory_order_acquire);
  if (c.gen != g) { c.gen = g; c.bits = 0; }
  for (;;) {
    if (c.bits) { int b = __builtin_ctzll(c.bits); c.bits &= c.bits - 1; s.live.fetch_add(1, std::memory_order_relaxed); return (long long)(c.base + b); }
    if (s.scan.load(std::memory_order_relaxed) >= s.nwords) break;
    size_t w = s.scan.fetch_add(1);
    if (w >= s.nwords) break;
    c.bits = s.freebits[w]; c.base = w * 64;
  }
  size_t i = s.hw.fetch_add(1);
  if (i >= s.cap) return -1;
  s.live.fetch_add(1, std::memory_order_relaxed);
  return (long long)i;
}

static uint32_t EPOCH = 1;  // step counter; only changed between steps
static inline uint8_t flg(const Node& n) { return __atomic_load_n(&n.flags, __ATOMIC_ACQUIRE); }
static inline void flg_or(Node& n, uint8_t b) { __atomic_fetch_or(&n.flags, b, __ATOMIC_ACQ_REL); }
static inline void flg_and(Node& n, uint8_t b) { __atomic_fetch_and(&n.flags, b, __ATOMIC_ACQ_REL); }
static inline float ldf(const float& x) { float v; __atomic_load(&x, &v, __ATOMIC_RELAXED); return v; }
static inline void stf(float& x, float v) { __atomic_store(&x, &v, __ATOMIC_RELAXED); }
static inline int ldi(const int32_t& x) { return __atomic_load_n(&x, __ATOMIC_RELAXED); }
static inline int first_child(const Node& n) { return __atomic_load_n(&n.child, __ATOMIC_ACQUIRE); }
static inline void atomic_max_f(float& x, float v) {
  float cur = ldf(x);
  while (v > cur && !__atomic_compare_exchange(&x, &cur, &v, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}
static inline AM deadm(const Node& n) { return __atomic_load_n(&n.dead, __ATOMIC_RELAXED); }
static inline bool is_dead(const Node& k) { return (k.flags & F_SOLVED) && k.Q <= 0 && k.floor <= 0; }
static inline void touch(Node& n) { __atomic_store_n(&n.last, EPOCH, __ATOMIC_RELAXED); }
static inline void lock(Node& n) { while (__atomic_fetch_or(&n.flags, (uint8_t)F_LOCK, __ATOMIC_ACQUIRE) & F_LOCK) __builtin_ia32_pause(); }
static inline void unlock(Node& n) { __atomic_fetch_and(&n.flags, (uint8_t)~F_LOCK, __ATOMIC_RELEASE); }
static inline const uint8_t* priors(const Node& n) {
  if (!(n.flags & F_OVF)) return n.pr;
  uint32_t o; memcpy(&o, n.pr, 4); return OVF.mem + (size_t)o * OVF_SZ;
}
static inline void children(const Node& n, int* ch) {
  for (int a = 0; a < NA; a++) ch[a] = -1;
  for (int c = first_child(n); c >= 0; c = ND[c].sib) ch[ND[c].act] = c;
}
static inline int find_child(const Node& n, int a) {
  for (int c = first_child(n); c >= 0; c = ND[c].sib) if (ND[c].act == a) return c;
  return -1;
}

// the child of node i by action a, created if missing (cs: the child's state). claim: a new unsolved child is marked
// as being evaluated by the caller. -1: the node array is full.
// hq: the value of the child if it is h8 (h8_value: its minutes, or 0 if the tour fails the rule)
static int get_child(int i, int a, const S& cs, bool claim, bool& made, float hq) {
  made = false; Node& p = ND[i];
  int c = find_child(p, a);
  if (c >= 0) return c;
  uint8_t f = F_LIVE; AM legal = 0; float q = 0; int nl = 0;  // worked out before taking the lock
  if (cs.pos == H8) { f |= F_EXP | F_SOLVED; q = hq; }
  else {
    legal = legal_mask(cs);
    if (!legal || (DEAD_BUDGET > 0 && dead_lookahead3(cs, DEAD_BUDGET) == 1)) f |= F_EXP | F_SOLVED;
    else { nl = __builtin_popcountll(legal); if (claim) f |= F_PEND; }
  }
  lock(p);
  c = find_child(p, a);
  if (c < 0) {
    long long k = slab_alloc(NODES, 0);
    if (k >= 0) {
      Node& n = ND[k];
      n.child = -1; n.sib = p.child; n.V = 0; n.Q = n.floor = q; n.N = 0; n.legal = legal; n.last = EPOCH;
      n.act = (uint8_t)a; n.nl = (uint8_t)nl; n.ver = NET_VER; n.dead = 0; n.flags = f;
      __atomic_store_n(&p.child, (int)k, __ATOMIC_RELEASE);
      c = (int)k; made = true;
    }
  }
  unlock(p);
  return c;
}

// recompute node i's value from its evaluated children; returns whether anything changed
static bool refresh(int i) {
  Node& n = ND[i];
  uint8_t f = flg(n);
  if (f & F_DEADP) return false;  // exact: proven dead (its children may still hold network values)
  float q = -1, of = ldf(n.floor), fl = of; bool all = (f & F_EXP) != 0; int cnt = 0;
  for (int c = first_child(n); c >= 0; c = ND[c].sib) {
    const Node& k = ND[c]; uint8_t fk = flg(k); cnt++;
    fl = max(fl, ldf(k.floor));  // a real finish, evaluated or not (imported lines, sites walked to through them)
    if (!(fk & F_EXP)) { all = false; continue; }
    q = max(q, ldf(k.Q));
    if (!(fk & F_SOLVED)) all = false;
  }
  if (AM dm = deadm(n) & n.legal) { cnt += __builtin_popcountll(dm); q = max(q, 0.f); }  // freed dead children
  if (cnt < n.nl) all = false;  // an action not tried yet
  float oq = ldf(n.Q), nq = q >= 0 ? q : oq;
  nq = qcap(max(nq, fl), fl);
  bool changed = false;
  if (nq != oq) { stf(n.Q, nq); changed = true; }
  if (fl > of) { atomic_max_f(n.floor, fl); changed = true; }  // verified: never drops
  if (all && !(f & F_SOLVED)) { flg_or(n, F_SOLVED); changed = true; }
  return changed;
}

// ---------------------------------------------------------------------------------------------------------------
// games
struct Game {
  int cur = 0, pending = -1, sims = 0;
  S cs, ps;                   // the cursor's state; the pending leaf's state
  vector<int> path, sp;       // nodes from the root to the cursor; nodes of the current simulation (cursor first)
  vector<uint8_t> acts;       // actions from a1 to the cursor
  uint64_t hash = 0;          // of acts (fork dedupe)
  bool greedy = false, noised = false;
  double cmul = 1;            // this game's share of CPUCT (lognormal, CPUCT_SIGMA)
  float NP[NA];               // the cursor's noised priors, legal-action order
  std::mt19937_64 rng;
};
static vector<Game> GAMES;
static int ROOT = 0;
static const uint64_t H0 = 0x6A09E667F3BCC908ULL;
static inline uint64_t mixh(uint64_t h, int a) { h = (h ^ (uint64_t)(a + 1)) * 0x9E3779B97F4A7C15ULL; return h ^ (h >> 29); }

static std::mutex MU;  // best
static string BEST_TEXT;
// per-window stats
static std::atomic<long long> ST_REEVAL{0}, ST_SDEAD{0}, ST_SPROBE{0}, ST_SITE{0}, ST_IMPORTED{0};
static std::atomic<long long> ST_GAMES{0}, ST_FIN{0}, ST_SUM{0}, ST_MAXO{0}, ST_EVALS{0}, ST_TREEFIN{0}, ST_SOLVED{0},
    ST_MOVES{0}, ST_BLOCKED{0}, ST_LEN{0}, ST_FPUSH{0}, ST_FTAKE{0}, ST_FSTALE{0}, ST_FDUP{0}, ST_ROOTSTART{0},
    ST_SDEPTH{0}, ST_LDEPTH{0}, ST_CDEPTH{0}, ST_OOM{0};
static std::atomic<long long> ST_DEADMARK{0}, ST_RESETS{0};
static long long ST_PRUNES = 0, LAST_FREED = 0; static double LAST_PRUNE_S = 0, LAST_AGE_S = 0;

static void note_tour(const vector<uint8_t>& acts, long long T) {
  if (T <= BEST.load()) return;
  std::lock_guard<std::mutex> lk(MU);
  if (T <= BEST.load()) return;
  BEST = T; BEST_TEXT = tour_text(acts);
}
// a finish found in the tree: g's simulation path plus action a into h8
static void found_finish(const Game& g, int a, long long T) {
  ST_TREEFIN++;
  if (T <= BEST.load()) return;
  vector<uint8_t> t = g.acts;
  for (size_t k = 1; k < g.sp.size(); k++) t.push_back(ND[g.sp[k]].act);
  t.push_back((uint8_t)a);
  note_tour(t, T);
}

// forks: a max-heap on the value, trimmed to FORK_CAP when it doubles; SEEN drops repeats (lossy)
struct Fork { float pri; vector<uint8_t> acts; };
static vector<Fork> FORKS;
static std::mutex FMU;
static const int SEEN_LG = 22;
static vector<uint64_t> SEEN;
static inline bool fork_less(const Fork& a, const Fork& b) { return a.pri < b.pri; }
static void push_fork(vector<uint8_t>&& acts, float pri, uint64_t key) {
  std::lock_guard<std::mutex> lk(FMU);
  if (key) { uint64_t& s = SEEN[key >> (64 - SEEN_LG)]; if (s == key) { ST_FDUP++; return; } s = key; }
  FORKS.push_back({pri, std::move(acts)}); std::push_heap(FORKS.begin(), FORKS.end(), fork_less);
  if (FORKS.size() > 2 * FORK_CAP) {
    std::nth_element(FORKS.begin(), FORKS.begin() + FORK_CAP, FORKS.end(), [](const Fork& a, const Fork& b) { return a.pri > b.pri; });
    FORKS.resize(FORK_CAP); std::make_heap(FORKS.begin(), FORKS.end(), fork_less);
  }
}
static bool pop_fork(vector<uint8_t>& acts, float& pri) {
  std::lock_guard<std::mutex> lk(FMU);
  if (FORKS.empty()) return false;
  std::pop_heap(FORKS.begin(), FORKS.end(), fork_less);
  pri = FORKS.back().pri; acts = std::move(FORKS.back().acts); FORKS.pop_back();
  return true;
}

// put g at the end of acts (nodes created where missing); false if the line is illegal, inside an exact subtree, or
// the node array is full
static bool walk(Game& g, const vector<uint8_t>& acts) {
  g.path.assign(1, ROOT); g.acts.clear(); g.hash = H0; touch(ND[ROOT]);
  S s = start_state(); int i = ROOT;
  for (uint8_t a : acts) {
    if (flg(ND[i]) & F_SOLVED) return false;
    int q; if (act_legal(s, a, q) < 0) return false;
    if (deadm(ND[i]) >> a & 1) return false;  // proven dead earlier
    S ns = s; step_state(ns, a);
    bool made; int c = get_child(i, a, ns, false, made, ns.pos == H8 ? h8_value(g.acts, NOACTS, a, ns.T) : 0.f);
    if (c < 0) return false;
    touch(ND[c]); g.path.push_back(c); g.acts.push_back(a); g.hash = mixh(g.hash, a); i = c; s = ns;
  }
  if (flg(ND[i]) & F_SOLVED) return false;
  g.cur = i; g.cs = s;
  return true;
}

// push sites: tours (actions) a game may restart in, cut at a random depth in [SITE_KMIN, SITE_KMAX]
static vector<vector<uint8_t>> SITES;
static int SITE_KMIN = 8, SITE_KMAX = 60;
static std::mutex SMU;

static void start_game(Game& g) {
  g.greedy = std::uniform_real_distribution<double>(0, 1)(g.rng) < GREEDY;
  g.cmul = CPUCT_SIGMA > 0 ? min(8.0, max(0.125, exp(std::normal_distribution<double>(0, CPUCT_SIGMA)(g.rng)))) : 1.0;
  g.noised = false; g.sims = 0; g.pending = -1; g.sp.clear();
  if (P_SITE > 0 && std::uniform_real_distribution<double>(0, 1)(g.rng) < P_SITE) {
    vector<uint8_t> acts;
    {
      std::lock_guard<std::mutex> lk(SMU);
      if (!SITES.empty()) {
        const vector<uint8_t>& t = SITES[std::uniform_int_distribution<size_t>(0, SITES.size() - 1)(g.rng)];
        int hi = min<int>(SITE_KMAX, (int)t.size() - 2), lo = min(SITE_KMIN, hi);
        if (hi >= 0) acts.assign(t.begin(), t.begin() + std::uniform_int_distribution<int>(lo, hi)(g.rng));
      }
    }
    if (!acts.empty() && walk(g, acts)) { ST_SITE++; ST_SDEPTH += (long long)g.path.size() - 1; return; }
  }
  if (P_FORK > 0 && std::uniform_real_distribution<double>(0, 1)(g.rng) < P_FORK) {
    vector<uint8_t> acts; float pri;
    for (int t = 0; t < 8 && pop_fork(acts, pri); t++) {
      if (!walk(g, acts)) continue;
      Node& n = ND[g.cur];
      float q = ldf(n.Q);
      if ((flg(n) & F_EXP) && q < pri - FORK_STALE) {  // searched since and found worse: back in at its new value
        if (q > 0) push_fork(std::move(acts), q, 0);
        ST_FSTALE++; continue;
      }
      ST_FTAKE++; ST_SDEPTH += (long long)g.path.size() - 1;
      return;
    }
  }
  g.path.assign(1, ROOT); g.acts.clear(); g.hash = H0; g.cur = ROOT; g.cs = start_state(); touch(ND[ROOT]);
  ST_ROOTSTART++;
}

// dead_lookahead with a 16x bigger table (budgets up to ~15k expansions): proofs for stuck games' paths
static int dead_lookahead_big(const S& s0, int budget) {  // extended moves (mz3)
  static thread_local vector<uint64_t> key; static thread_local vector<uint32_t> gen; static thread_local uint32_t G = 0;
  static thread_local vector<S> stk;
  return dead_x(s0, budget, 17, key, gen, G, stk);
}
// a game that got stuck: walk back up its path proving positions dead (exact, so a verified 0 for training and the
// search never enters them again) until one cannot be proven; then refresh the ancestors
static void prove_stuck(Game& g) {
  if (STUCK_BUDGET <= 0 || g.path.size() < 2) return;
  vector<S> st(g.acts.size() + 1); st[0] = start_state();
  for (size_t k = 0; k < g.acts.size(); k++) { st[k + 1] = st[k]; step_state(st[k + 1], g.acts[k]); }
  int k = (int)g.path.size() - 1, top = -1;
  for (; k >= 1; k--) {
    Node& n = ND[g.path[k]]; uint8_t f = flg(n);
    if (ldf(n.floor) > 0) break;                                          // a finish exists below
    if ((f & F_SOLVED) && ldf(n.Q) <= 0) { top = k; continue; }          // already exact and dead
    if (f & F_SOLVED) break;
    ST_SPROBE++;
    if (dead_lookahead_big(st[k], STUCK_BUDGET) != 1) break;
    stf(n.Q, 0.f); flg_or(n, (uint8_t)(F_DEADP | F_SOLVED | F_EXP)); ST_SDEAD++; top = k;
  }
  if (top >= 1) for (int j = top - 1; j >= 0; j--) if (!refresh(g.path[j])) break;
}

static void end_game(Game& g, long long outcome, bool finished) {
  if (!finished) prove_stuck(g);
  for (int i : g.path) touch(ND[i]);  // keeps "no node older than its children" for the subtree it searched last
  ST_GAMES++; ST_LEN += (long long)g.acts.size();
  if (finished) {
    ST_FIN++; ST_SUM += outcome;
    long long m = ST_MAXO.load(); while (outcome > m && !ST_MAXO.compare_exchange_weak(m, outcome)) {}
    note_tour(g.acts, outcome);
  }
  start_game(g);
}

// recompute values up the simulation path (visits were counted on the way down), then carry on above the cursor
// while they change
static void backup(Game& g) {
  bool go = true;
  for (int k = (int)g.sp.size() - 2; k >= 0 && go; k--) go = refresh(g.sp[k]);
  if (go) for (int k = (int)g.path.size() - 2; k >= 0; k--) if (!refresh(g.path[k])) break;
}
static inline void enter(Game& g, int i) { g.sp.push_back(i); Node& n = ND[i]; touch(n); __atomic_fetch_add(&n.N, 1, __ATOMIC_RELAXED); }
static inline void unwind(Game& g) { for (int i : g.sp) __atomic_fetch_sub(&ND[i].N, 1, __ATOMIC_RELAXED); g.sp.clear(); }

// one walk down from the cursor, avoiding the nodes in ex. Returns a leaf to evaluate (claimed; state in g.ps), -1 if
// the simulation ended at an exact node (backed up), -2 if blocked by other games' evaluations (*blk: the node to
// avoid next time; visits undone), -3 if the node array is full
static int descend(Game& g, const int* ex, int nex, int* blk) {
  g.sp.clear(); int i = g.cur; S& s = g.ps; s = g.cs;
  for (;;) {
    Node& n = ND[i]; enter(g, i);
    uint8_t f = flg(n);
    if (f & F_SOLVED) { backup(g); return -1; }
    if (!(f & F_EXP)) {
      while (!(f & (F_EXP | F_PEND)))
        if (__atomic_compare_exchange_n(&n.flags, &f, (uint8_t)(f | F_PEND), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return i;
      if (!(f & F_EXP)) { *blk = i; unwind(g); return -2; }  // another game is evaluating it
    }
    if (REEVAL && __atomic_load_n(&n.ver, __ATOMIC_RELAXED) != NET_VER) {  // evaluated by an older network: again
      while (!(f & (F_PEND | F_SOLVED)))
        if (__atomic_compare_exchange_n(&n.flags, &f, (uint8_t)(f | F_PEND), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) { ST_REEVAL++; return i; }
      // another game is re-evaluating it: search on with the old priors
    }
    int ch[NA]; children(n, ch);
    const bool root = i == g.cur;
    int ba = -1;
    if (ROOT_ALL && root)  // root completion: a value for every legal move first
      for (AM m = n.legal & ~deadm(n); m; m &= m - 1) if (ch[__builtin_ctzll(m)] < 0) { ba = __builtin_ctzll(m); break; }
    if (ba < 0) {
      uint8_t fc[NA];
      float V = ldf(n.V), lo = V, hi = V;
      for (AM m = n.legal; m; m &= m - 1) {
        int a = __builtin_ctzll(m), c = ch[a];
        if (c < 0) continue;
        fc[a] = flg(ND[c]);
        if (fc[a] & F_EXP) { float q = ldf(ND[c].Q); lo = min(lo, q); hi = max(hi, q); }
        else if (ldf(ND[c].floor) > 0) hi = max(hi, ldf(ND[c].floor));  // an imported line not evaluated yet
      }
      double rng = hi - lo, sq = sqrt((double)max(1, ldi(n.N))), best = -1e30; int k = 0, blocked = 0;
      const uint8_t* P = priors(n); const AM dm = deadm(n);
      for (AM m = n.legal; m; m &= m - 1, k++) {
        int a = __builtin_ctzll(m), c = ch[a]; float q = V; int cn = 0;
        if (c < 0 && (dm >> a & 1)) continue;  // proven dead (child freed): like a solved child
        if (c >= 0) {
          uint8_t x = fc[a];
          if (x & F_SOLVED) continue;
          bool out = false; for (int e = 0; e < nex; e++) out |= ex[e] == c;
          if (out || (!(x & F_EXP) && (x & F_PEND))) { blocked++; continue; }
          cn = ldi(ND[c].N);
          if (x & F_EXP) q = ldf(ND[c].Q);
          else q = max(V, ldf(ND[c].floor));
        }
        double p = root && g.noised ? (double)g.NP[k] : (double)PDEC[P[k]];
        double qn = rng > 1 ? (q - lo) / rng : 0.5;
        double sc = qn + CPUCT * g.cmul * p * sq / (1 + cn);
        if (sc > best) { best = sc; ba = a; }
      }
      if (ba < 0) {
        if (blocked) { *blk = i; unwind(g); return -2; }
        refresh(i); flg_or(n, F_SOLVED); backup(g); return -1;  // every move leads to an exact child
      }
    }
    int c = ch[ba];
    if (c < 0) {
      S ns = s; step_state(ns, ba);
      float hq = 0;
      if (ns.pos == H8) { vector<uint8_t> mid; for (size_t k = 1; k < g.sp.size(); k++) mid.push_back(ND[g.sp[k]].act); hq = h8_value(g.acts, mid, ba, ns.T); }
      bool made; c = get_child(i, ba, ns, true, made, hq);
      if (c < 0) { unwind(g); return -3; }
      if (made && ns.pos == H8 && ldf(ND[c].Q) > 0) found_finish(g, ba, ns.T);
      s = ns; i = c;
      if (made && !(flg(ND[c]) & F_SOLVED)) { enter(g, c); return c; }
      continue;
    }
    step_state(s, ba); i = c;
  }
}
// a descent that runs into other games' evaluations retries without the subtree that blocked it
static int select_leaf(Game& g) {
  int ex[8], nex = 0;
  for (;;) {
    int blk = -1, r = descend(g, ex, nex, &blk);
    if (r != -2 || blk == g.cur || nex == 8) return r;
    ex[nex++] = blk;
  }
}

// the network's answer for leaf i: priors (softmax over the legal actions), value
static bool expand(int i, const float* logit, float value) {
  Node& n = ND[i];
  if (flg(n) & F_DEADP) { flg_and(n, (uint8_t)~F_PEND); return true; }  // proven dead meanwhile: nothing to update
  const bool again = (flg(n) & F_EXP) != 0;  // a re-evaluation by a newer network: priors and value replaced
  int nl = n.nl; float e[NA], mx = -1e30f;
  for (AM m = n.legal; m; m &= m - 1) mx = max(mx, logit[__builtin_ctzll(m)]);
  double z = 0; int k = 0;
  for (AM m = n.legal; m; m &= m - 1, k++) { e[k] = expf(logit[__builtin_ctzll(m)] - mx); z += e[k]; }
  uint8_t* P = n.pr;
  if (nl > INLINE && again) {
    uint32_t o; memcpy(&o, n.pr, 4); P = OVF.mem + (size_t)o * OVF_SZ;
  } else if (nl > INLINE) {
    long long o = slab_alloc(OVF, 1);
    if (o < 0) { flg_and(n, (uint8_t)~F_PEND); ST_OOM++; return false; }
    uint32_t o32 = (uint32_t)o; memcpy(n.pr, &o32, 4);
    P = OVF.mem + (size_t)o * OVF_SZ; P[OVF_USE] = 1;
    flg_or(n, F_OVF);
  }
  for (k = 0; k < nl; k++) P[k] = penc((float)(e[k] / z));
  float v = min(max(value, 0.f), 30000.f);
  stf(n.V, v); stf(n.Q, qcap(max(v, ldf(n.floor)), ldf(n.floor)));  // refresh below puts back the max of evaluated children, if any
  __atomic_store_n(&n.ver, NET_VER, __ATOMIC_RELAXED);
  flg_or(n, F_EXP); flg_and(n, (uint8_t)~F_PEND);
  if (first_child(n) >= 0) refresh(i);  // children made before it was evaluated (a fork's line, a played move)
  return true;
}

static void root_noise(Game& g) {
  const Node& r = ND[g.cur]; const uint8_t* P = priors(r);
  for (int k = 0; k < r.nl; k++) g.NP[k] = PDEC[P[k]];
  g.noised = true;
  if (g.greedy || DIR_EPS <= 0 || !r.nl) return;
  std::gamma_distribution<double> gd(DIR_ALPHA, 1.0);
  double d[NA], z = 0;
  for (int k = 0; k < r.nl; k++) { d[k] = gd(g.rng); z += d[k]; }
  if (z <= 0) return;
  for (int k = 0; k < r.nl; k++) g.NP[k] = (float)((1 - DIR_EPS) * g.NP[k] + DIR_EPS * d[k] / z);
}

// the search at the cursor is done: play a move (and queue the close alternatives as forks). false: node array full
static bool play_move(Game& g) {
  Node& r = ND[g.cur]; uint8_t f = flg(r);
  if ((f & F_SOLVED) && ldf(r.Q) <= 0 && ldf(r.floor) <= 0) { end_game(g, 0, false); return true; }  // dead end
  int ch[NA]; children(r, ch);
  const uint8_t* P = priors(r);
  float Pa[NA] = {0}; { int k = 0; for (AM m = r.legal; m; m &= m - 1, k++) Pa[__builtin_ctzll(m)] = PDEC[P[k]]; }
  float V = ldf(r.V), lo = V, hi = V, Qa[NA]; bool ev[NA];
  int maxn = 0, bq = -1; float bqv = -1;
  for (int a = 0; a < NA; a++) {
    ev[a] = false;
    int c = ch[a];
    if (c < 0 || !(r.legal >> a & 1) || !(flg(ND[c]) & F_EXP)) continue;
    ev[a] = true; Qa[a] = ldf(ND[c].Q);
    lo = min(lo, Qa[a]); hi = max(hi, Qa[a]); maxn = max(maxn, ldi(ND[c].N));
    if (Qa[a] > bqv) { bqv = Qa[a]; bq = a; }
  }
  double rng = hi - lo, sig = C_SCALE * (C_VISIT + maxn), pi[NA], mx = -1e300;
  const AM dm = deadm(r);
  for (int a = 0; a < NA; a++) {
    if (!(r.legal >> a & 1) || (ch[a] < 0 && (dm >> a & 1))) { pi[a] = -1e300; continue; }
    if (PI_TEMP > 0) {
      double q = ev[a] ? Qa[a] : (bq >= 0 ? min(V, bqv) : V), ref = bq >= 0 ? max((double)bqv, q) : q;
      pi[a] = PI_PRIOR * log(max(1e-8, (double)Pa[a])) + (q - ref) / PI_TEMP;
    } else {
      float q = ev[a] ? Qa[a] : V;
      double qn = rng > 1 ? (q - lo) / rng : 0.5;
      pi[a] = log(max(1e-8, (double)Pa[a])) + sig * qn;
    }
    mx = max(mx, pi[a]);
  }
  double z = 0; for (int a = 0; a < NA; a++) { pi[a] = pi[a] < -1e299 ? 0 : exp(pi[a] - mx); z += pi[a]; }
  if (!(z > 0)) { end_game(g, 0, false); return true; }  // every move proven dead
  for (int a = 0; a < NA; a++) pi[a] /= z;
  int a = -1;
  if ((f & F_SOLVED) && bq >= 0) { a = bq; ST_SOLVED++; }
  else if (g.greedy || TAU <= 0) { double b = -1; for (int k = 0; k < NA; k++) if (pi[k] > b) { b = pi[k]; a = k; } }
  else {
    double w[NA], t = 0; for (int k = 0; k < NA; k++) { w[k] = pi[k] > 0 ? pow(pi[k], 1.0 / TAU) : 0; t += w[k]; }
    double u = std::uniform_real_distribution<double>(0, t)(g.rng), acc = 0;
    for (int k = 0; k < NA; k++) { if (w[k] <= 0) continue; acc += w[k]; a = k; if (acc >= u) break; }
  }
  if (FORK_MARGIN >= 0 && bq >= 0 && !(f & F_SOLVED))
    for (int b = 0; b < NA; b++) {
      if (b == a || !ev[b] || Qa[b] <= 0 || Qa[b] < bqv - FORK_MARGIN || (flg(ND[ch[b]]) & F_SOLVED)) continue;
      vector<uint8_t> t; t.reserve(g.acts.size() + 1); t = g.acts; t.push_back((uint8_t)b);
      push_fork(std::move(t), Qa[b], mixh(g.hash, b) | 1); ST_FPUSH++;
    }
  S ns = g.cs; int q, d = act_legal(ns, a, q); apply_move(ns, d, q);
  int c = ch[a]; bool made = false;
  if (c < 0) { c = get_child(g.cur, a, ns, false, made, q == H8 ? h8_value(g.acts, NOACTS, a, ns.T) : 0.f); if (c < 0) { ST_OOM++; return false; } }
  touch(ND[c]);
  g.acts.push_back((uint8_t)a); g.path.push_back(c); g.hash = mixh(g.hash, a);
  g.cur = c; g.cs = ns; g.sims = 0; g.noised = false; ST_MOVES++;
  if (q == H8) {
    if (made) ST_TREEFIN++;
    if (ldf(ND[c].Q) > 0) end_game(g, ns.T, true); else end_game(g, 0, false);  // a finish that fails the rule: dead end
    return true;
  }
  const Node& cn = ND[c];
  if ((flg(cn) & F_SOLVED) && ldf(cn.Q) <= 0 && ldf(cn.floor) <= 0) end_game(g, 0, false);  // stuck or proven dead
  return true;
}

// advance game g until it has a leaf waiting for the network (or is blocked this step)
static void run_game(Game& g) {
  for (int guard = 0; guard < 100000; guard++) {
    Node& r = ND[g.cur]; uint8_t f = flg(r);
    if ((f & F_SOLVED) || (g.sims >= SIMS && (f & F_EXP))) { if (!play_move(g)) { g.pending = -1; return; } continue; }
    if ((f & F_EXP) && !g.noised) root_noise(g);
    int leaf = select_leaf(g);
    if (leaf >= 0) { g.pending = leaf; return; }
    if (leaf == -1) { g.sims++; continue; }
    g.pending = -1;
    if (leaf == -2) ST_BLOCKED++; else ST_OOM++;
    return;
  }
  end_game(g, 0, false); g.pending = -1;  // pathological: should not happen
}

// ---------------------------------------------------------------------------------------------------------------
// persistent worker threads (a step takes a few ms, too short to start threads for each one); the caller works too
struct Pool {
  vector<std::thread> th; std::mutex m; std::condition_variable cv, done;
  std::function<void(int)> job; int n = 0, busy = 0; std::atomic<int> next{0}; uint64_t gen = 0;
  explicit Pool(int T) { for (int t = 0; t < T - 1; t++) th.emplace_back([this] { loop(); }); }
  void work() { for (int i; (i = next.fetch_add(4)) < n;) for (int j = i; j < min(n, i + 4); j++) job(j); }
  void loop() {
    uint64_t seen = 0;
    for (;;) {
      std::unique_lock<std::mutex> lk(m);
      cv.wait(lk, [&] { return gen != seen; });
      seen = gen; lk.unlock();
      work();
      lk.lock(); if (--busy == 0) done.notify_one();
    }
  }
  void run(int n_, std::function<void(int)> f) {
    { std::lock_guard<std::mutex> lk(m); job = std::move(f); n = n_; next = 0; busy = (int)th.size(); gen++; }
    cv.notify_all();
    work();
    std::unique_lock<std::mutex> lk(m); done.wait(lk, [&] { return busy == 0; });
  }
};
static Pool* POOL = nullptr; static int POOL_T = 0;
template <class F> static void parallel(int n, F f) {
  int T = max(1, THREADS);
  if (!POOL || POOL_T != T) { POOL = new Pool(T); POOL_T = T; }
  POOL->run(n, f);
}

// ---------------------------------------------------------------------------------------------------------------
// pruning
static double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static vector<std::pair<uint32_t, double>> EPOCH_T;  // (step, time) every 64 steps
static uint32_t T_PREV = 0;
static double epoch_time(uint32_t e) {
  auto it = std::upper_bound(EPOCH_T.begin(), EPOCH_T.end(), std::make_pair(e, 1e300));
  return it == EPOCH_T.begin() ? (EPOCH_T.empty() ? now_s() : EPOCH_T.front().second) : std::prev(it)->second;
}

// Pruning key: the step of the last visit, plus a bonus of up to BON_MAX steps for a verified floor within BONUS_WIDTH
// minutes of the best tour (BON_MAX = BONUS_MULT x the age window of the last prune). Both terms never decrease from a
// child to its parent (paths are stamped; floors are maxed upwards), so the nodes below a key threshold are still a
// union of whole subtrees.
static uint64_t BON_MAX = 0; static float BON_LO = 0, BON_W = 1;
static void set_bonus() {
  long long b = BEST.load();
  uint32_t win = EPOCH > T_PREV ? EPOCH - T_PREV : 1;
  BON_MAX = (b > 0 && BONUS_MULT > 0) ? (uint64_t)(BONUS_MULT * win) : 0;
  BON_W = (float)max(1.0, BONUS_WIDTH); BON_LO = (float)b - BON_W;
}
static inline uint64_t keyof(const Node& n) {
  uint64_t k = n.last;
  if (BON_MAX && n.floor > BON_LO) k += (uint64_t)(BON_MAX * min(1.f, (n.floor - BON_LO) / BON_W));
  return k;
}

// free the nodes with the lowest keys (least recently visited, minus the bonus) until PRUNE_TO of the array is in use. Paths of the games are stamped first,
// so a node is never older than its children and the freed set is a union of whole subtrees; the last steps' nodes
// (both halves' pending leaves) are always kept.
static void prune() {
  double t0 = now_s();
  for (auto& g : GAMES) for (int i : g.path) touch(ND[i]);
  set_bonus();
  const uint32_t E = EPOCH; const size_t hw = NODES.high(), CH = 1 << 20; const int nch = (int)((hw + CH - 1) / CH);
  const int NB = 4096; const uint32_t w = (E - T_PREV) / NB + 1;
  vector<long long> hist(NB, 0); std::mutex hm;
  parallel(nch, [&](int c) {
    vector<long long> h(NB, 0);
    for (size_t i = (size_t)c * CH, e = min(hw, i + CH); i < e; i++) {
      const Node& n = ND[i];
      if (n.flags & F_LIVE) { uint64_t k = keyof(n); h[min<uint64_t>(NB - 1, (k >= E ? 0 : E - k) / w)]++; }
    }
    std::lock_guard<std::mutex> lk(hm); for (int k = 0; k < NB; k++) hist[k] += h[k];
  });
  long long need = NODES.live.load() - (long long)(PRUNE_TO * NODES.cap), acc = 0; int kb = NB;
  if (OVF.live.load() > PRUNE_AT * OVF.cap)  // overflow blocks full first: free the same share of nodes
    need = max(need, (long long)(NODES.live.load() * (1 - PRUNE_TO / PRUNE_AT)));
  while (kb > 0 && acc < need) acc += hist[--kb];
  uint32_t age = max<uint32_t>((uint32_t)kb * w, 4);  // free nodes at least this many steps old
  if (age > E) age = E;
  const uint32_t t = E - age + 1;                      // i.e. last < t
  parallel(nch, [&](int c) {  // kept nodes drop their freed children (and remember the dead ones)
    long long dmk = 0;
    for (size_t i = (size_t)c * CH, e = min(hw, i + CH); i < e; i++) {
      Node& n = ND[i];
      if (!(n.flags & F_LIVE) || keyof(n) < t) continue;
      int* link = &n.child;
      AM dm = 0;
      while (*link >= 0) {
        Node& k = ND[*link];
        if (keyof(k) < t) { if (is_dead(k)) dm |= 1ULL << k.act; *link = k.sib; } else link = &k.sib;
      }
      if (dm) { n.dead |= dm; dmk += __builtin_popcountll(dm); }
    }
    ST_DEADMARK += dmk;
  });
  std::atomic<long long> fr{0}, ofr{0};
  parallel(nch, [&](int c) {  // free, and list the free slots (chunks are whole bitmap words)
    long long f = 0, of = 0;
    size_t b = (size_t)c * CH, e = min(hw, b + CH);
    for (size_t wd = b / 64; wd * 64 < e; wd++) {
      uint64_t bits = 0;
      for (int j = 0; j < 64; j++) {
        size_t i = wd * 64 + j; if (i >= e) break;
        Node& n = ND[i];
        if ((n.flags & F_LIVE) && keyof(n) < t) {
          if (n.flags & F_OVF) { uint32_t o; memcpy(&o, n.pr, 4); OVF.mem[(size_t)o * OVF_SZ + OVF_USE] = 0; of++; }
          n.flags = 0; f++;
        }
        if (!n.flags) bits |= 1ULL << j;
      }
      NODES.freebits[wd] = bits;
    }
    fr += f; ofr += of;
  });
  const size_t ohw = OVF.high(), onw = (ohw + 63) / 64, OCH = 1 << 14;
  parallel((int)((onw + OCH - 1) / OCH), [&](int c) {
    for (size_t wd = (size_t)c * OCH, e = min(onw, wd + OCH); wd < e; wd++) {
      uint64_t bits = 0;
      for (int j = 0; j < 64; j++) { size_t i = wd * 64 + j; if (i < ohw && !OVF.mem[i * OVF_SZ + OVF_USE]) bits |= 1ULL << j; }
      OVF.freebits[wd] = bits;
    }
  });
  NODES.nwords = (hw + 63) / 64; NODES.scan = 0; NODES.live -= fr.load(); NODES.gen++;
  OVF.nwords = onw; OVF.scan = 0; OVF.live -= ofr.load(); OVF.gen++;
  T_PREV = t; ST_PRUNES++; LAST_FREED = fr.load(); LAST_PRUNE_S = now_s() - t0; LAST_AGE_S = now_s() - epoch_time(t);
}

// ---------------------------------------------------------------------------------------------------------------
// training rows: (position, policy target, verified value) in az.py's row layout
#pragma pack(push, 1)
struct Row { Sample s; float pi[NA]; float z; float q; uint32_t legal_lo, legal_hi; uint32_t kind; };  // legal: 64 bits, little-endian
#pragma pack(pop)
static_assert(sizeof(Row) == 448, "Row");
static inline void set_legal(Row& w, AM m) { w.legal_lo = (uint32_t)m; w.legal_hi = (uint32_t)(m >> 32); }
// Row.kind (low byte): tree rows 0 alive (z = floor: best tour found below), 1 proven dead (z = 0), 2 policy only (z = -1);
// corpus rows 3 tour position (z = best tour through it, pi = its move), 4 position on a finished random branch-off
// (z = that tour), 5 proven dead off a tour (z = 0). Bit 8: pi is a policy target.
enum { K_ALIVE = 0, K_DEAD = 1, K_POL = 2, NK = 3, NDB = 32, DB_W = 6 };
static inline uint64_t smix(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL; x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31);
}
// which kind of training row node n gives (-1: none). Value labels only from verified facts: a finish found below
// (floor > 0), or proven dead after the network had evaluated it (solved, floor 0, nl > 0: every move was tried and
// leads to a dead node). Positions at h8 (legal 0, floor > 0) and positions without a move are left out.
static inline int row_kind(const Node& n, int nmin) {
  uint8_t f = n.flags;
  if (!(f & F_LIVE) || !n.legal) return -1;
  if (n.floor > 0) return K_ALIVE;
  if ((f & F_SOLVED) && n.nl > 0 && n.Q <= 0) return K_DEAD;
  if ((f & F_EXP) && !(f & F_SOLVED) && n.N >= nmin) return K_POL;
  return -1;
}
static inline bool policy_target(const Node& n, int nmin, double eps, float* pi) {
  for (int a = 0; a < NA; a++) pi[a] = 0;
  if (!(n.flags & F_EXP) || !n.nl || n.N < nmin || (n.floor <= 0 && (n.flags & F_SOLVED))) return false;
  double tot = 0;
  for (int c = n.child; c >= 0; c = ND[c].sib) if (ND[c].flags & F_LIVE) { int k = max(0, ND[c].N); pi[ND[c].act] += (float)k; tot += k; }
  if (tot < nmin / 2) { for (int a = 0; a < NA; a++) pi[a] = 0; return false; }
  int nl = __builtin_popcountll(n.legal);
  for (int a = 0; a < NA; a++) pi[a] = (n.legal >> a & 1) ? (float)((1 - eps) * pi[a] / tot + eps / nl) : 0.f;
  return true;
}
struct HItem { int node; int depth; S s; };
static inline int dbucket(int depth) { return min(NDB - 1, depth / DB_W); }

extern "C" {
// Sample about `target` training rows from the live tree (between steps only): every node with a row kind is
// counted per (kind, depth bucket), then each stratum is sampled at the rate that gives each kind its share
// (share[3]) spread as evenly over depth as the counts allow. Returns the rows written to out (at most cap).
// st: 0-2 nodes per kind, 3-5 rows per kind, 6 rows with a policy target, 7 seconds, 8 nodes walked.
long long mz2_harvest(Row* out, long long cap, double target, const double* share, int nmin, double eps, unsigned seed, double* st) {
  double t0 = now_s();
  for (auto& g : GAMES) for (int i : g.path) touch(ND[i]);
  // top of the tree, level by level, until the frontier is wide enough to split over threads
  vector<HItem> top, cur, nxt;
  cur.push_back({ROOT, 0, start_state()});
  while (!cur.empty() && cur.size() < 4096 && cur[0].depth < 60) {
    nxt.clear();
    for (auto& it : cur) {
      top.push_back(it);
      for (int c = ND[it.node].child; c >= 0; c = ND[c].sib) {
        if (!(ND[c].flags & F_LIVE)) continue;
        HItem h; h.node = c; h.depth = it.depth + 1; h.s = it.s; step_state(h.s, ND[c].act); nxt.push_back(h);
      }
    }
    cur.swap(nxt);
  }
  const int nf = (int)cur.size();
  // pass 1: counts
  vector<array<long long, NK * NDB>> cnt(nf + 1);
  for (auto& c : cnt) c.fill(0);
  for (auto& it : top) { int k = row_kind(ND[it.node], nmin); if (k >= 0) cnt[nf][k * NDB + dbucket(it.depth)]++; }
  std::atomic<long long> walked{(long long)top.size()};
  parallel(nf, [&](int f) {
    vector<std::pair<int, int>> stk; stk.push_back({cur[f].node, cur[f].depth}); long long w = 0;
    auto& C = cnt[f];
    while (!stk.empty()) {
      auto [i, d] = stk.back(); stk.pop_back(); w++;
      int k = row_kind(ND[i], nmin); if (k >= 0) C[k * NDB + dbucket(d)]++;
      for (int c = ND[i].child; c >= 0; c = ND[c].sib) if (ND[c].flags & F_LIVE) stk.push_back({c, d + 1});
    }
    walked += w;
  });
  array<long long, NK * NDB> tot; tot.fill(0);
  for (auto& c : cnt) for (int j = 0; j < NK * NDB; j++) tot[j] += c[j];
  // rates: water-filling per kind (the same cap K for every depth bucket, buckets below K taken whole)
  double rate[NK * NDB];
  for (int k = 0; k < NK; k++) {
    double want = target * share[k];
    vector<long long> v; for (int b = 0; b < NDB; b++) if (tot[k * NDB + b] > 0) v.push_back(tot[k * NDB + b]);
    std::sort(v.begin(), v.end());
    double K = 0, left = want; size_t m = v.size();
    for (size_t j = 0; j < v.size(); j++) {
      double even = left / (double)(m - j);
      if ((double)v[j] <= even) { left -= (double)v[j]; K = (double)v[j]; continue; }
      K = even; break;
    }
    for (int b = 0; b < NDB; b++) { long long c = tot[k * NDB + b]; rate[k * NDB + b] = c > 0 ? min(1.0, K / (double)c) : 0; }
  }
  // pass 2: rows
  vector<vector<Row>> rows(nf + 1);
  const uint64_t SEED = smix(seed);
  auto visit = [&](int i, int d, const S& s, vector<Row>& R) {
    const Node& n = ND[i]; int k = row_kind(n, nmin); if (k < 0) return;
    double r = rate[k * NDB + dbucket(d)];
    if (r <= 0 || (double)(smix(SEED ^ ((uint64_t)i * 0x9E3779B97F4A7C15ULL)) >> 11) * 0x1.0p-53 >= r) return;
    Row w; to_sample(s, d, w.s);
    bool hp = policy_target(n, nmin, eps, w.pi);
    w.z = k == K_ALIVE ? n.floor : k == K_DEAD ? 0.f : -1.f;
    w.q = (float)n.N; set_legal(w, n.legal); w.kind = (uint32_t)k | (hp ? 256u : 0u);
    if (k == K_POL && !hp) return;
    R.push_back(w);
  };
  for (auto& it : top) visit(it.node, it.depth, it.s, rows[nf]);
  parallel(nf, [&](int f) {
    vector<HItem> stk; stk.push_back(cur[f]);
    auto& R = rows[f];
    while (!stk.empty()) {
      HItem it = stk.back(); stk.pop_back();
      visit(it.node, it.depth, it.s, R);
      for (int c = ND[it.node].child; c >= 0; c = ND[c].sib) {
        if (!(ND[c].flags & F_LIVE)) continue;
        HItem h; h.node = c; h.depth = it.depth + 1; h.s = it.s; step_state(h.s, ND[c].act); stk.push_back(h);
      }
    }
  });
  long long total = 0; for (auto& R : rows) total += (long long)R.size();
  double keep = total > cap ? (double)cap / (double)total : 1.0;
  long long n = 0, byk[NK] = {0, 0, 0}, npol = 0; uint64_t h = SEED ^ 0x5bd1e995;
  for (auto& R : rows) for (auto& w : R) {
    if (n >= cap) break;
    if (keep < 1 && (double)((h = smix(h)) >> 11) * 0x1.0p-53 >= keep) continue;
    out[n++] = w; byk[w.kind & 255]++; npol += (w.kind >> 8) & 1;
  }
  for (int k = 0; k < NK; k++) { long long c = 0; for (int b = 0; b < NDB; b++) c += tot[k * NDB + b]; st[k] = (double)c; st[3 + k] = (double)byk[k]; }
  st[6] = (double)npol; st[7] = now_s() - t0; st[8] = (double)walked.load();
  return n;
}
}  // extern "C"

// ---------------------------------------------------------------------------------------------------------------
// pretraining corpus from tour files
static vector<vector<Mv>> parse_tours(const char* fn) {
  vector<vector<Mv>> out; FILE* f = fopen(fn, "r"); if (!f) return out;
  static thread_local char line[400000];
  while (fgets(line, sizeof line, f)) {
    vector<Mv> t; S s = start_state(); char* p = line; int w; char sq[8]; bool bad = false;
    while ((p = strchr(p, '(')) && sscanf(p, "(%d, %2s)", &w, sq) == 2) {
      int q = (sq[0] - 'a') + 8 * (sq[1] - '1'); int n = group_n(s, s.pos); int d = w / max(1, n);
      if (q < 0 || q > 63) { bad = true; break; }
      t.push_back({d, q}); apply_move(s, d, q); p++;
      if (q == H8) break;
    }
    if (!bad && !t.empty() && t.back().q == H8) out.push_back(t);
  }
  fclose(f); return out;
}
static int action_of(const S& s, const Mv& m) {
  int q;
  for (int a = 0; a < NA; a++) if (act_legal(s, a, q) == m.delta && q == m.q) return a;
  return -1;
}
struct CEnt { S s; int depth; float label; int act; int kind; };  // kind 3 tour, 4 finished branch-off, 5 dead

extern "C" {
// Rows for pretraining. files: newline-separated tour files (pairs of lines: minutes, tour). Tours above max_score
// are left out, repeats dropped, at most max_per_file kept per file (random). Each position of each tour: value = best
// kept tour through it, policy = that tour's move. From each tour n_branch random branch-offs (a random position, a
// different legal move, then uniformly random moves until stuck or h8): a finished one labels its positions with its
// minutes; a stuck one is walked back and every position dead_lookahead(hard_budget) proves dead gets 0 (positions
// the search's own check, dead_lookahead(DEAD_BUDGET), already proves are dropped: the network never sees those).
// st: 0 tours kept, 1 tour rows, 2 branch-off finish rows, 3 dead rows, 4 branch-offs, 5 stuck, 6 finished, 7 easy dead dropped.
long long mz2_corpus(const char* files, int max_score, int max_per_file, int n_branch, int hard_budget, unsigned seed,
                     Row* out, long long cap, double* st) {
  init_board(); init_actions();
  for (int c = 0; c < 256; c++) PDEC[c] = c == 255 ? 0.f : expf(-c / 16.f);
  std::mt19937_64 rng(seed);
  vector<vector<Mv>> tours; std::unordered_set<uint64_t> seen;
  {
    string fl(files); size_t a = 0;
    while (a < fl.size()) {
      size_t b = fl.find('\n', a); if (b == string::npos) b = fl.size();
      string fn = fl.substr(a, b - a); a = b + 1;
      if (fn.empty()) continue;
      auto v = parse_tours(fn.c_str()); vector<vector<Mv>> keep;
      for (auto& t : v) {
        S x = start_state(); uint64_t h = H0; bool ok = true;
        for (auto& m : t) { if (action_of(x, m) < 0) { ok = false; break; } apply_move(x, m.delta, m.q); h = mixh(h, m.q * 64 + min(m.delta, 63)); }
        if (!ok || x.T > max_score || !rule_ok_mv(t) || !seen.insert(h).second) continue;
        keep.push_back(t);
      }
      std::shuffle(keep.begin(), keep.end(), rng);
      if ((int)keep.size() > max_per_file) keep.resize(max_per_file);
      for (auto& t : keep) tours.push_back(std::move(t));
    }
  }
  std::unordered_map<uint64_t, int> idx; vector<CEnt> E;
  auto put = [&](const S& s, int depth, float label, int act, int kind) {
    S k = s; k.T = 0;
    uint64_t h = hashS(k, true) ^ ((uint64_t)s.T * 0x9E3779B97F4A7C15ULL);
    auto it = idx.find(h);
    if (it == idx.end()) { idx[h] = (int)E.size(); E.push_back({s, depth, label, act, kind}); return; }
    CEnt& e = E[it->second];
    if (kind == 5) return;                 // known to finish (or already dead)
    if (e.kind == 5) { e = {s, depth, label, act, kind}; return; }  // cannot happen for exact proofs; keep the finish
    if (label > e.label) { e.label = label; if (act >= 0) { e.act = act; e.kind = kind; } }
    else if (e.act < 0 && act >= 0) { e.act = act; e.kind = kind; }
  };
  long long n_tour = 0;
  for (auto& t : tours) {
    S s = start_state(); S x = s; for (auto& m : t) apply_move(x, m.delta, m.q);
    float T = (float)x.T;
    for (size_t k = 0; k < t.size(); k++) { int a = action_of(s, t[k]); put(s, (int)k, T, a, 3); n_tour++; apply_move(s, t[k].delta, t[k].q); }
  }
  // branch-offs, in parallel: each thread keeps its own results
  struct BRes { vector<std::pair<S, int>> fin; vector<float> fint; vector<std::pair<S, int>> dead; long long stuck = 0, done = 0, easy = 0; };
  int nt = (int)tours.size();
  vector<BRes> res(nt);
  parallel(nt, [&](int ti) {
    auto& t = tours[ti]; BRes& R = res[ti];
    std::mt19937_64 r(seed * 7919ULL + ti);
    for (int b = 0; b < n_branch; b++) {
      int k = (int)(r() % t.size());
      S s = start_state(); for (int j = 0; j < k; j++) apply_move(s, t[j].delta, t[j].q);
      int own = action_of(s, t[k]);
      AM m = legal_mask(s) & ~(own >= 0 ? 1ULL << own : 0ULL);
      if (!m) continue;
      vector<std::pair<S, int>> path; int depth = k;
      vector<Mv> mv(t.begin(), t.begin() + k);  // the branch-off's moves from a1 (for the rule check of a finish)
      auto play = [&](int a) { int q, d = act_legal(s, a, q); mv.push_back({d, q}); apply_move(s, d, q); };
      int a = -1; { int c = (int)(r() % __builtin_popcountll(m)); for (AM mm = m; mm; mm &= mm - 1) if (c-- == 0) { a = __builtin_ctzll(mm); break; } }
      path.push_back({s, depth}); play(a); depth++;
      for (;;) {
        if (s.pos == H8) break;
        AM lm = legal_mask(s); path.push_back({s, depth});
        if (!lm) break;
        int c = (int)(r() % __builtin_popcountll(lm));
        for (AM mm = lm; mm; mm &= mm - 1) if (c-- == 0) { a = __builtin_ctzll(mm); break; }
        play(a); depth++;
      }
      if (s.pos == H8 && !rule_ok_mv(mv)) continue;  // a finish that fails the rule: neither alive nor proven dead
      if (s.pos == H8) {
        R.done++;
        for (size_t j = 1; j < path.size(); j++) { R.fin.push_back(path[j]); R.fint.push_back((float)s.T); }
        continue;
      }
      R.stuck++;
      for (int j = (int)path.size() - 1; j >= 1; j--) {
        const S& q = path[j].first;
        if (!legal_mask(q)) continue;  // no move at all: trivially dead, left out
        if (dead_lookahead_big(q, hard_budget) != 1) break;
        if (DEAD_BUDGET > 0 && dead_lookahead3(q, DEAD_BUDGET) == 1) { R.easy++; continue; }
        R.dead.push_back(path[j]);
      }
    }
  });
  long long nfin = 0, ndead = 0, stuck = 0, done = 0, easy = 0;
  for (auto& R : res) {
    for (size_t j = 0; j < R.fin.size(); j++) { put(R.fin[j].first, R.fin[j].second, R.fint[j], -1, 4); nfin++; }
    for (auto& d : R.dead) { put(d.first, d.second, 0.f, -1, 5); ndead++; }
    stuck += R.stuck; done += R.done; easy += R.easy;
  }
  long long n = 0;
  for (auto& e : E) {
    if (n >= cap) break;
    Row& w = out[n++]; to_sample(e.s, e.depth, w.s);
    for (int a = 0; a < NA; a++) w.pi[a] = 0;
    bool hp = e.kind == 3 && e.act >= 0;
    if (hp) w.pi[e.act] = 1;
    w.z = e.kind == 5 ? 0.f : e.label; w.q = 0; set_legal(w, legal_mask(e.s)); w.kind = (uint32_t)e.kind | (hp ? 256u : 0u);
  }
  st[0] = (double)tours.size(); st[1] = (double)n_tour; st[2] = (double)nfin; st[3] = (double)ndead;
  st[4] = (double)(stuck + done); st[5] = (double)stuck; st[6] = (double)done; st[7] = (double)easy;
  return n;
}
}  // extern "C"

// a tour file's tours as actions (dropped: lines that do not replay)
static vector<vector<uint8_t>> tour_actions(const char* fn) {
  vector<vector<uint8_t>> out;
  for (auto& t : parse_tours(fn)) {
    S s = start_state(); vector<uint8_t> acts; bool ok = true;
    for (const Mv& m : t) { int a = action_of(s, m); if (a < 0) { ok = false; break; } acts.push_back((uint8_t)a); step_state(s, a); }
    if (ok && s.pos == H8 && rule_ok_acts(acts)) out.push_back(std::move(acts));
  }
  return out;
}

extern "C" {

// the tree's tour through node i (at state s, reached by acts): follow the child that holds the floor down to h8;
// false if that line was pruned
static bool floor_tour(int i, S s, vector<uint8_t>& acts) {
  for (int guard = 0; guard < 400; guard++) {
    float f = ldf(ND[i].floor); int bc = -1; float bf = -1;
    for (int c = first_child(ND[i]); c >= 0; c = ND[c].sib) if (ldf(ND[c].floor) > bf) { bf = ldf(ND[c].floor); bc = c; }
    if (bc < 0 || bf < f - 0.5f) return false;
    int a = ND[bc].act; step_state(s, a); acts.push_back((uint8_t)a); i = bc;
    if (s.pos == H8) return true;
  }
  return false;
}

// Diverse good tours (see the header), written to path as pairs of lines (minutes, tour). Call between steps.
// st: 0 candidates, 1 tours written, 2 lines lost to pruning, 3 best floor, 4 lowest floor written, 5 nodes visited.
long long mz2_sites(int dstep, int dmax, int per_level, double margin, const char* path, double* st) {
  for (int k = 0; k < 8; k++) st[k] = 0;
  float thr = ldf(ND[ROOT].floor) - (float)margin;
  if (ldf(ND[ROOT].floor) <= 0) return 0;
  struct Cand { float fl; int node, depth; vector<uint8_t> acts; S s; };
  vector<vector<Cand>> lv(dmax / dstep + 1);
  struct Fr { int i, d; S s; vector<uint8_t> acts; };
  vector<Fr> stk; stk.push_back({ROOT, 0, start_state(), {}});
  long long visited = 0, ncand = 0;
  while (!stk.empty()) {
    Fr fr = std::move(stk.back()); stk.pop_back(); visited++;
    if (fr.d > 0 && fr.d % dstep == 0) {  // keep the best few per level (a min-heap on the floor)
      auto& L = lv[fr.d / dstep]; float fl = ldf(ND[fr.i].floor); size_t capl = (size_t)per_level * 4;
      auto gt = [](const Cand& a, const Cand& b) { return a.fl > b.fl; };
      if (L.size() < capl) { L.push_back({fl, fr.i, fr.d, fr.acts, fr.s}); std::push_heap(L.begin(), L.end(), gt); }
      else if (fl > L.front().fl) { std::pop_heap(L.begin(), L.end(), gt); L.back() = {fl, fr.i, fr.d, fr.acts, fr.s}; std::push_heap(L.begin(), L.end(), gt); }
      ncand++;
    }
    if (fr.d >= dmax) continue;
    for (int c = first_child(ND[fr.i]); c >= 0; c = ND[c].sib) {
      if (ldf(ND[c].floor) < thr) continue;
      S ns = fr.s; step_state(ns, ND[c].act);
      if (ns.pos == H8) continue;
      vector<uint8_t> a2 = fr.acts; a2.push_back(ND[c].act);
      stk.push_back({c, fr.d + 1, ns, std::move(a2)});
    }
  }
  std::unordered_set<uint64_t> seen; vector<std::pair<float, string>> out; float lo = 1e30f;
  long long cands = 0, lost = 0;
  cands = ncand;
  for (auto& L : lv) {
    std::sort(L.begin(), L.end(), [](const Cand& a, const Cand& b) { return a.fl > b.fl; });
    int took = 0;
    for (auto& c : L) {
      if (took >= per_level) break;
      vector<uint8_t> t = c.acts;
      if (!floor_tour(c.node, c.s, t)) { lost++; continue; }
      uint64_t h = H0; for (uint8_t a : t) h = mixh(h, a);
      if (!seen.insert(h).second) continue;
      out.push_back({c.fl, tour_text(t)}); lo = min(lo, c.fl); took++;
    }
  }
  FILE* f = fopen(path, "w"); if (!f) return -1;
  for (auto& [fl, txt] : out) fprintf(f, "%.0f\n%s\n", fl, txt.c_str());
  fclose(f);
  st[0] = (double)cands; st[1] = (double)out.size(); st[2] = (double)lost; st[3] = ldf(ND[ROOT].floor);
  st[4] = out.empty() ? 0 : lo; st[5] = (double)visited;
  return (long long)out.size();
}

// the push sites for p_site games (replaces the list); returns how many
long long mz2_sites_load(const char* path) {
  auto t = tour_actions(path);
  std::lock_guard<std::mutex> lk(SMU);
  SITES = std::move(t);
  return (long long)SITES.size();
}

// Real tours into the tree (see the header). Call between steps. st: 0 tours read, 1 imported, 2 nodes made,
// 3 conflicts (a node on the line was exact with a lower value: would mean an unsound proof), 4 best minutes,
// 5 out of memory.
long long mz2_import(const char* path, double* st) {
  for (int k = 0; k < 8; k++) st[k] = 0;
  auto tours = tour_actions(path);
  st[0] = (double)tours.size();
  long long imported = 0, made_n = 0, conflicts = 0, oom = 0; long long best = 0;
  vector<int> line;
  for (auto& acts : tours) {
    S s = start_state(); int i = ROOT; line.assign(1, ROOT); bool ok = true;
    for (uint8_t a : acts) {
      S ns = s; step_state(ns, a);
      bool made; int c = get_child(i, a, ns, false, made, (float)ns.T);  // tour_actions checked the rule
      if (c < 0) { ok = false; oom++; break; }
      made_n += made; touch(ND[c]); line.push_back(c); i = c; s = ns;
    }
    if (!ok || s.pos != H8) continue;
    float T = (float)s.T;
    for (int k = (int)line.size() - 1; k >= 0; k--) {
      Node& n = ND[line[k]]; uint8_t f = flg(n);
      if ((f & F_SOLVED) && ldf(n.Q) < T - 0.5f) conflicts++;
      atomic_max_f(n.floor, T);
      if (ldf(n.Q) < T) stf(n.Q, T);
      touch(n);
    }
    note_tour(acts, (long long)s.T); best = max(best, (long long)s.T); imported++;
  }
  ST_IMPORTED += imported;
  st[1] = (double)imported; st[2] = (double)made_n; st[3] = (double)conflicts; st[4] = (double)best; st[5] = (double)oom;
  return imported;
}

int mz2_set(const char* k, double v) {
  string s(k);
  if (s == "p_site") P_SITE = v; else if (s == "q_cap") Q_CAP = v; else if (s == "site_kmin") SITE_KMIN = (int)v; else if (s == "site_kmax") SITE_KMAX = (int)v;
  else if (s == "sims") SIMS = (int)v; else if (s == "cpuct") CPUCT = v; else if (s == "c_visit") C_VISIT = v;
  else if (s == "c_scale") C_SCALE = v; else if (s == "tau") TAU = v; else if (s == "greedy") GREEDY = v;
  else if (s == "dead_budget") DEAD_BUDGET = (int)v; else if (s == "threads") THREADS = (int)v;
  else if (s == "dir_alpha") DIR_ALPHA = v; else if (s == "dir_eps") DIR_EPS = v; else if (s == "pi_temp") PI_TEMP = v;
  else if (s == "pi_prior") PI_PRIOR = v; else if (s == "root_all") ROOT_ALL = (int)v;
  else if (s == "p_fork") P_FORK = v; else if (s == "fork_margin") FORK_MARGIN = v; else if (s == "fork_stale") FORK_STALE = v;
  else if (s == "fork_cap") FORK_CAP = (size_t)v; else if (s == "prune_at") PRUNE_AT = v; else if (s == "prune_to") PRUNE_TO = v;
  else if (s == "cpuct_sigma") CPUCT_SIGMA = v; else if (s == "bonus_mult") BONUS_MULT = v; else if (s == "bonus_width") BONUS_WIDTH = v;
  else if (s == "reeval") REEVAL = (int)v; else if (s == "stuck_budget") STUCK_BUDGET = (int)v; else if (s == "net_version") NET_VER = (uint8_t)((int)v & 255);
  else return 1;
  return 0;
}

// max_nodes: size of the node array (56 bytes each); overflow priors get a quarter as many 32-byte blocks
static void make_root() {
  S s = start_state();
  ROOT = (int)slab_alloc(NODES, 0);
  Node& r = ND[ROOT];
  r.child = r.sib = -1; r.V = r.Q = r.floor = 0; r.N = 0; r.legal = legal_mask(s); r.last = EPOCH;
  r.act = 0; r.nl = (uint8_t)__builtin_popcountll(r.legal); r.ver = NET_VER; r.dead = 0; r.flags = F_LIVE;
}

void mz2_init(int n_games, unsigned seed, double max_nodes) {
  init_board(); init_actions();
  for (int c = 0; c < 256; c++) PDEC[c] = c == 255 ? 0.f : expf(-c / 16.f);
  NODES.init(sizeof(Node), (size_t)max_nodes); ND = (Node*)NODES.mem;
  OVF.init(OVF_SZ, (size_t)max_nodes / 4);
  SEEN.assign((size_t)1 << SEEN_LG, 0);
  EPOCH = 1; EPOCH_T.clear(); EPOCH_T.push_back({EPOCH, now_s()});
  make_root();
  GAMES.assign(n_games, Game());
  for (int i = 0; i < n_games; i++) { GAMES[i].rng.seed(seed * 1000003ULL + i); start_game(GAMES[i]); }
  ST_ROOTSTART = 0;
}

// a fresh tree: every node freed (pages given back) and the fork queue emptied; every game keeps its moves so far (its
// line is walked again in the new tree; its search below the cursor starts over). The best tour, the push sites, the
// settings and the step counter are kept. The caller then imports the verified tours again and asks every game for a
// new leaf (mz2_step_range with no answers).
void mz2_reset() {
  for (Slab* sl : {&NODES, &OVF}) {
    madvise(sl->mem, sl->esz * sl->cap, MADV_DONTNEED);  // anonymous private pages: zero again on the next touch
    sl->hw = 0; sl->scan = 0; sl->live = 0; sl->nwords = 0;
    memset(sl->freebits, 0, sl->cap / 64 * sizeof(uint64_t));
    sl->gen++;  // threads drop their cached free slots
  }
  { std::lock_guard<std::mutex> lk(FMU); FORKS.clear(); SEEN.assign((size_t)1 << SEEN_LG, 0); }
  make_root();
  for (auto& g : GAMES) {  // every game goes on from where it was: its moves so far walked again in the new tree
    vector<uint8_t> acts = std::move(g.acts);
    g.pending = -1; g.sims = 0; g.noised = false; g.sp.clear();
    if (!walk(g, acts)) start_game(g);
  }
  ST_RESETS++;
}

// one step for games [lo, hi): feed the network's answers for their previous leaves (logit/value may be null on the
// first call), then write each game's next leaf to out (a blocked game writes its cursor; its answer is ignored).
// Two halves stepped in turn let the network evaluate one while the other is searched. Calls must not overlap.
void mz2_step_range(int lo, int hi, const float* logit, const float* value, Sample* out) {
  EPOCH++;
  if ((EPOCH & 63) == 0) EPOCH_T.push_back({EPOCH, now_s()});
  if (NODES.live.load() > PRUNE_AT * NODES.cap || OVF.live.load() > PRUNE_AT * OVF.cap) prune();
  parallel(hi - lo, [&](int k) {
    Game& g = GAMES[lo + k];
    if (g.pending >= 0 && logit && expand(g.pending, logit + (size_t)k * NA, value[k])) {
      if (g.pending == g.cur) g.noised = false;  // the cursor was re-evaluated: fresh root noise on the new priors
      backup(g); g.sims++; ST_EVALS++;
      ST_LDEPTH += (long long)g.sp.size() - 1; ST_CDEPTH += (long long)g.path.size() - 1;
    }
    g.pending = -1;
    run_game(g);
    bool p = g.pending >= 0;
    to_sample(p ? g.ps : g.cs, (int)g.path.size() - 1 + (p ? (int)g.sp.size() - 1 : 0), out[k]);
  });
}

// stats; per window (reset by the call): 0 games ended, 1 finished, 2 sum of finished outcomes, 3 best outcome,
// 4 evals, 5 in-tree finishes, 6 solved-cursor moves, 7 moves, 8 blocked steps, 9 sum of ended games' lengths,
// 18 forks queued, 19 forks taken, 20 stale forks re-queued, 21 repeated forks dropped, 24 games started at a1,
// 25 sum of fork start depths, 26 sum of leaf depths below the cursor, 27 sum of cursor depths, 28 out of memory.
// Current: 10 best, 11 live nodes, 12 live overflow blocks, 13 node capacity, 14 prunes, 15 freed by the last prune,
// 16 its seconds, 17 age (s) of the newest node it freed, 22 forks queued now, 23 best fork value, 29 node high-water, 30 step,
// 31 re-evaluations (window), 32 network version, 33 root floor, 34 root value, 35 root visits.
void mz2_stats(double* o) {
  o[0] = (double)ST_GAMES.exchange(0); o[1] = (double)ST_FIN.exchange(0); o[2] = (double)ST_SUM.exchange(0);
  o[3] = (double)ST_MAXO.exchange(0); o[4] = (double)ST_EVALS.exchange(0); o[5] = (double)ST_TREEFIN.exchange(0);
  o[6] = (double)ST_SOLVED.exchange(0); o[7] = (double)ST_MOVES.exchange(0); o[8] = (double)ST_BLOCKED.exchange(0);
  o[9] = (double)ST_LEN.exchange(0); o[10] = (double)BEST.load(); o[11] = (double)NODES.live.load();
  o[12] = (double)OVF.live.load(); o[13] = (double)NODES.cap; o[14] = (double)ST_PRUNES; o[15] = (double)LAST_FREED;
  o[16] = LAST_PRUNE_S; o[17] = LAST_AGE_S;
  o[18] = (double)ST_FPUSH.exchange(0); o[19] = (double)ST_FTAKE.exchange(0); o[20] = (double)ST_FSTALE.exchange(0);
  o[21] = (double)ST_FDUP.exchange(0);
  { std::lock_guard<std::mutex> lk(FMU); o[22] = (double)FORKS.size(); o[23] = FORKS.empty() ? 0 : FORKS.front().pri; }
  o[24] = (double)ST_ROOTSTART.exchange(0); o[25] = (double)ST_SDEPTH.exchange(0); o[26] = (double)ST_LDEPTH.exchange(0);
  o[27] = (double)ST_CDEPTH.exchange(0); o[28] = (double)ST_OOM.exchange(0); o[29] = (double)NODES.high(); o[30] = (double)EPOCH;
  o[31] = (double)ST_REEVAL.exchange(0); o[32] = (double)NET_VER; o[33] = ROOT >= 0 ? (double)ND[ROOT].floor : 0;
  o[34] = ROOT >= 0 ? (double)ND[ROOT].Q : 0; o[35] = ROOT >= 0 ? (double)ND[ROOT].N : 0;
  o[36] = (double)ST_SPROBE.exchange(0); o[37] = (double)ST_SDEAD.exchange(0);
  o[38] = (double)ST_SITE.exchange(0); o[39] = (double)ST_IMPORTED.load(); o[40] = (double)ST_DEADMARK.load(); o[41] = (double)ST_RESETS.load();
  o[42] = (double)ST_RULEOK.exchange(0); o[43] = (double)ST_RULEBAD.exchange(0);
}

int mz2_best(char* buf, int cap) {
  std::lock_guard<std::mutex> lk(MU);
  snprintf(buf, cap, "%s", BEST_TEXT.c_str());
  return (int)BEST.load();
}

// consistency check (tests; not during a step): 0 nodes reachable from the root, 1 live nodes, 2 reached twice,
// 3 reachable but free, 4 max depth, 5 children newer than their parent once the games' paths are stamped (must be 0:
// pruning relies on it)
void mz2_check(double* o) {
  for (auto& g : GAMES) for (int i : g.path) touch(ND[i]);
  set_bonus();
  size_t cap = NODES.cap; vector<uint64_t> seen((cap + 63) / 64, 0);
  vector<std::pair<int, int>> st; st.push_back({ROOT, 0});
  long long reach = 0, twice = 0, freed = 0, newer = 0, dchild = 0; int maxd = 0;
  while (!st.empty()) {
    auto [i, d] = st.back(); st.pop_back();
    if (seen[i / 64] >> (i % 64) & 1) { twice++; continue; }
    seen[i / 64] |= 1ULL << (i % 64); reach++; maxd = max(maxd, d);
    if (!(ND[i].flags & F_LIVE)) freed++;
    for (int c = ND[i].child; c >= 0; c = ND[c].sib) {
      if (keyof(ND[c]) > keyof(ND[i])) newer++;
      if (ND[i].dead >> ND[c].act & 1) dchild++;  // a move marked dead must not get a child again
      st.push_back({c, d + 1});
    }
  }
  o[0] = (double)reach; o[1] = (double)NODES.live.load(); o[2] = (double)twice; o[3] = (double)freed; o[4] = maxd; o[5] = (double)newer;
  o[6] = (double)dchild;
  long long h[25] = {0}, ne = 0;
  for (size_t i = 0; i < NODES.high(); i++) if ((ND[i].flags & (F_LIVE | F_EXP)) == (F_LIVE | F_EXP) && ND[i].nl) { h[min<int>(ND[i].nl, 24)]++; ne++; }
  for (int k = 0; k <= 24; k++) o[8 + k] = ne ? (double)h[k] / ne : 0;
}

}  // extern "C"

extern "C" {
// test: for each tour of the file (pairs or lines), 1 if it parses into actions and passes the rule, 0 if it parses
// but fails, -1 if it does not parse (free sinks of 5+ units, illegal). Returns the number of tours.
long long mz3_rulecheck(const char* path, int* out, long long cap) {
  init_board(); init_actions();
  long long n = 0;
  for (auto& t : parse_tours(path)) {
    if (n >= cap) break;
    S s = start_state(); vector<uint8_t> acts; bool ok = true;
    for (const Mv& m : t) { int a = action_of(s, m); if (a < 0) { ok = false; break; } acts.push_back((uint8_t)a); step_state(s, a); }
    out[n++] = !ok ? -1 : rule_ok_acts(acts) ? 1 : 0;
  }
  return n;
}
}
