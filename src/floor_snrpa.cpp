// snrpa: Stabilized Generalized NRPA with a flexible dance oracle, for strict Knight Moves 5 tours.
//
// What it adds over src/nrpa.cpp:
//  - Stabilized NRPA (Cazenave 2020): every level-1 iteration plays --stab P rollouts with the same
//    policy and adapts toward the best of them, which steadies the policy gradient.
//  - GNRPA (Cazenave 2020): a move's probability is exp(w / tau + beta), with temperature --tau and a
//    prior beta = --bias x (minutes the move waits) / 100.
//  - Restart on stagnation: a level stops early after --patience iterations without improvement
//    (the remaining budget goes to fresh restarts, which keeps the search diverse).
//  - A dance oracle that turns rollouts into real tours. --donor FILE:K[:STEP] takes FILE's moves from
//    K on (and from K+STEP, K+2*STEP, ... if STEP > 0) as dance templates (square, altitude change).
//    Whenever a rollout stands on a template's first square, the template is replayed with waits
//    re-derived from the actual position:
//      * where a template move is illegal, it tries to drop one back-and-forth pair (two moves) and
//        go on;
//      * where the visits still needed by the rest of the template leave room, it adds one extra
//        back-and-forth pair on the squares just used (more sits, nothing new knocked out).
//    A replay that reaches h8 is a real strict tour, and the rollout scores its exact minutes.
// Search: anchors on the first k moves of a seed tour (k in [--anchor-min, --anchor-max]), warm-started
// from the seed's own continuation, so a restart can only return the seed or something at least as long.
// Every finished tour at least --pool-min long is appended to --pool.
//
// usage: snrpa --seed-tours FILE --donor FILE:K[:STEP] ... [--level 3] [--iters 100] [--stab 4]
//              [--tau 1] [--bias 0] [--alpha 1] [--patience 30] [--anchor-min A] [--anchor-max B]
//              [--threads N] [--time SEC] [--rng R] [--out FILE] [--pool FILE] [--pool-min M]
//              [--no-flex] [--seed-adapt 10] [--max-tries 8] [--rules [--free-k 4]] [--repair]
// --policy table|nn|hybrid [--carry] [--no-init]: see "neural move scorer" below (nn: the NRPA policy is a network;
// hybrid: table + a network prior trained on elite tours between restarts). --no-init drops the warm start.
// --repair (implies --rules): seeds may fail the rules (e.g. free-wait tours); each is anchored no later
// than its first unpinned free sink and only rule-valid finishes count.
// Hunt options (2026-12-20):
//   --dvis B [--dvis-until M]  GNRPA prior against the climb landing on dance squares: every policy move before
//                              move M (default 90) that lands on a dance square gets -B on its logit. Each such
//                              landing uses a visit the dance needs (9,497's climb costs it about 6 sits).
//   --dance-tour FILE[:K]      dance squares = squares sat on from move K (default 90) on in FILE's first tour
//                              (default: the longest seed); also the network's dance feature.
//   --gbest-p P                a restart anchors on the best tour so far with probability P (default 0.7), else
//                              on a random seed.
//   --donor-all                every tour in a --donor file gives templates (default: only the first).
//   --prior-k K                hybrid ensemble prior: --prior-file FILE names FILE.0 .. FILE.K-1 (each reloaded when it
//                              changes); every restart draws one member at random (Thompson sampling over priors).
//   --export-v2                --export-rows also writes, per row, the tour's line in its --rows-from file, the move
//                              number, the minutes so far and the full state (for tools/nrpa_awr.py's value network).
//   --tm-dedupe                identical templates are kept once (by default a dance shared by several donors
//                              is tried more often, which favours it).
//   --tm-window W              the oracle only tries templates that started within W moves of the rollout's
//                              current move number in their donor (0: any).
#include "eng.h"
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <cstring>
#include <map>
#include <set>
#include <algorithm>
#include <sys/stat.h>

struct Mv { int delta, q; bool operator==(const Mv& o) const { return delta == o.delta && q == o.q; } };
static int KIDX[64][64];
static const int NCODE = 64 * 16 * 32 * 4;
static int POLMODE = 0;  // --policy: 0 table (plain NRPA), 1 nn (the policy is a network), 2 hybrid (table + network prior)
struct Policy { vector<float> w, net; Policy() : w(POLMODE == 1 ? 0 : NCODE, 0.f) {} };
static inline uint32_t code_of(const S& s, int delta, int q) {
  return (((uint32_t)s.pos * 16 + KIDX[s.pos][q]) * 32 + (uint32_t)min(delta, 31)) * 4 + (uint32_t)min<int>(s.vis[q], 3);
}
static double TAU = 1, BIAS = 0, ALPHA = 1, D0 = 1;
static int ITERS = 100, STAB = 4, PATIENCE = 30, MAXTRIES = 8; static bool FLEX = true;
static bool TMDEDUPE = false; static double DVIS = 0, GBESTP = 0.7; static int DVIS_UNTIL = 90, TMWIN = 0;
static bool DANCE[64];
static thread_local int ROOTIDX = 0, CUR_IDX = 0;  // moves before the search root; move number being chosen
// --rules: the rules of 2026-12-14 (gt + ceil). Besides pinned moves, a "free sink" waits k = 1..--free-k units and
// then hops (knight move) to a level square of the knight's group; a finished tour must pass the exact ceil test
// (as src/mz3.cpp): for every free sink, two huge lengthenings of that wait must each break a later jump.
static bool RULES = false; static int FREEK = 4;
static double FLOOR_W = 0.0; static int POOLMINF = 183;
static inline int state_floor(const S& s) {
  int lo = s.alt[0];
  for (int k = 1; k < 64; k++) if (s.alt[k] < lo) lo = s.alt[k];
  return -lo;
}
static inline int tour_floor(const vector<Mv>& seq) {
  S s = start_state();
  for (auto& m : seq) apply_move(s, m.delta, m.q);
  return state_floor(s);
}
static thread_local const vector<Mv>* PREFIX = nullptr;  // the anchored moves before the search root
static inline void gen_moves(const S& s, vector<pair<int, int>>& mv) {
  pinned_moves(s, 3, true, mv);
  if (!RULES) return;
  int p = s.pos, a = s.alt[p], lo = s.alt[0];
  for (int i = 1; i < 64; i++) if (s.alt[i] < lo) lo = s.alt[i];
  for (int k = 0; k < NBN[p]; k++) {
    int q = NBQ[p][k];
    if (NBT[p][k] != 0 || q == H8 || q == 63 - p || s.vis[q] >= 3 || s.alt[q] != a) continue;
    for (int u = 1; u <= FREEK; u++) {
      if (a - u < lo - 2) break;
      mv.push_back({u, q});
    }
  }
}
static inline int move_minutes(const S& s, int d) { return d ? d * group_n(s, s.pos) : 0; }
// GNRPA priors added to every logit: the wait prior (--bias) and the climb's dance-square prior (--dvis)
static inline double xbias(const S& s, int d, int q) {
  double x = 0;
  if (BIAS != 0 && d) x += BIAS * move_minutes(s, d) / 100.0;
  if (DVIS != 0 && CUR_IDX < DVIS_UNTIL && DANCE[q]) x -= DVIS;
  return x;
}
static inline double move_logit(const Policy& pol, const S& s, int d, int q) {
  return pol.w[code_of(s, d, q)] / TAU + xbias(s, d, q);
}
static double h8dist(const S& s) {
  int p = s.pos; double dx = 7 - p % 8, dy = 7 - p / 8, dz = (double)s.alt[H8] - s.alt[p];
  return sqrt(dx * dx + dy * dy + dz * dz) / D0;
}

// ---------------- dance oracle ----------------
struct TMv { int q, dz, fk; };
struct Tmpl { int start, k; vector<TMv> mv; vector<array<uint8_t, 64>> need; };  // need[i][x]: visits to x in mv[i..]
static vector<Tmpl> TM;
static vector<int> TM_AT[64];  // templates by first square
static std::atomic<long long> ORACLE_CALLS{0}, ORACLE_FIN{0};

static int typ(int p, int q) { for (int k = 0; k < NBN[p]; k++) if (NBQ[p][k] == q) return NBT[p][k]; return -1; }
// the pinned wait that makes the jump p->q land with altitude change dz, or -1
static int pinned_delta(const S& s, int q, int dz) {
  int p = s.pos, t = typ(p, q); if (t < 0 || !legal_dz(t, dz)) return -1;
  if (q != H8 && s.vis[q] >= 3) return -1;
  int a = s.alt[p];
  if (s.alt[q] == a && q != 63 - p) return dz == 0 ? 0 : -1;
  int d = dz - (s.alt[q] - a); return d >= 0 ? d : -1;
}
// the wait for template move m from s (a free sink keeps its own length), or -1
static inline int tm_delta(const S& s, const TMv& m) {
  if (m.fk > 0) {
    int p = s.pos;
    if (!RULES || typ(p, m.q) != 0 || m.q == H8 || m.q == 63 - p || s.vis[m.q] >= 3 || s.alt[m.q] != s.alt[p]) return -1;
    return m.fk;
  }
  return pinned_delta(s, m.q, m.dz);
}
// replay template tm from s; on success appends the moves to out and returns true
static bool replay(S s, const Tmpl& tm, vector<Mv>& out, long long& Tfin, int& Ffin) {
  const auto& mv = tm.mv; size_t i = 0; int inserted = 0;
  while (i < mv.size()) {
    int q = mv[i].q, dz = mv[i].dz;
    int d = tm_delta(s, mv[i]);
    if (d < 0) {
      // drop one back-and-forth pair: needs the template to come back here after two moves
      if (FLEX && i + 2 < mv.size() && mv[i + 1].q == s.pos) { i += 2; continue; }
      return false;
    }
    int p = s.pos;
    out.push_back({d, q}); apply_move(s, d, q); i++;
    if (q == H8) { Tfin = s.T; Ffin = state_floor(s); return true; }
    // add a back-and-forth pair q->p->q when the rest of the template leaves the visits free
    if (FLEX && d >= 3 && mv[i - 1].fk == 0 && inserted < 12 && i < mv.size()) {
      const auto& nd = tm.need[i];
      if (s.vis[p] + nd[p] + 1 <= 3 && s.vis[q] + nd[q] + 1 <= 3 && p != H8) {
        S c = s; int d1 = pinned_delta(c, p, -dz);
        if (d1 >= 3) { Mv m1{d1, p}; apply_move(c, d1, p); int d2 = pinned_delta(c, q, dz);
          if (d2 >= 3) { apply_move(c, d2, q);
            // keep it only if the template's next move still works from here
            if (tm_delta(c, mv[i]) >= 0) { out.push_back(m1); out.push_back({d2, q}); s = c; inserted++; } } }
      }
    }
  }
  return false;
}
static void add_template(const vector<Mv>& tour, int k) {
  if (k < 0 || k >= (int)tour.size() - 4) return;
  S t = start_state(); Tmpl tm; tm.k = k;
  for (int i = 0; i < (int)tour.size(); i++) {
    if (i == k) tm.start = t.pos;
    int p = t.pos, q = tour[i].q, fk = (tour[i].delta > 0 && q != 63 - p && t.alt[q] == t.alt[p]) ? tour[i].delta : 0;
    apply_move(t, tour[i].delta, q);
    if (i >= k) tm.mv.push_back({q, t.alt[q] - t.alt[p], fk});
  }
  tm.need.assign(tm.mv.size() + 1, array<uint8_t, 64>{});
  for (int i = (int)tm.mv.size() - 1; i >= 0; i--) { tm.need[i] = tm.need[i + 1]; if (tm.mv[i].q != H8) tm.need[i][tm.mv[i].q]++; }
  static std::set<string> seen;  // --tm-dedupe: identical templates (donors sharing a dance) are kept once
  string key((const char*)&tm.start, sizeof(int));
  for (auto& m : tm.mv) { int v[3] = {m.q, m.dz, m.fk}; key.append((const char*)v, sizeof v); }
  if (TMDEDUPE && !seen.insert(key).second) return;
  TM_AT[tm.start].push_back((int)TM.size()); TM.push_back(std::move(tm));
}

// ---------------- exact rule check (ceil form; implies gt) ----------------
typedef __int128 LL;
static int TYP[64][64];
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
static std::atomic<long long> RULE_OK{0}, RULE_BAD{0};
// hot counters are tallied per thread and added to the shared total every 256 counts (one shared cache line would
// otherwise bounce between 30+ cores several times per rollout)
static inline void bump(std::atomic<long long>& g, long long& loc) { if (++loc >= 256) { g += loc; loc = 0; } }
static thread_local long long L_ROK = 0, L_RBAD = 0, L_PO = 0, L_OC = 0, L_OF = 0;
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
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 || probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1) { bump(RULE_BAD, L_RBAD); return false; }
  }
  bump(RULE_OK, L_ROK); return true;
}
// index of the first free sink that fails the ceil probes (-1: the tour passes)
static int first_bad_free(const vector<Mv>& X) {
  size_t m = X.size(); vector<S> st(m + 1); vector<int> W(m); vector<char> fr(m, 0);
  S s = start_state(); st[0] = s;
  for (size_t i = 0; i < m; i++) {
    int p = s.pos, q = X[i].q;
    if (X[i].delta > 0 && q != 63 - p && s.alt[q] == s.alt[p]) fr[i] = 1;
    long long T0 = s.T; apply_move(s, X[i].delta, q); W[i] = (int)(s.T - T0); st[i + 1] = s;
  }
  for (size_t i = 0; i < m; i++) {
    if (!fr[i]) continue;
    long long t = W[i];
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 || probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1) return (int)i;
  }
  return -1;
}
static bool has_free(const vector<Mv>& X) {
  S s = start_state();
  for (auto& m : X) { if (m.delta > 0 && m.q != 63 - s.pos && s.alt[m.q] == s.alt[s.pos]) return true; apply_move(s, m.delta, m.q); }
  return false;
}
static bool tour_ok(const vector<Mv>& rest) {  // PREFIX + rest passes the rules
  if (!RULES) return true;
  vector<Mv> X; if (PREFIX) X = *PREFIX; X.insert(X.end(), rest.begin(), rest.end());
  return rule_ok_mv(X);
}


// ---------------- neural move scorer (--policy nn | hybrid) ----------------
// f(s, m): one hidden layer of NH relu units over NF dense features of the move, plus learned embeddings of the
// knight's square, the target square and the wait (added into the hidden layer); one output logit.
//  --policy nn:     logit = f(s, m) / tau (+ the wait prior). NRPA's adapt step is the same log-likelihood gradient,
//                   taken with respect to the network's weights by backpropagation (SGD, --nn-lr).
//  --policy hybrid: logit = w[key] / tau + --nn-w * g(s, m). The table adapts as in plain NRPA; g is a separate network,
//                   frozen during a restart, trained between restarts (Adam, --nn-lr2) by cross-entropy on the moves of
//                   the best tours found so far (an elite buffer of --elite-n tours), i.e. the same gradient on many tours.
static const int NF = 24, NHMAX = 512;
static int NH, oW1, ob1, oEp, oEq, oEd, ow2, ob2, NP;  // --nn-hidden: hidden units; flat layout W1[NH][NF] b1 Ep[64][NH] Eq[64][NH] Ed[32][NH] w2 b2
static void net_layout(int h) {
  NH = h; oW1 = 0; ob1 = NH * NF; oEp = ob1 + NH; oEq = oEp + 64 * NH; oEd = oEq + 64 * NH; ow2 = oEd + 32 * NH; ob2 = ow2 + NH; NP = ob2 + 1;
}
static double NNLR = 4.0, NNW = 1.0, NNLR2 = 1e-3, NNCLIP = 0.5; static int NNTRAIN = 300, NNBATCH = 16, NNTMAX = 110, ELN = 48;
static vector<float> net_init(std::mt19937& rng) {
  vector<float> P(NP, 0.f); std::normal_distribution<float> g(0, 1);
  float s1 = sqrtf(2.f / NF); for (int i = 0; i < NH * NF; i++) P[oW1 + i] = g(rng) * s1;
  for (int i = oEp; i < ow2; i++) P[i] = g(rng) * 0.1f;
  return P;  // w2 = b2 = 0: the first policy is uniform, like the table's
}
struct SF { int p, a, n, O, fl; bool Olev; float t; uint64_t hs; };
static inline void state_feat(const S& s, SF& f) {
  f.p = s.pos; f.a = s.alt[f.p]; f.n = group_n(s, f.p); f.O = 63 - f.p; f.Olev = s.alt[f.O] == f.a;
  int fl = s.alt[0]; for (int k = 1; k < 64; k++) fl = min<int>(fl, s.alt[k]); f.fl = fl; f.t = s.T / 10000.f;
  f.hs = hashS(s, true);
}
static inline void move_feat(const S& s, const SF& f, int d, int q, float* x) {
  int t = TYP[f.p][q], grp = 0;
  auto after = [&](int k) { int v = s.alt[k]; if (d > 0) { if (v == f.a && k != f.O) v -= d; else if (k == f.O && !f.Olev) v += d; } return v; };
  int aq = after(q), ah = after(H8);  // altitudes after the wait
  if (d == 0) { for (int k = 0; k < 64; k++) grp += s.alt[k] == aq; }
  else for (int k = 0; k < 64; k++) grp += after(k) == aq;
  int ak = f.a - d, dz = aq - ak;
  x[0] = 1; x[1] = t == 0; x[2] = t == 1; x[3] = t == 2; x[4] = dz > 0; x[5] = dz < 0;
  x[6] = d / 8.f; x[7] = d == 0; x[8] = d * f.n / 200.f; x[9] = f.n / 64.f;
  x[10] = s.vis[q] == 0; x[11] = s.vis[q] == 1; x[12] = s.vis[q] >= 2; x[13] = DANCE[q]; x[14] = DANCE[f.p]; x[15] = s.vis[f.p] / 3.f;
  x[16] = (aq - ah) / 16.f; x[17] = max(7 - q % 8, 7 - q / 8) / 7.f; x[18] = d > 0 && t == 0 && s.alt[q] == f.a; x[19] = f.Olev;
  x[20] = grp / 64.f; x[21] = f.t; x[22] = (ak - f.fl) / 16.f; x[23] = (s.alt[q] - f.fl) / 16.f;
}
static inline float net_fwd(const float* P, const float* x, int p, int q, int d, float* h) {
  const float *W = P + oW1, *ep = P + oEp + p * NH, *eq = P + oEq + q * NH, *ed = P + oEd + min(d, 31) * NH;
  float out = P[ob2];
  for (int j = 0; j < NH; j++) {
    float a = P[ob1 + j] + ep[j] + eq[j] + ed[j]; const float* w = W + j * NF;
    for (int i = 0; i < NF; i++) a += w[i] * x[i];
    h[j] = a > 0 ? a : 0; out += P[ow2 + j] * h[j];
  }
  return out;
}
// G += c * d f / d params
static inline void net_back(const float* P, float* G, const float* x, int p, int q, int d, const float* h, float c) {
  G[ob2] += c;
  for (int j = 0; j < NH; j++) {
    G[ow2 + j] += c * h[j];
    if (h[j] <= 0) continue;
    float g = c * P[ow2 + j];
    G[ob1 + j] += g; G[oEp + p * NH + j] += g; G[oEq + q * NH + j] += g; G[oEd + min(d, 31) * NH + j] += g;
    float* gw = G + oW1 + j * NF; for (int i = 0; i < NF; i++) gw[i] += g * x[i];
  }
}
static thread_local const float* PRI = nullptr;  // hybrid: this restart's frozen prior network
static vector<float> GNET;
// cache of network outputs by (state, move), valid while the weights are unchanged: NEPOCH moves on whenever they change
struct CE { uint64_t k; uint32_t ep; float v; };
static thread_local vector<CE> NCACHE; static thread_local uint32_t NEPOCH = 1;
static thread_local long long NC_HIT = 0, NC_MISS = 0;  // per thread: shared counters would bounce between cores
static const int CBITS = 21;
static inline float net_cached(const float* P, const S& s, const SF& f, int d, int q) {
  uint64_t k = (f.hs ^ ((uint64_t)(d * 64 + q + 1) * 0x9E3779B97F4A7C15ULL)) | 1;
  if (NCACHE.empty()) NCACHE.assign((size_t)1 << CBITS, CE{0, 0, 0.f});
  CE& e = NCACHE[(k * 0xff51afd7ed558ccdULL) >> (64 - CBITS)];
  if (e.k == k && e.ep == NEPOCH) { NC_HIT++; return e.v; }
  NC_MISS++; float xf[NF], h[NHMAX]; move_feat(s, f, d, q, xf); float v = net_fwd(P, xf, f.p, q, d, h);
  e = CE{k, NEPOCH, v}; return v;
}
// the policy's logit for move (d, q) at s; f must be state_feat(s) when POLMODE != 0
static inline double logit2(const Policy& pol, const S& s, const SF& f, int d, int q) {
  double x;
  if (POLMODE == 0) x = pol.w[code_of(s, d, q)] / TAU;
  else if (POLMODE == 1) x = net_cached(pol.net.data(), s, f, d, q) / TAU;
  else x = pol.w[code_of(s, d, q)] / TAU + (PRI ? NNW * net_cached(PRI, s, f, d, q) : 0.0);
  return x + xbias(s, d, q);
}
// --policy nn: one NRPA adapt step on the network (gradient of log P(seq), applied after the pass)
static void adapt_nn(Policy& pol, const S& root, const vector<Mv>& seq, double lr) {
  static thread_local vector<float> G, XS, HS2; static thread_local vector<double> e; static thread_local vector<pair<int, int>> mv;
  G.assign(NP, 0.f); const float* P = pol.net.data(); S s = root; int ns = 0;
  for (const Mv& m : seq) {
    if (m.q == H8) break;
    CUR_IDX = ROOTIDX + ns; ns++;
    gen_moves(s, mv); SF f; state_feat(s, f);
    vector<pair<int, int>> c; int ci = -1;
    for (auto& x : mv) if (x.second != H8) { if (x.first == m.delta && x.second == m.q) ci = (int)c.size(); c.push_back(x); }
    if (ci < 0) { ci = (int)c.size(); c.push_back({m.delta, m.q}); }
    size_t n = c.size(); XS.resize(n * NF); HS2.resize(n * NH); e.resize(n); double mx = -1e300, z = 0;
    for (size_t i = 0; i < n; i++) {
      move_feat(s, f, c[i].first, c[i].second, &XS[i * NF]);
      double x = net_fwd(P, &XS[i * NF], f.p, c[i].second, c[i].first, &HS2[i * NH]) / TAU + xbias(s, c[i].first, c[i].second);
      e[i] = x; mx = max(mx, x);
    }
    for (auto& x : e) { x = exp(x - mx); z += x; }
    for (size_t i = 0; i < n; i++) net_back(P, G.data(), &XS[i * NF], f.p, c[i].second, c[i].first, &HS2[i * NH], (float)(((int)i == ci ? 1.0 : 0.0) - e[i] / z) / TAU);
    apply_move(s, m.delta, m.q);
  }
  double sc = 1.0 / max(1, ns);  // mean over the tour's moves: shared weights would overshoot on the plain sum
  if (NNCLIP > 0) { double nn = 0; for (float g : G) nn += (double)g * g; nn = sqrt(nn) * sc; if (nn > NNCLIP) sc *= NNCLIP / nn; }
  sc *= lr; NEPOCH++;
  for (int i = 0; i < NP; i++) pol.net[i] += (float)(sc * G[i]);
}
// --policy hybrid: the elite buffer and the prior's training
struct Elite { long long T; vector<Mv> seq; vector<S> st; };
static std::mutex EMX; static vector<Elite> ELITE; static vector<float> ADM, ADV; static long long ADT = 0;
static std::atomic<long long> NN_STEPS{0}; static double NN_LOSS = 0;
// --prior-file: a prior trained elsewhere (tools/nrpa_prior.py, on a GPU), reloaded whenever the file changes
static string PRIORFILE; static long long PRIOR_MTIME = -1; static int PRIOR_LOADS = 0;
static bool load_prior_file(const string& fn, long long& mtime, vector<float>& out) {
  struct stat sb; if (stat(fn.c_str(), &sb) != 0) return false;
  long long mt = (long long)sb.st_mtim.tv_sec * 1000000000LL + sb.st_mtim.tv_nsec; if (mt == mtime) return false;
  mtime = mt;
  FILE* f = fopen(fn.c_str(), "rb"); if (!f) return false;
  char mg[8]; int hd[2]; bool ok = fread(mg, 1, 8, f) == 8 && fread(hd, 4, 2, f) == 2 && !memcmp(mg, "NRPAPRI1", 8);
  if (ok && (hd[0] != NF || hd[1] != NH)) { fprintf(stderr, "prior %s has %d features, %d hidden units; this run uses %d, %d (--nn-hidden)\n", fn.c_str(), hd[0], hd[1], NF, NH); ok = false; }
  vector<float> P(NP); if (ok) ok = fread(P.data(), 4, NP, f) == (size_t)NP;
  fclose(f); if (!ok) return false;
  out = std::move(P); PRIOR_LOADS++; return true;
}
static bool prior_load() { return load_prior_file(PRIORFILE, PRIOR_MTIME, GNET); }  // caller holds EMX
// --prior-k: an ensemble of priors FILE.0 .. FILE.K-1 (caller holds EMX)
static int PRIORK = 0; static vector<vector<float>> GNETS; static vector<long long> GMT;
static void prior_load_all() {
  if ((int)GNETS.size() != PRIORK) { GNETS.assign(PRIORK, {}); GMT.assign(PRIORK, -1); }
  for (int i = 0; i < PRIORK; i++) load_prior_file(PRIORFILE + "." + std::to_string(i), GMT[i], GNETS[i]);
}
static void elite_add(const vector<Mv>& seq, long long T) {  // caller holds EMX
  for (auto& e : ELITE) if (e.seq == seq) return;
  if ((int)ELITE.size() >= ELN && T <= ELITE.back().T) return;
  Elite e; e.T = T; e.seq = seq; S s = start_state(); e.st.push_back(s);
  for (auto& m : seq) { apply_move(s, m.delta, m.q); e.st.push_back(s); }
  ELITE.push_back(std::move(e));
  std::stable_sort(ELITE.begin(), ELITE.end(), [](const Elite& a, const Elite& b) { return a.T > b.T; });
  if ((int)ELITE.size() > ELN) ELITE.pop_back();
}
static void prior_train(std::mt19937& rng, int steps) {  // caller holds EMX
  if (ELITE.empty()) return;
  vector<float> G(NP), XS, HS2; vector<double> e; vector<pair<int, int>> mv; double loss = 0; int cnt = 0;
  for (int it = 0; it < steps; it++) {
    std::fill(G.begin(), G.end(), 0.f); int nb = 0;
    for (int b = 0; b < NNBATCH; b++) {
      const Elite& E = ELITE[rng() % ELITE.size()];
      int L = min<int>((int)E.seq.size() - 1, NNTMAX); if (L <= 0) continue;
      int t = rng() % L; const Mv& m = E.seq[t]; if (m.q == H8) continue;
      const S& s = E.st[t]; gen_moves(s, mv); SF f; state_feat(s, f);
      vector<pair<int, int>> c; int ci = -1;
      for (auto& x : mv) if (x.second != H8) { if (x.first == m.delta && x.second == m.q) ci = (int)c.size(); c.push_back(x); }
      if (ci < 0) { ci = (int)c.size(); c.push_back({m.delta, m.q}); }
      size_t n = c.size(); XS.resize(n * NF); HS2.resize(n * NH); e.resize(n); double mx = -1e300, z = 0;
      for (size_t i = 0; i < n; i++) { move_feat(s, f, c[i].first, c[i].second, &XS[i * NF]); e[i] = net_fwd(GNET.data(), &XS[i * NF], f.p, c[i].second, c[i].first, &HS2[i * NH]); mx = max(mx, e[i]); }
      for (auto& x : e) { x = exp(x - mx); z += x; }
      loss += -log(e[ci] / z); cnt++; nb++;
      for (size_t i = 0; i < n; i++) net_back(GNET.data(), G.data(), &XS[i * NF], f.p, c[i].second, c[i].first, &HS2[i * NH], (float)(((int)i == ci ? 1.0 : 0.0) - e[i] / z));
    }
    if (!nb) continue;
    ADT++; const double b1 = 0.9, b2 = 0.999, c1 = 1 - pow(b1, (double)ADT), c2 = 1 - pow(b2, (double)ADT);
    for (int i = 0; i < NP; i++) {
      double g = G[i] / nb; ADM[i] = (float)(b1 * ADM[i] + (1 - b1) * g); ADV[i] = (float)(b2 * ADV[i] + (1 - b2) * g * g);
      GNET[i] += (float)(NNLR2 * (ADM[i] / c1) / (sqrt(ADV[i] / c2) + 1e-8));  // ascent on log-likelihood
    }
    NN_STEPS++;
  }
  if (cnt) NN_LOSS = loss / cnt;
}

// ---------------- NRPA ----------------
struct Result { double score = -1e18; long long minutes = 0; int floorF = 0; bool finished = false; vector<Mv> seq; };
static std::atomic<bool> STOP{false};
static std::atomic<long long> PLAYOUTS{0};

static Result playout(const S& root, const Policy& pol, std::mt19937& rng) {
  S s = root; Result r; vector<pair<int, int>> mv; vector<double> w;
  long long finT = -1; int finF = 0; double finSc = -1e18; vector<Mv> finSeq; int tries = 0;
  struct Cand { double sc; long long T; int F; vector<Mv> seq; };
  vector<Cand> cand;  // the best few finishes (checked against the rules at the end)
  auto offer = [&](long long T, int F, const vector<Mv>& pre, const vector<Mv>* tl, const Mv* last) {
    double sc = (double)T + FLOOR_W * (double)F;
    if (cand.size() >= 4 && sc <= cand.back().sc) return;
    vector<Mv> sq = pre; if (tl) sq.insert(sq.end(), tl->begin(), tl->end()); if (last) sq.push_back(*last);
    cand.push_back({sc, T, F, std::move(sq)});
    std::sort(cand.begin(), cand.end(), [](const Cand& x, const Cand& y) { return x.sc > y.sc; });
    if (cand.size() > 4) cand.pop_back();
  };
  static thread_local vector<uint32_t> stamp; static thread_local uint32_t gen = 0;
  if (stamp.size() != TM.size()) stamp.assign(TM.size(), 0);
  if (++gen == 0) { std::fill(stamp.begin(), stamp.end(), 0); gen = 1; }
  vector<Mv> tail;
  while (true) {
    // the oracle: splice in a donor dance from here
    if (tries < MAXTRIES && !TM_AT[s.pos].empty()) {
      const auto& L = TM_AT[s.pos]; size_t b0 = 0, n = L.size();
      if (TMWIN > 0) {  // TM_AT lists are sorted by donor move number: try only templates near this one
        int cur = ROOTIDX + (int)r.seq.size();
        b0 = std::lower_bound(L.begin(), L.end(), cur - TMWIN, [](int id, int v) { return TM[id].k < v; }) - L.begin();
        n = std::upper_bound(L.begin(), L.end(), cur + TMWIN, [](int v, int id) { return v < TM[id].k; }) - L.begin() - b0;
      }
      size_t off = n ? rng() % n : 0;
      for (size_t j = 0; j < n && tries < MAXTRIES; j++) {
        int id = L[b0 + (off + j) % n];
        if (stamp[id] == gen) continue;
        if (tm_delta(s, TM[id].mv[0]) < 0) continue;  // cheap filter: first move must work
        stamp[id] = gen; tries++;
        tail.clear(); long long T; int F = 0; bump(ORACLE_CALLS, L_OC);
        if (replay(s, TM[id], tail, T, F)) { bump(ORACLE_FIN, L_OF); offer(T, F, r.seq, &tail, nullptr); }
      }
    }
    gen_moves(s, mv); CUR_IDX = ROOTIDX + (int)r.seq.size();
    w.clear(); double mx = -1e300; int nonfin = 0; SF f; if (POLMODE) state_feat(s, f);
    for (auto& [d, q] : mv) {
      if (q == H8) { S c = s; apply_move(c, d, q); Mv last{d, q}; offer(c.T, state_floor(c), r.seq, nullptr, &last); w.push_back(-1e300); continue; }
      double x = POLMODE ? logit2(pol, s, f, d, q) : move_logit(pol, s, d, q); w.push_back(x); mx = max(mx, x); nonfin++;
    }
    if (nonfin == 0) break;
    double z = 0; for (auto& x : w) { x = x <= -1e299 ? 0 : exp(x - mx); z += x; }
    double u = std::uniform_real_distribution<double>(0, z)(rng), acc = 0; int pick = -1;
    for (size_t i = 0; i < mv.size(); i++) { if (w[i] == 0) continue; acc += w[i]; pick = (int)i; if (acc >= u) break; }
    r.seq.push_back({mv[pick].first, mv[pick].second});
    apply_move(s, mv[pick].first, mv[pick].second);
  }
  bump(PLAYOUTS, L_PO);
  for (auto& c : cand) if (tour_ok(c.seq)) { finT = c.T; finF = c.F; finSc = c.sc; finSeq = std::move(c.seq); break; }
  if (finT >= 0) { r.seq = finSeq; r.finished = true; r.minutes = finT; r.floorF = finF; r.score = finSc; }
  else { r.minutes = s.T; r.floorF = state_floor(s); r.score = -1e7 + (s.T + FLOOR_W * r.floorF) * exp(-h8dist(s)); }
  return r;
}

static void adapt(Policy& pol, const S& root, const vector<Mv>& seq, double alpha) {
  if (POLMODE == 1) { adapt_nn(pol, root, seq, NNLR); return; }
  static thread_local vector<pair<uint32_t, float>> upd; upd.clear();
  static thread_local vector<pair<int, int>> mv; static thread_local vector<double> e;
  S s = root; int idx = ROOTIDX;
  for (const Mv& m : seq) {
    if (m.q == H8) break;
    gen_moves(s, mv); CUR_IDX = idx++;
    e.clear(); double z = 0, mx = -1e300; SF f; if (POLMODE) state_feat(s, f);
    for (auto& [d, q] : mv) { double x = q == H8 ? -1e300 : POLMODE ? logit2(pol, s, f, d, q) : move_logit(pol, s, d, q); e.push_back(x); mx = max(mx, x); }
    for (auto& x : e) { x = x <= -1e299 ? 0 : exp(x - mx); z += x; }
    // gradient of log softmax(w / tau): d/dw = (1[chosen] - p) / tau
    for (size_t i = 0; i < mv.size(); i++) if (mv[i].second != H8) upd.push_back({code_of(s, mv[i].first, mv[i].second), (float)(-alpha * e[i] / z / TAU)});
    upd.push_back({code_of(s, m.delta, m.q), (float)(alpha / TAU)});
    apply_move(s, m.delta, m.q);
  }
  for (auto& [c, d] : upd) pol.w[c] += d;
}

static Result nrpa(int level, const S& root, Policy pol, std::mt19937& rng, const Result* init = nullptr, Policy* outPol = nullptr) {
  Result best; if (init) best = *init;
  if (level == 1 && POLMODE == 1) NEPOCH++;  // a fresh copy of the parent's network
  int stale = 0;
  for (int i = 0; i < ITERS && !STOP; i++) {
    Result r;
    if (level == 1) { for (int k = 0; k < STAB; k++) { Result x = playout(root, pol, rng); if (x.score > r.score) r = x; } }
    else r = nrpa(level - 1, root, pol, rng);
    if (r.score > best.score) { best = r; stale = 0; } else if (r.score == best.score) { best = r; stale++; } else stale++;
    if (PATIENCE > 0 && level >= 2 && stale >= PATIENCE) break;
    adapt(pol, root, best.seq, ALPHA);
  }
  if (outPol) *outPol = std::move(pol);
  return best;
}

static vector<vector<Mv>> read_tours(const char* fn, vector<int>* lines = nullptr) {
  vector<vector<Mv>> out; FILE* f = fopen(fn, "r"); if (!f) { fprintf(stderr, "cannot open %s\n", fn); exit(1); }
  static thread_local char line[200000]; int ln = -1;
  while (fgets(line, sizeof line, f)) { ln++;
    vector<Mv> t; S s = start_state(); char* p = line; int w; char sq[8];
    while ((p = strchr(p, '(')) && sscanf(p, "(%d, %2s)", &w, sq) == 2) {
      int q = (sq[0] - 'a') + 8 * (sq[1] - '1'); int n = group_n(s, s.pos); int d = w / max(1, n);
      t.push_back({d, q}); apply_move(s, d, q); p++;
    }
    if (t.size() > 1 && t.back().q == H8) { out.push_back(t); if (lines) lines->push_back(ln); }
  }
  fclose(f); return out;
}
static string tour_text(const vector<Mv>& seq) {
  string out; S s = start_state(); char buf[64];
  for (size_t i = 0; i < seq.size(); i++) { int w = apply_move(s, seq[i].delta, seq[i].q); snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(seq[i].q).c_str()); out += buf; }
  return out;
}
static long long tour_minutes(const vector<Mv>& seq) { S s = start_state(); for (auto& m : seq) apply_move(s, m.delta, m.q); return s.T; }

int main(int argc, char** argv) {
  init_board(); D0 = 1; D0 = h8dist(start_state());
  for (int p = 0; p < 64; p++) { for (int q = 0; q < 64; q++) { KIDX[p][q] = 0; TYP[p][q] = -1; } for (int k = 0; k < NBN[p]; k++) { KIDX[p][NBQ[p][k]] = k; TYP[p][NBQ[p][k]] = NBT[p][k]; } }
  int LEVEL = 3, THREADS = 1, SEEDADAPT = 10, AMIN = 0, AMAX = 0; double TIME = 0; unsigned RNG = 1; long long POOLMIN = 0; bool REPAIR = false, NOINIT = false, CARRY = false, ELSEEDS = true;
  string seedFile, outFile = "snrpa_best.txt", poolFile, exportFile, danceTour; bool DONORALL = false, EXPV2 = false; vector<string> donors, rowsFrom; int NHOPT = 32;
  for (int i = 1; i < argc; i++) {
    string a = argv[i]; auto nx = [&]() { if (i + 1 >= argc) { fprintf(stderr, "missing value for %s\n", a.c_str()); exit(1); } return string(argv[++i]); };
    if (a == "--level") LEVEL = stoi(nx()); else if (a == "--iters") ITERS = stoi(nx()); else if (a == "--stab") STAB = stoi(nx());
    else if (a == "--tau") TAU = stod(nx()); else if (a == "--bias") BIAS = stod(nx()); else if (a == "--alpha") ALPHA = stod(nx());
    else if (a == "--patience") PATIENCE = stoi(nx()); else if (a == "--threads") THREADS = stoi(nx()); else if (a == "--time") TIME = stod(nx());
    else if (a == "--rng") RNG = (unsigned)stoul(nx()); else if (a == "--seed-tours") seedFile = nx(); else if (a == "--seed-adapt") SEEDADAPT = stoi(nx());
    else if (a == "--anchor-min") AMIN = stoi(nx()); else if (a == "--anchor-max") AMAX = stoi(nx());
    else if (a == "--donor") donors.push_back(nx()); else if (a == "--rules") RULES = true; else if (a == "--repair") { RULES = true; REPAIR = true; } else if (a == "--free-k") FREEK = stoi(nx()); else if (a == "--no-flex") FLEX = false; else if (a == "--max-tries") MAXTRIES = stoi(nx());
    else if (a == "--policy") { string v = nx(); POLMODE = v == "table" ? 0 : v == "nn" ? 1 : v == "hybrid" ? 2 : -1; if (POLMODE < 0) { fprintf(stderr, "--policy table|nn|hybrid\n"); return 1; } }
    else if (a == "--nn-lr") NNLR = stod(nx()); else if (a == "--nn-lr2") NNLR2 = stod(nx()); else if (a == "--nn-w") NNW = stod(nx()); else if (a == "--nn-clip") NNCLIP = stod(nx());
    else if (a == "--nn-train") NNTRAIN = stoi(nx()); else if (a == "--nn-batch") NNBATCH = stoi(nx()); else if (a == "--nn-tmax") NNTMAX = stoi(nx()); else if (a == "--elite-n") ELN = stoi(nx());
    else if (a == "--nn-hidden") NHOPT = stoi(nx()); else if (a == "--prior-file") PRIORFILE = nx();
    else if (a == "--export-rows") exportFile = nx(); else if (a == "--rows-from") rowsFrom.push_back(nx());
    else if (a == "--dvis") DVIS = stod(nx()); else if (a == "--dvis-until") DVIS_UNTIL = stoi(nx()); else if (a == "--gbest-p") GBESTP = stod(nx());
    else if (a == "--dance-tour") danceTour = nx(); else if (a == "--donor-all") DONORALL = true; else if (a == "--tm-window") TMWIN = stoi(nx()); else if (a == "--tm-dedupe") TMDEDUPE = true; else if (a == "--prior-k") PRIORK = stoi(nx()); else if (a == "--export-v2") EXPV2 = true;
    else if (a == "--no-elite-seeds") ELSEEDS = false; else if (a == "--no-init") NOINIT = true; else if (a == "--carry") CARRY = true;
    else if (a == "--out") outFile = nx(); else if (a == "--pool") poolFile = nx(); else if (a == "--pool-min") POOLMIN = stoll(nx());
    else if (a == "--floor-w") FLOOR_W = stod(nx()); else if (a == "--pool-min-f") POOLMINF = stoi(nx());
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
  }
  if (NHOPT < 1 || NHOPT > NHMAX) { fprintf(stderr, "--nn-hidden must be 1-%d\n", NHMAX); return 1; }
  net_layout(NHOPT);
  for (auto& d : donors) {  // FILE:K[:STEP]
    size_t c1 = d.find(':'); string fn = d.substr(0, c1); int k = 0, step = 0;
    if (c1 != string::npos) { size_t c2 = d.find(':', c1 + 1); k = stoi(d.substr(c1 + 1, c2 - c1 - 1)); if (c2 != string::npos) step = stoi(d.substr(c2 + 1)); }
    auto ts = read_tours(fn.c_str()); if (ts.empty()) { fprintf(stderr, "no finished tour in %s\n", fn.c_str()); return 1; }
    for (size_t ti = 0; ti < (DONORALL ? ts.size() : 1); ti++)
      for (int kk = k; kk < (int)ts[ti].size() - 4; kk += (step > 0 ? step : 1 << 30)) add_template(ts[ti], kk);
  }
  for (auto& L : TM_AT) std::stable_sort(L.begin(), L.end(), [](int a, int b) { return TM[a].k < TM[b].k; });
  printf("%zu dance templates\n", TM.size());
  vector<vector<Mv>> seeds; if (!seedFile.empty()) seeds = read_tours(seedFile.c_str());
  if (seeds.empty()) { fprintf(stderr, "need --seed-tours\n"); return 1; }
  if (AMAX < AMIN) AMAX = AMIN;
  // sanity: the oracle must reproduce each seed from its anchor-free start where a template begins
  printf("rules: %s (free sinks of 1-%d units), floor-w %.1f\n", RULES ? "gt+ceil" : "strict only", FREEK, FLOOR_W);
  for (auto& t : seeds) if (!RULES && has_free(t)) { fprintf(stderr, "a seed tour has free sinks: use --rules\n"); return 1; }
  // --repair: a seed may fail the rules; its anchor is then capped at its first failing free sink,
  // so that sink and everything after it is searched again, and it never counts as a finished tour
  vector<int> seedCap(seeds.size()); vector<char> seedOk(seeds.size(), 1);
  for (size_t i = 0; i < seeds.size(); i++) {
    seedCap[i] = (int)seeds[i].size() - 1;
    if (!RULES) continue;
    int b = first_bad_free(seeds[i]);
    if (b < 0) continue;
    if (!REPAIR) { fprintf(stderr, "a seed tour fails the rules (free sink at move %d): use --repair\n", b + 1); return 1; }
    seedOk[i] = 0; seedCap[i] = b;
    printf("seed %zu (%lld minutes) fails the rules at move %d: anchors capped at %d\n", i, tour_minutes(seeds[i]), b + 1, b);
  }
  {  // dance squares (a network feature and --dvis): squares sat on from move K (90) on in --dance-tour or the longest seed
    vector<Mv> dt; int dk = 90;
    if (!danceTour.empty()) {
      size_t c = danceTour.find(':'); if (c != string::npos) { dk = stoi(danceTour.substr(c + 1)); danceTour = danceTour.substr(0, c); }
      auto ts = read_tours(danceTour.c_str()); if (ts.empty()) { fprintf(stderr, "no finished tour in %s\n", danceTour.c_str()); return 1; } dt = ts[0];
    } else { size_t bi = 0; for (size_t i = 1; i < seeds.size(); i++) if (tour_minutes(seeds[i]) > tour_minutes(seeds[bi])) bi = i; dt = seeds[bi]; }
    S t = start_state(); int nd = 0;
    for (size_t i = 0; i < dt.size(); i++) { if ((int)i >= dk && dt[i].delta > 0 && !DANCE[t.pos]) { DANCE[t.pos] = true; nd++; } apply_move(t, dt[i].delta, dt[i].q); }
    if (DVIS != 0) { printf("dvis %.2f before move %d on %d dance squares:", DVIS, DVIS_UNTIL, nd); for (int q = 0; q < 64; q++) if (DANCE[q]) printf(" %s", nm(q).c_str()); printf("\n"); }
  }
  if (!exportFile.empty()) {  // training rows for tools/nrpa_prior.py from the best --elite-n distinct tours
    std::map<string, int> seen; vector<pair<long long, vector<Mv>>> T; vector<int> Tsrc; long long nread = 0; int fbase = 0;
    for (auto& fn : rowsFrom) {  // a tour's source: (file index) * 2^24 + its line in that file
      struct stat sb; if (stat(fn.c_str(), &sb) != 0) { fbase++; continue; }
      vector<int> ln; auto ts = read_tours(fn.c_str(), &ln);
      for (size_t i = 0; i < ts.size(); i++) { nread++; if (!seen.emplace(tour_text(ts[i]), 1).second) continue; T.push_back({tour_minutes(ts[i]), ts[i]}); Tsrc.push_back(fbase * (1 << 24) + ln[i]); }
      fbase++;
    }
    vector<int> ord(T.size()); for (size_t i = 0; i < ord.size(); i++) ord[i] = (int)i;
    std::stable_sort(ord.begin(), ord.end(), [&](int a, int b) { return T[a].first > T[b].first; });
    vector<pair<long long, vector<Mv>>> E; vector<int> Esrc; std::set<string> seenPre;  // one tour per trained prefix: copies would only re-weight it
    for (int oi : ord) {
      auto& t = T[oi];
      if ((int)E.size() >= ELN) break;
      vector<Mv> pre(t.second.begin(), t.second.begin() + min<size_t>(t.second.size(), NNTMAX));
      if (!seenPre.insert(tour_text(pre)).second) continue;
      if (RULES && !rule_ok_mv(t.second)) continue; E.push_back(std::move(t)); Esrc.push_back(Tsrc[oi]);
    }
    vector<int> rs{0}, rt, rm; vector<float> fx; vector<int16_t> ix; vector<pair<int, int>> mv;
    vector<int> rti, rmi, rTs; vector<int16_t> ralt; vector<uint8_t> rvis;  // --export-v2: tour, move number, minutes so far, state
    for (size_t ei = 0; ei < E.size(); ei++) {
      auto& [Tm, tour] = E[ei];
      S s = start_state();
      for (int t = 0; t < (int)tour.size() - 1 && t < NNTMAX; t++) {
        const Mv& m = tour[t]; if (m.q == H8) break;
        gen_moves(s, mv); SF f; state_feat(s, f);
        vector<pair<int, int>> c; int ci = -1;
        for (auto& x : mv) if (x.second != H8) { if (x.first == m.delta && x.second == m.q) ci = (int)c.size(); c.push_back(x); }
        if (ci < 0) { ci = (int)c.size(); c.push_back({m.delta, m.q}); }
        for (auto& [d, q] : c) { float xf[NF]; move_feat(s, f, d, q, xf); fx.insert(fx.end(), xf, xf + NF); ix.push_back((int16_t)f.p); ix.push_back((int16_t)q); ix.push_back((int16_t)min(d, 31)); }
        rt.push_back(ci); rm.push_back((int)Tm); rs.push_back(rs.back() + (int)c.size());
        if (EXPV2) {
          rti.push_back((int)ei); rmi.push_back(t); rTs.push_back(s.T);
          for (int k = 0; k < 64; k++) { ralt.push_back((int16_t)max(-30000, min(30000, (int)s.alt[k] - (int)s.alt[s.pos]))); rvis.push_back(s.vis[k]); }
        }
        apply_move(s, m.delta, m.q);
      }
    }
    string tmp = exportFile + ".tmp"; FILE* f = fopen(tmp.c_str(), "wb"); if (!f) { fprintf(stderr, "cannot write %s\n", tmp.c_str()); return 1; }
    int hd[3] = {NF, (int)rt.size(), rs.back()}; fwrite(EXPV2 ? "NRPAROW2" : "NRPAROWS", 1, 8, f); fwrite(hd, 4, 3, f);
    fwrite(rs.data(), 4, rs.size(), f); fwrite(rt.data(), 4, rt.size(), f); fwrite(rm.data(), 4, rm.size(), f);
    fwrite(fx.data(), 4, fx.size(), f); fwrite(ix.data(), 2, ix.size(), f);
    if (EXPV2) {  // then: ntours, per tour its source (file * 2^24 + line); per row tour index, move number, minutes so far,
                  // altitudes relative to the knight's square [64] (int16), visits [64] (uint8)
      int nt = (int)E.size(); fwrite(&nt, 4, 1, f); fwrite(Esrc.data(), 4, Esrc.size(), f);
      fwrite(rti.data(), 4, rti.size(), f); fwrite(rmi.data(), 4, rmi.size(), f); fwrite(rTs.data(), 4, rTs.size(), f);
      fwrite(ralt.data(), 2, ralt.size(), f); fwrite(rvis.data(), 1, rvis.size(), f);
    }
    fclose(f); rename(tmp.c_str(), exportFile.c_str());
    if (!PRIORFILE.empty() && prior_load()) {  // parity check for tools/nrpa_prior.py: this prior's loss on these rows, in C++
      double loss = 0; float h[NHMAX];
      for (size_t r = 0; r < rt.size(); r++) {
        double mx = -1e300, z = 0; vector<double> o;
        for (int c = rs[r]; c < rs[r + 1]; c++) { o.push_back(net_fwd(GNET.data(), &fx[(size_t)c * NF], ix[3 * c], ix[3 * c + 1], ix[3 * c + 2], h)); mx = max(mx, o.back()); }
        for (double v : o) z += exp(v - mx);
        loss += -(o[rt[r]] - mx - log(z));
      }
      printf("prior loss %.6f on %zu positions\n", rt.empty() ? 0.0 : loss / rt.size(), rt.size());
    }
    printf("exported %zu positions (%d candidate moves) from %zu tours (%lld-%lld minutes; %lld read, %zu distinct) -> %s\n", rt.size(), rs.back(), E.size(),
           E.empty() ? 0LL : E.back().first, E.empty() ? 0LL : E[0].first, nread, T.size(), exportFile.c_str());
    return 0;
  }
  if (POLMODE == 2) {
    std::mt19937 r0(RNG * 7 + 1); GNET = net_init(r0); ADM.assign(NP, 0.f); ADV.assign(NP, 0.f);
    if (!PRIORFILE.empty()) {
      NNTRAIN = 0;  // the prior comes from the file (tools/nrpa_prior.py) and is reloaded whenever it changes
      bool ok = false; if (PRIORK > 0) { prior_load_all(); for (auto& g : GNETS) ok |= !g.empty(); } else ok = prior_load();
      printf("hybrid prior: %d params from %s%s (%s)\n", NP, PRIORFILE.c_str(), PRIORK > 0 ? (".0-" + std::to_string(PRIORK - 1)).c_str() : "", ok ? "loaded" : "not loaded yet: uniform until a valid file appears");
    } else {
      if (ELSEEDS) { for (size_t i = 0; i < seeds.size(); i++) if (seedOk[i]) elite_add(seeds[i], tour_minutes(seeds[i])); prior_train(r0, NNTRAIN * 10); }
      printf("hybrid prior: %d params, %zu elite tours, pretrain loss %.3f\n", NP, ELITE.size(), NN_LOSS);
    }
  }
  printf("policy: %s%s%s\n", POLMODE == 0 ? "table" : POLMODE == 1 ? "nn" : "hybrid", CARRY ? " (carried across restarts)" : "", NOINIT ? ", no warm start" : "");
  printf("snrpa: level %d, iters %d, stab %d, tau %.2f, bias %.2f, alpha %.2f, patience %d, flex %d, anchors %d-%d, %d threads, gbest-p %.2f, tm-window %d, max-tries %d, floor-w %.1f\n",
         LEVEL, ITERS, STAB, TAU, BIAS, ALPHA, PATIENCE, (int)FLEX, AMIN, AMAX, THREADS, GBESTP, TMWIN, MAXTRIES, FLOOR_W); fflush(stdout);

  std::mutex mtx; Result gbest; long long gbestT = 0; int gbestF = 0; std::map<int, long long> bestByF;
  for (size_t i = 0; i < seeds.size(); i++) {
    if (!seedOk[i]) continue;
    long long m = tour_minutes(seeds[i]); int ff = tour_floor(seeds[i]); double sc = (double)m + FLOOR_W * ff;
    if (sc > gbest.score) { gbest.seq = seeds[i]; gbest.minutes = m; gbest.floorF = ff; gbest.score = sc; gbest.finished = true; }
    if (m > gbestT) gbestT = m;
    if (ff > gbestF) gbestF = ff;
    if (!bestByF.count(ff) || m > bestByF[ff]) bestByF[ff] = m;
  }
  printf("best seed: %lld minutes, F=%d (score %.1f)\n", gbestT, gbestF, gbest.score); fflush(stdout);
  long long seedBest = gbestT;
  auto t0 = std::chrono::steady_clock::now();
  auto elapsed = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  auto worker = [&](int tid) {
    std::mt19937 rng(RNG * 1000003u + tid * 7919u);
    for (int restart = 0; !STOP; restart++) {
      vector<Mv> seed; int cap; bool sok;
      { std::lock_guard<std::mutex> lk(mtx);
        // mostly the best tour so far, sometimes another seed (diversity)
        if (!gbest.seq.empty() && std::uniform_real_distribution<double>(0, 1)(rng) < GBESTP) { seed = gbest.seq; cap = (int)seed.size() - 1; sok = true; }
        else { size_t i = rng() % seeds.size(); seed = seeds[i]; cap = seedCap[i]; sok = seedOk[i]; } }
      int hi = min<int>(AMAX, cap), lo = min(AMIN, hi);
      int k = std::uniform_int_distribution<int>(lo, hi)(rng);
      S root = start_state(); vector<Mv> prefix(seed.begin(), seed.begin() + k), rest(seed.begin() + k, seed.end());
      for (const Mv& m : prefix) apply_move(root, m.delta, m.q);
      PREFIX = &prefix; ROOTIDX = k;
      static thread_local Policy carried; static thread_local bool hasCarried = false;
      Policy pol; if (CARRY && hasCarried) pol = carried; else if (POLMODE == 1) pol.net = net_init(rng);
      vector<float> pri; int member = -1;
      if (POLMODE == 2) {
        std::lock_guard<std::mutex> lk(EMX); pri = GNET;
        if (PRIORK > 0) {  // Thompson sampling: this restart follows one ensemble member, drawn at random
          prior_load_all(); vector<int> ok; for (int i = 0; i < PRIORK; i++) if (!GNETS[i].empty()) ok.push_back(i);
          if (!ok.empty()) { member = ok[rng() % ok.size()]; pri = GNETS[member]; }
        } else if (!PRIORFILE.empty()) { prior_load(); pri = GNET; }
      }
      PRI = POLMODE == 2 ? pri.data() : nullptr; NEPOCH++;
      for (int a = 0; a < SEEDADAPT; a++) adapt(pol, root, rest, ALPHA);
      Result init; init.seq = rest; init.finished = true;
      { S s = root; for (auto& m : rest) apply_move(s, m.delta, m.q); init.minutes = s.T; init.floorF = state_floor(s); init.score = (double)s.T + FLOOR_W * init.floorF; }
      Policy fin; Result r = nrpa(LEVEL, root, pol, rng, (sok && !NOINIT) ? &init : nullptr, CARRY ? &fin : nullptr);
      if (CARRY) { carried = std::move(fin); hasCarried = true; }
      r.seq.insert(r.seq.begin(), prefix.begin(), prefix.end());
      if (RULES && r.finished && !rule_ok_mv(r.seq)) r.finished = false;  // a safety net: checked finishes always pass
      char pmsg[200] = "";
      if (POLMODE == 2) {  // the prior learns from this restart's tour (outside the global lock), then the next restart uses it
        std::lock_guard<std::mutex> lk2(EMX);
        if (NNTRAIN > 0) {
          if (r.finished) elite_add(r.seq, (long long)r.score);
          prior_train(rng, NNTRAIN);
          snprintf(pmsg, sizeof pmsg, "    prior: %zu elite tours (best sc %lld), %lld steps, loss %.3f\n", ELITE.size(), ELITE.empty() ? 0LL : ELITE[0].T, (long long)NN_STEPS, NN_LOSS);
        } else if (PRIORK > 0) snprintf(pmsg, sizeof pmsg, "    prior: member %d of %d (files loaded %d times)\n", member, PRIORK, PRIOR_LOADS);
        else snprintf(pmsg, sizeof pmsg, "    prior: file loaded %d times\n", PRIOR_LOADS);
      }
      std::lock_guard<std::mutex> lk(mtx);
      printf("[%7.0fs] t%d r%d anchor %d: %s T=%lld F=%d (bestT=%lld bestF=%d; %lld rollouts, oracle %lld/%lld)\n", elapsed(), tid, restart, k,
             r.finished ? "finished" : "unfinished", r.minutes, r.floorF, gbestT, gbestF, (long long)PLAYOUTS, (long long)ORACLE_FIN, (long long)ORACLE_CALLS);
      if (RULES) printf("    rule checks: %lld ok, %lld rejected\n", (long long)RULE_OK, (long long)RULE_BAD);
      if (POLMODE) printf("    network cache (this thread): %.1f%% hits\n", 100.0 * NC_HIT / max(1LL, NC_HIT + NC_MISS));
      if (pmsg[0]) fputs(pmsg, stdout);
      if (r.finished && !poolFile.empty() && (r.minutes >= POOLMIN || r.floorF >= POOLMINF)) {
        FILE* f = fopen(poolFile.c_str(), "a"); if (f) { fprintf(f, "%lld %d\n%s\n", r.minutes, r.floorF, tour_text(r.seq).c_str()); fclose(f); }
      }
      if (r.finished) {
        if (r.score > gbest.score || (r.score == gbest.score && r.seq != gbest.seq)) gbest = r;
        if (r.minutes > gbestT) {
          gbestT = r.minutes;
          FILE* f = fopen(outFile.c_str(), "w"); if (f) { fprintf(f, "%lld\n%s\n", r.minutes, tour_text(r.seq).c_str()); fclose(f); }
          printf("*** NEW BEST T=%lld F=%d (%zu moves)%s -> %s ***\n", r.minutes, r.floorF, r.seq.size(), r.minutes > seedBest ? " ABOVE SEED" : "", outFile.c_str());
        }
        if (r.floorF >= 183 && (!bestByF.count(r.floorF) || r.minutes > bestByF[r.floorF])) {
          bestByF[r.floorF] = r.minutes;
          if (r.floorF > gbestF) gbestF = r.floorF;
          string ffn = outFile + ".F" + std::to_string(r.floorF) + ".txt";
          FILE* f = fopen(ffn.c_str(), "w"); if (f) { fprintf(f, "%lld\n%s\n", r.minutes, tour_text(r.seq).c_str()); fclose(f); }
          printf("*** NEW FLOOR RECORD F=%d T=%lld (%zu moves) -> %s ***\n", r.floorF, r.minutes, r.seq.size(), ffn.c_str());
        }
      }
      fflush(stdout);
    }
  };
  vector<std::thread> th; for (int t = 0; t < THREADS; t++) th.emplace_back(worker, t);
  while (TIME <= 0 || elapsed() < TIME) std::this_thread::sleep_for(std::chrono::milliseconds(200));
  STOP = true; for (auto& t : th) t.join();
  printf("done: bestT %lld bestF %d after %.0fs, %lld rollouts\n", gbestT, gbestF, elapsed(), (long long)PLAYOUTS);
}
