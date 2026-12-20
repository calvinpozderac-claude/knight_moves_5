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
// --repair (implies --rules): seeds may fail the rules (e.g. free-wait tours); each is anchored no later
// than its first unpinned free sink and only rule-valid finishes count.
#include "eng.h"
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

struct Mv { int delta, q; bool operator==(const Mv& o) const { return delta == o.delta && q == o.q; } };
static int KIDX[64][64];
static const int NCODE = 64 * 16 * 32 * 4;
struct Policy { vector<float> w; Policy() : w(NCODE, 0.f) {} };
static inline uint32_t code_of(const S& s, int delta, int q) {
  return (((uint32_t)s.pos * 16 + KIDX[s.pos][q]) * 32 + (uint32_t)min(delta, 31)) * 4 + (uint32_t)min<int>(s.vis[q], 3);
}
static double TAU = 1, BIAS = 0, ALPHA = 1, D0 = 1;
static int ITERS = 100, STAB = 4, PATIENCE = 30, MAXTRIES = 8; static bool FLEX = true;
// --rules: the rules of 2026-12-14 (gt + ceil). Besides pinned moves, a "free sink" waits k = 1..--free-k units and
// then hops (knight move) to a level square of the knight's group; a finished tour must pass the exact ceil test
// (as src/mz3.cpp): for every free sink, two huge lengthenings of that wait must each break a later jump.
static bool RULES = false; static int FREEK = 4;
static thread_local const vector<Mv>* PREFIX = nullptr;  // the anchored moves before the search root
static inline void gen_moves(const S& s, vector<pair<int, int>>& mv) {
  pinned_moves(s, 3, true, mv);
  if (!RULES) return;
  int p = s.pos, a = s.alt[p];
  for (int k = 0; k < NBN[p]; k++) {
    int q = NBQ[p][k];
    if (NBT[p][k] != 0 || q == H8 || q == 63 - p || s.vis[q] >= 3 || s.alt[q] != a) continue;
    for (int u = 1; u <= FREEK; u++) mv.push_back({u, q});
  }
}
static inline int move_minutes(const S& s, int d) { return d ? d * group_n(s, s.pos) : 0; }
static inline double move_logit(const Policy& pol, const S& s, int d, int q) {
  double x = pol.w[code_of(s, d, q)] / TAU;
  if (BIAS != 0 && d) x += BIAS * move_minutes(s, d) / 100.0;
  return x;
}
static double h8dist(const S& s) {
  int p = s.pos; double dx = 7 - p % 8, dy = 7 - p / 8, dz = (double)s.alt[H8] - s.alt[p];
  return sqrt(dx * dx + dy * dy + dz * dz) / D0;
}

// ---------------- dance oracle ----------------
struct TMv { int q, dz, fk; };
struct Tmpl { int start; vector<TMv> mv; vector<array<uint8_t, 64>> need; };  // need[i][x]: visits to x in mv[i..]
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
static bool replay(S s, const Tmpl& tm, vector<Mv>& out, long long& Tfin) {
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
    if (q == H8) { Tfin = s.T; return true; }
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
  S t = start_state(); Tmpl tm;
  for (int i = 0; i < (int)tour.size(); i++) {
    if (i == k) tm.start = t.pos;
    int p = t.pos, q = tour[i].q, fk = (tour[i].delta > 0 && q != 63 - p && t.alt[q] == t.alt[p]) ? tour[i].delta : 0;
    apply_move(t, tour[i].delta, q);
    if (i >= k) tm.mv.push_back({q, t.alt[q] - t.alt[p], fk});
  }
  tm.need.assign(tm.mv.size() + 1, array<uint8_t, 64>{});
  for (int i = (int)tm.mv.size() - 1; i >= 0; i--) { tm.need[i] = tm.need[i + 1]; if (tm.mv[i].q != H8) tm.need[i][tm.mv[i].q]++; }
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
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 || probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1) { RULE_BAD++; return false; }
  }
  RULE_OK++; return true;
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

// ---------------- NRPA ----------------
struct Result { double score = -1e18; long long minutes = 0; bool finished = false; vector<Mv> seq; };
static std::atomic<bool> STOP{false};
static std::atomic<long long> PLAYOUTS{0};

static Result playout(const S& root, const Policy& pol, std::mt19937& rng) {
  S s = root; Result r; vector<pair<int, int>> mv; vector<double> w;
  long long finT = -1; vector<Mv> finSeq; int tries = 0;
  vector<pair<long long, vector<Mv>>> cand;  // the best few finishes (checked against the rules at the end)
  auto offer = [&](long long T, const vector<Mv>& pre, const vector<Mv>* tl, const Mv* last) {
    if (cand.size() >= 4 && T <= cand.back().first) return;
    vector<Mv> sq = pre; if (tl) sq.insert(sq.end(), tl->begin(), tl->end()); if (last) sq.push_back(*last);
    cand.push_back({T, std::move(sq)}); std::sort(cand.begin(), cand.end(), [](auto& x, auto& y) { return x.first > y.first; });
    if (cand.size() > 4) cand.pop_back();
  };
  static thread_local vector<uint32_t> stamp; static thread_local uint32_t gen = 0;
  if (stamp.size() != TM.size()) stamp.assign(TM.size(), 0);
  if (++gen == 0) { std::fill(stamp.begin(), stamp.end(), 0); gen = 1; }
  vector<Mv> tail;
  while (true) {
    // the oracle: splice in a donor dance from here
    if (tries < MAXTRIES && !TM_AT[s.pos].empty()) {
      const auto& lst = TM_AT[s.pos]; size_t n = lst.size(), off = rng() % n;
      for (size_t j = 0; j < n && tries < MAXTRIES; j++) {
        int id = lst[(off + j) % n];
        if (stamp[id] == gen) continue;
        if (tm_delta(s, TM[id].mv[0]) < 0) continue;  // cheap filter: first move must work
        stamp[id] = gen; tries++;
        tail.clear(); long long T; ORACLE_CALLS++;
        if (replay(s, TM[id], tail, T)) { ORACLE_FIN++; offer(T, r.seq, &tail, nullptr); }
      }
    }
    gen_moves(s, mv);
    w.clear(); double mx = -1e300; int nonfin = 0;
    for (auto& [d, q] : mv) {
      if (q == H8) { S c = s; apply_move(c, d, q); Mv last{d, q}; offer(c.T, r.seq, nullptr, &last); w.push_back(-1e300); continue; }
      double x = move_logit(pol, s, d, q); w.push_back(x); mx = max(mx, x); nonfin++;
    }
    if (nonfin == 0) break;
    double z = 0; for (auto& x : w) { x = x <= -1e299 ? 0 : exp(x - mx); z += x; }
    double u = std::uniform_real_distribution<double>(0, z)(rng), acc = 0; int pick = -1;
    for (size_t i = 0; i < mv.size(); i++) { if (w[i] == 0) continue; acc += w[i]; pick = (int)i; if (acc >= u) break; }
    r.seq.push_back({mv[pick].first, mv[pick].second});
    apply_move(s, mv[pick].first, mv[pick].second);
  }
  PLAYOUTS++;
  for (auto& [T, sq] : cand) if (tour_ok(sq)) { finT = T; finSeq = std::move(sq); break; }
  if (finT >= 0) { r.seq = finSeq; r.finished = true; r.minutes = finT; r.score = (double)finT; }
  else { r.minutes = s.T; r.score = -1e7 + s.T * exp(-h8dist(s)); }
  return r;
}

static void adapt(Policy& pol, const S& root, const vector<Mv>& seq, double alpha) {
  static thread_local vector<pair<uint32_t, float>> upd; upd.clear();
  static thread_local vector<pair<int, int>> mv; static thread_local vector<double> e;
  S s = root;
  for (const Mv& m : seq) {
    if (m.q == H8) break;
    gen_moves(s, mv);
    e.clear(); double z = 0, mx = -1e300;
    for (auto& [d, q] : mv) { double x = q == H8 ? -1e300 : move_logit(pol, s, d, q); e.push_back(x); mx = max(mx, x); }
    for (auto& x : e) { x = x <= -1e299 ? 0 : exp(x - mx); z += x; }
    // gradient of log softmax(w / tau): d/dw = (1[chosen] - p) / tau
    for (size_t i = 0; i < mv.size(); i++) if (mv[i].second != H8) upd.push_back({code_of(s, mv[i].first, mv[i].second), (float)(-alpha * e[i] / z / TAU)});
    upd.push_back({code_of(s, m.delta, m.q), (float)(alpha / TAU)});
    apply_move(s, m.delta, m.q);
  }
  for (auto& [c, d] : upd) pol.w[c] += d;
}

static Result nrpa(int level, const S& root, Policy pol, std::mt19937& rng, const Result* init = nullptr) {
  Result best; if (init) best = *init;
  int stale = 0;
  for (int i = 0; i < ITERS && !STOP; i++) {
    Result r;
    if (level == 1) { for (int k = 0; k < STAB; k++) { Result x = playout(root, pol, rng); if (x.score > r.score) r = x; } }
    else r = nrpa(level - 1, root, pol, rng);
    if (r.score > best.score) { best = r; stale = 0; } else if (r.score == best.score) { best = r; stale++; } else stale++;
    if (PATIENCE > 0 && level >= 2 && stale >= PATIENCE) break;
    adapt(pol, root, best.seq, ALPHA);
  }
  return best;
}

static vector<vector<Mv>> read_tours(const char* fn) {
  vector<vector<Mv>> out; FILE* f = fopen(fn, "r"); if (!f) { fprintf(stderr, "cannot open %s\n", fn); exit(1); }
  static char line[200000];
  while (fgets(line, sizeof line, f)) {
    vector<Mv> t; S s = start_state(); char* p = line; int w; char sq[8];
    while ((p = strchr(p, '(')) && sscanf(p, "(%d, %2s)", &w, sq) == 2) {
      int q = (sq[0] - 'a') + 8 * (sq[1] - '1'); int n = group_n(s, s.pos); int d = w / max(1, n);
      t.push_back({d, q}); apply_move(s, d, q); p++;
    }
    if (t.size() > 1 && t.back().q == H8) out.push_back(t);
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
  int LEVEL = 3, THREADS = 1, SEEDADAPT = 10, AMIN = 0, AMAX = 0; double TIME = 0; unsigned RNG = 1; long long POOLMIN = 0; bool REPAIR = false;
  string seedFile, outFile = "snrpa_best.txt", poolFile; vector<string> donors;
  for (int i = 1; i < argc; i++) {
    string a = argv[i]; auto nx = [&]() { if (i + 1 >= argc) { fprintf(stderr, "missing value for %s\n", a.c_str()); exit(1); } return string(argv[++i]); };
    if (a == "--level") LEVEL = stoi(nx()); else if (a == "--iters") ITERS = stoi(nx()); else if (a == "--stab") STAB = stoi(nx());
    else if (a == "--tau") TAU = stod(nx()); else if (a == "--bias") BIAS = stod(nx()); else if (a == "--alpha") ALPHA = stod(nx());
    else if (a == "--patience") PATIENCE = stoi(nx()); else if (a == "--threads") THREADS = stoi(nx()); else if (a == "--time") TIME = stod(nx());
    else if (a == "--rng") RNG = (unsigned)stoul(nx()); else if (a == "--seed-tours") seedFile = nx(); else if (a == "--seed-adapt") SEEDADAPT = stoi(nx());
    else if (a == "--anchor-min") AMIN = stoi(nx()); else if (a == "--anchor-max") AMAX = stoi(nx());
    else if (a == "--donor") donors.push_back(nx()); else if (a == "--rules") RULES = true; else if (a == "--repair") { RULES = true; REPAIR = true; } else if (a == "--free-k") FREEK = stoi(nx()); else if (a == "--no-flex") FLEX = false; else if (a == "--max-tries") MAXTRIES = stoi(nx());
    else if (a == "--out") outFile = nx(); else if (a == "--pool") poolFile = nx(); else if (a == "--pool-min") POOLMIN = stoll(nx());
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
  }
  for (auto& d : donors) {  // FILE:K[:STEP]
    size_t c1 = d.find(':'); string fn = d.substr(0, c1); int k = 0, step = 0;
    if (c1 != string::npos) { size_t c2 = d.find(':', c1 + 1); k = stoi(d.substr(c1 + 1, c2 - c1 - 1)); if (c2 != string::npos) step = stoi(d.substr(c2 + 1)); }
    auto ts = read_tours(fn.c_str()); if (ts.empty()) { fprintf(stderr, "no finished tour in %s\n", fn.c_str()); return 1; }
    for (int kk = k; kk < (int)ts[0].size() - 4; kk += (step > 0 ? step : 1 << 30)) add_template(ts[0], kk);
  }
  printf("%zu dance templates\n", TM.size());
  vector<vector<Mv>> seeds; if (!seedFile.empty()) seeds = read_tours(seedFile.c_str());
  if (seeds.empty()) { fprintf(stderr, "need --seed-tours\n"); return 1; }
  if (AMAX < AMIN) AMAX = AMIN;
  // sanity: the oracle must reproduce each seed from its anchor-free start where a template begins
  printf("rules: %s (free sinks of 1-%d units)\n", RULES ? "gt+ceil" : "strict only", FREEK);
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
  printf("snrpa: level %d, iters %d, stab %d, tau %.2f, bias %.2f, alpha %.2f, patience %d, flex %d, anchors %d-%d, %d threads\n",
         LEVEL, ITERS, STAB, TAU, BIAS, ALPHA, PATIENCE, (int)FLEX, AMIN, AMAX, THREADS); fflush(stdout);

  std::mutex mtx; Result gbest;
  for (size_t i = 0; i < seeds.size(); i++) { if (!seedOk[i]) continue; long long m = tour_minutes(seeds[i]); if (m > gbest.minutes) { gbest.seq = seeds[i]; gbest.minutes = m; gbest.score = (double)m; gbest.finished = true; } }
  printf("best seed: %lld minutes\n", gbest.minutes); fflush(stdout);
  long long seedBest = gbest.minutes;
  auto t0 = std::chrono::steady_clock::now();
  auto elapsed = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  auto worker = [&](int tid) {
    std::mt19937 rng(RNG * 1000003u + tid * 7919u);
    for (int restart = 0; !STOP; restart++) {
      vector<Mv> seed; int cap; bool sok;
      { std::lock_guard<std::mutex> lk(mtx);
        // mostly the best tour so far, sometimes another seed (diversity)
        if (!gbest.seq.empty() && std::uniform_real_distribution<double>(0, 1)(rng) < 0.7) { seed = gbest.seq; cap = (int)seed.size() - 1; sok = true; }
        else { size_t i = rng() % seeds.size(); seed = seeds[i]; cap = seedCap[i]; sok = seedOk[i]; } }
      int hi = min<int>(AMAX, cap), lo = min(AMIN, hi);
      int k = std::uniform_int_distribution<int>(lo, hi)(rng);
      S root = start_state(); vector<Mv> prefix(seed.begin(), seed.begin() + k), rest(seed.begin() + k, seed.end());
      for (const Mv& m : prefix) apply_move(root, m.delta, m.q);
      PREFIX = &prefix;
      Policy pol; for (int a = 0; a < SEEDADAPT; a++) adapt(pol, root, rest, ALPHA);
      Result init; init.seq = rest; init.finished = true; { S s = root; for (auto& m : rest) apply_move(s, m.delta, m.q); init.minutes = s.T; init.score = (double)s.T; }
      Result r = nrpa(LEVEL, root, pol, rng, sok ? &init : nullptr);
      r.seq.insert(r.seq.begin(), prefix.begin(), prefix.end());
      std::lock_guard<std::mutex> lk(mtx);
      printf("[%7.0fs] t%d r%d anchor %d: %s %lld (best %lld; %lld rollouts, oracle %lld/%lld)\n", elapsed(), tid, restart, k,
             r.finished ? "finished" : "unfinished", r.minutes, gbest.minutes, (long long)PLAYOUTS, (long long)ORACLE_FIN, (long long)ORACLE_CALLS);
      if (RULES) printf("    rule checks: %lld ok, %lld rejected\n", (long long)RULE_OK, (long long)RULE_BAD);
      if (RULES && r.finished && !rule_ok_mv(r.seq)) r.finished = false;  // a safety net: checked finishes always pass
      if (r.finished && !poolFile.empty() && r.minutes >= POOLMIN) { FILE* f = fopen(poolFile.c_str(), "a"); if (f) { fprintf(f, "%lld\n%s\n", r.minutes, tour_text(r.seq).c_str()); fclose(f); } }
      if (r.finished && (r.minutes > gbest.minutes || (r.minutes == gbest.minutes && r.seq != gbest.seq))) {
        bool better = r.minutes > gbest.minutes; gbest = r;
        if (better) {
          FILE* f = fopen(outFile.c_str(), "w"); if (f) { fprintf(f, "%lld\n%s\n", r.minutes, tour_text(r.seq).c_str()); fclose(f); }
          printf("NEW BEST %lld minutes (%zu moves)%s -> %s\n", r.minutes, r.seq.size(), r.minutes > seedBest ? " ABOVE SEED" : "", outFile.c_str());
        }
      }
      fflush(stdout);
    }
  };
  vector<std::thread> th; for (int t = 0; t < THREADS; t++) th.emplace_back(worker, t);
  while (TIME <= 0 || elapsed() < TIME) std::this_thread::sleep_for(std::chrono::milliseconds(200));
  STOP = true; for (auto& t : th) t.join();
  printf("done: best %lld minutes after %.0fs, %lld rollouts\n", gbest.minutes, elapsed(), (long long)PLAYOUTS);
}
