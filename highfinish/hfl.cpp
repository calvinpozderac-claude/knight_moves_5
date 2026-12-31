// Highest finish with a learned guide. Every thread plays beams (as in hf.cpp) at its own target height, from the empty board or from
// positions met before. All positions of a beam get a lesson: the smallest ramp cost that any of their descendants reached (below 0: a
// finish). A small network (one table row per square, height and visits left, summed up, then two layers) learns that while the search
// runs, and re-ranks the candidates that the ramp cost lets through.
// usage: hfl seconds threads width top [net file]
#define LIB
#include "hf.cpp"
static const int K = 64, H2 = 32, HR = 48, NF = 64 * HR * 4 + 64 + 16, EX = 4;
struct Net {
  alignas(64) float E[NF][K], GE[NF][K], A[H2][K + 16], GA[H2][K + 16], bA[H2], gbA[H2], B[H2], gB[H2], bB, gbB, bK[K], gbK[K];
  void init(u64 seed) { memset((void*)this, 0, sizeof *this); mt19937_64 R(seed); normal_distribution<float> N(0, 1); for (auto& r : E) for (float& x : r) x = 0.02f * N(R); for (auto& r : A) for (float& x : r) x = 0.12f * N(R); for (float& x : B) x = 0.1f * N(R); bB = 0.5; for (float& x : bK) x = 0.1; }
};
struct Smp { S s; u8 X; i8 D; u8 c1, c2; float y; };
static inline int feat(const S& s, int X, int* ix) { for (int i = 0; i < 64; i++) ix[i] = (i * HR + min(HR - 1, max(0, s.h[i] + 20))) * 4 + s.v[i]; ix[64] = 64 * HR * 4 + s.p; ix[65] = 64 * HR * 4 + 64 + (X & 15); return 66; }
struct Fwd { alignas(64) float a[K], h[K + 16], z[H2]; };
float forward(const Net& n, const Smp& m, const int* ix, Fwd& f) {
  __m512 a[K / 16]; for (int k = 0; k < K / 16; k++) a[k] = _mm512_load_ps(n.bK + 16 * k);
  for (int i = 0; i < 66; i++) for (int k = 0; k < K / 16; k++) a[k] = _mm512_add_ps(a[k], _mm512_load_ps(n.E[ix[i]] + 16 * k));
  for (int k = 0; k < K / 16; k++) _mm512_store_ps(f.a + 16 * k, a[k]), _mm512_store_ps(f.h + 16 * k, _mm512_max_ps(a[k], _mm512_setzero_ps()));
  for (int k = 0; k < 16; k++) f.h[K + k] = 0; f.h[K] = m.c1 * .1f; f.h[K + 1] = m.c2 * .1f; f.h[K + 2] = m.D * .3f; f.h[K + 3] = m.c1 + m.c2 == 0;
  float o = n.bB; for (int j = 0; j < H2; j++) { __m512 t = _mm512_setzero_ps(); for (int k = 0; k < K + 16; k += 16) t = _mm512_fmadd_ps(_mm512_load_ps(n.A[j] + k), _mm512_load_ps(f.h + k), t); f.z[j] = _mm512_reduce_add_ps(t) + n.bA[j]; if (f.z[j] > 0) o += f.z[j] * n.B[j]; }
  return o;
}
static inline void upd(float& w, float& g2, float g, float lr) { g2 = g2 * 0.9999f + g * g; w -= lr * g / (sqrtf(g2) + 1e-3f); }
float learn(Net& n, const Smp& m, float lr) {
  int ix[66]; feat(m.s, m.X, ix); Fwd f; float o = forward(n, m, ix, f), e = o - m.y * .1f, g = max(-1.f, min(1.f, e));
  alignas(64) float gh[K + 16] = {};
  for (int j = 0; j < H2; j++) if (f.z[j] > 0) { float gz = g * n.B[j]; for (int k = 0; k < K + 16; k++) gh[k] += gz * n.A[j][k]; upd(n.B[j], n.gB[j], g * f.z[j], lr); upd(n.bA[j], n.gbA[j], gz, lr);
    __m512 G = _mm512_set1_ps(gz), L = _mm512_set1_ps(lr), D = _mm512_set1_ps(.9999f), ep = _mm512_set1_ps(1e-3f); for (int k = 0; k < K + 16; k += 16) { __m512 q = _mm512_mul_ps(G, _mm512_load_ps(f.h + k)), r = _mm512_fmadd_ps(_mm512_load_ps(n.GA[j] + k), D, _mm512_mul_ps(q, q)); _mm512_store_ps(n.GA[j] + k, r); _mm512_store_ps(n.A[j] + k, _mm512_sub_ps(_mm512_load_ps(n.A[j] + k), _mm512_div_ps(_mm512_mul_ps(L, q), _mm512_add_ps(_mm512_sqrt_ps(r), ep)))); } }
  upd(n.bB, n.gbB, g, lr); for (int k = 0; k < K; k++) if (f.a[k] <= 0) gh[k] = 0;
  __m512 L = _mm512_set1_ps(lr * .5f), D = _mm512_set1_ps(.9999f), ep = _mm512_set1_ps(1e-3f);
  for (int i = 0; i < 67; i++) { float *w = i < 66 ? n.E[ix[i]] : n.bK, *a = i < 66 ? n.GE[ix[i]] : n.gbK; for (int k = 0; k < K; k += 16) { __m512 q = _mm512_load_ps(gh + k), r = _mm512_fmadd_ps(_mm512_load_ps(a + k), D, _mm512_mul_ps(q, q)); _mm512_store_ps(a + k, r); _mm512_store_ps(w + k, _mm512_sub_ps(_mm512_load_ps(w + k), _mm512_div_ps(_mm512_mul_ps(L, q), _mm512_add_ps(_mm512_sqrt_ps(r), ep)))); } }
  return e * e * 100;
}
Net* net; const size_t RING = 3000000; vector<Smp> ring; atomic<size_t> wr{0}; mutex mu;
struct Seed { S s; vector<Mv> mv; int T; float sc; }; vector<Seed> pool; size_t pw = 0; const size_t PMAX = 20000;
int TOP; double T0, SEC; atomic<long> nb{0}, nl{0}; double lossS = 0, lossB = 0; long lossN = 0; map<int, int> runsX, hitX, scr, allX; map<int, double> lowX; int bestX = 0; set<string> known;
double now() { return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }
struct C2 { int par; u8 P, d, q, b, w, c1, c2; float base, sc; u64 key, ter; };
vector<vector<Mv>> seeds; double SEEDP = .7;
int WIDTH; double WIDE = 0.03, LOW2 = .2, LOW1 = .3; vector<double> SIG = {0, 0, 1, 3};
void worker(int id) {
  mt19937_64 R(random_device{}() + id * 1000003ULL); auto U = [&] { return (R() >> 11) * 0x1p-53; };
  Eval* E = new (align_val_t(64)) Eval; E->WR = 2; E->WL = 1; E->A1P = 1; vector<vector<Node>> L; vector<vector<C2>> info;
  auto path = [&](int l, int i) { vector<vector<Mv>*> ps; while (l >= 0 && i >= 0) { ps.push_back(&L[l][i].mv); i = L[l][i].par; l--; } vector<Mv> o; for (int k = ps.size() - 1; k >= 0; k--) o.insert(o.end(), ps[k]->begin(), ps[k]->end()); return o; };
  while (now() - T0 < SEC) {
    const int top = TOP; double r = U(); int X = top + (r < LOW2 ? -2 : r < LOW2 + LOW1 ? -1 : r < .92 ? 0 : 1); E->X = X;
    const int W = WIDTH * (U() < WIDE ? 12 : U() < .3 ? 3 : U() < .5 ? 1 : 0.4), M = 6 * W, PER = 1 + R() % 3; const double noise = (double[]){.3, 1, 2}[R() % 3], wv = (double[]){.01, .02, .05}[R() % 3], lam = nl < 300000 ? 0 : (double[]){.5, .8, .8, 1}[R() % 4]; const int fr = R() % 2 ? 3 : 6; const u64 salt = R(); const double sig = SIG[R() % SIG.size()]; double whim[64][4]; { normal_distribution<double> N(0, 1); for (auto& r : whim) for (double& x : r) x = sig * N(R); } vector<vector<float>> wh;
    L.clear(); info.clear(); wh.assign(1, vector<float>(1, 0.f)); Seed st; bool scratch = true;
    if (!seeds.empty() && U() < SEEDP) {   // the first jumps of a tour or of a near-solution
      const vector<Mv>& m = seeds[R() % seeds.size()]; int n = m.size(), cut = n * (.15 + .85 * U()); for (int q = 0; q < 8; q++) for (int x = 0; x < 8; x++) st.s.h[x + 8 * (7 - q)] = RAW[q][x]; memset(st.s.v, 3, 64); st.s.v[63] = 1; st.s.v[0] = 2; st.s.p = 0; st.T = 0;
      for (int i = 0; i < cut && m[i].q != 63; i++) { st.T += sit(st.s, m[i].d); st.s.p = m[i].q; st.s.v[m[i].q]--; st.mv.push_back(m[i]); } if (st.s.h[63] <= X) scratch = false; }
    else if (U() < .9) { lock_guard<mutex> g(mu); if (pool.size() > 500) { size_t b = R() % pool.size(); int tn = R() % 6; for (int k = 0; k < tn; k++) { size_t c = R() % pool.size(); if (pool[c].sc < pool[b].sc) b = c; } st = pool[b]; scratch = false; } }
    if (!scratch && st.s.h[63] > X) scratch = true;
    if (scratch) { for (int q = 0; q < 8; q++) for (int x = 0; x < 8; x++) st.s.h[x + 8 * (7 - q)] = RAW[q][x]; memset(st.s.v, 3, 64); st.s.v[63] = 1; st.s.v[0] = 2; st.s.p = 0; st.mv.clear(); st.T = 0; }
    L.push_back({}); { Node n; n.s = st.s; n.par = -1; n.sc = 0; n.key = hashS(st.s); n.mv = st.mv; n.T = st.T; L[0].push_back(n); } info.push_back({C2{}}); info[0][0].base = 200;
    unordered_set<u64> seen; double low = 1e9; int lowAt = 0, fl = -1, fi = -1; bool hit = false; int hl = -1, wrote = 0; vector<pair<int, int>> hits;
    for (int l = 0; l < 45 && now() - T0 < SEC; l++) {
      vector<C2> O; double thr = 1e5; unordered_set<u64> ev; int n = L[l].size(); fi = -1; C2 fc{};
      for (int j = 0; j < n && fi < 0; j++) { const S& s = L[l][j].s; int pr[2][64], ord[64], no; bfs(s, pr[0], ord, no); { int o2[64], n2; sparing(s, pr[1], o2, n2); }
        for (int kind = 0; kind < 2 && fi < 0; kind++) for (int k = 0; k < no && fi < 0; k++) { const int* prev = pr[kind]; int P = ord[k]; if (P == 63) continue;
          if (kind) { bool same = true; for (int x = P; x != s.p && same; x = pr[0][x]) same = pr[0][x] == pr[1][x]; if (same) continue; }
          S w = s; for (int x = P; x != s.p; x = prev[x]) w.v[x]--; w.p = P; short leg2[64]; memset(leg2, -1, sizeof leg2); int a = w.h[P];
          for (int e = 0; e < NN[P]; e++) { int q = NQ[P][e], nd = ND[P][e]; if (q == 63 || !w.v[q]) continue; int ds[8], m = 0, hq = w.h[q];
            if (hq == a) { if (nd) continue; for (int d = 1; d <= fr; d++) ds[m++] = d; } else { int d = a - hq - nd; if (d > 0) ds[m++] = d; if (nd && (d = a - hq + nd) > 0) ds[m++] = d; }
            for (int y = 0; y < m; y++) { int d = ds[y]; if (d > 45 || a - d < -60) continue; S z = w; int tm = sit(z, d); z.p = q; z.v[q]--; if (z.h[63] > X || z.h[63] < 17) continue;
              u64 key = hashS(z); if (seen.count(key) || !ev.insert(key).second) continue; int used = 0; for (int g = 0; g < 63; g++) used += (3 - z.v[g]) * (3 - z.v[g]); double ex = (l < 10 ? wh[l][j] + whim[P][min(3, (d - 1) / 2)] : 0) + wv * used + noise * (mix(key ^ salt) >> 40) / 16777216.0; if (ex > thr) continue;
              double b = E->cost(z, (int)min(1e4, thr - ex), leg2 + d); if (b >= 1e5) continue;
              if (E->c1 + E->c2 <= 1) { vector<Mv> mv; if (finish(z, mv, X)) { int T = L[l][j].T + tm; for (auto& g : mv) T += g.t; if (hits.empty() || hits.back() != make_pair(l, j)) hits.push_back({l, j}); hit = true; if (hl < 0) hl = l;
                if (wrote < 3 || X > bestX) { wrote++; auto mm = path(l, j); S g = s; walkTo(g, prev, P, mm); int tt = sit(g, d); g.p = q; g.v[q]--; mm.push_back({(u8)d, (u8)q, tt}); mm.insert(mm.end(), mv.begin(), mv.end());
                string str; for (auto& g : mm) str += (str.empty() ? "(" : ", (") + to_string(g.t) + ", " + nm(g.q) + ")"; lock_guard<mutex> lk(mu); if (known.insert(str).second) { ofstream(T >= 180 ? "runs/pool.txt" : "runs/short.txt", ios::app) << X << ' ' << str << '\n'; if (T >= 180 && X > bestX) { bestX = X; printf("%.0fs NEW BEST %d (%d minutes, %zu moves): %s\n", now() - T0, X, T, mm.size(), str.c_str()); fflush(stdout); } if (T >= 180 && X >= TOP) TOP = X + 1; } } } }
              u64 ter = ZP[q]; for (int g = 0; g < 64; g++) ter ^= ZH[g][(u8)z.h[g]];
              O.push_back({j, (u8)P, (u8)d, (u8)q, (u8)min(3, X - z.h[63]), (u8)kind, (u8)min(255, E->c1), (u8)min(255, E->c2), (float)b, (float)(b + ex), key, ter}); }
            } }
        if ((int)O.size() > 4 * M) { nth_element(O.begin(), O.begin() + 2 * M, O.end(), [](auto& a, auto& b) { return a.sc < b.sc; }); thr = O[2 * M].sc; O.resize(2 * M); } }
      if (hl >= 0 && l >= hl + 3) break;
      sort(O.begin(), O.end(), [](auto& a, auto& b) { return a.sc < b.sc; }); unordered_map<u64, int> tt; vector<Node> C; vector<C2> CI;
      for (auto& x : O) { if ((int)C.size() >= M) break; int& t = tt[x.ter]; if (t >= PER) continue; t++; Node nd; nd.par = x.par; nd.key = x.key; nd.s = L[l][x.par].s; int prev[64], ord[64], no; ways(nd.s, x.w, prev, ord, no); walkTo(nd.s, prev, x.P, nd.mv); int tm = sit(nd.s, x.d); nd.T = L[l][x.par].T + tm; nd.s.p = x.q; nd.s.v[x.q]--; nd.mv.push_back({x.d, x.q, tm});
        { int c2 = E->refined(nd.s, x.c2), up = c2 - x.c2; x.c2 = min(255, c2); x.base += up; x.sc += up; } nd.sc = x.sc; if (lam > 0) { Smp m{nd.s, (u8)X, (i8)(X - nd.s.h[63]), x.c1, x.c2, 0}; int ix[66]; feat(m.s, X, ix); Fwd f; nd.sc = (1 - lam) * x.sc + lam * (10 * forward(*net, m, ix, f) + x.sc - x.base); } C.push_back(move(nd)); CI.push_back(x); }
      if (C.empty()) break;
      vector<int> id(C.size()); iota(id.begin(), id.end(), 0); stable_sort(id.begin(), id.end(), [&](int a, int b) { return C[a].sc < C[b].sc; }); int cnt[4] = {}, cap = W / 2; vector<char> tk(C.size()); vector<int> sel;
      if (lam > 0) for (int i = 0; i < (int)C.size() && (int)sel.size() < W / 5; i++) tk[i] = 1, sel.push_back(i), cnt[CI[i].b]++;   // some by ramp cost alone
      for (int ps = 0; ps < 2; ps++) for (int i : id) { if ((int)sel.size() >= W) break; if (tk[i] || (!ps && cnt[CI[i].b] >= cap)) continue; tk[i] = 1; cnt[CI[i].b]++; sel.push_back(i); }
      L.push_back({}); info.push_back({}); wh.push_back({}); double bl = 1e9; for (int i : sel) { seen.insert(C[i].key); bl = min(bl, (double)CI[i].base); L[l + 1].push_back(move(C[i])); info[l + 1].push_back(CI[i]); wh[l + 1].push_back(l < 10 ? wh[l][CI[i].par] + whim[CI[i].P][min(3, (CI[i].d - 1) / 2)] : 0); }
      if (bl < low - .5) low = bl, lowAt = l; else if (l - lowAt >= 10) break;
    }
    if (!hit && X >= bestX + 1) { float bb = 1e9; int bi = -1, bl = -1; for (int l = 1; l < (int)L.size(); l++) for (size_t i = 0; i < L[l].size(); i++) { float v = info[l][i].base + 0.001f * l; if (v < bb) bb = v, bl = l, bi = i; }
      if (bi >= 0 && bb < 3) { string str; for (auto& g : path(bl, bi)) str += (str.empty() ? "(" : ", (") + to_string(g.t) + ", " + nm(g.q) + ")"; lock_guard<mutex> lk(mu); ofstream("runs/near.txt", ios::app) << X << ' ' << (int)bb << ' ' << L[bl][bi].T << ' ' << str << '\n'; } }
    // lessons
    const int n = L.size(); vector<vector<float>> y(n); for (int l = 0; l < n; l++) for (auto& x : info[l]) y[l].push_back(max(x.base, 1.f));   // a small cost without a finish is worth no more than 1
     for (auto [a, b] : hits) y[a][b] = -6;
    for (int l = n - 1; l > 0; l--) for (size_t i = 0; i < L[l].size(); i++) { float& t = y[l - 1][L[l][i].par]; t = min(t, y[l][i]); }
    long ns = 0; for (int l = 1; l < n; l++) {  for (size_t i = 0; i < L[l].size(); i++) { size_t k = wr.fetch_add(1) % RING; auto& x = info[l][i]; ring[k] = {L[l][i].s, (u8)X, (i8)(X - L[l][i].s.h[63]), x.c1, x.c2, y[l][i]}; ns++; } }
    { lock_guard<mutex> g(mu); runsX[X]++; if (scratch) scr[X]++; if (hit) allX[X]++; if (hit && scratch) hitX[X]++; if (scratch) { if (!lowX.count(X)) lowX[X] = 99; lowX[X] = min(lowX[X], hit ? -3 : low); }
      for (int l = 1; l < n - 1; l++) for (int k = 0; k < 1 + (int)L[l].size() / 60; k++) { int i = R() % L[l].size(); for (int z = 0; z < 2; z++) { int j = R() % L[l].size(); if (y[l][j] < y[l][i]) i = j; } Seed sd{L[l][i].s, path(l, i), L[l][i].T, y[l][i]}; if (pool.size() < PMAX) pool.push_back(sd); else pool[pw++ % PMAX] = sd; } }
    nb++; double ls = 0, lb = 0; long cn = 0; size_t have = min<size_t>(wr, RING); if (have > 20000) for (long k = 0; k < 3 * ns; k++) { const Smp& m = ring[R() % have]; ls += learn(*net, m, 0.01f); double b = m.c1 + m.c2 + m.D - m.y; lb += b * b; cn++; }
    nl += cn; { lock_guard<mutex> g(mu); lossS += ls; lossB += lb; lossN += cn; }
  }
}
int main(int c, char** v) {
  init(); SEC = atof(v[1]); int th = atoi(v[2]); WIDTH = atoi(v[3]); TOP = atoi(v[4]); if (getenv("LOW2")) LOW2 = atof(getenv("LOW2")); if (getenv("LOW1")) LOW1 = atof(getenv("LOW1")); if (getenv("WIDE")) WIDE = atof(getenv("WIDE")); if (getenv("SIG")) SIG = {atof(getenv("SIG"))}; string nf = c > 5 ? v[5] : "runs/net.bin"; T0 = now(); net = new (align_val_t(64)) Net; net->init(1); { ifstream f(nf, ios::binary); if (f && f.read((char*)net, sizeof *net)) { nl = 1000000; printf("network loaded\n"); } } ring.resize(RING); bestX = TOP - 1; if (getenv("SEEDP")) SEEDP = atof(getenv("SEEDP"));
  regex re("\\((\\d+), ?([a-h])([1-8])\\)"); for (int i = 6; i < c; i++) { ifstream f(v[i]); string l; while (getline(f, l)) { S s; for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) s.h[x + 8 * (7 - r)] = RAW[r][x]; s.p = 0; vector<Mv> m; size_t a = l.find('('); if (a == string::npos) continue; for (sregex_iterator k(l.begin() + a, l.end(), re), e; k != e; ++k) { int tm = stoi((*k)[1]), n = 0; for (int j = 0; j < 64; j++) n += s.h[j] == s.h[s.p] && j != 63 - s.p; int q = (*k)[2].str()[0] - 'a' + 8 * ((*k)[3].str()[0] - '1'); if (tm) sit(s, tm / n); m.push_back({(u8)(tm / n), (u8)q, tm}); s.p = q; } if (m.size() > 9) seeds.push_back(m); } }
  printf("%zu openings\n", seeds.size());
  vector<thread> t; for (int i = 0; i < th; i++) t.emplace_back(worker, i);
  thread rep([&] { double last = now(); while (now() - T0 < SEC) { this_thread::sleep_for(chrono::seconds(1)); if (now() - last < 60) continue; last = now(); lock_guard<mutex> g(mu); printf("%4.0fs beams %ld lessons %ldk rmse %.2f (ramp cost alone %.2f) pool %zu |", now() - T0, nb.load(), nl.load() / 1000, sqrt(lossS / max(1L, lossN)), sqrt(lossB / max(1L, lossN)), pool.size()); for (auto& [x, r] : runsX) printf(" X=%d: %d/%d (from the empty board %d/%d, low %.0f);", x, allX[x], r, hitX[x], scr[x], lowX.count(x) ? lowX[x] : 99); printf("\n"); fflush(stdout); lossS = lossB = 0; lossN = 0; lowX.clear(); hitX.clear(); scr.clear(); allX.clear(); runsX.clear(); ofstream(nf, ios::binary).write((char*)net, sizeof *net); } });
  for (auto& x : t) x.join(); rep.join(); ofstream(nf, ios::binary).write((char*)net, sizeof *net);
}
