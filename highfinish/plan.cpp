// Highest finish by repairing plans. A plan is a list of waits (square, levels); the walks between them are cheapest paths in which a jump
// of the wrong height or a visit too many is allowed at a price. Annealing changes the plan until nothing is violated: then it is a tour.
// usage: plan seconds threads X [tour files: lines "height tour"]     env: STEPS (per anneal), TLO, THI
#define LIB
#include "hf.cpp"
struct Sit { u8 P, d; };
struct Viol { u8 u, q, at; i8 up; u8 e; };   // jump u -> q after wait number at: q is e levels too high (up 1) or too low (up -1); e 0: visit too many
// a small vector without heap memory
template <class T, int N> struct SV { int n = 0; T a[N]; void push_back(const T& x) { if (n < N) a[n++] = x; } int size() const { return n; } bool empty() const { return !n; } void clear() { n = 0; } T* begin() { return a; } T* end() { return a + n; } const T* begin() const { return a; } const T* end() const { return a + n; } T& operator[](int i) { return a[i]; } const T& operator[](int i) const { return a[i]; } const T& back() const { return a[n - 1]; }
  SV() {} SV(const SV& o) : n(o.n) { memcpy(a, o.a, n * sizeof(T)); } SV& operator=(const SV& o) { n = o.n; memcpy(a, o.a, n * sizeof(T)); return *this; } };
typedef SV<u8, 70> Way; typedef SV<Viol, 70> Vis;
struct Stage { S s; float V; int T; short path[2]; };   // the state with the knight on the square of wait i, before it waits
static thread_local double XP = 8, MU0 = .4, MU1 = 1.2, MU2 = 0, NU = 1.2, TB = 0;   // TB: price per minute short of 900 (long tours sink large groups)
static double now() { return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }
struct Plan {
  vector<Sit> w; float price[64] = {}; vector<Stage> st; vector<Way> way; vector<Vis> vi; double V = 1e9; int T = 0;
};
static thread_local float PEN[91]; static u8 IX[3][8][64];
// cheapest walk; visits left may go below zero (kept as signed)
double routeSlow(const S& s, const float* price, int goal, Way& way, Vis& vi, int at) {
  float dist[64]; i8 prev[64]; u64 done = 0, open = 0; for (int i = 0; i < 64; i++) dist[i] = 1e9; dist[s.p] = 0; prev[s.p] = -1; open = 1ULL << s.p; way.clear(); vi.clear();
  while (open) {
    int u = -1; float b = 1e9; for (u64 m = open; m; m &= m - 1) { int i = __builtin_ctzll(m); if (dist[i] < b) b = dist[i], u = i; } open &= ~(1ULL << u); done |= 1ULL << u; if (u == goal) break; if (u == 63) continue;
    for (int k = 0; k < NN[u]; k++) { int q = NQ[u][k]; if (done >> q & 1 || (q == 63 && goal != 63)) continue; int e = abs(abs(s.h[q] - s.h[u]) - ND[u][k]), v = (i8)s.v[q]; float c = b + .02f + price[q] + PEN[e < 90 ? e : 90] + (v <= 0 ? NU * (1 - v) : v == 1 ? .03f : 0); if (c < dist[q]) dist[q] = c, prev[q] = u, open |= 1ULL << q; }
  }
  for (int x = goal; x != s.p; x = prev[x]) way.push_back(x); reverse(way.begin(), way.end()); double V = 0; int u = s.p;
  for (int q : way) { int nd = 0; for (int k = 0; k < NN[u]; k++) if (NQ[u][k] == q) nd = ND[u][k]; int df = s.h[q] - s.h[u], e = abs(abs(df) - nd), v = (i8)s.v[q]; V += .02 + PEN[e < 90 ? e : 90] + (v <= 0 ? NU * (1 - v) : v == 1 ? .03f : 0);
    if (e) { int up; if (df > nd) up = 1; else if (df < -nd) up = -1; else up = -1; vi.push_back({(u8)u, (u8)q, (u8)at, (i8)up, (u8)e}); } if (v <= 0) vi.push_back({(u8)u, (u8)q, (u8)at, 0, 0}); u = q; }
  return V;
}
// the same with all squares at once; costs in units of 0.05, at most 12.7; falls back to the slow way beyond that
static thread_local u8 PB[64]; static thread_local __m512i PBV;
static void prices() { for (int e = 1; e < 91; e++) PEN[e] = MU0 + MU1 * e + MU2 * e * e; for (int e = 0; e < 64; e++) PB[e] = min(255, (int)(PEN[e] * 20 + .5f)); PBV = _mm512_loadu_si512(PB); }
static inline double viol(const S& s, Way& way, Vis& vi, int at) {
  double V = 0; int u = s.p; for (int q : way) { int a = abs(q % 8 - u % 8), b = abs(q / 8 - u / 8), nd = a + b == 3 ? 0 : a + b == 1 ? 2 : 1, df = s.h[q] - s.h[u], e = abs(abs(df) - nd), v = (i8)s.v[q]; V += .05 + PEN[e < 90 ? e : 90] + (v <= 0 ? NU * (1 - v) : v == 1 ? .05f : 0);
    if (e) vi.push_back({(u8)u, (u8)q, (u8)at, (i8)(df > nd ? 1 : -1), (u8)e}); if (v <= 0) vi.push_back({(u8)u, (u8)q, (u8)at, 0, 0}); u = q; }
  return V;
}
double route(const S& s, const float* price, int goal, Way& way, Vis& vi, int at, double room = 1e18) {   // room: a price above this is useless
  if (goal == s.p) { way.clear(); vi.clear(); return 0; }
  alignas(64) u8 enter[64], ds[64], cs[3][8][64]; for (int q = 0; q < 64; q++) { int v = (i8)s.v[q]; float c = .05f + price[q] + (v <= 0 ? NU * (1 - v) : v == 1 ? .05f : 0); enter[q] = q == 63 && goal != 63 ? 255 : min(255, (int)(c * 20 + .5f)); }
  const __m512i h = _mm512_loadu_si512(s.h), en = _mm512_load_si512(enter), ff = _mm512_set1_epi8(-1), c63 = _mm512_set1_epi8(63); __m512i C[3][8];
  for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) { __m512i e = _mm512_abs_epi8(_mm512_sub_epi8(_mm512_abs_epi8(_mm512_sub_epi8(_mm512_permutexvar_epi8(JI[t][j], h), h)), _mm512_set1_epi8(t))); C[t][j] = _mm512_mask_mov_epi8(ff, JM[t][j], _mm512_adds_epu8(en, _mm512_permutexvar_epi8(_mm512_min_epu8(e, c63), PBV))); }
  __m512i d = _mm512_mask_mov_epi8(ff, 1ULL << s.p, _mm512_setzero_si512());
  for (int it = 0; it < 64; it++) { __m512i o = d; for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) d = _mm512_min_epu8(d, _mm512_adds_epu8(_mm512_permutexvar_epi8(JI[t][j], d), C[t][j])); if (_mm512_cmpeq_epi8_mask(o, d) == ~0ULL) break; }
  _mm512_store_si512(ds, d); if (ds[goal] == 255) { if (room < 10) return 1e9; return routeSlow(s, price, goal, way, vi, at); }
  way.clear(); vi.clear(); for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) _mm512_store_si512(cs[t][j], C[t][j]);
  for (int x = goal; x != s.p;) { way.push_back(x); int nx = -1; for (int t = 0; t < 3 && nx < 0; t++) for (int j = 0; j < NJ[t]; j++) if (JM[t][j] >> x & 1) { int u = IX[t][j][x]; if (cs[t][j][x] < 255 && ds[u] + cs[t][j][x] == ds[x]) { nx = u; break; } } if (nx < 0 || way.size() > 64) return routeSlow(s, price, goal, way, vi, at); x = nx; }
  reverse(way.begin(), way.end()); return viol(s, way, vi, at);
}
static thread_local int XT; static int BEST = 0; static S START;
bool evalFrom(Plan& p, int k, double limit = 1e18) {   // recompute everything from wait k on; false as soon as the price passes the limit
  double base = 0; if (limit < 1e17) { int h = 17; for (auto& z : p.w) if (z.P == 0) h += z.d; base = XP * max(0, XT - h); if (base > limit) return false; }
  int n = p.w.size(); p.st.resize(n + 1); p.way.resize(n + 1); p.vi.resize(n + 1);
  for (int i = k; i <= n; i++) { S s; double V; int T; if (i == 0) s = START, V = 0, T = 0; else { s = p.st[i - 1].s; V = p.st[i - 1].V; T = p.st[i - 1].T; T += sit(s, p.w[i - 1].d); }
    int g = i < n ? p.w[i].P : 63; V += route(s, p.price, g, p.way[i], p.vi[i], i, limit - V - base); if (V + base > limit) return false; for (int q : p.way[i]) s.v[q]--; s.p = g; if (i < n && i > 0 && p.way[i].empty()) V += 5; p.st[i].s = s; p.st[i].V = V; p.st[i].T = T; if (V + base > limit) return false; }
  auto& e = p.st[n]; p.T = e.T; p.V = e.V + XP * max(0, XT - e.s.h[63]) + max(0, 180 - e.T) * .03 + TB * max(0, 900 - e.T); return p.V <= limit;
}
string text(const Plan& p) { string o; int n = p.w.size(); S s = START; auto add = [&](int t, int q) { o += (o.empty() ? "(" : ", (") + to_string(t) + ", " + nm(q) + ")"; }; int t = 0; for (int i = 0; i <= n; i++) { for (int q : p.way[i]) add(t, q), t = 0, s.p = q; if (i < n) t = sit(s, p.w[i].d); } return o; }
bool good(const Plan& p) { for (auto& v : p.vi) if (!v.empty()) return false; for (size_t i = 1; i < p.w.size(); i++) if (p.way[i].empty()) return false; return p.st.back().s.h[63] >= XT && p.T >= 180; }
static const bool TUNE = getenv("TUNE"); static const bool NOPUSH = getenv("NOPUSH");
// Narrow beam from state s0: walk, wait, jump, ... until the exact finish on h8 at height X. Returns the waits of the tour and its text, or
// the waits of the closest dead end. Many narrow beams finish more often per second than few wide ones (40 times more at 60 than at 4000).
struct BN { S s; int par; float sc; u64 key; int T; vector<Mv> mv; };
struct BR { bool won = false; vector<Mv> mv; int T = 0; double low = 1e9; };
static thread_local Eval* EV = nullptr;
BR beam(const S& s0, int T0b, int width, u64 seed) {
  if (!EV) EV = new Eval; Eval& E = *EV; E.X = ::X; E.WR = ::WR; E.WL = ::WL; E.A1P = ::A1P; E.UPW = 0; BR res; vector<vector<BN>> L(1); L[0].push_back({s0, -1, 0, hashS(s0), T0b, {}}); unordered_set<u64> seen, ev; int lowAt = 0; double low = 1e9; int bl = 0, bi = 0;
  auto path = [&](int l, int i) { vector<vector<Mv>*> ps; while (l >= 0 && i >= 0) { ps.push_back(&L[l][i].mv); i = L[l][i].par; l--; } vector<Mv> o; for (int k = ps.size() - 1; k >= 0; k--) o.insert(o.end(), ps[k]->begin(), ps[k]->end()); return o; };
  vector<Cand> O;
  for (int l = 0; l < 25; l++) { O.clear(); double thr = 1e5; ev.clear(); int n = L[l].size();
    for (int j = 0; j < n; j++) { const S& s = L[l][j].s; int pr[2][64], ord[64], no, o2[64], n2; bfs(s, pr[0], ord, no); sparing(s, pr[1], o2, n2);
      for (int kind = 0; kind < 2; kind++) { const int* prev = pr[kind]; for (int k = 0; k < no; k++) { int P = ord[k]; if (P == 63) continue; if (kind) { bool same = true; for (int x = P; x != s.p && same; x = pr[0][x]) same = pr[0][x] == pr[1][x]; if (same) continue; }
        S w = s; for (int x = P; x != s.p; x = prev[x]) w.v[x]--; w.p = P; short leg2[64]; memset(leg2, -1, sizeof leg2); int a = w.h[P];
        for (int e = 0; e < NN[P]; e++) { int q = NQ[P][e], nd = ND[P][e]; if (q == 63 || !w.v[q]) continue; int ds[40], m = 0, hq = w.h[q]; if (hq == a) { if (nd) continue; for (int d = 1; d <= FREE; d++) ds[m++] = d; } else { int d = a - hq - nd; if (d > 0) ds[m++] = d; if (nd && (d = a - hq + nd) > 0) ds[m++] = d; }
          for (int y = 0; y < m; y++) { int d = ds[y]; if (d > 45 || a - d < -60) continue; S z = w; int tt = sit(z, d); z.p = q; z.v[q]--; if (z.h[63] > X || z.h[63] < 17) continue; u64 key = hashS(z); if (seen.count(key) || !ev.insert(key).second) continue; int used = 0; for (int g = 0; g < 63; g++) used += (3 - z.v[g]) * (3 - z.v[g]);
            if (WVIS * used > thr) continue; double sc = E.cost(z, (int)min(1e4, thr - WVIS * used), d < 64 ? leg2 + d : nullptr); if (sc >= 1e5) continue; double raw = sc; u64 ter = ZP[q]; for (int g = 0; g < 64; g++) ter ^= ZH[g][(u8)z.h[g]]; sc += WVIS * used + NOISE * (mix(key ^ seed) >> 40) / 16777216.0;
            if (raw <= A1P * (X - z.h[63]) + 1) { vector<Mv> f; if (finish(z, f)) { int tot = L[l][j].T + tt; for (auto& g : f) tot += g.t; if (tot >= 180) { res.won = true; res.T = tot; res.mv = path(l, j); S c = s; walkTo(c, prev, P, res.mv); res.mv.push_back({(u8)d, (u8)q, tt}); res.mv.insert(res.mv.end(), f.begin(), f.end()); return res; } } }
            O.push_back({j, (u8)P, (u8)d, (u8)q, (u8)min(7, z.h[63] - 17), (u8)kind, (float)sc, key, ter}); } } } }
      if ((int)O.size() > 6 * width + 200) { nth_element(O.begin(), O.begin() + 3 * width, O.end(), [](auto& a, auto& b) { return a.sc < b.sc; }); thr = O[3 * width].sc; O.resize(3 * width); } }
    if (O.empty()) break; sort(O.begin(), O.end(), [](auto& a, auto& b) { return a.sc < b.sc; }); int quota[8] = {}, nb = 0; bool hh[8] = {}; for (auto& x : O) if (!hh[x.b]) hh[x.b] = true, nb++; vector<Cand> A, B; int cap = 3 * width / (2 * nb); for (auto& x : O) (quota[x.b]++ < cap ? A : B).push_back(x); A.insert(A.end(), B.begin(), B.end());
    L.push_back({}); auto& N = L.back(); unordered_map<u64, int> tc; for (auto& x : A) { if ((int)N.size() >= width) break; int& z = tc[x.ter]; if (z >= PERTER) continue; z++; if (!seen.insert(x.key).second) continue; BN nd; nd.par = x.par; nd.sc = x.sc; nd.key = x.key; nd.s = L[l][x.par].s; int prev[64], ord[64], no; ways(nd.s, x.w, prev, ord, no); walkTo(nd.s, prev, x.P, nd.mv); int t = sit(nd.s, x.d); nd.T = L[l][x.par].T + t; nd.s.p = x.q; nd.s.v[x.q]--; nd.mv.push_back({x.d, x.q, t}); N.push_back(move(nd)); }
    if (N.empty()) break; if (N[0].sc < low - .25) low = N[0].sc, lowAt = l, bl = l + 1, bi = 0; else if (l - lowAt >= 5) break; }
  if (bl) res.mv = path(bl, bi), res.low = low; return res;
}
// Systematic repair: all plans within B changes of a near-solution, with legal walks only (limited discrepancy search).
// A change: another depth (1), another square level with the wait (2), one more wait (2), a wait left out (2).
struct Lds {
  const vector<Sit>* w; int X; long nodes, cap; unordered_map<u64, i8> memo; vector<Mv> mv; bool won = false; int T = 0; u64 tag; mt19937_64* R;
  bool exits(const S& s) { for (int k = 0; k < NN[s.p]; k++) { int q = NQ[s.p][k]; if (s.v[q] && abs(s.h[q] - s.h[s.p]) == ND[s.p][k]) return true; } return false; }
  bool go(int i, const S& s, int T, int B, int last) {   // last: depth of the wait just made (0: none), its minutes are lt
    if (++nodes > cap) return false; u64 key = hashS(s) ^ mix(i * 977 + 13); auto it = memo.find(key); if (it != memo.end() && it->second >= B) return false; memo[key] = B;
    int prev[64], ord[64], no; bfs(s, prev, ord, no); int n = w->size(), h8 = s.h[63];
    if (h8 == X && prev[63] != -2 && T >= 180) { int st[64], m = 0; for (int x = 63; x != s.p; x = prev[x]) st[m++] = x; while (m) mv.push_back({0, (u8)st[--m], 0}); this->T = T; return won = true; }
    auto wait = [&](int P, int d, int ni, int nb) { S z = s; size_t keep = mv.size(); if (P != s.p) walkTo(z, prev, P, mv); int t = sit(z, d); if (z.h[63] > X || !exits(z)) { mv.resize(keep); return false; } mv.push_back({(u8)d, 255, t}); if (go(ni, z, T + t, nb, d)) return true; mv.resize(keep); return false; };
    if (i < n) { int P = (*w)[i].P, d0 = (*w)[i].d; bool ok = prev[P] != -2 && (P != s.p || (i == 0 && mv.empty()));
      if (ok && wait(P, d0, i + 1, B)) return true;
      if (ok && B >= 1) for (int e = 1; e <= 14; e++) for (int g = -1; g <= 1; g += 2) { int d = d0 + g * e; if (d > 0 && d <= 30 && wait(P, d, i + 1, B - 1)) return true; if (nodes > cap) return false; }
      if (B >= 2) { if (go(i + 1, s, T, B - 2, 0)) return true; for (int k = 1; k < no; k++) { int q = ord[k]; if (q != P && q != 63 && s.h[q] == s.h[P] && wait(q, d0, i + 1, B - 2)) return true; } } }
    if (B >= 2) for (int k = 1; k < no; k++) { int q = ord[k]; if (q == 63) continue; for (int d = 1; d <= (q == 0 ? X - h8 : 6); d++) if (wait(q, d, i, B - 2)) return true; if (nodes > cap) return false; }
    return false; }
};
struct Elite { vector<Sit> w; float price[64]; double V; u64 fam; int uses; }; map<int, vector<Elite>> elites; map<int, vector<vector<Sit>>> pools; size_t EMAX = 1500; int FMAX = 8; double EL = .5;
u64 famOf(const vector<Sit>& w) { u64 k = 7; for (int i = 0; i < min<int>(4, w.size()); i++) k = mix(k * 131 + w[i].P * 40 + w[i].d); return k; }
mutex mu;  set<string> seen; atomic<long> evals{0}, anneals{0}, wins{0}; double T0, SEC; long STEPS = 60000; double THI = .8, TLO = .15; double TBS = 1, SAME = .35, BEAM = .97, NEXT = .85; map<int, atomic<long>> bRun, bWon, bNew, rRun, rWon; struct Job { int X; vector<Sit> w; double V; }; deque<Job> jobs; set<u64> repaired; map<int, int> wonAt; map<int, map<int, int>> endV;  double lowV = 1e9;
map<int, set<u64>> solved;   // NOPUSH: designs (first 4 waits) already finished at a height leave the elite pool, to keep the finds different
void retire(int x, const vector<Sit>& w) { u64 f = famOf(w); solved[x].insert(f); auto& e = elites[x]; e.erase(remove_if(e.begin(), e.end(), [&](const Elite& z) { return z.fam == f; }), e.end()); }
map<u64, int> famN;   // how many tours of a pool share a design: starts are drawn evenly over designs
const vector<Sit>& even(const vector<vector<Sit>>& p, mt19937_64& R) { size_t b = R() % p.size(); for (int k = 0; k < 30; k++) { b = R() % p.size(); u64 f = mix(famOf(p[b]) ^ (u64)&p); auto it = famN.find(f); if (it == famN.end()) { for (auto& w : p) famN[mix(famOf(w) ^ (u64)&p)] = 0; for (auto& w : p) famN[mix(famOf(w) ^ (u64)&p)]++; it = famN.find(f); } if (R() % it->second == 0) break; } return p[b]; }
void worker(int id) {
  mt19937_64 R(random_device{}() * 77 + id); auto U = [&] { return (R() >> 11) * 0x1p-53; }; auto I = [&](int n) { return (int)(R() % n); };
  auto putElite = [&](vector<Elite>& elite, const Plan& b) { if (NOPUSH && solved[XT].count(famOf(b.w))) return false; Elite e; e.w = b.w; memcpy(e.price, b.price, sizeof e.price); e.V = 8 * max(0, XT - b.st.back().s.h[63]); for (auto& x : b.vi) for (auto& v : x) e.V += v.e ? .4 + 1.2 * v.e : .6; e.fam = famOf(b.w); e.uses = 0; bool same = false; int n = 0, worst = -1, wf = -1; for (int i = 0; i < (int)elite.size(); i++) { auto& x = elite[i]; if (x.w.size() == e.w.size() && !memcmp(x.w.data(), e.w.data(), 2 * e.w.size())) same = true; if (x.fam == e.fam) { n++; if (wf < 0 || x.V > elite[wf].V) wf = i; } if (worst < 0 || x.V > elite[worst].V) worst = i; }
      if (!same) { if (n >= FMAX) { if (e.V < elite[wf].V) elite[wf] = e; } else if (elite.size() < EMAX) elite.push_back(e); else if (e.V < elite[worst].V) elite[worst] = e; } if (!same && e.V <= 7.5) { u64 k = XT; for (auto& z : e.w) k = mix(k * 131 + z.P * 40 + z.d); if (repaired.insert(k).second) { jobs.push_back({XT, e.w, e.V}); if (jobs.size() > 400) jobs.pop_front(); } } return !same; };
  while (now() - T0 < SEC) {
    XT = BEST + (U() < SAME ? 0 : U() < NEXT ? 1 : 2); MU2 = (double[]){0, .1, .3, .8}[I(4)]; NU = (double[]){.35, .8, 2, 3}[I(4)]; TB = (double[]){0, .001, .002, .004, .008}[I(5)] * TBS; prices(); const int si = I(4); const long STEPS = ::STEPS * (double[]){.25, 1, 3, 10}[si]; const double thm = (double[]){.25, .5, .9, 1.5}[I(4)], TLO = ::TLO * (double[]){.3, .6, 1}[I(3)]; const long ev0 = evals; vector<Elite>& elite = [&]() -> vector<Elite>& { lock_guard<mutex> g(mu); return elites[XT]; }();
    { Job j; { lock_guard<mutex> g(mu); if (!jobs.empty() && U() < .6) { int b = jobs.size() - 1; for (int k = 0; k < 4; k++) { int q = I(jobs.size()); if (jobs[q].X * -100 + jobs[q].V < jobs[b].X * -100 + jobs[b].V) b = q; } j = jobs[b]; jobs.erase(jobs.begin() + b); } }
      if (!j.w.empty() && j.X >= BEST) { Lds D; D.w = &j.w; D.X = j.X; D.nodes = 0; D.cap = 800000; D.R = &R; for (int b = 1; b <= 3 && !D.won && D.nodes < D.cap; b++) { D.memo.clear(); D.mv.clear(); D.go(0, START, 0, b, 0); } lock_guard<mutex> g(mu); rRun[j.X]++;
        if (D.won) { rWon[j.X]++; string o; int tt = 0; vector<Sit> w; S s = START; for (auto& x : D.mv) { if (x.q == 255) tt = x.t, w.push_back({s.p, x.d}); else o += (o.empty() ? "(" : ", (") + to_string(tt) + ", " + nm(x.q) + ")", tt = 0, s.p = x.q; }
          if (seen.insert(o).second) { ofstream("runs/plans.txt", ios::app) << j.X << ' ' << o << '\n'; pools[j.X].push_back(w); if (NOPUSH) retire(j.X, w); else if (j.X > BEST) { BEST = j.X; printf("%.0fs NEW BEST %d by repair (%d minutes, %zu waits): %s\n", now() - T0, j.X, D.T, w.size(), o.c_str()); fflush(stdout); } } } continue; } }
    if (U() < BEAM) {   // narrow beam
      Plan p; bool tour = false; { lock_guard<mutex> g(mu); auto& pool = pools[XT - 1]; if (!pool.empty() && (elite.size() < 20 || U() < .2)) p.w = even(pool, R), tour = true; else if (elite.size() >= 20) { int b = I(elite.size()); for (int k = 0; k < 3; k++) { int j = I(elite.size()); if (elite[j].V + .1 * elite[j].uses < elite[b].V + .1 * elite[b].uses) b = j; } elite[b].uses++; p.w = elite[b].w; memcpy(p.price, elite[b].price, sizeof p.price); } }
      if (!p.w.empty()) { evalFrom(p, 0); int n = p.w.size(), ok = 0; while (ok < n && p.vi[ok].empty()) ok++; int cut = min(ok, (int)(n * (.15 + .85 * U()))); (void)tour;   // keep the first `cut` waits and the walk after them (or part of it)
        S s = START; vector<Mv> pre; int t = 0, T = 0, dl = 0; for (int i = 0; i <= cut; i++) { int len = p.way[i].size(); if (i == cut) { int lim = 0; bool bad = !p.vi[i].empty(); lim = bad ? 0 : I(len + 1); if (i == n) lim = min(lim, len - 1); if (i) lim = max(lim, 1); if (bad && i) { lim = 0; } len = min(len, lim); } for (int k = 0; k < len; k++) { int q = p.way[i][k]; pre.push_back({(u8)dl, (u8)q, t}); T += t; t = dl = 0; s.v[q]--; s.p = q; } if (i < cut) { dl = p.w[i].d; t = sit(s, dl); } }
        if (t) { s = START; T = 0; for (auto& m : pre) { T += m.t; if (m.d) sit(s, m.d); s.p = m.q; s.v[m.q]--; } }   // a wait without its jump: leave it out
        ::X = XT; ::WR = 1 + (U() < .67); ::WL = 1; ::A1P = U() < .5 ? .5 : 1; ::NOISE = (double[]){.3, 1, 2}[I(3)]; ::WVIS = (double[]){.01, .03, .08}[I(3)]; ::PERTER = 1 << I(3); ::CMAX = 120; ::FREE = 6; ::UPW = 0;
        BR r = beam(s, T, (int[]){30, 60, 60, 120}[I(4)], R()); { lock_guard<mutex> g(mu); bRun[XT]++; }
        vector<Mv> m = pre; m.insert(m.end(), r.mv.begin(), r.mv.end()); vector<Sit> w; int at = 0; for (auto& x : m) { if (x.d) { if (!w.empty() && w.back().P == at) w.back().d += x.d; else w.push_back({(u8)at, x.d}); } at = x.q; }
        if (r.won) { string o; int tt = 0; for (auto& x : m) o += (o.empty() ? "(" : ", (") + to_string(x.t) + ", " + nm(x.q) + ")", tt += x.t; lock_guard<mutex> g(mu); bWon[XT]++; if (seen.insert(o).second) { ofstream("runs/plans.txt", ios::app) << XT << ' ' << o << '\n'; pools[XT].push_back(w); wonAt[XT]++; if (NOPUSH) retire(XT, w); else if (XT > BEST) { BEST = XT; printf("%.0fs NEW BEST %d by beam (%d minutes, %zu waits): %s\n", now() - T0, XT, tt, w.size(), o.c_str()); fflush(stdout); } } }
        else if (r.low < 25 && !r.mv.empty()) { S z = START; for (auto& x : m) { if (x.d) sit(z, x.d); z.p = x.q; } if (z.h[63] < XT) { if (!w.empty() && w.back().P == 0) w.back().d += XT - z.h[63]; else w.push_back({0, (u8)(XT - z.h[63])}); } Plan q; q.w = w; evalFrom(q, 0); double v = 8 * max(0, XT - q.st.back().s.h[63]); for (auto& x : q.vi) for (auto& y : x) v += y.e ? .4 + 1.2 * y.e : .6; if (v < 9) { lock_guard<mutex> g(mu); if (putElite(elite, q)) bNew[XT]++; } }
        continue; } }
    Plan c; bool fromE = false; int fromH = XT; { lock_guard<mutex> g(mu); int from = XT - 1; while (from > 10 && pools[from].empty()) from--; if (U() < .25 && !pools[from - 1].empty()) from--; auto& pool = pools[from]; fromH = from; if (elite.size() > 20 && U() < EL) { int b = I(elite.size()); for (int k = 0; k < 2; k++) { int j = I(elite.size()); if (elite[j].V + .3 * elite[j].uses < elite[b].V + .3 * elite[b].uses) b = j; } elite[b].uses++; c.w = elite[b].w; memcpy(c.price, elite[b].price, sizeof c.price); fromE = true; } else if (!pool.empty() && U() < .85) c.w = even(pool, R); else { int n = 4 + I(20); for (int i = 0; i < n; i++) c.w.push_back({(u8)I(63), (u8)(1 + I(4))}); } }
    auto deepenCorner = [&](vector<Sit>& w, int by) { double pr = .4 + .6 * U(); for (auto& z : w) if (z.P % 8 + z.P / 8 <= 3 && U() < pr) z.d = min(30, z.d + by); };
    if (!fromE && U() < .8) for (int g = XT - fromH; g > 0; g--) deepenCorner(c.w, 1);
    if (U() < .3) { lock_guard<mutex> g(mu); auto pick = [&]() { auto& p = pools[XT - 1]; if (elite.size() < 20 || (!p.empty() && U() < .3)) return p.empty() ? c.w : even(p, R); int b = I(elite.size()); for (int k = 0; k < 2; k++) { int j = I(elite.size()); if (elite[j].V < elite[b].V) b = j; } return elite[b].w; }; vector<Sit> A = pick(), B = pick(); int i = I(A.size() + 1), j = max(0, min<int>(B.size(), (int)(B.size() * (double)i / max<size_t>(1, A.size()) + .5) + I(3) - 1)); A.resize(i); for (; j < (int)B.size(); j++) { if (!A.empty() && A.back().P == B[j].P) A.back().d = min(30, A.back().d + B[j].d); else A.push_back(B[j]); } if (A.size() > 2) c.w = A, memset(c.price, 0, sizeof c.price); }   // the start of one plan with the end of another
    evalFrom(c, 0); Plan b = c; double thi = THI * thm; (void)fromE; (void)ev0; bool won = false; long s = 0;
    Plan d; for (; s < STEPS; s++) { if (!(s & 255) && now() - T0 > SEC) break; double tp = thi * pow(TLO / thi, (double)s / STEPS);
      int n = c.w.size(), k = n; d.w = c.w; memcpy(d.price, c.price, sizeof d.price); double r = U(); auto ins = [&](int i, int P, int dd) { if (P == 63 || dd <= 0) return; d.w.insert(d.w.begin() + i, {(u8)P, (u8)min(30, dd)}); k = min(k, i); };
      auto deepen = [&](int P, int lim, int e) { vector<int> a; for (int i = 0; i < min(lim, n); i++) if (d.w[i].P == P) a.push_back(i); if (a.empty()) return false; int i = a[I(a.size())]; d.w[i].d = min(30, d.w[i].d + e); k = min(k, i); return true; };
      int nv = 0; for (auto& v : c.vi) nv += v.size();
      if (r < .4 && nv) { int j = I(nv); Viol v{}; for (auto& x : c.vi) { if (j < (int)x.size()) { v = x[j]; break; } j -= x.size(); } int e = v.e && U() < .8 ? v.e : 1 + I(3), at = v.at;
        if (!v.e) { double z = U(); if (z < .5) d.price[v.q] += .1f + .4f * U(), k = 0; else if (n && z < .8) { int i = I(n); d.w.erase(d.w.begin() + i); k = i; } else if (n) { int i = I(n); d.w[i].P = NQ[d.w[i].P][I(NN[d.w[i].P])]; if (d.w[i].P == 63) continue; k = i; } }
        else { int lo, hi; if (v.up > 0) lo = v.q, hi = v.u; else lo = v.u, hi = v.q;   // lo has to come down, or hi to rise
          double z = U(); if (z < .35) { if (U() < .5 || !deepen(lo, at, e)) { if (v.up < 0 && U() < .6) { int i = at; bool same = i > 0 && i <= n && d.w[i - 1].P == lo; if (same) d.w[i - 1].d += e, k = min(k, i - 1); else ins(at, lo, e); } else ins(I(at + 1), lo, e); } }
          else if (z < .85) { if (hi == 0) continue; int o = 63 - hi; if (U() < .5 || !deepen(o, at, e)) ins(I(at + 1), o, e); }
          else if (n) { int i = I(n); int dd = d.w[i].d + (U() < .5 ? 1 : -1) * e; if (dd <= 0) continue; d.w[i].d = min(dd, 30); k = i; } } }
      else if (r < .55 && n) { int i = I(n), x = d.w[i].d + (I(2) ? 1 : -1) * (1 + (I(4) == 0)); if (x <= 0) d.w.erase(d.w.begin() + i); else d.w[i].d = min(30, x); k = i; }
      else if (r < .63 && n) { int i = I(n); d.w.erase(d.w.begin() + i); k = i; }
      else if (r < .72) { int i = I(n + 1), P; if (!c.way[i].empty() && U() < .7) P = c.way[i][I(c.way[i].size())]; else P = I(63); ins(i, P, 1 + I(5)); }
      else if (r < .81 && n > 1) { int i = I(n), j = U() < .5 ? (i + 1) % n : I(n); if (i == j) continue; Sit x = d.w[i]; d.w.erase(d.w.begin() + i); d.w.insert(d.w.begin() + j, x); k = min(i, j); }
      else if (r < .91 && n) { int i = I(n); const S& z = c.st[i].s; int P = d.w[i].P, q = -1, m = 0; if (U() < .6) { for (int y = 0; y < 63; y++) if (y != P && z.h[y] == z.h[P] && I(++m) == 0) q = y; } else q = NQ[P][I(NN[P])]; if (q < 0 || q == 63) continue; d.w[i].P = q; k = i; }
      else if (r < .95 && n > 1) { int i = I(n), j = I(n); if (i == j || d.w[i].d < 2) continue; d.w[i].d--; d.w[j].d++; k = min(i, j); }
      else if (r < .97 && n) { for (auto& z : d.w) if (U() < .35) z.d = max(1, min(30, z.d + (U() < .6 ? 1 : -1))); k = 0; }
      else { int q = I(63); if (U() < .5) for (float& x : d.price) x *= .7f; else d.price[q] = max(0., d.price[q] + .4 * (U() - .4)); k = 0; }
      if (d.w.size() > 45) continue; bool bad = false; for (size_t i = 1; i < d.w.size(); i++) if (d.w[i].P == d.w[i - 1].P) { d.w[i - 1].d = min(30, d.w[i - 1].d + d.w[i].d); d.w.erase(d.w.begin() + i); k = min<int>(k, i - 1); i--; } if (bad) continue; k = min<int>(k, d.w.size());
      d.st.assign(c.st.begin(), c.st.begin() + k); d.way.assign(c.way.begin(), c.way.begin() + k); d.vi.assign(c.vi.begin(), c.vi.begin() + k); evals++; 
      if (evalFrom(d, k, c.V - tp * log(U() + 1e-300))) { swap(c, d); if (c.V < b.V) b = c; if (c.V < 6 + 900 * TB && good(c)) { string t = text(c); lock_guard<mutex> g(mu); if (seen.insert(t).second) { wins++; ofstream("runs/plans.txt", ios::app) << (int)c.st.back().s.h[63] << ' ' << t << '\n';  int hh = c.st.back().s.h[63]; if (NOPUSH) hh = min(hh, BEST); if (!NOPUSH) pools[hh].push_back(c.w); else retire(XT, c.w); wonAt[hh]++; if (hh > BEST) { BEST = hh; printf("%.0fs NEW BEST %d (%d minutes, %zu waits): %s\n", now() - T0, hh, c.T, c.w.size(), t.c_str()); fflush(stdout); } } won = true; break; } } }
    { lock_guard<mutex> g(mu); if (TUNE) { ofstream("runs/tune.txt", ios::app) << XT << ' ' << won << ' ' << s << ' ' << MU2 << ' ' << NU << ' ' << si << ' ' << thm << ' ' << TLO << '\n'; } }
    anneals++; if (!won) { lock_guard<mutex> g(mu); putElite(elite, b); }
    { lock_guard<mutex> g(mu); int z = 0; for (auto& v : b.vi) z += v.size(); endV[XT][won ? 0 : max(1, z)]++; }
  }
}
#ifndef LIB2
int main(int c, char** v) {
  init(); SEC = atof(v[1]); int th = atoi(v[2]); BEST = atoi(v[3]) - 1; if (getenv("TBS")) TBS = atof(getenv("TBS")); if (getenv("NEXT")) NEXT = atof(getenv("NEXT")); if (getenv("BEAM")) BEAM = atof(getenv("BEAM")); if (getenv("STEPS")) STEPS = atol(getenv("STEPS")); if (getenv("EL")) EL = atof(getenv("EL")); if (getenv("FMAX")) FMAX = atoi(getenv("FMAX")); if (getenv("SAME")) SAME = atof(getenv("SAME")); if (getenv("THI")) THI = atof(getenv("THI")); if (getenv("TLO")) TLO = atof(getenv("TLO")); T0 = now(); for (int a = 0; a < 3; a++) for (int j = 0; j < NJ[a]; j++) _mm512_storeu_si512(IX[a][j], JI[a][j]);
  for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) START.h[x + 8 * (7 - r)] = RAW[r][x]; memset(START.v, 3, 64); START.v[63] = 1; START.v[0] = 2; START.p = 0;
  MU2 = 0; NU = 2; TB = 0; prices(); if (getenv("ELITE")) { ifstream f("runs/elite.txt"); int x, n; double V; while (f >> x >> V >> n) { Elite e; e.V = V; e.uses = 0; for (int i = 0; i < n; i++) { int a, b; f >> a >> b; e.w.push_back({(u8)a, (u8)b}); } for (float& p : e.price) f >> p; e.fam = famOf(e.w); Plan q; q.w = e.w; memcpy(q.price, e.price, sizeof q.price); XT = x; evalFrom(q, 0); e.V = 8 * max(0, x - q.st.back().s.h[63]); for (auto& y : q.vi) for (auto& z : y) e.V += z.e ? .4 + 1.2 * z.e : .6; elites[x].push_back(e); } }   // near-solutions; their prices are computed anew
  regex re("\\((\\d+), ?([a-h])([1-8])\\)"); auto load = [&](const char* file, long skip) { ifstream f(file); string l; long n = 0; while (getline(f, l)) { if (n++ < skip) continue; S s = START; vector<Sit> w; size_t a = l.find('('); if (a == string::npos) continue; for (sregex_iterator k(l.begin() + a, l.end(), re), e; k != e; ++k) { int tm = stoi((*k)[1]), n = 0; for (int j = 0; j < 64; j++) n += s.h[j] == s.h[s.p] && j != 63 - s.p; if (tm) { w.push_back({s.p, (u8)(tm / n)}); sit(s, tm / n); } s.p = (*k)[2].str()[0] - 'a' + 8 * ((*k)[3].str()[0] - '1'); } pools[(int)s.h[63]].push_back(w); } return n; }; for (int i = 4; i < c; i++) load(v[i], 0); long routed = load("runs/routed.txt", 1L << 40);
  if (getenv("SHOW")) { XT = atoi(getenv("SHOW")); prices(); auto& v = elites[XT]; sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.V < b.V; }); set<string> had; int sh = 0; for (auto& e : v) { Plan p; p.w = e.w; memcpy(p.price, e.price, sizeof p.price); evalFrom(p, 0); string o; int n = 0; if (getenv("PREFIX")) { if (e.V > atof(getenv("PREFIX"))) break; string x; int t = 0; bool bad = false; S s = START; for (int i = 0; i <= (int)p.w.size() && !bad; i++) { for (int q : p.way[i]) { for (auto& z : p.vi[i]) if (z.q == q) bad = true; if (bad) break; x += (x.empty() ? "(" : ", (") + to_string(t) + ", " + nm(q) + ")"; t = 0; s.p = q; } if (i < (int)p.w.size()) t = sit(s, p.w[i].d); } if (had.insert(x).second) printf("%s\n", x.c_str()); continue; }
      for (int i = 0; i <= (int)p.w.size(); i++) for (auto& z : p.vi[i]) { n++; const S& s = p.st[i].s; S q = s; o += nm(z.u) + "->" + nm(z.q) + (z.e ? (z.up > 0 ? " high" : " low") + to_string(z.e) : " visit") + "@" + to_string(i) + " "; } if (!had.insert(o).second) continue; if (++sh > 25) break; printf("%.1f T=%d h8=%d %s|", e.V, p.T, p.st.back().s.h[63], o.c_str()); for (auto& z : p.w) printf(" %s-%d", nm(z.P).c_str(), z.d); printf(" | last climb:"); S q = p.st.back().s; for (auto& z : p.way.back()) printf(" %s", nm(z).c_str()); printf("\n"); } return 0; }
  if (NOPUSH) for (auto& [h, p] : pools) if (h > BEST) for (auto& w : p) retire(h, w);
  for (auto& [h, p] : pools) printf("height %d: %zu plans; ", h, p.size()); printf("\n"); fflush(stdout); vector<thread> t; for (int i = 0; i < th; i++) t.emplace_back(worker, i);
  auto report = [&] { lock_guard<mutex> g(mu); printf("%.0fs best %d, %ld anneals, %.0fM plans |", now() - T0, BEST, anneals.load(), evals / 1e6); for (auto& [x, m] : endV) { printf(" X=%d won %d, left", x, m[0]); for (auto& [a, b] : m) if (a) printf(" %d:%d", a, b); set<u64> f; double lo = 99; for (auto& e : elites[x]) f.insert(e.fam), lo = min(lo, e.V); printf(", elite %zu in %zu families, lowest %.1f;", elites[x].size(), f.size(), lo); } for (auto& [x, z] : bRun) printf(" beams at %d: %ld, won %ld, new near-solutions %ld, repairs %ld, won %ld;", x, z.load(), bWon[x].load(), bNew[x].load(), rRun[x].load(), rWon[x].load()); printf(" %zu waiting", jobs.size()); printf("\n"); fflush(stdout); };
  auto save = [&] { lock_guard<mutex> g(mu); ofstream f("runs/elite.txt"); for (auto& [x, v] : elites) if (x > BEST - 1) for (auto& e : v) { f << x << ' ' << e.V << ' ' << e.w.size(); for (auto& z : e.w) f << ' ' << (int)z.P << ' ' << (int)z.d; for (float p : e.price) f << ' ' << p; f << '\n'; } };
  double last = now(); while (now() - T0 < SEC) { this_thread::sleep_for(chrono::milliseconds(500)); if (now() - last > 60) { last = now(), report(), save(); { lock_guard<mutex> g(mu); routed = load("runs/routed.txt", routed); for (auto& [h, p] : pools) if (h > BEST && !p.empty() && !NOPUSH) { BEST = h; printf("NEW BEST %d by exact routing\n", h); fflush(stdout); } } if (NOPUSH) { lock_guard<mutex> g(mu); for (auto& [x, f] : solved) printf("   %zu designs solved at %d\n", f.size(), x); fflush(stdout); } } } for (auto& x : t) x.join(); report(); save();
}
#endif
