// bridge_rules.cpp: Exact rule-aware (pinned + free sinks, exact __int128 ceil+gt check)
// bridge search for Knight Moves 5.
// Fixes moves [0..k) of a tour (optionally with freewait[:15] spliced for [0..17)),
// and exhaustively enumerates continuations up to depth (K - k) + extra that reach
// square pos(K) and replay tour[K..] (re-deriving waits, preserving free sinks in tail).
//
// Modes (env vars):
//   FREEK=4      max free sink units (default 4)
//   RELATIVE=1   match target altitudes up to any uniform shift (finds lo = -12, -13, ...)
//   ANY=1        accept ANY altitude profile at target.pos and score via replay_tail!
//   SPLICE_FW=1  replace tour[0..17) with freewait_9947[0..15) (frees c2,d2,d1,e1 visits!)
//   OUT=file     save best tour > startT (and any F >= 183 tour)
#include "eng.h"
#include <algorithm>
#include <chrono>
#include <cstring>

struct Mv { int16_t d; uint8_t q; bool fr; };
static int TYP[64][64];

typedef __int128 LL;
static inline LL gcdL(LL a, LL b) {
  if (a < 0) a = -a;
  if (b < 0) b = -b;
  while (b) { LL t = a % b; a = b; b = t; }
  return a;
}
static int probe_mv(const vector<Mv>& X, const vector<int>& W, const vector<S>& st,
                    int i, long long tn, long long td) {
  LL alt[64], D = 1;
  for (int k = 0; k < 64; k++) alt[k] = st[i].alt[k];
  int pos = st[i].pos;
  for (int j = i; j < (int)X.size(); j++) {
    LL a = alt[pos];
    int O = 63 - pos;
    LL num = (j == i) ? tn : W[j], den = (j == i) ? td : 1;
    if (num > 0) {
      bool rise = alt[O] != a;
      int n = 0;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) n++;
      LL need = den * n, g = gcdL(num * D, need), f = need / g;
      if (f > 1) {
        if (D > ((LL)1 << 90) / f) return -1;
        D *= f;
        for (int k = 0; k < 64; k++) alt[k] *= f;
        a = alt[pos];
      }
      LL d = num * D / need;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) alt[k] -= d;
      if (rise) alt[O] += d;
    }
    int q = X[j].q, t = TYP[pos][q];
    if (t < 0) return 1;
    LL dz = alt[q] - alt[pos];
    bool ok = (t == 0) ? (dz == 0) : (t == 1) ? (dz == 2 * D || dz == -2 * D) : (dz == D || dz == -D);
    if (!ok) return 1;
    pos = q;
    bool same = true;
    for (int k = 0; k < 64; k++) if (alt[k] != (LL)st[j + 1].alt[k] * D) { same = false; break; }
    if (same) return 0;
  }
  return 0;
}

static bool rule_ok_full(const vector<Mv>& X, int* outF = nullptr, long long* outT = nullptr) {
  size_t m = X.size();
  vector<S> st(m + 1);
  vector<int> W(m);
  vector<char> fr(m, 0);
  bool any = false;
  S s = start_state();
  st[0] = s;
  for (size_t i = 0; i < m; i++) {
    int p = s.pos, q = X[i].q, t = TYP[p][q];
    if (t < 0 || (q == H8 && i + 1 != m) || (q != H8 && s.vis[q] >= 3)) return false;
    if (X[i].d > 0 && q != 63 - p && s.alt[q] == s.alt[p]) { fr[i] = 1; any = true; }
    long long T0 = s.T;
    apply_move(s, X[i].d, q);
    if (!legal_dz(t, s.alt[q] - s.alt[p])) return false;
    W[i] = (int)(s.T - T0);
    st[i + 1] = s;
  }
  if (s.pos != H8) return false;
  if (outT) *outT = s.T;
  if (outF) {
    int lo = s.alt[0];
    for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]);
    *outF = -lo;
  }
  if (!any) return true;
  for (size_t i = 0; i < m; i++) {
    if (!fr[i]) continue;
    long long t = W[i];
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 ||
        probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1)
      return false;
  }
  return true;
}

static vector<Mv> load(const char* f) {
  std::ifstream in(f);
  string l, line;
  while (getline(in, l)) {
    if (!l.empty() && l[0] == '#') continue;
    if (l.find('(') != string::npos) { line = l; break; }
  }
  vector<Mv> out;
  S s = start_state();
  size_t k = 0;
  while ((k = line.find('(', k)) != string::npos) {
    int w; char sq[3];
    if (sscanf(line.c_str() + k, "(%d, %2s)", &w, sq) != 2) break;
    k++;
    int q = (sq[0] - 'a') + 8 * (sq[1] - '1');
    int p = s.pos, n = group_n(s, p);
    int d = w ? w / n : 0;
    bool fr = (d > 0 && q != 63 - p && s.alt[q] == s.alt[p]);
    out.push_back({(int16_t)d, (uint8_t)q, fr});
    apply_move(s, d, q);
  }
  return out;
}

static string tour_text(const vector<Mv>& X) {
  string out;
  S s = start_state();
  char buf[32];
  for (size_t i = 0; i < X.size(); i++) {
    int w = apply_move(s, X[i].d, X[i].q);
    snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(X[i].q).c_str());
    out += buf;
  }
  return out;
}

struct TM { uint8_t q; int8_t dz; int16_t fk; };
static S target;
static int cap[64], maxDepth, FREEK = 4;
static bool RELATIVE = false, ANY = false;
static vector<Mv> PRE;
static vector<TM> TAIL;
static long long bestTotal = -1, startTotal = -1;
static int bestF = 0;
static string OUTFILE;
static long long nodes = 0, hits = 0, found = 0;
static vector<Mv> path;
struct TE { uint64_t h; int32_t T; int16_t depth; };
static vector<TE> tt;
static uint64_t mask;
static double TLIM;
static std::chrono::steady_clock::time_point t0;
static bool timedOut = false;

static bool replay_tail(const S& s0, vector<Mv>& tailOut, long long& Tfin, int& Ffin) {
  S s = s0;
  tailOut.clear();
  int inserted = 0;
  size_t i = 0;
  auto step_tm = [&](const S& cur, const TM& tm, int& outD, bool& outFr) -> bool {
    int p = cur.pos, q = tm.q, t = TYP[p][q];
    if (t < 0 || !legal_dz(t, tm.dz) || (q != H8 && cur.vis[q] >= 3)) return false;
    int a = cur.alt[p];
    if (tm.fk > 0) {
      if (t != 0 || q == 63 - p || cur.alt[q] != a) return false;
      outD = tm.fk; outFr = true; return true;
    }
    outFr = false;
    if (cur.alt[q] == a && q != 63 - p) { if (tm.dz != 0) return false; outD = 0; return true; }
    int d = tm.dz - (cur.alt[q] - a);
    if (d < 0) return false;
    outD = d; return true;
  };
  while (i < TAIL.size()) {
    int d = 0; bool fr = false;
    if (!step_tm(s, TAIL[i], d, fr)) {
      if (i + 2 < TAIL.size() && TAIL[i + 1].q == s.pos) { i += 2; continue; }
      return false;
    }
    int p = s.pos, q = TAIL[i].q, dz = TAIL[i].dz;
    apply_move(s, d, q);
    tailOut.push_back({(int16_t)d, (uint8_t)q, fr});
    i++;
    if (q == H8) break;
    // FLEX insert: if visits allow an extra back-and-forth sit (q->p->q), try it!
    if (d >= 3 && !fr && inserted < 6 && i < TAIL.size() && p != H8) {
      int needP = 0, needQ = 0;
      for (size_t j = i; j < TAIL.size(); j++) { if (TAIL[j].q == p) needP++; if (TAIL[j].q == q) needQ++; }
      if (s.vis[p] + needP + 1 <= 3 && s.vis[q] + needQ + 1 <= 3) {
        TM m1{(uint8_t)p, (int8_t)(-dz), 0}, m2{(uint8_t)q, (int8_t)dz, 0};
        S c = s; int d1 = 0, d2 = 0; bool f1 = false, f2 = false;
        if (step_tm(c, m1, d1, f1) && d1 >= 3) {
          apply_move(c, d1, p);
          if (step_tm(c, m2, d2, f2) && d2 >= 3) {
            apply_move(c, d2, q);
            int d3 = 0; bool f3 = false;
            if (step_tm(c, TAIL[i], d3, f3)) {
              tailOut.push_back({(int16_t)d1, (uint8_t)p, false});
              tailOut.push_back({(int16_t)d2, (uint8_t)q, false});
              s = c; inserted++;
            }
          }
        }
      }
    }
  }
  if (s.pos != H8) return false;
  Tfin = s.T;
  int lo = s.alt[0];
  for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]);
  Ffin = -lo;
  return true;
}

static bool feasible(const S& s) {
  for (int x = 0; x < 64; x++) {
    if (s.vis[x] > cap[x]) return false;
    if (!RELATIVE && !ANY && s.alt[x] < target.alt[x]) {
      int o = 63 - x;
      if (s.pos != o && s.vis[o] >= cap[o]) return false;
    }
  }
  return true;
}

static vector<Mv> tailBuf;

static void dfs(const S& s, int depth) {
  if (timedOut) return;
  if ((++nodes & 0xFFFFF) == 0 &&
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > TLIM) {
    timedOut = true;
    return;
  }
  bool hit = (s.pos == target.pos);
  if (hit && !ANY) {
    int sh = RELATIVE ? s.alt[s.pos] - target.alt[target.pos] : 0;
    for (int i = 0; i < 64 && hit; i++) hit = (s.alt[i] - sh == target.alt[i]);
  }
  if (hit) {
    found++;
    long long tot = -1;
    int fl = 0;
    if (replay_tail(s, tailBuf, tot, fl)) {
      if (tot > bestTotal || fl > bestF) {
        vector<Mv> full = PRE;
        full.insert(full.end(), path.begin(), path.end());
        full.insert(full.end(), tailBuf.begin(), tailBuf.end());
        int Fv = 0;
        long long Tv = 0;
        if (rule_ok_full(full, &Fv, &Tv)) {
          bool newT = Tv > bestTotal;
          bool newF = Fv > bestF;
          if (newT) bestTotal = Tv;
          if (newF) bestF = Fv;
          if (newT || newF) {
            printf("  *** VALID BRIDGE! depth=%d T=%lld F=%d moves=%zu (start=%lld)%s ***\n",
                   depth, Tv, Fv, full.size(), startTotal, Tv > startTotal ? " BEAT!" : "");
            fflush(stdout);
            if (!OUTFILE.empty() && (Tv > startTotal || Fv >= 183)) {
              string fn = OUTFILE + "_T" + to_string(Tv) + "_F" + to_string(Fv) + ".txt";
              FILE* f = fopen(fn.c_str(), "w");
              if (f) { fprintf(f, "%lld\n%s\n", Tv, tour_text(full).c_str()); fclose(f); }
            }
          }
        }
      }
    }
  }
  if (depth >= maxDepth) return;
  uint64_t h = hashS(s, true);
  TE& e = tt[h & mask];
  if (e.h == h) {
    if (s.T <= e.T && depth >= e.depth) { hits++; return; }
    if (s.T > e.T) { e.T = s.T; e.depth = (int16_t)depth; }
  } else {
    e.h = h; e.T = s.T; e.depth = (int16_t)depth;
  }

  int lo = s.alt[0];
  for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]);

  vector<pair<int, int>> mv;
  pinned_moves(s, 3, false, mv);
  int p = s.pos, a = s.alt[p];
  if (FREEK > 0) {
    for (int k = 0; k < NBN[p]; k++) {
      int q = NBQ[p][k];
      if (NBT[p][k] != 0 || q == H8 || q == 63 - p || s.vis[q] + 1 > cap[q] || s.alt[q] != a) continue;
      for (int u = 1; u <= FREEK; u++) {
        if (a - u < lo - 2) break;  // never sink into a pit
        mv.push_back({-u, q});
      }
    }
  }
  for (auto& [dl, q] : mv) {
    if (s.vis[q] + 1 > cap[q]) continue;
    int d = abs(dl);
    S n = s;
    apply_move(n, d, q);
    if (!feasible(n)) continue;
    path.push_back({(int16_t)d, (uint8_t)q, dl < 0});
    dfs(n, depth + 1);
    path.pop_back();
  }
}

int main(int argc, char** argv) {
  init_board();
  for (int i = 0; i < 64; i++) {
    for (int j = 0; j < 64; j++) TYP[i][j] = -1;
    for (int k = 0; k < NBN[i]; k++) TYP[i][NBQ[i][k]] = NBT[i][k];
  }
  RELATIVE = getenv("RELATIVE") != nullptr;
  ANY = getenv("ANY") != nullptr;
  if (getenv("FREEK")) FREEK = atoi(getenv("FREEK"));
  if (getenv("OUT")) OUTFILE = getenv("OUT");
  bool spliceFW = getenv("SPLICE_FW") != nullptr;

  if (argc < 4) {
    fprintf(stderr, "usage: %s TOUR K k [extra=4] [lgTT=24] [time=60]\n", argv[0]);
    return 1;
  }
  auto tour = load(argv[1]);
  int K = atoi(argv[2]), k = atoi(argv[3]);
  int extra = argc > 4 ? atoi(argv[4]) : 4;
  int lg = argc > 5 ? atoi(argv[5]) : 24;
  TLIM = argc > 6 ? atof(argv[6]) : 60.0;

  S s = start_state();
  for (int i = 0; i < (int)tour.size(); i++) apply_move(s, tour[i].d, tour[i].q);
  startTotal = s.T;
  int startLo = s.alt[0];
  for (int j = 1; j < 64; j++) startLo = min<int>(startLo, s.alt[j]);
  bestTotal = startTotal;
  bestF = -startLo;

  // Build target at K and TAIL from K..end
  s = start_state();
  for (int i = 0; i < K; i++) apply_move(s, tour[i].d, tour[i].q);
  target = s;
  int dv[64] = {0};
  for (size_t i = K; i < tour.size(); i++) {
    int p = s.pos, q = tour[i].q;
    if (q != H8) dv[q]++;
    apply_move(s, tour[i].d, q);
    TAIL.push_back({(uint8_t)q, (int8_t)(s.alt[q] - s.alt[p]), tour[i].fr ? tour[i].d : (int16_t)0});
  }
  for (int x = 0; x < 64; x++) cap[x] = 3 - dv[x];
  cap[H8] = 0;

  // Build PRE (0..k), optionally splicing freewait[:15]
  S sk = start_state();
  if (spliceFW) {
    auto fw = load("data/tours/freewait_9947.txt");
    for (int i = 0; i < 15; i++) { PRE.push_back(fw[i]); apply_move(sk, fw[i].d, fw[i].q); }
    for (int i = 17; i < k; i++) { PRE.push_back(tour[i]); apply_move(sk, tour[i].d, tour[i].q); }
  } else {
    for (int i = 0; i < k; i++) { PRE.push_back(tour[i]); apply_move(sk, tour[i].d, tour[i].q); }
  }

  maxDepth = (K - k) + extra;
  tt.assign(1ULL << lg, TE{0, 0, 0});
  mask = (1ULL << lg) - 1;
  printf("bridge_rules %s: K=%d (%s) k=%d (%s) maxDepth=%d FREEK=%d REL=%d ANY=%d FW=%d startT=%lld startF=%d\n",
         argv[1], K, nm(target.pos).c_str(), k, nm(sk.pos).c_str(), maxDepth, FREEK, (int)RELATIVE, (int)ANY,
         (int)spliceFW, startTotal, bestF);
  fflush(stdout);

  t0 = std::chrono::steady_clock::now();
  dfs(sk, 0);
  double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  printf("%s: nodes=%lld hits=%lld found=%lld bestT=%lld bestF=%d (%.1fs)\n",
         timedOut ? "TIMEOUT" : "DONE", nodes, hits, found, bestTotal, bestF, el);
  return 0;
}
