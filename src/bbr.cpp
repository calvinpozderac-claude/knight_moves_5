// Exhaustive suffix search with free sinks under the user's "ceil" rule (2026-12-15).
// From move K of a tour, enumerate every continuation of pinned moves (eng.h) and free sinks (a sink of k = 1..KMAX
// units before a knight jump to a level square of the knight's group, not the opposite point), and report the best
// finish. A free sink is kept only if BOTH huge probes (its wait replaced by t + 10^5 + 1/997 and by t + 10^6 + 3/7,
// every other wait unchanged) break a later jump: the probes are carried along the path exactly (__int128 rationals)
// and a sink is resolved as soon as a probe's jump is illegal; a probe that rejoins the real trajectory, or reaches
// h8 legally, makes the branch invalid. Free sinks of the prefix that are not resolved within the prefix are carried
// the same way. The transposition table is used only when no probe is pending (the value is then history-free), so
// the result is exact: "EXACT suffix optimum" = the best rule-valid tour that keeps moves 1..K.
// usage: bbr TOURFILE K [--kmax 4] [--time SEC] [--tt LOG2] [--out FILE] [--alpha A] [--nofree]
#include "eng.h"
#include <chrono>
#include <regex>
#include <sstream>
typedef __int128 LL;
static int TYP[64][64];
static inline int sqi(const string& s) { return (s[0] - 'a') + 8 * (s[1] - '1'); }
static inline LL gcdL(LL a, LL b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { LL t = a % b; a = b; b = t; } return a; }

struct Probe { LL alt[64]; LL D; int pos; int src; };  // src = tour index of the sink being probed
// apply W minutes at the probe's position (W given as num/den), then the jump to q; false = jump illegal (resolved)
// overflow -> treated as "legal" (unresolved), i.e. conservative (may reject a valid tour, never accept a bad one)
static bool probe_step(Probe& P, LL num, LL den, int q, bool& overflow) {
  overflow = false;
  int pos = P.pos; LL a = P.alt[pos]; int O = 63 - pos;
  if (num > 0) {
    bool rise = P.alt[O] != a; int n = 0;
    for (int k = 0; k < 64; k++) if (P.alt[k] == a && k != O) n++;
    LL need = den * n, g = gcdL(num * P.D, need), f = need / g;
    if (f > 1) { if (P.D > ((LL)1 << 90) / f) { overflow = true; return true; } P.D *= f; for (int k = 0; k < 64; k++) P.alt[k] *= f; a = P.alt[pos]; }
    LL d = num * P.D / need;
    for (int k = 0; k < 64; k++) if (P.alt[k] == a && k != O) P.alt[k] -= d;
    if (rise) P.alt[O] += d;
  }
  int t = TYP[pos][q]; if (t < 0) return false;
  LL dz = P.alt[q] - P.alt[pos], D = P.D;
  bool ok = t == 0 ? dz == 0 : t == 1 ? (dz == 2 * D || dz == -2 * D) : (dz == D || dz == -D);
  P.pos = q;
  return ok;
}
static bool probe_rejoined(const Probe& P, const S& s) {
  if (P.pos != s.pos) return false;
  for (int k = 0; k < 64; k++) if (P.alt[k] != (LL)s.alt[k] * P.D) return false;
  return true;
}
static Probe make_probe(const S& s, int src) { Probe P; for (int k = 0; k < 64; k++) P.alt[k] = s.alt[k]; P.D = 1; P.pos = s.pos; P.src = src; return P; }

struct MvW { int delta, q, wait; bool fr; };
static vector<MvW> prefix, stk;
static int KPRE, KMAX = 4, BEST = 0, ALPHA0 = 0; static bool NOFREE = false;
static long long nodes = 0, tthits = 0, rejoin_cuts = 0, h8_bad = 0, ovf = 0; static double TLIM = 1e18; static bool timed_out = false;
static chrono::steady_clock::time_point t0;
static string OUTF; static vector<pair<int, int>> tourW;
static const int NEG = -1000000000;
struct TTE { uint64_t key, key2; int32_t val; int32_t exact; };
static vector<TTE> TT; static uint64_t TTMASK;
static inline uint64_t keyS(const S& s) {
  uint64_t h = 1469598103934665603ULL ^ (s.pos * 0x9E3779B97F4A7C15ULL); AT b = s.alt[s.pos];
  for (int i = 0; i < 64; i++) { uint64_t v = (uint64_t)(uint16_t)(s.alt[i] - b) | ((uint64_t)s.vis[i] << 16) | ((uint64_t)i << 24);
    v *= 0xff51afd7ed558ccdULL; v ^= v >> 33; h ^= v; h *= 0xc4ceb9fe1a85ec53ULL; h ^= h >> 29; }
  return h | 1;
}
static inline uint64_t keyS2(const S& s) {
  uint64_t h = 0x84222325cbf29ce4ULL + s.pos; AT b = s.alt[s.pos];
  for (int i = 0; i < 64; i++) { uint64_t v = ((uint64_t)(uint16_t)(s.alt[i] - b) << 8) ^ s.vis[i] ^ ((uint64_t)i << 40);
    h = (h ^ v) * 0x100000001b3ULL; h ^= h >> 31; h *= 0x9E3779B97F4A7C15ULL; }
  return h;
}
static string tour_str(const vector<MvW>& a, const vector<MvW>& b) {
  string o; bool first = true;
  for (auto* v : {&a, &b}) for (auto& m : *v) { if (!first) o += ", "; first = false; o += "(" + to_string(m.wait) + ", " + nm(m.q) + ")"; }
  return o;
}
static void save(int T) {
  string s = tour_str(prefix, stk);
  printf("FOUND %d (%.1fs, %lld nodes)\n%s\n", T, chrono::duration<double>(chrono::steady_clock::now() - t0).count(), nodes, s.c_str()); fflush(stdout);
  if (!OUTF.empty()) { FILE* f = fopen(OUTF.c_str(), "w"); fprintf(f, "%d\n%s\n", T, s.c_str()); fclose(f); }
}
// pending probes: two per unresolved free sink. Returns false if the move makes the branch invalid
// (a probe rejoined or reached h8 legally). Resolved probes are removed (both probes of a sink must break; a sink is
// resolved when both have broken).
static bool advance(vector<Probe>& pend, int waitMin, int q, const S& after) {
  for (size_t i = 0; i < pend.size();) {
    bool ov; bool ok = probe_step(pend[i], waitMin, 1, q, ov);
    if (ov) { ovf++; return false; }  // conservative: give up on this branch
    if (!ok) { pend.erase(pend.begin() + i); continue; }
    if (q == H8) { h8_bad++; return false; }
    if (probe_rejoined(pend[i], after)) { rejoin_cuts++; return false; }
    i++;
  }
  return true;
}
static int dfs(S& s, vector<Probe>& pend, int depth, bool onTour, bool* ex) {
  nodes++; *ex = false;
  if ((nodes & 0xFFFF) == 0 && chrono::duration<double>(chrono::steady_clock::now() - t0).count() > TLIM) timed_out = true;
  if (timed_out) return NEG;
  bool useTT = pend.empty();
  uint64_t key = 0, key2 = 0; TTE* e = nullptr;
  if (useTT) { key = keyS(s); key2 = keyS2(s); e = &TT[key & TTMASK]; if (e->key == key && e->key2 == key2 && e->exact) { tthits++; *ex = true; return e->val; } }
  vector<pair<int, int>> mv; pinned_moves(s, 3, true, mv);
  int p = s.pos, n = group_n(s, p), O = 63 - p;
  vector<char> isfree(mv.size(), 0);
  if (!NOFREE)
    for (int k = 0; k < NBN[p]; k++) {
      int q = NBQ[p][k]; if (NBT[p][k] != 0 || q == H8 || q == O || s.vis[q] >= 3 || s.alt[q] != s.alt[p]) continue;
      for (int u = 1; u <= KMAX; u++) { mv.push_back({u, q}); isfree.push_back(1); }
    }
  int tourIdx = -1, ti = KPRE + depth;
  if (onTour && ti < (int)tourW.size()) for (size_t i = 0; i < mv.size(); i++) if (mv[i].second == tourW[ti].second && n * mv[i].first == tourW[ti].first) tourIdx = (int)i;
  vector<int> ord(mv.size()); iota(ord.begin(), ord.end(), 0);
  stable_sort(ord.begin(), ord.end(), [&](int x, int y) { if (x == tourIdx) return y != tourIdx; if (y == tourIdx) return false; return mv[x].first > mv[y].first; });
  int best = NEG; bool allex = true;
  for (int oi : ord) {
    auto m = mv[oi]; int g = n * m.first;
    S s2 = s; apply_move(s2, m.first, m.second);
    vector<Probe> p2 = pend;
    if (!advance(p2, g, m.second, s2)) continue;  // this move invalidates a pending free sink: no valid tour this way
    if (isfree[oi]) {  // two probes for the new free sink, starting at s with the probe wait
      Probe a = make_probe(s, KPRE + depth), b = a; bool ov1, ov2;
      bool ok1 = probe_step(a, 997LL * g + 997LL * 100000 + 1, 997, m.second, ov1);
      bool ok2 = probe_step(b, 7LL * g + 7LL * 1000000 + 3, 7, m.second, ov2);
      if (ov1 || ov2 || !ok1 || !ok2) continue;  // a level jump stays legal under any wait; cannot happen
      p2.push_back(a); p2.push_back(b);
    }
    if (m.second == H8) {
      int T = s.T + g;
      if (T > BEST) { BEST = T; stk.push_back({m.first, m.second, g, (bool)isfree[oi]}); save(T); stk.pop_back(); }
      best = max(best, g); continue;
    }
    stk.push_back({m.first, m.second, g, (bool)isfree[oi]});
    bool cex; int r = dfs(s2, p2, depth + 1, onTour && oi == tourIdx, &cex);
    stk.pop_back();
    if (timed_out) return NEG;
    if (!cex) allex = false;
    if (r > NEG / 2) best = max(best, g + r);
  }
  if (useTT) { e->key = key; e->key2 = key2; e->val = best; e->exact = allex; }
  *ex = allex;
  return best;
}
int main(int argc, char** argv) {
  init_board();
  for (int p = 0; p < 64; p++) { for (int q = 0; q < 64; q++) TYP[p][q] = -1; for (int k = 0; k < NBN[p]; k++) TYP[p][NBQ[p][k]] = NBT[p][k]; }
  const char* tf = argv[1]; KPRE = atoi(argv[2]); int ttlog = 24;
  for (int i = 3; i < argc; i++) { string a = argv[i];
    if (a == "--kmax") KMAX = atoi(argv[++i]); else if (a == "--time") TLIM = atof(argv[++i]); else if (a == "--tt") ttlog = atoi(argv[++i]);
    else if (a == "--out") OUTF = argv[++i]; else if (a == "--alpha") ALPHA0 = atoi(argv[++i]); else if (a == "--nofree") NOFREE = true; }
  TT.assign(1ULL << ttlog, TTE{0, 0, 0, 0}); TTMASK = (1ULL << ttlog) - 1;
  { ifstream f(tf); string all((istreambuf_iterator<char>(f)), istreambuf_iterator<char>()); regex re("\\((\\d+), ([a-h][1-8])\\)");
    string line; istringstream is(all); while (getline(is, line)) { if (line.empty() || line[0] == '#') continue; if (line.find('(') == string::npos) continue;
      for (sregex_iterator it(line.begin(), line.end(), re), e; it != e; ++it) tourW.push_back({stoi((*it)[1]), sqi((*it)[2])}); if (!tourW.empty()) break; } }
  if (tourW.empty() || tourW.back().second != H8) { printf("no tour\n"); return 1; }
  // replay the whole tour: units per move, free sinks, legality
  S s = start_state(); vector<Probe> pend; long long Tfull = 0;
  vector<S> sts; sts.push_back(s);
  for (size_t i = 0; i < tourW.size(); i++) {
    int w = tourW[i].first, q = tourW[i].second, p = s.pos, n = group_n(s, p);
    if (w % n) { printf("move %zu: wait %d not a multiple of the group %d (fractional altitudes unsupported)\n", i + 1, w, n); return 1; }
    int d = w / n; bool fr = d > 0 && q != 63 - p && s.alt[q] == s.alt[p];
    S s2 = s; apply_move(s2, d, q);
    int t = TYP[p][q]; if (t < 0 || !legal_dz(t, s2.alt[q] - s2.alt[p])) { printf("illegal move %zu\n", i + 1); return 1; }
    if (i < (size_t)KPRE) {
      if (!advance(pend, w, q, s2)) { printf("prefix free sink fails inside the prefix (move %zu)\n", i + 1); return 1; }
      if (fr) { Probe a = make_probe(s, (int)i), b = a; bool o1, o2; probe_step(a, 997LL * w + 997LL * 100000 + 1, 997, q, o1); probe_step(b, 7LL * w + 7LL * 1000000 + 3, 7, q, o2); pend.push_back(a); pend.push_back(b); }
      prefix.push_back({d, q, w, fr});
    }
    s = s2; sts.push_back(s); Tfull = s.T;
  }
  S r = sts[KPRE];
  BEST = max(ALPHA0, 0);
  printf("k=%d of %zu moves, tour T=%lld, prefix T=%d pos=%s, prefix free sinks still pending: %zu, kmax %d%s\n", KPRE, tourW.size(), Tfull, r.T,
         nm(r.pos).c_str(), pend.size() / 2, KMAX, NOFREE ? " (no free sinks: strict)" : ""); fflush(stdout);
  t0 = chrono::steady_clock::now();
  bool rex; int v = dfs(r, pend, 0, true, &rex);
  double el = chrono::duration<double>(chrono::steady_clock::now() - t0).count();
  if (timed_out) printf("TIMEOUT k=%d after %.1fs nodes=%lld best=%d\n", KPRE, el, nodes, BEST);
  else printf("DONE k=%d %.1fs nodes=%lld tthits=%lld rejoin_cuts=%lld h8_bad=%lld ovf=%lld %s suffix optimum from k: %d (prefix T=%d, tour %lld)\n", KPRE, el, nodes, tthits,
              rejoin_cuts, h8_bad, ovf, (rex && !ovf) ? "EXACT" : "(not exact: TT miss chain or overflow)", v > NEG / 2 ? r.T + v : -1, r.T, Tfull);
}
