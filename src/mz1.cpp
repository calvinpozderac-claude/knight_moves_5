// AlphaZero-style search on ONE shared tree with a frozen network (build/libmz1.so, driven by nnastar/aztree.py).
//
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
//  - Memory: 52-byte nodes in one preallocated array (priors of up to 16 legal moves inline, quantised to a byte as
//    -16 ln p; more in a 32-byte overflow block: ~7% of positions in the tree). Every visit stamps a node with the step number; a game's path is
//    stamped when it ends and before each prune, so no node is older than its children. When PRUNE_AT of the array
//    is in use, the oldest nodes are freed (whole subtrees, by that ordering) down to PRUNE_TO and their slots reused.
//  - Games meet in the tree (several can share a cursor): child creation takes a per-node spin lock, a leaf is claimed
//    for evaluation (PEND), visits are counted on the way down (virtual visits, so simulations in flight spread out),
//    and a descent that runs into leaves other games are evaluating backs off that subtree and tries again.
#include "eng.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <sys/mman.h>
#include <thread>

static const int NA = 24;
static int ADX[NA], ADY[NA], ADZ[NA];
static void init_actions() {
  int k = 0;
  int kn[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
  for (auto& d : kn) { ADX[k] = d[0]; ADY[k] = d[1]; ADZ[k] = 0; k++; }
  int ad[4][2] = {{1,0},{0,1},{-1,0},{0,-1}};
  for (auto& d : ad) for (int z : {2, -2}) { ADX[k] = d[0]; ADY[k] = d[1]; ADZ[k] = z; k++; }
  for (auto& d : ad) for (int z : {1, -1}) { ADX[k] = 2 * d[0]; ADY[k] = 2 * d[1]; ADZ[k] = z; k++; }
}
// returns the sink delta, or -1 if action a is illegal; sets q
static inline int act_legal(const S& s, int a, int& q) {
  int p = s.pos, x = p % 8 + ADX[a], y = p / 8 + ADY[a];
  if (x < 0 || x > 7 || y < 0 || y > 7) return -1;
  q = x + 8 * y;
  if (q != H8 && s.vis[q] >= 3) return -1;
  int O = 63 - p;
  if (s.alt[q] == s.alt[p] && q != O) return ADZ[a] == 0 ? 0 : -1;  // same group: only a flat knight move
  int delta = ADZ[a] - (s.alt[q] - s.alt[p]);
  return delta >= 0 ? delta : -1;
}
static inline uint32_t legal_mask(const S& s) {
  uint32_t m = 0; int q;
  for (int a = 0; a < NA; a++) if (act_legal(s, a, q) >= 0) m |= 1u << a;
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
static double P_FORK = 0.5, FORK_MARGIN = 50, FORK_STALE = 10, PRUNE_AT = 0.92, PRUNE_TO = 0.6;
static size_t FORK_CAP = 250000;

// ---------------------------------------------------------------------------------------------------------------
// nodes
enum : uint8_t { F_LIVE = 1, F_EXP = 2, F_SOLVED = 4, F_PEND = 8, F_LOCK = 16, F_OVF = 32 };
struct Node {
  int32_t child, sib;     // first child, next sibling (-1: none); a child is published by a release store of `child`
  float V, Q, floor;      // network value, backed-up value, best exact finish at or below (0: none)
  int32_t N;              // simulations through this node
  uint32_t legal, last;   // legal actions; step of the last visit
  uint8_t act, flags, nl; // action from the parent; F_*; legal actions with priors (0: created solved)
  uint8_t pr[17];         // nl <= 16: quantised priors in legal-action order; else pr[0..3] = overflow block
};
static_assert(sizeof(Node) == 52, "Node");
static const int INLINE = 16;
static const int OVF_SZ = 32;  // 24 priors; byte 24 = in use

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
static int get_child(int i, int a, const S& cs, bool claim, bool& made) {
  made = false; Node& p = ND[i];
  int c = find_child(p, a);
  if (c >= 0) return c;
  uint8_t f = F_LIVE; uint32_t legal = 0; float q = 0; int nl = 0;  // worked out before taking the lock
  if (cs.pos == H8) { f |= F_EXP | F_SOLVED; q = (float)cs.T; }
  else {
    legal = legal_mask(cs);
    if (!legal || (DEAD_BUDGET > 0 && dead_lookahead(cs, DEAD_BUDGET) == 1)) f |= F_EXP | F_SOLVED;
    else { nl = __builtin_popcount(legal); if (claim) f |= F_PEND; }
  }
  lock(p);
  c = find_child(p, a);
  if (c < 0) {
    long long k = slab_alloc(NODES, 0);
    if (k >= 0) {
      Node& n = ND[k];
      n.child = -1; n.sib = p.child; n.V = 0; n.Q = n.floor = q; n.N = 0; n.legal = legal; n.last = EPOCH;
      n.act = (uint8_t)a; n.nl = (uint8_t)nl; n.flags = f;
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
  float q = -1, of = ldf(n.floor), fl = of; bool all = (f & F_EXP) != 0; int cnt = 0;
  for (int c = first_child(n); c >= 0; c = ND[c].sib) {
    const Node& k = ND[c]; uint8_t fk = flg(k); cnt++;
    if (!(fk & F_EXP)) { all = false; continue; }
    q = max(q, ldf(k.Q)); fl = max(fl, ldf(k.floor));
    if (!(fk & F_SOLVED)) all = false;
  }
  if (cnt < n.nl) all = false;  // an action not tried yet
  float oq = ldf(n.Q), nq = q >= 0 ? q : oq;
  nq = max(nq, fl);
  bool changed = false;
  if (nq != oq) { stf(n.Q, nq); changed = true; }
  if (fl != of) { stf(n.floor, fl); changed = true; }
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
  float NP[NA];               // the cursor's noised priors, legal-action order
  std::mt19937_64 rng;
};
static vector<Game> GAMES;
static int ROOT = 0;
static const uint64_t H0 = 0x6A09E667F3BCC908ULL;
static inline uint64_t mixh(uint64_t h, int a) { h = (h ^ (uint64_t)(a + 1)) * 0x9E3779B97F4A7C15ULL; return h ^ (h >> 29); }

static std::mutex MU;  // best
static std::atomic<long long> BEST{0};
static string BEST_TEXT;
// per-window stats
static std::atomic<long long> ST_GAMES{0}, ST_FIN{0}, ST_SUM{0}, ST_MAXO{0}, ST_EVALS{0}, ST_TREEFIN{0}, ST_SOLVED{0},
    ST_MOVES{0}, ST_BLOCKED{0}, ST_LEN{0}, ST_FPUSH{0}, ST_FTAKE{0}, ST_FSTALE{0}, ST_FDUP{0}, ST_ROOTSTART{0},
    ST_SDEPTH{0}, ST_LDEPTH{0}, ST_CDEPTH{0}, ST_OOM{0};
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
    S ns = s; step_state(ns, a);
    bool made; int c = get_child(i, a, ns, false, made);
    if (c < 0) return false;
    touch(ND[c]); g.path.push_back(c); g.acts.push_back(a); g.hash = mixh(g.hash, a); i = c; s = ns;
  }
  if (flg(ND[i]) & F_SOLVED) return false;
  g.cur = i; g.cs = s;
  return true;
}

static void start_game(Game& g) {
  g.greedy = std::uniform_real_distribution<double>(0, 1)(g.rng) < GREEDY;
  g.noised = false; g.sims = 0; g.pending = -1; g.sp.clear();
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

static void end_game(Game& g, long long outcome, bool finished) {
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
    int ch[NA]; children(n, ch);
    const bool root = i == g.cur;
    int ba = -1;
    if (ROOT_ALL && root)  // root completion: a value for every legal move first
      for (uint32_t m = n.legal; m; m &= m - 1) if (ch[__builtin_ctz(m)] < 0) { ba = __builtin_ctz(m); break; }
    if (ba < 0) {
      uint8_t fc[NA];
      float V = ldf(n.V), lo = V, hi = V;
      for (uint32_t m = n.legal; m; m &= m - 1) {
        int a = __builtin_ctz(m), c = ch[a];
        if (c < 0) continue;
        fc[a] = flg(ND[c]);
        if (fc[a] & F_EXP) { float q = ldf(ND[c].Q); lo = min(lo, q); hi = max(hi, q); }
      }
      double rng = hi - lo, sq = sqrt((double)max(1, ldi(n.N))), best = -1e30; int k = 0, blocked = 0;
      const uint8_t* P = priors(n);
      for (uint32_t m = n.legal; m; m &= m - 1, k++) {
        int a = __builtin_ctz(m), c = ch[a]; float q = V; int cn = 0;
        if (c >= 0) {
          uint8_t x = fc[a];
          if (x & F_SOLVED) continue;
          bool out = false; for (int e = 0; e < nex; e++) out |= ex[e] == c;
          if (out || (!(x & F_EXP) && (x & F_PEND))) { blocked++; continue; }
          cn = ldi(ND[c].N);
          if (x & F_EXP) q = ldf(ND[c].Q);
        }
        double p = root && g.noised ? (double)g.NP[k] : (double)PDEC[P[k]];
        double qn = rng > 1 ? (q - lo) / rng : 0.5;
        double sc = qn + CPUCT * p * sq / (1 + cn);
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
      bool made; c = get_child(i, ba, ns, true, made);
      if (c < 0) { unwind(g); return -3; }
      if (made && ns.pos == H8) found_finish(g, ba, ns.T);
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
  int nl = n.nl; float e[NA], mx = -1e30f;
  for (uint32_t m = n.legal; m; m &= m - 1) mx = max(mx, logit[__builtin_ctz(m)]);
  double z = 0; int k = 0;
  for (uint32_t m = n.legal; m; m &= m - 1, k++) { e[k] = expf(logit[__builtin_ctz(m)] - mx); z += e[k]; }
  uint8_t* P = n.pr;
  if (nl > INLINE) {
    long long o = slab_alloc(OVF, 1);
    if (o < 0) { flg_and(n, (uint8_t)~F_PEND); ST_OOM++; return false; }
    uint32_t o32 = (uint32_t)o; memcpy(n.pr, &o32, 4);
    P = OVF.mem + (size_t)o * OVF_SZ; P[24] = 1;
    flg_or(n, F_OVF);
  }
  for (k = 0; k < nl; k++) P[k] = penc((float)(e[k] / z));
  float v = min(max(value, 0.f), 30000.f);
  stf(n.V, v); stf(n.Q, max(v, ldf(n.floor)));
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
  float Pa[NA] = {0}; { int k = 0; for (uint32_t m = r.legal; m; m &= m - 1, k++) Pa[__builtin_ctz(m)] = PDEC[P[k]]; }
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
  for (int a = 0; a < NA; a++) {
    if (!(r.legal >> a & 1)) { pi[a] = -1e300; continue; }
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
  if (c < 0) { c = get_child(g.cur, a, ns, false, made); if (c < 0) { ST_OOM++; return false; } }
  touch(ND[c]);
  g.acts.push_back((uint8_t)a); g.path.push_back(c); g.hash = mixh(g.hash, a);
  g.cur = c; g.cs = ns; g.sims = 0; g.noised = false; ST_MOVES++;
  if (q == H8) { if (made) ST_TREEFIN++; end_game(g, ns.T, true); return true; }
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

// free the least recently visited nodes until PRUNE_TO of the array is in use. Paths of the games are stamped first,
// so a node is never older than its children and the freed set is a union of whole subtrees; the last steps' nodes
// (both halves' pending leaves) are always kept.
static void prune() {
  double t0 = now_s();
  for (auto& g : GAMES) for (int i : g.path) touch(ND[i]);
  const uint32_t E = EPOCH; const size_t hw = NODES.high(), CH = 1 << 20; const int nch = (int)((hw + CH - 1) / CH);
  const int NB = 4096; const uint32_t w = (E - T_PREV) / NB + 1;
  vector<long long> hist(NB, 0); std::mutex hm;
  parallel(nch, [&](int c) {
    vector<long long> h(NB, 0);
    for (size_t i = (size_t)c * CH, e = min(hw, i + CH); i < e; i++) {
      const Node& n = ND[i];
      if (n.flags & F_LIVE) h[min<uint32_t>(NB - 1, (E - n.last) / w)]++;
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
  parallel(nch, [&](int c) {  // kept nodes drop their freed children
    for (size_t i = (size_t)c * CH, e = min(hw, i + CH); i < e; i++) {
      Node& n = ND[i];
      if (!(n.flags & F_LIVE) || n.last < t) continue;
      int* link = &n.child;
      while (*link >= 0) { Node& k = ND[*link]; if (k.last < t) *link = k.sib; else link = &k.sib; }
    }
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
        if ((n.flags & F_LIVE) && n.last < t) {
          if (n.flags & F_OVF) { uint32_t o; memcpy(&o, n.pr, 4); OVF.mem[(size_t)o * OVF_SZ + 24] = 0; of++; }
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
      for (int j = 0; j < 64; j++) { size_t i = wd * 64 + j; if (i < ohw && !OVF.mem[i * OVF_SZ + 24]) bits |= 1ULL << j; }
      OVF.freebits[wd] = bits;
    }
  });
  NODES.nwords = (hw + 63) / 64; NODES.scan = 0; NODES.live -= fr.load(); NODES.gen++;
  OVF.nwords = onw; OVF.scan = 0; OVF.live -= ofr.load(); OVF.gen++;
  T_PREV = t; ST_PRUNES++; LAST_FREED = fr.load(); LAST_PRUNE_S = now_s() - t0; LAST_AGE_S = now_s() - epoch_time(t);
}

extern "C" {

int mz1_set(const char* k, double v) {
  string s(k);
  if (s == "sims") SIMS = (int)v; else if (s == "cpuct") CPUCT = v; else if (s == "c_visit") C_VISIT = v;
  else if (s == "c_scale") C_SCALE = v; else if (s == "tau") TAU = v; else if (s == "greedy") GREEDY = v;
  else if (s == "dead_budget") DEAD_BUDGET = (int)v; else if (s == "threads") THREADS = (int)v;
  else if (s == "dir_alpha") DIR_ALPHA = v; else if (s == "dir_eps") DIR_EPS = v; else if (s == "pi_temp") PI_TEMP = v;
  else if (s == "pi_prior") PI_PRIOR = v; else if (s == "root_all") ROOT_ALL = (int)v;
  else if (s == "p_fork") P_FORK = v; else if (s == "fork_margin") FORK_MARGIN = v; else if (s == "fork_stale") FORK_STALE = v;
  else if (s == "fork_cap") FORK_CAP = (size_t)v; else if (s == "prune_at") PRUNE_AT = v; else if (s == "prune_to") PRUNE_TO = v;
  else return 1;
  return 0;
}

// max_nodes: size of the node array (52 bytes each); overflow priors get a quarter as many 32-byte blocks
void mz1_init(int n_games, unsigned seed, double max_nodes) {
  init_board(); init_actions();
  for (int c = 0; c < 256; c++) PDEC[c] = c == 255 ? 0.f : expf(-c / 16.f);
  NODES.init(sizeof(Node), (size_t)max_nodes); ND = (Node*)NODES.mem;
  OVF.init(OVF_SZ, (size_t)max_nodes / 4);
  SEEN.assign((size_t)1 << SEEN_LG, 0);
  EPOCH = 1; EPOCH_T.clear(); EPOCH_T.push_back({EPOCH, now_s()});
  S s = start_state();
  ROOT = (int)slab_alloc(NODES, 0);
  Node& r = ND[ROOT];
  r.child = r.sib = -1; r.V = r.Q = r.floor = 0; r.N = 0; r.legal = legal_mask(s); r.last = EPOCH;
  r.act = 0; r.nl = (uint8_t)__builtin_popcount(r.legal); r.flags = F_LIVE;
  GAMES.assign(n_games, Game());
  for (int i = 0; i < n_games; i++) { GAMES[i].rng.seed(seed * 1000003ULL + i); start_game(GAMES[i]); }
  ST_ROOTSTART = 0;
}

// one step for games [lo, hi): feed the network's answers for their previous leaves (logit/value may be null on the
// first call), then write each game's next leaf to out (a blocked game writes its cursor; its answer is ignored).
// Two halves stepped in turn let the network evaluate one while the other is searched. Calls must not overlap.
void mz1_step_range(int lo, int hi, const float* logit, const float* value, Sample* out) {
  EPOCH++;
  if ((EPOCH & 63) == 0) EPOCH_T.push_back({EPOCH, now_s()});
  if (NODES.live.load() > PRUNE_AT * NODES.cap || OVF.live.load() > PRUNE_AT * OVF.cap) prune();
  parallel(hi - lo, [&](int k) {
    Game& g = GAMES[lo + k];
    if (g.pending >= 0 && logit && expand(g.pending, logit + (size_t)k * NA, value[k])) {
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
// 16 its seconds, 17 age (s) of the newest node it freed, 22 forks queued now, 23 best fork value, 29 node high-water, 30 step.
void mz1_stats(double* o) {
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
}

int mz1_best(char* buf, int cap) {
  std::lock_guard<std::mutex> lk(MU);
  snprintf(buf, cap, "%s", BEST_TEXT.c_str());
  return (int)BEST.load();
}

// consistency check (tests; not during a step): 0 nodes reachable from the root, 1 live nodes, 2 reached twice,
// 3 reachable but free, 4 max depth, 5 children newer than their parent once the games' paths are stamped (must be 0:
// pruning relies on it)
void mz1_check(double* o) {
  for (auto& g : GAMES) for (int i : g.path) touch(ND[i]);
  size_t cap = NODES.cap; vector<uint64_t> seen((cap + 63) / 64, 0);
  vector<std::pair<int, int>> st; st.push_back({ROOT, 0});
  long long reach = 0, twice = 0, freed = 0, newer = 0; int maxd = 0;
  while (!st.empty()) {
    auto [i, d] = st.back(); st.pop_back();
    if (seen[i / 64] >> (i % 64) & 1) { twice++; continue; }
    seen[i / 64] |= 1ULL << (i % 64); reach++; maxd = max(maxd, d);
    if (!(ND[i].flags & F_LIVE)) freed++;
    for (int c = ND[i].child; c >= 0; c = ND[c].sib) { if (ND[c].last > ND[i].last) newer++; st.push_back({c, d + 1}); }
  }
  o[0] = (double)reach; o[1] = (double)NODES.live.load(); o[2] = (double)twice; o[3] = (double)freed; o[4] = maxd; o[5] = (double)newer;
  long long h[25] = {0}, ne = 0;
  for (size_t i = 0; i < NODES.high(); i++) if ((ND[i].flags & (F_LIVE | F_EXP)) == (F_LIVE | F_EXP) && ND[i].nl) { h[ND[i].nl]++; ne++; }
  for (int k = 0; k <= 24; k++) o[8 + k] = ne ? (double)h[k] / ne : 0;
}

}  // extern "C"
