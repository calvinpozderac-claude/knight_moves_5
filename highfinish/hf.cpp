// Highest finish: beam search over sits for a tour that ends on h8 at height X.
// A layer is one sit: walk without waiting to a square, wait d levels, jump away. States are ranked by the "ramp cost":
// how many levels of raising (weight WR) and lowering (weight WL) are missing until there is a climbable way
//   knight -> a1 (which then sinks by what h8 still has to rise) -> h8 at height X.
// usage: hf X W layers seed [key=value ...]
#include <bits/stdc++.h>
#include <thread>
#include <immintrin.h>
#include <regex>
using namespace std;
#ifdef LIB
#define TL static thread_local   // plan.cpp runs one beam per thread
#else
#define TL
#endif
typedef uint64_t u64; typedef int8_t i8; typedef uint8_t u8;
static const int RAW[8][8] = {{9,8,10,12,11,8,10,17},{7,9,11,9,10,12,14,12},{4,7,5,8,8,6,13,10},{4,10,7,9,6,8,7,9},{2,6,4,2,5,9,8,11},{0,3,1,4,2,7,10,7},{1,2,0,1,2,5,7,6},{0,2,4,3,5,6,2,4}};
int NN[64], NQ[64][20], ND[64][20];
u64 ZH[64][256], ZV[64][4], ZP[64];
struct S { i8 h[64]; u8 v[64]; u8 p; };   // v: visits left
struct Mv { u8 d, q; int t; };             // d levels, t minutes
struct Node { S s; int par; float sc; u64 key; vector<Mv> mv; int T = 0; };
struct Cand { int par; u8 P, d, q, b, w; float sc; u64 key, ter; };
TL int X, W, LAY; TL double WR = 2, WL = 1, A1P = 0, NOISE = 0.3, WVIS = 0.02; int FREE = 6, CMAX = 120, THR = 4, PERPOS = 0, PERTER = 3; TL double WALL = 1e9; TL double UPW = 0; TL int UPK = 2, BUCK = 1, KINDS = 2, CUT = 0, STALL = 12, TMIN = 180; string FROM;
__m512i JI[3][8], REV; u64 JM[3][8]; int NJ[3];
static inline u64 mix(u64 x) { x += 0x9e3779b97f4a7c15ULL; x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ULL; x = (x ^ x >> 27) * 0x94d049bb133111ebULL; return x ^ x >> 31; }
string nm(int q) { string s; s += 'a' + q % 8; s += '1' + q / 8; return s; }
void init() {
  for (int p = 0; p < 64; p++) for (int dx = -2; dx <= 2; dx++) for (int dy = -2; dy <= 2; dy++) {
    int a = abs(dx), b = abs(dy), t; if (a + b == 3) t = 0; else if (a + b == 1) t = 2; else if (a + b == 2 && a != b) t = 1; else continue;
    int x = p % 8 + dx, y = p / 8 + dy; if (x < 0 || x > 7 || y < 0 || y > 7) continue; NQ[p][NN[p]] = y * 8 + x; ND[p][NN[p]++] = t; }
  for (int dx = -2; dx <= 2; dx++) for (int dy = -2; dy <= 2; dy++) { int a = abs(dx), b = abs(dy), t; if (a + b == 3) t = 0; else if (a + b == 1) t = 2; else if (a + b == 2 && a != b) t = 1; else continue;
    alignas(64) u8 ix[64]; u64 m = 0; for (int q = 0; q < 64; q++) { int x = q % 8 + dx, y = q / 8 + dy; ix[q] = 0; if (x >= 0 && x < 8 && y >= 0 && y < 8) ix[q] = y * 8 + x, m |= 1ULL << q; } JI[t][NJ[t]] = _mm512_load_si512(ix); JM[t][NJ[t]++] = m; }
  { alignas(64) u8 ix[64]; for (int q = 0; q < 64; q++) ix[q] = 63 - q; REV = _mm512_load_si512(ix); }
  u64 z = 1; for (int i = 0; i < 64; i++) { for (int j = 0; j < 256; j++) ZH[i][j] = mix(z++); for (int j = 0; j < 4; j++) ZV[i][j] = mix(z++); ZP[i] = mix(z++); }
}
u64 hashS(const S& s) { u64 k = ZP[s.p]; for (int i = 0; i < 64; i++) k ^= ZH[i][(u8)s.h[i]] ^ ZV[i][s.v[i]]; return k; }
int sit(S& s, int d) { int p = s.p, o = 63 - p, a = s.h[p], n = 0; bool up = s.h[o] != a; for (int i = 0; i < 64; i++) if (s.h[i] == a && i != o) s.h[i] -= d, n++; if (up) s.h[o] += d; return n * d; }
// static walk: parents by fewest jumps, prefers squares with more visits left
void bfs(const S& s, int prev[64], int ord[64], int& no) {
  for (int i = 0; i < 64; i++) prev[i] = -2; prev[s.p] = -1; no = 0; ord[no++] = s.p; int dist[64]; dist[s.p] = 0;
  for (int i = 0; i < no; i++) { int u = ord[i]; if (u == 63) continue; for (int k = 0; k < NN[u]; k++) { int q = NQ[u][k];
    if (abs(s.h[q] - s.h[u]) != ND[u][k] || !s.v[q]) continue;
    if (prev[q] == -2) prev[q] = u, dist[q] = dist[u] + 1, ord[no++] = q;
    else if (dist[q] == dist[u] + 1 && prev[q] >= 0 && s.v[u] > s.v[prev[q]]) prev[q] = u; } }
}
// the same, but a square costs more the fewer visits it has left
double PW[4] = {0, 4, 1.6, 1};
void sparing(const S& s, int prev[64], int ord[64], int& no) {
  double dist[64]; bool done[64] = {}; for (int i = 0; i < 64; i++) prev[i] = -2, dist[i] = 1e9; prev[s.p] = -1; dist[s.p] = 0; no = 0;
  for (;;) { int u = -1; for (int i = 0; i < 64; i++) if (!done[i] && dist[i] < 1e8 && (u < 0 || dist[i] < dist[u])) u = i; if (u < 0) break; done[u] = true; ord[no++] = u; if (u == 63) continue;
    for (int k = 0; k < NN[u]; k++) { int q = NQ[u][k]; if (done[q] || abs(s.h[q] - s.h[u]) != ND[u][k] || !s.v[q]) continue; double d = dist[u] + PW[min<int>(3, s.v[q])]; if (d < dist[q]) dist[q] = d, prev[q] = u; } }
}
void ways(const S& s, int kind, int prev[64], int ord[64], int& no) { if (kind) sparing(s, prev, ord, no); else bfs(s, prev, ord, no); }
// cheapest cost to climb from square a at height ha to the goal: H[c][q] = greatest height at which the knight can stand on q for cost c
struct Eval {
  int X = ::X; double WR = ::WR, WL = ::WL, A1P = ::A1P, UPW = ::UPW; int c1 = 0, c2 = 0;
  i8 H[260][64]; int cmax;
  int legSlow(const S& s, int a, int ha, int goal, int hg, int wr, int wl, int lim) {
    // goal reached when it can be entered at height hg exactly (no price) -- for a1: at its own height or sunk
    memset(H, -100, (lim + 1) * 64); H[0][a] = ha;
    int st[4096]; bool in[64];
    for (int c = 0; c <= lim; c++) {
      if (c) for (int i = 0; i < 64; i++) if (H[c - 1][i] > H[c][i]) H[c][i] = H[c - 1][i];
      int n = 0; for (int i = 0; i < 64; i++) { in[i] = false; if (H[c][i] > -100 && (c == 0 || H[c][i] > H[c - 1][i])) st[n++] = i, in[i] = true; }
      while (n) {
        int u = st[--n]; in[u] = false; int h = H[c][u]; if (u == goal) continue;
        for (int k = 0; k < NN[u]; k++) { int q = NQ[u][k]; int top = h + ND[u][k];
          if (q == goal && goal == 63) { if (hg <= top) return c; continue; }
          if (q == 63 || !s.v[q] || q == a) continue;
          int hq = s.h[q];
          if (hq > top) { int cc = c + (hq - top) * wl; if (q == goal) { } if (cc <= lim && H[cc][q] < top) H[cc][q] = top; continue; }
          if (q == goal) return c;
          if (H[c][q] < hq) { H[c][q] = hq; if (!in[q]) in[q] = true, st[n++] = q; }
          if (s.v[63 - q]) for (int r = 1; hq + r <= top; r++) { int cc = c + r * wr; if (cc > lim) break; if (H[cc][q] < hq + r) H[cc][q] = hq + r; }
        }
      }
      if (goal != 63 && H[c][goal] > -100) return c;
    }
    return lim + 1;
  }
  // the same with all 64 squares at once (AVX-512 VBMI)
  alignas(64) i8 V[260][64];
  int leg(const S& s, int a, int ha, int goal, int hg, int wr, int wl, int lim) {
    const __m512i lo = _mm512_set1_epi8(-100), hq = _mm512_loadu_si512(s.h);
    u64 can = _cvtmask64_u64(_mm512_test_epi8_mask(_mm512_loadu_si512(s.v), _mm512_loadu_si512(s.v)));
    u64 rs = 0; { __m512i vv = _mm512_loadu_si512(s.v); rs = _cvtmask64_u64(_mm512_test_epi8_mask(_mm512_permutexvar_epi8(REV, vv), _mm512_permutexvar_epi8(REV, vv))); }
    can &= ~(1ULL << 63 | 1ULL << a); u64 src = ~(1ULL << 63 | (goal != a ? 1ULL << goal : 0)); rs &= can & ~(goal != 63 ? 1ULL << goal : 0);
    for (int c = 0; c <= lim; c++) _mm512_store_si512(V[c], lo);
    V[0][a] = ha; __m512i prev = lo;
    for (int c = 0; c <= lim; c++) {
      __m512i cur = _mm512_max_epi8(prev, _mm512_load_si512(V[c]));
      if (c && _mm512_cmpeq_epi8_mask(cur, prev) == ~0ULL) continue;   // nothing new at this price
      if (goal != 63 && _mm512_mask_cmpgt_epi8_mask(1ULL << goal, cur, lo)) return c;
      __m512i top;
      for (;;) {
        __m512i x = _mm512_mask_mov_epi8(lo, src, cur); top = lo;
        for (int t = 0; t < 3; t++) { __m512i m = lo; for (int j = 0; j < NJ[t]; j++) m = _mm512_max_epi8(m, _mm512_mask_permutexvar_epi8(lo, JM[t][j], JI[t][j], x)); top = _mm512_max_epi8(top, _mm512_adds_epi8(m, _mm512_set1_epi8(t))); }
        if (goal == 63) { if ((_cvtmask64_u64(_mm512_cmpge_epi8_mask(top, _mm512_set1_epi8(hg))) >> 63) & 1) return c; }
        else if (_mm512_mask_cmpge_epi8_mask(can & 1ULL << goal, top, hq)) return c;
        u64 ok = _mm512_mask_cmple_epi8_mask(can, hq, top); u64 nw = _mm512_mask_cmpgt_epi8_mask(ok, hq, cur); if (!nw) break;
        cur = _mm512_mask_mov_epi8(cur, nw, hq);
      }
      prev = cur;
      const __m512i real = _mm512_set1_epi8(-90); u64 seen = _mm512_mask_cmpgt_epi8_mask(can, top, real);
      __m512i h = hq; for (int r = 1; c + r * wr <= lim; r++) { h = _mm512_add_epi8(h, _mm512_set1_epi8(1)); u64 m = _mm512_mask_cmple_epi8_mask(seen & rs, h, top); if (!m) break; __m512i* p = (__m512i*)V[c + r * wr]; _mm512_store_si512(p, _mm512_mask_max_epi8(_mm512_load_si512(p), m, _mm512_load_si512(p), h)); }
      u64 high = _mm512_mask_cmpgt_epi8_mask(seen, hq, top); __m512i t2 = top;
      for (int r = 1; high && c + r * wl <= lim; r++) { t2 = _mm512_add_epi8(t2, _mm512_set1_epi8(1)); u64 m = _mm512_mask_cmpeq_epi8_mask(high, hq, t2); high &= ~m; if (!m) continue; __m512i* p = (__m512i*)V[c + r * wl]; _mm512_store_si512(p, _mm512_mask_max_epi8(_mm512_load_si512(p), m, _mm512_load_si512(p), top)); }
    }
    return lim + 1;
  }
  // the same with the visits that the walk to a1 takes; only if a1 can be reached without waiting
  int refined(const S& s, int c2) {
    int D = X - s.h[63]; if (D <= 0) return c2; S t = s;
    if (s.p) { int prev[64], ord[64], no; sparing(s, prev, ord, no); if (prev[0] == -2) return c2; for (int x = 0; x != s.p; x = prev[x]) t.v[x]--; t.p = 0; }
    sit(t, D); return max(c2, leg(t, 0, t.h[0], 63, X, WR, WL, 60));
  }
  double cost(const S& s, int lim, short* memo) {
    int CMAX = min(lim, ::CMAX);
    int D = X - s.h[63]; if (D < 0) return 1e6;
    int wr = WR, wl = WL;
    if (D == 0) { int r = leg(s, s.p, s.h[s.p], 63, X, wr, wl, CMAX); this->c1 = 0; this->c2 = r; if (r > CMAX) return 1e6; if (UPW == 0) return r; int m = r + (int)((CMAX - r) / UPW) + 1; return r + UPW * leg(s, s.p, s.h[s.p], 63, X + UPK, wr, wl, min({m, r + 40, 250})); }
    if (!s.v[0] && s.p != 0) return 1e6;
    // the way from a1 up to h8 is the same for all jumps after this wait, as long as the square keeps a visit
    int c2; if (memo && s.v[s.p] && *memo >= 0 && (*memo <= CMAX || true)) { c2 = *memo; if (c2 > CMAX) return 1e6; }
    else { S t = s; t.p = 0; sit(t, D); c2 = leg(t, 0, t.h[0], 63, X, wr, wl, CMAX); if (memo && s.v[s.p]) *memo = c2; if (c2 > CMAX) return 1e6; }
    int c1 = 0; if (s.p != 0) c1 = leg(s, s.p, s.h[s.p], 0, 0, wr, wl, CMAX - c2);
    if (c1 + c2 > CMAX) return 1e6;
    this->c1 = c1; this->c2 = c2;
    if (UPW > 0) return c1 + c2 + A1P * D + UPW * leg(s, 0, s.h[0] - D, 63, X + UPK, wr, wl, min({c2 + (int)((CMAX - c1 - c2) / UPW) + 1, c2 + 40, 250}));
    return c1 + c2 + A1P * D;
  }
};
void walkTo(S& s, const int prev[64], int P, vector<Mv>& mv) { int st[64], n = 0; for (int x = P; x != s.p; x = prev[x]) st[n++] = x; while (n) { int q = st[--n]; s.v[q]--; s.p = q; mv.push_back({0, (u8)q, 0}); } }
// exact finish: walk to a1, let h8 rise by what is missing, walk to h8 without waiting; or walk straight to h8
bool finish(const S& s, vector<Mv>& mv, int X = ::X) {
  int prev[64], ord[64], no; bfs(s, prev, ord, no); int D = X - s.h[63];
  if (D == 0) { if (prev[63] == -2) return false; S w = s; walkTo(w, prev, 63, mv); return true; }
  if (D < 0 || prev[0] == -2) return false;
  S w = s; vector<Mv> m; walkTo(w, prev, 0, m); int a = w.h[0];
  for (int e = 0; e < NN[0]; e++) { int q = NQ[0][e]; if (!w.v[q]) continue; S z = w; int t = sit(z, D); if (abs(z.h[q] - z.h[0]) != ND[0][e]) continue; (void)a;
    z.p = q; z.v[q]--; int pv[64]; bfs(z, pv, ord, no); if (pv[63] == -2) continue; mv = m; mv.push_back({(u8)D, (u8)q, t}); walkTo(z, pv, 63, mv); return true; }
  return false;
}
vector<vector<Node>> L;
vector<Mv> full(int l, int i) { vector<vector<Mv>*> ps; while (l >= 0 && i >= 0) { ps.push_back(&L[l][i].mv); i = L[l][i].par; l--; } vector<Mv> o; for (int k = ps.size() - 1; k >= 0; k--) o.insert(o.end(), ps[k]->begin(), ps[k]->end()); return o; }
void show(const vector<Mv>& m) { for (size_t i = 0; i < m.size(); i++) printf("%s(%d, %s)", i ? ", " : "", m[i].t, nm(m[i].q).c_str()); printf("\n"); fflush(stdout); }
#ifndef LIB
int main(int c, char** v) {
  init(); X = atoi(v[1]); W = atoi(v[2]); LAY = atoi(v[3]); u64 seed = atoll(v[4]); string start; int all = 0;
  for (int i = 5; i < c; i++) { string a = v[i]; auto e = a.find('='); string k = a.substr(0, e), x = a.substr(e + 1); double f = atof(x.c_str());
    if (k == "WR") WR = f; else if (k == "WL") WL = f; else if (k == "A1P") A1P = f; else if (k == "NOISE") NOISE = f; else if (k == "WVIS") WVIS = f; else if (k == "FREE") FREE = f; else if (k == "THR") THR = f; else if (k == "PERPOS") PERPOS = f; else if (k == "PERTER") PERTER = f; else if (k == "CMAX") CMAX = f; else if (k == "WALL") WALL = f; else if (k == "UPW") UPW = f; else if (k == "UPK") UPK = f; else if (k == "TMIN") TMIN = f; else if (k == "STALL") STALL = f; else if (k == "KINDS") KINDS = f; else if (k == "CUT") CUT = f; else if (k == "FROM") FROM = x; else if (k == "BUCK") BUCK = f; else if (k == "ALL") all = f; else { fprintf(stderr, "? %s\n", k.c_str()); return 1; } }
  S s0; for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) s0.h[x + 8 * (7 - r)] = RAW[r][x]; memset(s0.v, 3, 64); s0.v[63] = 1; s0.v[0] = 2; s0.p = 0;
  vector<Mv> pre; if (!FROM.empty()) { ifstream f(FROM); string t((istreambuf_iterator<char>(f)), {}); regex re("\\((\\d+), ?([a-h])([1-8])\\)");
    for (sregex_iterator i(t.begin(), t.end(), re), e; i != e && (int)pre.size() < CUT; ++i) { int tm = stoi((*i)[1]), q = (*i)[2].str()[0] - 'a' + 8 * ((*i)[3].str()[0] - '1'), n = 0; for (int j = 0; j < 64; j++) n += s0.h[j] == s0.h[s0.p] && j != 63 - s0.p; if (tm % n) { fprintf(stderr, "fraction\n"); return 1; } sit(s0, tm / n); s0.p = q; s0.v[q]--; pre.push_back({(u8)(tm / n), (u8)q, tm}); } }
  L.push_back({}); L[0].push_back({s0, -1, 0, hashS(s0), pre}); for (auto& x : pre) L[0][0].T += x.t;
  auto t0 = chrono::steady_clock::now(); auto el = [&] { return chrono::duration<double>(chrono::steady_clock::now() - t0).count(); };
  unordered_set<u64> seen; int found = 0, lowAt = 0; double low = 1e9;
  for (int l = 0; l < LAY && el() < WALL; l++) {
    int n = L[l].size(); vector<vector<Cand>> out(THR); atomic<int> next(0); atomic<int> fin(-1); mutex mx; Cand finc;
    auto work = [&](int t) { Eval E; auto& O = out[t]; double thr = 1e5; unordered_set<u64> ev; ev.reserve(1 << 16);
      for (int i; (i = next.fetch_add(8)) < n;) for (int j = i; j < min(n, i + 8); j++) {
        const S& s = L[l][j].s; int pr[2][64], ord[64], no; bfs(s, pr[0], ord, no); if (KINDS > 1) { int o2[64], n2; sparing(s, pr[1], o2, n2); }
        for (int kind = 0; kind < KINDS; kind++) { const int* prev = pr[kind];
        if (fin >= 0) return;
        for (int k = 0; k < no; k++) { int P = ord[k]; if (P == 63) continue; if (kind) { bool same = true; for (int x = P; x != s.p && same; x = pr[0][x]) same = pr[0][x] == pr[1][x]; if (same) continue; }
          S w = s; for (int x = P; x != s.p; x = prev[x]) w.v[x]--; w.p = P; short leg2[64]; memset(leg2, -1, sizeof leg2);
          int a = w.h[P]; u64 done[64]; memset(done, 0, sizeof done);
          for (int e = 0; e < NN[P]; e++) { int q = NQ[P][e], nd = ND[P][e]; if (q == 63 || !w.v[q]) continue;
            int ds[40], m = 0; int hq = w.h[q];
            if (hq == a) { if (nd) continue; for (int d = 1; d <= FREE; d++) ds[m++] = d; }
            else { int d = a - hq - nd; if (d > 0) ds[m++] = d; if (nd && (d = a - hq + nd) > 0) ds[m++] = d; }
            for (int y = 0; y < m; y++) { int d = ds[y]; if (d > 45 || a - d < -60) continue; S z = w; sit(z, d); z.p = q; z.v[q]--; if (z.h[63] > X || z.h[63] < 17) continue;
              u64 key = hashS(z); if (seen.count(key) || !ev.insert(key).second) continue; int used = 0; for (int g = 0; g < 63; g++) used += (3 - z.v[g]) * (3 - z.v[g]);
              if (WVIS * used > thr) continue; double sc = E.cost(z, (int)min(1e4, thr - WVIS * used), d < 64 ? leg2 + d : nullptr); if (sc >= 1e5) continue; u64 ter = ZP[q]; for (int g = 0; g < 64; g++) ter ^= ZH[g][(u8)z.h[g]];
              double fcost = UPW * 60 + A1P * (X - z.h[63]) + 1 + WVIS * used + NOISE + 1; sc += WVIS * used + NOISE * (mix(key ^ seed) >> 40) / 16777216.0; if (sc < fcost && fin < 0) { vector<Mv> m; int tot = L[l][j].T; if (finish(z, m)) for (auto& y : m) tot += y.t; { S y = w; tot += sit(y, d); } if (!m.empty() && tot >= TMIN) { lock_guard<mutex> g(mx); if (fin < 0) { fin = j; finc = {j, (u8)P, (u8)d, (u8)q, 0, (u8)kind, 0, key, ter}; } } }
              O.push_back({j, (u8)P, (u8)d, (u8)q, (u8)(BUCK ? min(7, z.h[63] - 17) : 0), (u8)kind, (float)sc, key, ter}); } } } }
        if ((int)O.size() > 6 * W + 1000) { nth_element(O.begin(), O.begin() + 3 * W, O.end(), [](auto& a, auto& b) { return a.sc < b.sc; }); thr = O[3 * W].sc; O.resize(3 * W); }
      } };
    vector<thread> th; for (int t = 0; t < THR; t++) th.emplace_back(work, t); for (auto& t : th) t.join();
    if (fin >= 0) { vector<Mv> m = full(l, fin); S z = L[l][fin].s; int prev[64], ord[64], no; ways(z, finc.w, prev, ord, no); walkTo(z, prev, finc.P, m); int tt = sit(z, finc.d); z.p = finc.q; z.v[z.p]--; m.push_back({finc.d, finc.q, tt}); vector<Mv> m2; finish(z, m2); m.insert(m.end(), m2.begin(), m2.end()); int T = 0; for (auto& x : m) T += x.t;
      printf("FOUND X=%d sits=%d moves=%zu T=%d t=%.0fs: ", X, l, m.size(), T, el()); show(m); found++; if (!all) return 0; }
    vector<Cand> C; for (auto& o : out) C.insert(C.end(), o.begin(), o.end()); sort(C.begin(), C.end(), [](auto& a, auto& b) { return a.sc < b.sc; });
    L.push_back({}); auto& N = L.back(); int quota[8] = {}, nb = 0; { bool h[8] = {}; for (auto& x : C) if (!h[x.b]) h[x.b] = true, nb++; } if (BUCK && nb) { vector<Cand> A, B; int cap = 3 * W / (2 * nb); for (auto& x : C) (quota[x.b]++ < cap ? A : B).push_back(x); A.insert(A.end(), B.begin(), B.end()); C.swap(A); }
    unordered_map<int, int> pp; unordered_map<u64, int> tt; size_t used = 0;
    for (auto& x : C) { used++; if ((int)N.size() >= W) break; if (PERPOS && ++pp[x.par] > PERPOS) continue; if (PERTER) { int& z = tt[x.ter]; if (z >= PERTER) continue; z++; } if (!seen.insert(x.key).second) continue;
      Node nd; nd.par = x.par; nd.sc = x.sc; nd.key = x.key; nd.s = L[l][x.par].s; int prev[64], ord[64], no; ways(nd.s, x.w, prev, ord, no); walkTo(nd.s, prev, x.P, nd.mv); int t = sit(nd.s, x.d); nd.T = L[l][x.par].T + t; nd.s.p = x.q; nd.s.v[x.q]--; nd.mv.push_back({x.d, x.q, t}); N.push_back(move(nd)); }
    if (N.empty()) { printf("X=%d: dead at %d\n", X, l + 1); break; }
    if (N[0].sc < low - 0.25) low = N[0].sc, lowAt = l; else if (l - lowAt >= STALL) break;
    int hh = 0; for (auto& y : N) hh = max(hh, (int)y.s.h[63]);
    if (l % 5 == 4) { printf("  X=%d layer %d n=%zu best %.2f worst %.2f h8max %d %.0fs\n", X, l + 1, N.size(), N[0].sc, N.back().sc, hh, el()); fflush(stdout); }
  }
  if (!found) printf("X=%d nothing\n", X);
}
#endif
