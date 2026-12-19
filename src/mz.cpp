// AlphaZero-style self-play with max backups (build/libmz.so, driven by nnastar/az.py via ctypes).
//
// Many games run side by side, each with its own search tree. Every call to mz_step hands back one leaf per game for
// the network (policy over 24 actions + value) and takes the network's answers for the leaves of the previous call.
//
//  - Values are final scores: the best total minutes reachable from a position (T + minutes to go), 0 if no finish can
//    be reached. So a child's value compares directly with its siblings' and no rewards are added along a path.
//  - Backup is the Bellman max, recomputed: a node's value is the max of its expanded children's current values (a
//    leaf: the network's value). It drops again when a child that looked good is searched and turns out worse.
//  - Exact values: reaching h8 is a finished tour (value = its minutes). A position with no legal move, or proven dead
//    by dead_lookahead, is worth 0. A node whose every legal action leads to an exact child is exact too (solved) and
//    is not visited again. floor = best finished tour found at or below a node: replayable, so it never drops.
//  - Selection: PUCT on per-node min-max normalised values; an action not yet tried counts as the node's own network value.
//  - Move choice and policy target (Gumbel MuZero's completed-Q policy): pi' = softmax(log P + sigma(q)), q the
//    normalised value of each action (untried: the node's network value), sigma = c_scale * (c_visit + max visits) * q.
//    Moves are sampled from pi'^(1/tau); a share of games play argmax pi'. A solved root plays its best action.
//  - Value target of a played position: the game's outcome raised to any finish found by the search from that position
//    or later on the game's path (z), plus the search value at that root (q); az.py mixes them.
//  - Variety: with probability p_restart a game starts partway along an earlier game (or seed tour), at a random point.
#include "eng.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <malloc.h>
#include <mutex>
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

#pragma pack(push, 1)
struct Sample {  // same layout as nnastar's (nnastar/model.py unpack)
  int16_t alt[64]; uint8_t vis[64]; uint8_t pos; uint8_t src; uint16_t depth; int32_t T; float label;
};
struct Row { Sample s; float pi[NA]; float z; float q; uint32_t legal; uint32_t game; };
#pragma pack(pop)
static_assert(sizeof(Sample) == 204, "Sample"); static_assert(sizeof(Row) == 316, "Row");
static inline void to_sample(const S& s, int depth, int src, Sample& o) {
  memcpy(o.alt, s.alt, sizeof o.alt); memcpy(o.vis, s.vis, sizeof o.vis);
  o.pos = s.pos; o.src = (uint8_t)src; o.depth = (uint16_t)depth; o.T = s.T; o.label = 0;
}

struct Mv { int delta, q; };
static string tour_text(const vector<Mv>& seq) {
  string out; S s = start_state(); char buf[64];
  for (size_t i = 0; i < seq.size(); i++) {
    int w = apply_move(s, seq[i].delta, seq[i].q);
    snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(seq[i].q).c_str()); out += buf;
  }
  return out;
}
static vector<vector<Mv>> parse_tours(const char* fn) {
  vector<vector<Mv>> out; FILE* f = fopen(fn, "r"); if (!f) return out;
  static char line[400000];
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

// ---------------------------------------------------------------------------------------------------------------
// Memory (44 bytes a node + 2 per legal action): a node keeps no board state (it is recomputed while walking down
// from the root, whose state the game keeps). Children hang off a node as a list (first child, next sibling), so only
// actions actually tried cost anything; the priors of the legal actions are in the game's prior array, in action
// order, in half precision. A solved node (finish, no move, proven dead) gets no priors. Nodes are created after
// their parents, so a parent's index is always below its children's; reroot compacts both arrays in place and keeps
// that order.
#ifdef MZ_P32
typedef float PT;  // full-precision priors (tests: then identical to the layout before, one array of 24 per node)
#else
typedef _Float16 PT;
#endif
struct Node {
  int32_t parent, child, sib;  // first child, next sibling (-1: none)
  uint32_t pe;        // first prior
  float V, Q, floor;  // network value, backed-up value, best exact finish at or below (0: none)
  int32_t N;
  uint32_t legal;
  uint16_t depth;
  uint8_t act, expanded, solved, nl;  // nl: priors (legal actions; 0 for a solved node)
};
static_assert(sizeof(Node) == 44, "Node");
struct PendRow { Row r; float floor; };
struct Game {
  vector<Node> nodes; vector<PT> pri; int root = -1, pending = -1, sims = 0, iters = 0;
  S rs, ps;  // the root's state; the pending leaf's state
  vector<Mv> moves;  // played from a1 (prefix included)
  vector<PendRow> rows;
  bool greedy = false, noised = false; uint32_t id = 0;
  float P0[NA];  // the root's prior before noise (the policy target is built on it)
  std::mt19937_64 rng;
};
// the prior of legal action a at node n (n.nl > 0)
static inline PT& prior_of(Game& g, const Node& n, int a) { return g.pri[n.pe + __builtin_popcount(n.legal & ((1u << a) - 1))]; }
// node n's children by action (-1: not tried yet)
static inline void children(const Game& g, const Node& n, int* ch) {
  for (int a = 0; a < NA; a++) ch[a] = -1;
  for (int c = n.child; c >= 0; c = g.nodes[c].sib) ch[g.nodes[c].act] = c;
}
static inline void step_state(S& s, int a) { int q, d = act_legal(s, a, q); apply_move(s, d, q); }

static int NG = 0, SIMS = 64, DEAD_BUDGET = 200, THREADS = 8;
static double CPUCT = 1.5, C_VISIT = 50, C_SCALE = 0.1, TAU = 1.0, P_RESTART = 0.25, GREEDY = 0.05;
static size_t ARCHIVE_CAP = 20000;
// root noise: P = (1 - eps) P + eps Dirichlet(alpha) at every root (not in greedy games)
static double DIR_ALPHA = 0.3, DIR_EPS = 0.25;
// policy target: pi'(a) ~ P0(a) exp((q(a) - q_best) / PI_TEMP), q in minutes (untried: min(root value, q_best));
// PI_TEMP <= 0: Gumbel MuZero's completed-Q softmax(log P + C_SCALE (C_VISIT + max visits) q_minmax)
static double PI_TEMP = 0;
// PI_PRIOR: weight of log P0 in that target (1: as above; 0: pi'(a) ~ exp((q(a) - q_best) / PI_TEMP), search values only,
// so a confident prior cannot keep reinforcing itself). PI_SMOOTH: share of the stored target spread evenly over the
// legal moves (moves are still chosen from the unsmoothed target). ROOT_ALL: every legal root move gets one visit first.
static double PI_PRIOR = 1, PI_SMOOTH = 0; static int ROOT_ALL = 0;
// restarts: RESTART_K candidate (game, move) points from the archive, the one whose cell (knight square, depth,
// T / CELL_T) has been played least is chosen; at least RESTART_TAIL moves before the game's end
static int RESTART_K = 32, RESTART_TAIL = 10; static double CELL_T = 50;
static const int CELL_LG = 22;
static std::atomic<uint32_t>* CELLS = nullptr;
static inline uint32_t cell_of(const S& s, int depth) {
  uint64_t h = (uint64_t)s.pos * 0x9E3779B97F4A7C15ULL ^ ((uint64_t)depth + 0x51ED27ULL) * 0xC2B2AE3D27D4EB4FULL ^
               ((uint64_t)(s.T / CELL_T) + 0x1234567ULL) * 0x165667B19E3779F9ULL;
  h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ULL; h ^= h >> 32;
  return (uint32_t)(h >> (64 - CELL_LG));
}
static vector<Game> GAMES;
static std::mutex MU;  // OUT, archive, best, stats
static vector<Row> OUT;
static vector<vector<Mv>> ARCHIVE; static size_t ARCH_AT = 0;
static std::atomic<long long> BEST{0};
static string BEST_TEXT;
static std::atomic<uint32_t> GAME_ID{0};
// stats: games, finished games, sum of outcomes, best outcome (since last read), evals, in-tree finishes, solved roots, moves, restarts
static std::atomic<long long> ST_GAMES{0}, ST_FIN{0}, ST_SUM{0}, ST_MAXO{0}, ST_EVALS{0}, ST_TREEFIN{0}, ST_SOLVED{0}, ST_MOVES{0}, ST_RESTART{0}, ST_LEN{0}, ST_RDEPTH{0};

static void note_tour(const vector<Mv>& t, long long T) {
  if (T <= BEST.load()) return;
  std::lock_guard<std::mutex> lk(MU);
  if (T <= BEST.load()) return;
  BEST = T; BEST_TEXT = tour_text(t);
}

static int new_node(Game& g, const S& s, int parent, int act, int depth) {
  Node n; n.parent = parent; n.child = n.sib = -1; n.pe = 0; n.nl = 0;
  n.V = n.Q = n.floor = 0; n.N = 0; n.depth = (uint16_t)depth; n.act = (uint8_t)act; n.expanded = 0; n.solved = 0;
  if (s.pos == H8) { n.solved = 1; n.expanded = 1; n.Q = n.floor = (float)s.T; n.legal = 0; }
  else {
    n.legal = legal_mask(s);
    if (!n.legal || (DEAD_BUDGET > 0 && dead_lookahead(s, DEAD_BUDGET) == 1)) { n.solved = 1; n.expanded = 1; n.Q = 0; }
  }
  if (!n.solved) {
    n.pe = (uint32_t)g.pri.size(); n.nl = (uint8_t)__builtin_popcount(n.legal);
    g.pri.resize(g.pri.size() + n.nl, (PT)0.f);
  }
  g.nodes.push_back(n);
  return (int)g.nodes.size() - 1;
}

// recompute an expanded node's values from its children
static void refresh(Game& g, int i) {
  Node& n = g.nodes[i];
  float q = -1, fl = 0; bool all = true; int cnt = 0;
  for (int c = n.child; c >= 0; c = g.nodes[c].sib) {
    const Node& k = g.nodes[c]; cnt++;
    q = max(q, k.Q); fl = max(fl, k.floor);
    if (!k.solved) all = false;
  }
  if (cnt < n.nl) all = false;  // an action not tried yet
  if (q >= 0) n.Q = q;
  n.floor = max(n.floor, fl);
  n.Q = max(n.Q, n.floor);
  if (all) n.solved = 1;
}
static void backup(Game& g, int i) {
  g.nodes[i].N++;
  for (int p = g.nodes[i].parent; p >= 0; p = g.nodes[p].parent) { g.nodes[p].N++; refresh(g, p); }
}

static void path_moves(Game& g, int i, vector<Mv>& out) {  // moves from the game's start to node i
  vector<int> acts;
  for (int c = i; c != g.root; c = g.nodes[c].parent) acts.push_back(g.nodes[c].act);
  out = g.moves; S s = g.rs;
  for (size_t k = acts.size(); k-- > 0;) { int q, d = act_legal(s, acts[k], q); out.push_back({d, q}); apply_move(s, d, q); }
}

// s: node i's state on entry, the new child's on return
static int make_child(Game& g, int i, int a, S& s) {
  int q, d = act_legal(s, a, q); apply_move(s, d, q);
  int c = new_node(g, s, i, a, g.nodes[i].depth + 1);
  g.nodes[c].sib = g.nodes[i].child; g.nodes[i].child = c;
  if (q == H8) {
    ST_TREEFIN++;
    if (s.T > BEST.load()) { vector<Mv> t; path_moves(g, c, t); note_tour(t, s.T); }
  }
  return c;
}

// per-node normalisation range over the values selection compares
static void q_range(const Game& g, const Node& n, float& lo, float& hi) {
  lo = hi = n.V;
  for (int c = n.child; c >= 0; c = g.nodes[c].sib) { float q = g.nodes[c].Q; lo = min(lo, q); hi = max(hi, q); }
}

// walk down from the root; returns a leaf to evaluate (its state in g.ps), or -1 if this simulation ended at an exact node
static int select_leaf(Game& g) {
  int i = g.root; S& s = g.ps; s = g.rs;
  while (true) {
    Node& n = g.nodes[i];
    if (n.solved) { backup(g, i); return -1; }
    if (!n.expanded) return i;
    int ch[NA]; children(g, n, ch);
    if (ROOT_ALL && i == g.root) {  // root completion: a value for every legal move before any is preferred
      int fa = -1;
      for (uint32_t m = n.legal; m; m &= m - 1) if (ch[__builtin_ctz(m)] < 0) { fa = __builtin_ctz(m); break; }
      if (fa >= 0) { i = make_child(g, i, fa, s); continue; }
    }
    float lo = n.V, hi = n.V;
    for (int a = 0; a < NA; a++) if (ch[a] >= 0) { float q = g.nodes[ch[a]].Q; lo = min(lo, q); hi = max(hi, q); }
    double rng = hi - lo, sq = sqrt((double)max(1, n.N)), best = -1e30; int ba = -1, k = 0;
    const PT* P = &g.pri[n.pe];
    for (uint32_t m = n.legal; m; m &= m - 1, k++) {
      int a = __builtin_ctz(m), c = ch[a]; float q; int cn = 0;
      if (c >= 0) { if (g.nodes[c].solved) continue; q = g.nodes[c].Q; cn = g.nodes[c].N; } else q = n.V;
      double qn = rng > 1 ? (q - lo) / rng : 0.5;
      double sc = qn + CPUCT * (float)P[k] * sq / (1 + cn);
      if (sc > best) { best = sc; ba = a; }
    }
    if (ba < 0) { refresh(g, i); g.nodes[i].solved = 1; backup(g, i); return -1; }
    int c = ch[ba];
    if (c < 0) c = make_child(g, i, ba, s);
    else step_state(s, ba);
    i = c;
  }
}

static void expand(Game& g, int i, const float* logit, float value) {
  Node& n = g.nodes[i];
  PT* E = &g.pri[n.pe]; float e[NA];
  float mx = -1e30f; for (int a = 0; a < NA; a++) if (n.legal >> a & 1) mx = max(mx, logit[a]);
  double z = 0; int k = 0;
  for (uint32_t m = n.legal; m; m &= m - 1, k++) { e[k] = expf(logit[__builtin_ctz(m)] - mx); z += e[k]; }
  for (k = 0; k < n.nl; k++) E[k] = (PT)(float)(e[k] / z);
  n.V = min(max(value, 0.f), 30000.f); n.Q = max(n.V, n.floor); n.expanded = 1;
  backup(g, i);
  ST_EVALS++;
}

static void root_noise(Game& g) {
  Node& r = g.nodes[g.root];
  for (int a = 0; a < NA; a++) g.P0[a] = (r.legal >> a & 1) && r.nl ? (float)prior_of(g, r, a) : 0.f;
  g.noised = true;
  if (g.greedy || DIR_EPS <= 0 || !r.nl) return;
  std::gamma_distribution<double> gd(DIR_ALPHA, 1.0);
  double d[NA], z = 0;
  for (int k = 0; k < r.nl; k++) { d[k] = gd(g.rng); z += d[k]; }
  if (z <= 0) return;
  for (int k = 0; k < r.nl; k++) { PT& p = g.pri[r.pe + k]; p = (PT)(float)((1 - DIR_EPS) * (float)p + DIR_EPS * d[k] / z); }
}

static void start_game(Game& g) {
  g.nodes.clear(); g.pri.clear(); g.rows.clear(); g.moves.clear(); g.sims = 0; g.pending = -1; g.noised = false;
  g.id = GAME_ID++;
  g.greedy = std::uniform_real_distribution<double>(0, 1)(g.rng) < GREEDY;
  S s = start_state();
  if (P_RESTART > 0 && std::uniform_real_distribution<double>(0, 1)(g.rng) < P_RESTART) {
    // the least-played cell among RESTART_K random points of archived games
    vector<Mv> src; size_t bk = 0; uint32_t bc = UINT32_MAX;
    {
      std::lock_guard<std::mutex> lk(MU);
      int bi = -1;
      for (int t = 0; t < RESTART_K && !ARCHIVE.empty(); t++) {
        int gi = (int)(g.rng() % ARCHIVE.size()); const auto& m = ARCHIVE[gi];
        if (m.size() <= (size_t)RESTART_TAIL + 1) continue;
        size_t k = 1 + g.rng() % (m.size() - RESTART_TAIL - 1);
        S x = start_state(); for (size_t j = 0; j < k; j++) apply_move(x, m[j].delta, m[j].q);
        uint32_t c = CELLS[cell_of(x, (int)k)].load(std::memory_order_relaxed);
        if (c < bc) { bc = c; bi = gi; bk = k; }
      }
      if (bi >= 0) src.assign(ARCHIVE[bi].begin(), ARCHIVE[bi].begin() + bk);
    }
    if (!src.empty()) {
      for (auto& m : src) { apply_move(s, m.delta, m.q); g.moves.push_back(m); }
      ST_RESTART++; ST_RDEPTH += (long long)src.size();
    }
  }
  g.rs = s;
  g.root = new_node(g, s, -1, 0, (int)g.moves.size());
}

static void end_game(Game& g, long long outcome, bool finished) {
  float run = (float)outcome;
  for (size_t k = g.rows.size(); k-- > 0;) { run = max(run, g.rows[k].floor); g.rows[k].r.z = run; }
  {
    std::lock_guard<std::mutex> lk(MU);
    for (auto& pr : g.rows) OUT.push_back(pr.r);
    if (finished && g.moves.size() > 2) {  // finished games only: restarts should lead somewhere
      if (ARCHIVE.size() < ARCHIVE_CAP) ARCHIVE.push_back(g.moves);
      else { ARCHIVE[ARCH_AT] = g.moves; ARCH_AT = (ARCH_AT + 1) % ARCHIVE_CAP; }
    }
  }
  ST_GAMES++; ST_LEN += (long long)g.moves.size();
  if (finished) {
    ST_FIN++; ST_SUM += outcome;
    long long m = ST_MAXO.load(); while (outcome > m && !ST_MAXO.compare_exchange_weak(m, outcome)) {}
    note_tour(g.moves, outcome);
  }
  start_game(g);
}

// capacity for about `need` elements: grow once, or reallocate smaller when far too big
template <class T> static void fit(vector<T>& v, size_t need) {
  if (v.capacity() < need) v.reserve(need + need / 8);
  else if (v.capacity() > 2 * need + 4096) { vector<T> w; w.reserve(need + need / 8); w.assign(v.begin(), v.end()); v.swap(w); }
}

// keep the subtree under node c as the new tree: a stable in-place compaction of nodes and priors (both are in
// creation order, so nothing is overwritten before it is moved); no allocation once the arrays have grown
static void reroot(Game& g, int c) {
  static thread_local vector<int> remap;
  int n0 = (int)g.nodes.size(), nw = 0; uint32_t np = 0;
  remap.assign(n0 - c, -1);
  for (int o = c; o < n0; o++) {
    int p = g.nodes[o].parent;
    if (o != c && (p < c || remap[p - c] < 0)) continue;
    Node x = g.nodes[o];
    if (o == c) { x.parent = -1; x.sib = -1; } else x.parent = remap[p - c];
    if (x.nl) { memmove(&g.pri[np], &g.pri[x.pe], x.nl * sizeof(PT)); x.pe = np; np += x.nl; }
    remap[o - c] = nw; g.nodes[nw++] = x;
  }
  g.nodes.resize(nw); g.pri.resize(np);
  for (auto& x : g.nodes) {  // every child and sibling of a kept node is kept (siblings share its parent)
    if (x.child >= 0) x.child = remap[x.child - c];
    if (x.sib >= 0) x.sib = remap[x.sib - c];
  }
  // room for the next search (a simulation adds at most one node), and no more: a tree that shrank gives memory back
  size_t add = (size_t)SIMS + 64, per = nw ? (np + nw - 1) / nw + 2 : 12;
  fit(g.nodes, nw + add); fit(g.pri, np + per * add);
  g.root = 0; g.noised = false;
}

// the search at the root is done: record the position and play a move
static void play_move(Game& g) {
  // stuck at the start, or a root proven dead before it was searched (no priors)
  if (!g.nodes[g.root].legal || !g.nodes[g.root].nl) { end_game(g, (long long)g.nodes[g.root].floor, false); return; }
  Node& r = g.nodes[g.root];
  CELLS[cell_of(g.rs, r.depth)].fetch_add(1, std::memory_order_relaxed);
  float Pn[NA]; for (int a = 0; a < NA; a++) Pn[a] = (r.legal >> a & 1) ? (float)prior_of(g, r, a) : 0.f;
  const float* P = g.noised ? g.P0 : Pn;  // the target is built on the network's own prior, not the noise
  float lo, hi; q_range(g, r, lo, hi); double rng = hi - lo;
  int ch[NA]; children(g, r, ch);
  int maxn = 0; for (int a = 0; a < NA; a++) if (ch[a] >= 0) maxn = max(maxn, g.nodes[ch[a]].N);
  double sig = C_SCALE * (C_VISIT + maxn);
  int bq = -1; float bqv = -1;
  for (int a = 0; a < NA; a++) if (ch[a] >= 0 && g.nodes[ch[a]].Q > bqv) { bqv = g.nodes[ch[a]].Q; bq = a; }
  double pi[NA], mx = -1e300;
  for (int a = 0; a < NA; a++) {
    if (!(r.legal >> a & 1)) { pi[a] = -1e300; continue; }
    int c = ch[a];
    if (PI_TEMP > 0) {
      double q = c >= 0 ? g.nodes[c].Q : (bq >= 0 ? min(r.V, bqv) : r.V), ref = bq >= 0 ? max(bqv, (float)q) : q;
      pi[a] = PI_PRIOR * log(max(1e-8, (double)P[a])) + (q - ref) / PI_TEMP;
    } else {
      float q = c >= 0 ? g.nodes[c].Q : r.V;
      double qn = rng > 1 ? (q - lo) / rng : 0.5;
      pi[a] = log(max(1e-8, (double)P[a])) + sig * qn;
    }
    mx = max(mx, pi[a]);
  }
  double z = 0; for (int a = 0; a < NA; a++) { pi[a] = pi[a] < -1e299 ? 0 : exp(pi[a] - mx); z += pi[a]; }
  PendRow pr; to_sample(g.rs, r.depth, 0, pr.r.s);
  int nl = __builtin_popcount(r.legal);
  for (int a = 0; a < NA; a++) {
    pi[a] /= z;
    pr.r.pi[a] = (float)((r.legal >> a & 1) ? (1 - PI_SMOOTH) * pi[a] + PI_SMOOTH / max(1, nl) : 0.0);
  }
  pr.r.q = r.Q; pr.r.legal = r.legal; pr.r.game = g.id; pr.r.z = 0; pr.floor = r.floor;
  if (r.expanded && !r.solved) g.rows.push_back(pr);  // a solved root's value is exact but carries no search: still useful
  else if (r.solved) { pr.r.q = r.Q; g.rows.push_back(pr); }
  int a = -1;
  if (r.solved && bq >= 0) { a = bq; ST_SOLVED++; }
  else if (g.greedy || TAU <= 0) { double b = -1; for (int k = 0; k < NA; k++) if (pi[k] > b) { b = pi[k]; a = k; } }
  else {
    double w[NA], t = 0; for (int k = 0; k < NA; k++) { w[k] = pi[k] > 0 ? pow(pi[k], 1.0 / TAU) : 0; t += w[k]; }
    double u = std::uniform_real_distribution<double>(0, t)(g.rng), acc = 0;
    for (int k = 0; k < NA; k++) { if (w[k] <= 0) continue; acc += w[k]; a = k; if (acc >= u) break; }
  }
  int q, d = act_legal(g.rs, a, q);
  S cs = g.rs;
  int c = ch[a];
  if (c < 0) c = make_child(g, g.root, a, cs);
  else apply_move(cs, d, q);
  g.moves.push_back({d, q}); ST_MOVES++;
  const Node& cn = g.nodes[c];
  if (q == H8) { end_game(g, cs.T, true); return; }
  if (cn.solved && cn.floor <= 0 && cn.Q <= 0) { end_game(g, 0, false); return; }  // stuck or proven dead
  reroot(g, c); g.rs = cs; g.sims = 0;
}

// advance game g until it has a leaf waiting for the network
static void run_game(Game& g) {
  for (int guard = 0; guard < 1000000; guard++) {
    if (g.nodes[g.root].solved || (g.sims >= SIMS && g.nodes[g.root].expanded)) { play_move(g); continue; }
    if (!g.noised && g.nodes[g.root].expanded) root_noise(g);
    int leaf = select_leaf(g);
    if (leaf >= 0) { g.pending = leaf; return; }
    g.sims++;
  }
  start_game(g); g.pending = g.root; g.ps = g.rs;  // pathological: should not happen
}

// persistent worker threads (a step takes a few ms, too short to start threads for each one); the caller works too.
// Dynamic scheduling in chunks of 4: games differ a lot in work per step. Never destroyed (threads wait at exit).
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
  if (!POOL || POOL_T != T) { POOL = new Pool(T); POOL_T = T; }  // an old pool (thread count changed) is left idle
  POOL->run(n, f);
}

extern "C" {

void mz_init(int n_games, unsigned seed) {
  init_board(); init_actions();
  // tree arrays (MBs each) are reallocated as trees grow and shrink: map them directly, so freed ones go back to the
  // system instead of fragmenting the heap (the old layout held ~4x its node bytes in RSS)
  mallopt(M_MMAP_THRESHOLD, 256 << 10);
  if (!CELLS) { CELLS = new std::atomic<uint32_t>[1u << CELL_LG]; for (uint32_t i = 0; i < (1u << CELL_LG); i++) CELLS[i] = 0; }
  NG = n_games; GAMES.assign(NG, Game());
  for (int i = 0; i < NG; i++) { GAMES[i].rng.seed(seed * 1000003ULL + i); start_game(GAMES[i]); }
}

int mz_set(const char* k, double v) {
  string s(k);
  if (s == "sims") SIMS = (int)v; else if (s == "cpuct") CPUCT = v; else if (s == "c_visit") C_VISIT = v;
  else if (s == "c_scale") C_SCALE = v; else if (s == "tau") TAU = v; else if (s == "p_restart") P_RESTART = v;
  else if (s == "greedy") GREEDY = v; else if (s == "dead_budget") DEAD_BUDGET = (int)v; else if (s == "threads") THREADS = (int)v;
  else if (s == "archive") ARCHIVE_CAP = (size_t)v;
  else if (s == "dir_alpha") DIR_ALPHA = v; else if (s == "dir_eps") DIR_EPS = v; else if (s == "pi_temp") PI_TEMP = v;
  else if (s == "pi_prior") PI_PRIOR = v; else if (s == "pi_smooth") PI_SMOOTH = v; else if (s == "root_all") ROOT_ALL = (int)v;
  else if (s == "restart_k") RESTART_K = (int)v; else if (s == "restart_tail") RESTART_TAIL = (int)v; else if (s == "cell_t") CELL_T = v;
  else return 1;
  return 0;
}

// seed tours go into the restart archive; returns how many
int mz_archive_tours(const char* fn) {
  auto v = parse_tours(fn);
  std::lock_guard<std::mutex> lk(MU);
  for (auto& t : v) ARCHIVE.push_back(t);
  return (int)v.size();
}

// rows for every position of the finished tours in fn (pi = the move played, z = q = the tour's minutes)
long long mz_tour_rows(const char* fn, Row* out, long long cap) {
  init_board(); init_actions();
  auto v = parse_tours(fn); long long n = 0;
  for (auto& t : v) {
    S s = start_state(); long long T = 0;
    { S x = s; for (auto& m : t) apply_move(x, m.delta, m.q); T = x.T; }
    for (size_t k = 0; k < t.size() && n < cap; k++) {
      int a = action_of(s, t[k]); if (a < 0) break;
      Row& r = out[n++]; to_sample(s, (int)k, 5, r.s);
      for (int j = 0; j < NA; j++) r.pi[j] = j == a ? 1.f : 0.f;
      r.z = r.q = (float)T; r.legal = legal_mask(s); r.game = 0xFFFFFFFF;
      apply_move(s, t[k].delta, t[k].q);
    }
  }
  return n;
}

// one step: feed the network's answers for the previous leaves (logit/value may be null on the first call), then
// write each game's next leaf to out[i]
// mz_step_range: the same for games [lo, hi) only, with logit/value/out indexed from lo. Two halves stepped in turn
// let the network evaluate one half while the other is searched (az.py). Calls must not overlap.
void mz_step_range(int lo, int hi, const float* logit, const float* value, Sample* out) {
  parallel(hi - lo, [&](int k) {
    Game& g = GAMES[lo + k];
    if (g.pending >= 0 && logit) { expand(g, g.pending, logit + (size_t)k * NA, value[k]); g.sims++; }
    g.pending = -1;
    run_game(g);
    to_sample(g.ps, g.nodes[g.pending].depth, 0, out[k]);
  });
}
void mz_step(const float* logit, const float* value, Sample* out) {
  mz_step_range(0, NG, logit, value, out);
}

long long mz_rows(Row* out, long long cap) {
  std::lock_guard<std::mutex> lk(MU);
  long long n = min<long long>(cap, (long long)OUT.size());
  memcpy(out, OUT.data(), n * sizeof(Row));
  OUT.erase(OUT.begin(), OUT.begin() + n);
  return n;
}
long long mz_pending_rows() { std::lock_guard<std::mutex> lk(MU); return (long long)OUT.size(); }

// stats (since the last call for the per-window ones): games, finished, sum of finished outcomes, max outcome,
// evals, in-tree finishes, solved-root moves, moves, restarts, total moves of ended games, best, nodes in all trees,
// restart depth, bytes held by all trees
void mz_stats(double* o) {
  o[0] = (double)ST_GAMES.exchange(0); o[1] = (double)ST_FIN.exchange(0); o[2] = (double)ST_SUM.exchange(0);
  o[3] = (double)ST_MAXO.exchange(0); o[4] = (double)ST_EVALS.exchange(0); o[5] = (double)ST_TREEFIN.exchange(0);
  o[6] = (double)ST_SOLVED.exchange(0); o[7] = (double)ST_MOVES.exchange(0); o[8] = (double)ST_RESTART.exchange(0);
  o[9] = (double)ST_LEN.exchange(0); o[10] = (double)BEST.load();
  double nn = 0, nb = 0;
  for (auto& g : GAMES) { nn += (double)g.nodes.size(); nb += (double)(g.nodes.capacity() * sizeof(Node) + g.pri.capacity() * sizeof(PT)); }
  o[11] = nn; o[12] = (double)ST_RDEPTH.exchange(0); o[13] = nb;
}

int mz_best(char* buf, int cap) {
  std::lock_guard<std::mutex> lk(MU);
  snprintf(buf, cap, "%s", BEST_TEXT.c_str());
  return (int)BEST.load();
}

}  // extern "C"
