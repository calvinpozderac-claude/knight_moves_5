// Highest finish by repairing plans. A plan is a list of waits (square, levels); the walks between them are cheapest paths in which a jump
// of the wrong height or a visit too many is allowed at a price. Annealing changes the plan until nothing is violated: then it is a tour.
// usage: plan seconds threads X [tour files: lines "height tour"]     env: STEPS (per anneal), TLO, THI
#define LIB
#include "hf.cpp"
struct Sit { u8 P, d; };
struct Viol { u8 u, q, at; i8 up; u8 e; };   // jump u -> q after wait number at: q is e levels too high (up 1) or too low (up -1); e 0: visit too many
struct Stage { S s; float V; int T; short path[2]; };   // the state with the knight on the square of wait i, before it waits
static thread_local double XP = 8, MU0 = .4, MU1 = 1.2, MU2 = 0, NU = 1.2;
static double now() { return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }
struct Plan {
  vector<Sit> w; float price[64] = {}; vector<Stage> st; vector<vector<u8>> way; vector<vector<Viol>> vi; double V = 1e9; int T = 0;
};
static thread_local float PEN[91]; static u8 IX[3][8][64];
// cheapest walk; visits left may go below zero (kept as signed)
double routeSlow(const S& s, const float* price, int goal, vector<u8>& way, vector<Viol>& vi, int at) {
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
static inline double viol(const S& s, vector<u8>& way, vector<Viol>& vi, int at) {
  double V = 0; int u = s.p; for (int q : way) { int a = abs(q % 8 - u % 8), b = abs(q / 8 - u / 8), nd = a + b == 3 ? 0 : a + b == 1 ? 2 : 1, df = s.h[q] - s.h[u], e = abs(abs(df) - nd), v = (i8)s.v[q]; V += .05 + PEN[e < 90 ? e : 90] + (v <= 0 ? NU * (1 - v) : v == 1 ? .05f : 0);
    if (e) vi.push_back({(u8)u, (u8)q, (u8)at, (i8)(df > nd ? 1 : -1), (u8)e}); if (v <= 0) vi.push_back({(u8)u, (u8)q, (u8)at, 0, 0}); u = q; }
  return V;
}
double route(const S& s, const float* price, int goal, vector<u8>& way, vector<Viol>& vi, int at) {
  if (goal == s.p) { way.clear(); vi.clear(); return 0; }
  alignas(64) u8 enter[64], ds[64], cs[3][8][64]; for (int q = 0; q < 64; q++) { int v = (i8)s.v[q]; float c = .05f + price[q] + (v <= 0 ? NU * (1 - v) : v == 1 ? .05f : 0); enter[q] = q == 63 && goal != 63 ? 255 : min(255, (int)(c * 20 + .5f)); }
  const __m512i h = _mm512_loadu_si512(s.h), en = _mm512_load_si512(enter), ff = _mm512_set1_epi8(-1), c63 = _mm512_set1_epi8(63); __m512i C[3][8];
  for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) { __m512i e = _mm512_abs_epi8(_mm512_sub_epi8(_mm512_abs_epi8(_mm512_sub_epi8(_mm512_permutexvar_epi8(JI[t][j], h), h)), _mm512_set1_epi8(t))); C[t][j] = _mm512_mask_mov_epi8(ff, JM[t][j], _mm512_adds_epu8(en, _mm512_permutexvar_epi8(_mm512_min_epu8(e, c63), PBV))); }
  __m512i d = _mm512_mask_mov_epi8(ff, 1ULL << s.p, _mm512_setzero_si512());
  for (int it = 0; it < 64; it++) { __m512i o = d; for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) d = _mm512_min_epu8(d, _mm512_adds_epu8(_mm512_permutexvar_epi8(JI[t][j], d), C[t][j])); if (_mm512_cmpeq_epi8_mask(o, d) == ~0ULL) break; }
  _mm512_store_si512(ds, d); if (ds[goal] == 255) return routeSlow(s, price, goal, way, vi, at);
  way.clear(); vi.clear(); for (int t = 0; t < 3; t++) for (int j = 0; j < NJ[t]; j++) _mm512_store_si512(cs[t][j], C[t][j]);
  for (int x = goal; x != s.p;) { way.push_back(x); int nx = -1; for (int t = 0; t < 3 && nx < 0; t++) for (int j = 0; j < NJ[t]; j++) if (JM[t][j] >> x & 1) { int u = IX[t][j][x]; if (cs[t][j][x] < 255 && ds[u] + cs[t][j][x] == ds[x]) { nx = u; break; } } if (nx < 0 || way.size() > 64) return routeSlow(s, price, goal, way, vi, at); x = nx; }
  reverse(way.begin(), way.end()); return viol(s, way, vi, at);
}
static thread_local int XT; static int BEST = 0; static S START;
void evalFrom(Plan& p, int k) {   // recompute everything from wait k on
  int n = p.w.size(); p.st.resize(n + 1); p.way.resize(n + 1); p.vi.resize(n + 1);
  for (int i = k; i <= n; i++) { S s; double V; int T; if (i == 0) s = START, V = 0, T = 0; else { s = p.st[i - 1].s; V = p.st[i - 1].V; T = p.st[i - 1].T; T += sit(s, p.w[i - 1].d); }
    int g = i < n ? p.w[i].P : 63; V += route(s, p.price, g, p.way[i], p.vi[i], i); for (int q : p.way[i]) s.v[q]--; s.p = g; if (i < n && i > 0 && p.way[i].empty()) V += 5; p.st[i].s = s; p.st[i].V = V; p.st[i].T = T; }
  auto& e = p.st[n]; p.T = e.T; p.V = e.V + XP * max(0, XT - e.s.h[63]) + max(0, 180 - e.T) * .03;
}
string text(const Plan& p) { string o; int n = p.w.size(); S s = START; auto add = [&](int t, int q) { o += (o.empty() ? "(" : ", (") + to_string(t) + ", " + nm(q) + ")"; }; int t = 0; for (int i = 0; i <= n; i++) { for (int q : p.way[i]) add(t, q), t = 0, s.p = q; if (i < n) t = sit(s, p.w[i].d); } return o; }
bool good(const Plan& p) { for (auto& v : p.vi) if (!v.empty()) return false; for (size_t i = 1; i < p.w.size(); i++) if (p.way[i].empty()) return false; return p.st.back().s.h[63] >= XT && p.T >= 180; }
static const bool NOPUSH = getenv("NOPUSH");
struct Elite { vector<Sit> w; float price[64]; double V; u64 fam; int uses; }; map<int, vector<Elite>> elites; map<int, vector<vector<Sit>>> pools; size_t EMAX = 400; int FMAX = 12; double EL = .5;
u64 famOf(const vector<Sit>& w) { u64 k = 7; for (int i = 0; i < min<int>(4, w.size()); i++) k = mix(k * 131 + w[i].P * 40 + w[i].d); return k; }
mutex mu;  set<string> seen; atomic<long> evals{0}, anneals{0}, wins{0}; double T0, SEC; long STEPS = 60000; double THI = .8, TLO = .15; double SAME = .35; map<int, int> wonAt; map<int, map<int, int>> endV;  double lowV = 1e9;
void worker(int id) {
  mt19937_64 R(random_device{}() * 77 + id); auto U = [&] { return (R() >> 11) * 0x1p-53; }; auto I = [&](int n) { return (int)(R() % n); };
  while (now() - T0 < SEC) {
    XT = BEST + (U() < SAME ? 0 : U() < .85 ? 1 : 2); MU2 = (double[]){0, 0, .1, .3}[I(4)]; NU = (double[]){.8, 1.2, 2}[I(3)]; prices(); const long STEPS = ::STEPS * (double[]){.5, 1, 1, 3}[I(4)]; vector<Elite>& elite = [&]() -> vector<Elite>& { lock_guard<mutex> g(mu); return elites[XT]; }();
    Plan c; bool fromE = false; { lock_guard<mutex> g(mu); int from = XT - 1; while (from > 10 && pools[from].empty()) from--; if (U() < .25 && !pools[from - 1].empty()) from--; auto& pool = pools[from]; if (elite.size() > 20 && U() < EL) { int b = I(elite.size()); for (int k = 0; k < 2; k++) { int j = I(elite.size()); if (elite[j].V + .3 * elite[j].uses < elite[b].V + .3 * elite[b].uses) b = j; } elite[b].uses++; c.w = elite[b].w; memcpy(c.price, elite[b].price, sizeof c.price); fromE = true; } else if (!pool.empty() && U() < .85) c.w = pool[I(pool.size())]; else { int n = 4 + I(8); for (int i = 0; i < n; i++) c.w.push_back({(u8)I(63), (u8)(1 + I(4))}); } }
    evalFrom(c, 0); Plan b = c; double thi = THI * (fromE ? (U() < .5 ? .5 : 1) : U() < .5 ? 1 : U() < .5 ? .5 : 2); bool won = false; long s = 0;
    for (; s < STEPS; s++) { if (!(s & 255) && now() - T0 > SEC) break; double tp = thi * pow(TLO / thi, (double)s / STEPS);
      Plan d; int n = c.w.size(), k = n; d.w = c.w; memcpy(d.price, c.price, sizeof d.price); double r = U(); auto ins = [&](int i, int P, int dd) { if (P == 63 || dd <= 0) return; d.w.insert(d.w.begin() + i, {(u8)P, (u8)min(30, dd)}); k = min(k, i); };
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
      else { int q = I(63); if (U() < .5) for (float& x : d.price) x *= .7f; else d.price[q] = max(0., d.price[q] + .4 * (U() - .4)); k = 0; }
      if (d.w.size() > 45) continue; bool bad = false; for (size_t i = 1; i < d.w.size(); i++) if (d.w[i].P == d.w[i - 1].P) { d.w[i - 1].d = min(30, d.w[i - 1].d + d.w[i].d); d.w.erase(d.w.begin() + i); k = min<int>(k, i - 1); i--; } if (bad) continue; k = min<int>(k, d.w.size());
      d.st.assign(c.st.begin(), c.st.begin() + k); d.way.assign(c.way.begin(), c.way.begin() + k); d.vi.assign(c.vi.begin(), c.vi.begin() + k); evalFrom(d, k); evals++;
      if (d.V <= c.V || U() < exp((c.V - d.V) / tp)) { swap(c, d); if (c.V < b.V) b = c; if (c.V < 6 && good(c)) { string t = text(c); lock_guard<mutex> g(mu); if (seen.insert(t).second) { wins++; ofstream("runs/plans.txt", ios::app) << (int)c.st.back().s.h[63] << ' ' << t << '\n';  int hh = c.st.back().s.h[63]; if (!NOPUSH) pools[hh].push_back(c.w); wonAt[hh]++; if (hh > BEST) { BEST = hh; printf("%.0fs NEW BEST %d (%d minutes, %zu waits): %s\n", now() - T0, hh, c.T, c.w.size(), t.c_str()); fflush(stdout); } } won = true; break; } } }
    anneals++; if (!won) { lock_guard<mutex> g(mu); Elite e; e.w = b.w; memcpy(e.price, b.price, sizeof e.price); e.V = 8 * max(0, XT - b.st.back().s.h[63]); for (auto& x : b.vi) for (auto& v : x) e.V += v.e ? .4 + 1.2 * v.e : 1.2; e.fam = famOf(b.w); e.uses = 0; bool same = false; int n = 0, worst = -1, wf = -1; for (int i = 0; i < (int)elite.size(); i++) { auto& x = elite[i]; if (x.w.size() == e.w.size() && !memcmp(x.w.data(), e.w.data(), 2 * e.w.size())) same = true; if (x.fam == e.fam) { n++; if (wf < 0 || x.V > elite[wf].V) wf = i; } if (worst < 0 || x.V > elite[worst].V) worst = i; }
      if (!same) { if (n >= FMAX) { if (e.V < elite[wf].V) elite[wf] = e; } else if (elite.size() < EMAX) elite.push_back(e); else if (e.V < elite[worst].V) elite[worst] = e; } if (XT > BEST) lowV = min(lowV, e.V); }
    { lock_guard<mutex> g(mu); int z = 0; for (auto& v : b.vi) z += v.size(); endV[XT][won ? 0 : max(1, z)]++; }
  }
}
int main(int c, char** v) {
  init(); SEC = atof(v[1]); int th = atoi(v[2]); BEST = atoi(v[3]) - 1; if (getenv("STEPS")) STEPS = atol(getenv("STEPS")); if (getenv("EL")) EL = atof(getenv("EL")); if (getenv("FMAX")) FMAX = atoi(getenv("FMAX")); if (getenv("SAME")) SAME = atof(getenv("SAME")); if (getenv("THI")) THI = atof(getenv("THI")); if (getenv("TLO")) TLO = atof(getenv("TLO")); T0 = now(); for (int a = 0; a < 3; a++) for (int j = 0; j < NJ[a]; j++) _mm512_storeu_si512(IX[a][j], JI[a][j]);
  for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) START.h[x + 8 * (7 - r)] = RAW[r][x]; memset(START.v, 3, 64); START.v[63] = 1; START.v[0] = 2; START.p = 0;
  regex re("\\((\\d+), ?([a-h])([1-8])\\)"); for (int i = 4; i < c; i++) { ifstream f(v[i]); string l; while (getline(f, l)) { S s = START; vector<Sit> w; size_t a = l.find('('); if (a == string::npos) continue; for (sregex_iterator k(l.begin() + a, l.end(), re), e; k != e; ++k) { int tm = stoi((*k)[1]), n = 0; for (int j = 0; j < 64; j++) n += s.h[j] == s.h[s.p] && j != 63 - s.p; if (tm) { w.push_back({s.p, (u8)(tm / n)}); sit(s, tm / n); } s.p = (*k)[2].str()[0] - 'a' + 8 * ((*k)[3].str()[0] - '1'); } pools[(int)s.h[63]].push_back(w); } }
  for (auto& [h, p] : pools) printf("height %d: %zu plans; ", h, p.size()); printf("\n"); fflush(stdout); vector<thread> t; for (int i = 0; i < th; i++) t.emplace_back(worker, i);
  auto report = [&] { lock_guard<mutex> g(mu); printf("%.0fs best %d, %ld anneals, %.0fM plans |", now() - T0, BEST, anneals.load(), evals / 1e6); for (auto& [x, m] : endV) { printf(" X=%d won %d, left", x, m[0]); for (auto& [a, b] : m) if (a) printf(" %d:%d", a, b); set<u64> f; double lo = 99; for (auto& e : elites[x]) f.insert(e.fam), lo = min(lo, e.V); printf(", elite %zu in %zu families, lowest %.1f;", elites[x].size(), f.size(), lo); } printf("\n"); fflush(stdout); };
  double last = now(); while (now() - T0 < SEC) { this_thread::sleep_for(chrono::milliseconds(500)); if (now() - last > 60) last = now(), report(); } for (auto& x : t) x.join(); report();
}
