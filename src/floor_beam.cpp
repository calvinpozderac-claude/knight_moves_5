// floor_beam.cpp: Wide state-deduplicated Beam Search with flexible dance-splice oracle,
// exact __int128 ceil+gt rule verification, and floor-first / merge-aware heuristics.
//
// Targets:
//   1. Push dance entry floor lo <= -12 (F >= 183 -> ~9,530-9,650+)
//   2. Beat 9,499 at F = 182 (higher R_pre, eliminate zero-rise sits, use unused visits)
//   3. Re-optimize the dance itself from move 95 (with pinned + free sinks)
//   4. Splice freewait[:15] (which frees visits on c2, d2, d1, e1!) into rules_9499
#include "eng.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

struct Mv { int16_t delta; uint8_t q; };
static int TYP[64][64];

// ---------------- exact ceil+gt check (same __int128 exact rationals as snrpa/rulelns) ----------------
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
    int p = s.pos, q = X[i].q;
    int t = TYP[p][q];
    if (t < 0) return false;
    if (q == H8 && i + 1 != m) return false;
    if (q != H8 && s.vis[q] >= 3) return false;
    if (X[i].delta > 0 && q != 63 - p && s.alt[q] == s.alt[p]) { fr[i] = 1; any = true; }
    long long T0 = s.T;
    apply_move(s, X[i].delta, q);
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

// ---------------- dance templates ----------------
struct TMv { uint8_t q; int8_t dz; int8_t fk; };
struct Tmpl {
  int start, k;
  vector<TMv> mv;
  vector<array<uint8_t, 64>> need;
};
static vector<Tmpl> TM;
static vector<int> TM_AT[64];

static int pinned_delta(const S& s, int q, int dz) {
  int p = s.pos, t = TYP[p][q];
  if (t < 0 || !legal_dz(t, dz)) return -1;
  if (q != H8 && s.vis[q] >= 3) return -1;
  int a = s.alt[p];
  if (s.alt[q] == a && q != 63 - p) return dz == 0 ? 0 : -1;
  int d = dz - (s.alt[q] - a);
  return d >= 0 ? d : -1;
}
static inline int tm_delta(const S& s, const TMv& m) {
  if (m.fk > 0) {
    int p = s.pos;
    if (TYP[p][m.q] != 0 || m.q == H8 || m.q == 63 - p || s.vis[m.q] >= 3 || s.alt[m.q] != s.alt[p]) return -1;
    return m.fk;
  }
  return pinned_delta(s, m.q, m.dz);
}

static bool replay_tmpl(S s, const Tmpl& tm, vector<Mv>& out, long long& Tfin, int& Ffin, bool flex = true) {
  const auto& mv = tm.mv;
  size_t i = 0;
  int inserted = 0;
  while (i < mv.size()) {
    int q = mv[i].q, dz = mv[i].dz;
    int d = tm_delta(s, mv[i]);
    if (d < 0) {
      if (flex && i + 2 < mv.size() && mv[i + 1].q == s.pos) { i += 2; continue; }
      return false;
    }
    int p = s.pos;
    out.push_back({(int16_t)d, (uint8_t)q});
    apply_move(s, d, q);
    i++;
    if (q == H8) {
      Tfin = s.T;
      int lo = s.alt[0];
      for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]);
      Ffin = -lo;
      return true;
    }
    if (flex && d >= 3 && mv[i - 1].fk == 0 && inserted < 12 && i < mv.size()) {
      const auto& nd = tm.need[i];
      if (s.vis[p] + nd[p] + 1 <= 3 && s.vis[q] + nd[q] + 1 <= 3 && p != H8) {
        S c = s;
        int d1 = pinned_delta(c, p, -dz);
        if (d1 >= 3) {
          Mv m1{(int16_t)d1, (uint8_t)p};
          apply_move(c, d1, p);
          int d2 = pinned_delta(c, q, dz);
          if (d2 >= 3) {
            apply_move(c, d2, q);
            if (tm_delta(c, mv[i]) >= 0) {
              out.push_back(m1);
              out.push_back({(int16_t)d2, (uint8_t)q});
              s = c;
              inserted++;
            }
          }
        }
      }
    }
  }
  return false;
}

static vector<vector<Mv>> read_tours(const char* fn) {
  vector<vector<Mv>> out;
  FILE* f = fopen(fn, "r");
  if (!f) { fprintf(stderr, "cannot open %s\n", fn); exit(1); }
  static char line[200000];
  while (fgets(line, sizeof line, f)) {
    vector<Mv> t;
    S s = start_state();
    char* p = line;
    int w;
    char sq[8];
    while ((p = strchr(p, '(')) && sscanf(p, "(%d, %2s)", &w, sq) == 2) {
      int q = (sq[0] - 'a') + 8 * (sq[1] - '1');
      int n = group_n(s, s.pos);
      int d = w / max(1, n);
      t.push_back({(int16_t)d, (uint8_t)q});
      apply_move(s, d, q);
      p++;
    }
    if (t.size() > 1 && t.back().q == H8) out.push_back(std::move(t));
  }
  fclose(f);
  return out;
}

static string tour_text(const vector<Mv>& seq) {
  string out;
  S s = start_state();
  char buf[64];
  for (size_t i = 0; i < seq.size(); i++) {
    int w = apply_move(s, seq[i].delta, seq[i].q);
    snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(seq[i].q).c_str());
    out += buf;
  }
  return out;
}

static void add_template(const vector<Mv>& tour, int k) {
  if (k < 0 || k >= (int)tour.size() - 4) return;
  S t = start_state();
  Tmpl tm;
  tm.k = k;
  for (int i = 0; i < (int)tour.size(); i++) {
    if (i == k) tm.start = t.pos;
    int p = t.pos, q = tour[i].q;
    int fk = (tour[i].delta > 0 && q != 63 - p && t.alt[q] == t.alt[p]) ? tour[i].delta : 0;
    apply_move(t, tour[i].delta, q);
    if (i >= k) tm.mv.push_back({(uint8_t)q, (int8_t)(t.alt[q] - t.alt[p]), (int8_t)fk});
  }
  tm.need.assign(tm.mv.size() + 1, array<uint8_t, 64>{});
  for (int i = (int)tm.mv.size() - 1; i >= 0; i--) {
    tm.need[i] = tm.need[i + 1];
    if (tm.mv[i].q != H8) tm.need[i][tm.mv[i].q]++;
  }
  static set<string> seen;
  string key((const char*)&tm.start, sizeof(int));
  for (auto& m : tm.mv) { int v[3] = {m.q, m.dz, m.fk}; key.append((const char*)v, sizeof v); }
  if (!seen.insert(key).second) return;
  TM_AT[tm.start].push_back((int)TM.size());
  TM.push_back(std::move(tm));
}

// Idealized dance potential from state s (fast two-group leapfrog estimate)
static double dance_pot(const S& s, int& outLo, int& outGrp2) {
  int lo = s.alt[0];
  for (int i = 1; i < 64; i++) lo = min<int>(lo, s.alt[i]);
  outLo = lo;
  // Find best pair of altitudes (h, h+2) near lo that contains h8
  int ah = s.alt[H8];
  int best2 = 0, bestUp = ah;
  for (int up : {ah, ah + 2}) {
    int cnt = 0;
    for (int i = 0; i < 64; i++) if (s.alt[i] == up || s.alt[i] == up - 2) cnt++;
    if (cnt > best2) { best2 = cnt; bestUp = up; }
  }
  outGrp2 = best2;
  // Also count how many squares are in [lo, lo+2] and [lo, lo+4]
  int c0 = 0, c1 = 0, c2 = 0, c3 = 0, c4 = 0;
  for (int i = 0; i < 64; i++) {
    int d = s.alt[i] - lo;
    if (d == 0) c0++;
    else if (d == 1) c1++;
    else if (d == 2) c2++;
    else if (d == 3) c3++;
    else if (d == 4) c4++;
  }
  // Stranded height above lo+2
  int above = 0;
  for (int i = 0; i < 64; i++) if (s.alt[i] > lo + 2) above += s.alt[i] - (lo + 2);
  // Count remaining visits on left/top dance sitters
  return (double)s.T + 45.0 * (-lo) + 18.0 * best2 + 10.0 * (c0 + c2) - 4.0 * above;
}

static bool IS_DANCE[64];

struct Node {
  S s;
  int parent;
  Mv mv;
  double score;
};

int main(int argc, char** argv) {
  init_board();
  for (int p = 0; p < 64; p++) {
    for (int q = 0; q < 64; q++) TYP[p][q] = -1;
    for (int k = 0; k < NBN[p]; k++) TYP[p][NBQ[p][k]] = NBT[p][k];
  }

  string seedFile = "data/tours/rules_9499.txt";
  string donorFile = "runs/exp1/all_seeds.txt";
  string outDir = "runs/beam1";
  int anchor = 70;
  int plies = 32;
  int width = 40000;
  int freek = 4;
  int mode = 0; // 0=merge+floor, 1=heavy floor, 2=dance-only, 3=opening+climb
  bool spliceFW = false; // replace moves 0..17 with freewait_9947[:15]!
  double wFloor = 60.0, wDancePen = 75.0, wGrp = 14.0;
  int maxDvis = 7;

  for (int i = 1; i < argc; i++) {
    string a = argv[i];
    auto nx = [&]() { return string(argv[++i]); };
    if (a == "--seed") seedFile = nx();
    else if (a == "--donors") donorFile = nx();
    else if (a == "--out") outDir = nx();
    else if (a == "--anchor") anchor = stoi(nx());
    else if (a == "--plies") plies = stoi(nx());
    else if (a == "--width") width = stoi(nx());
    else if (a == "--free-k") freek = stoi(nx());
    else if (a == "--mode") mode = stoi(nx());
    else if (a == "--splice-fw") spliceFW = true;
    else if (a == "--w-floor") wFloor = stod(nx());
    else if (a == "--w-dpen") wDancePen = stod(nx());
    else if (a == "--w-grp") wGrp = stod(nx());
    else if (a == "--max-dvis") maxDvis = stoi(nx());
  }

  auto seeds = read_tours(seedFile.c_str());
  auto donors = read_tours(donorFile.c_str());
  vector<Mv> base = seeds[0];

  // Mark dance sitters of rules_9499 (moves 95..end)
  memset(IS_DANCE, 0, sizeof IS_DANCE);
  {
    auto r99 = read_tours("data/tours/rules_9499.txt")[0];
    S s = start_state();
    for (int i = 0; i < (int)r99.size(); i++) {
      if (i >= 95 && r99[i].delta > 0) IS_DANCE[s.pos] = true;
      apply_move(s, r99[i].delta, r99[i].q);
    }
  }

  // Load templates from all donors (every move from k=65..end-5)
  for (auto& d : donors) {
    int k0 = max(60, (int)d.size() - 105);
    for (int k = k0; k < (int)d.size() - 5; k++) add_template(d, k);
  }
  printf("Loaded %zu unique dance templates from %zu donor tours\n", TM.size(), donors.size());

  // Build prefix
  vector<Mv> prefix;
  if (spliceFW) {
    auto fw = read_tours("data/tours/freewait_9947.txt")[0];
    for (int i = 0; i < 15; i++) prefix.push_back(fw[i]);
    for (int i = 17; i < anchor && i < (int)base.size(); i++) prefix.push_back(base[i]);
  } else {
    for (int i = 0; i < anchor && i < (int)base.size(); i++) prefix.push_back(base[i]);
  }

  S s0 = start_state();
  for (auto& m : prefix) apply_move(s0, m.delta, m.q);
  int lo0 = s0.alt[0];
  for (int k = 1; k < 64; k++) lo0 = min<int>(lo0, s0.alt[k]);
  printf("Start prefix: %zu moves, pos=%s, T=%d, lo=%d (spliceFW=%d, mode=%d, width=%d, plies=%d, freek=%d)\n",
         prefix.size(), nm(s0.pos).c_str(), s0.T, lo0, (int)spliceFW, mode, width, plies, freek);

  // Beam layers stored for path reconstruction
  vector<vector<Node>> layers(plies + 1);
  layers[0].push_back({s0, -1, {0, 0}, 0.0});

  long long bestT = 0;
  int bestF = 0;
  map<int, long long> bestByF;
  long long checked = 0, oracleHits = 0;

  auto reconstruct = [&](int ply, int idx) {
    vector<Mv> seq = prefix;
    vector<Mv> rev;
    int p = ply, cur = idx;
    while (p > 0) {
      rev.push_back(layers[p][cur].mv);
      cur = layers[p][cur].parent;
      p--;
    }
    std::reverse(rev.begin(), rev.end());
    seq.insert(seq.end(), rev.begin(), rev.end());
    return seq;
  };

  auto save_tour = [&](const string& tag, long long T, int F, const vector<Mv>& full) {
    string fn = outDir + "/" + tag + ".txt";
    FILE* f = fopen(fn.c_str(), "w");
    if (f) {
      fprintf(f, "# %s: T=%lld F=%d moves=%zu\n%s\n", tag.c_str(), T, F, full.size(), tour_text(full).c_str());
      fclose(f);
    }
  };

  auto try_finish = [&](int ply, int idx, const vector<Mv>& tail, long long candT, int candF) {
    // Filter: only exact-check if it could set a new bestT, new bestF, or new best for its F (>= 181)!
    bool interesting = (candT > bestT) || (candF >= 182 && (!bestByF.count(candF) || candT > bestByF[candF])) ||
                       (candF > bestF);
    if (!interesting) return;
    vector<Mv> full = reconstruct(ply, idx);
    full.insert(full.end(), tail.begin(), tail.end());
    int F = 0;
    long long T = 0;
    checked++;
    if (!rule_ok_full(full, &F, &T)) return;
    bool beatT = T > bestT;
    bool beatF = F > bestF;
    bool beatAtF = !bestByF.count(F) || T > bestByF[F];
    if (beatT) bestT = T;
    if (beatF) bestF = F;
    if (beatAtF) bestByF[F] = T;
    if (beatT || beatF || (F >= 182 && beatAtF)) {
      printf("  [ply %2d] FOUND valid! T=%lld F=%d moves=%zu (bestT=%lld bestF=%d)%s\n",
             ply, T, F, full.size(), bestT, bestF, T > 9499 ? " *** NEW RECORD > 9499 ***" : "");
      fflush(stdout);
      if (T > 9499) save_tour("RECORD_" + to_string(T) + "_F" + to_string(F), T, F, full);
      if (F >= 182 && beatAtF) save_tour("best_F" + to_string(F) + "_T" + to_string(T), T, F, full);
    }
  };

  vector<pair<int, int>> mv;
  vector<Mv> tail;

  for (int ply = 0; ply < plies; ply++) {
    const auto& curLayer = layers[ply];
    if (curLayer.empty()) break;

    // 1. Run dance oracle & direct h8 finish check on current layer
    if (mode != 2) {
      for (int idx = 0; idx < (int)curLayer.size(); idx++) {
        const S& s = curLayer[idx].s;
        if (ply > 0 && !TM_AT[s.pos].empty()) {
          for (int tid : TM_AT[s.pos]) {
            if (tm_delta(s, TM[tid].mv[0]) < 0) continue;
            tail.clear();
            long long Tfin = 0;
            int Ffin = 0;
            if (replay_tmpl(s, TM[tid], tail, Tfin, Ffin, true)) {
              oracleHits++;
              try_finish(ply, idx, tail, Tfin, Ffin);
            }
          }
        }
      }
    }

    // 2. Expand current layer into next layer with state deduplication
    unordered_map<uint64_t, int> seen;
    seen.reserve(min((size_t)width * 8, (size_t)2000000));
    vector<Node> nextLayer;
    nextLayer.reserve(min((size_t)width * 4, (size_t)1000000));

    for (int idx = 0; idx < (int)curLayer.size(); idx++) {
      const S& s = curLayer[idx].s;
      int curLo = s.alt[0];
      for (int k = 1; k < 64; k++) curLo = min<int>(curLo, s.alt[k]);
      pinned_moves(s, 3, true, mv);
      // Add free sinks (1..freek), strictly forbidding pit sinks (a - u < curLo - 2)
      if (freek > 0) {
        int p = s.pos, a = s.alt[p];
        for (int k = 0; k < NBN[p]; k++) {
          int q = NBQ[p][k];
          if (NBT[p][k] != 0 || q == H8 || q == 63 - p || s.vis[q] >= 3 || s.alt[q] != a) continue;
          for (int u = 1; u <= freek; u++) {
            if (a - u < curLo - 2) break;  // sinking below curLo - 2 creates a pit -> always violates ceil!
            mv.push_back({u, q});
          }
        }
      }
      for (auto& [d, q] : mv) {
        S ns = s;
        apply_move(ns, d, q);
        if (q == H8) {
          int lo = ns.alt[0];
          for (int k = 1; k < 64; k++) lo = min<int>(lo, ns.alt[k]);
          tail.clear();
          tail.push_back({(int16_t)d, (uint8_t)H8});
          try_finish(ply, idx, tail, ns.T, -lo);
          continue;
        }

        // Heuristic score
        int lo = ns.alt[0], hi = ns.alt[0];
        for (int k = 1; k < 64; k++) {
          if (ns.alt[k] < lo) lo = ns.alt[k];
          if (ns.alt[k] > hi) hi = ns.alt[k];
        }
        // Count dance visits spent
        int dvis = 0;
        if (mode != 2) {
          for (int k = 0; k < 64; k++) if (IS_DANCE[k]) dvis += ns.vis[k];
          if (dvis > maxDvis) continue;
        }

        double sc = 0.0;
        if (mode == 2) {
          // Dance mode: score by T + floor + remaining big-group potential
          int ah = ns.alt[H8];
          int gA = 0, gB = 0;
          for (int k = 0; k < 64; k++) {
            if (ns.alt[k] == lo) gA++;
            else if (ns.alt[k] == lo + 2) gB++;
          }
          if (ah > lo + 4) continue;
          sc = (double)ns.T + wFloor * (-lo) + 40.0 * (gA + gB);
        } else {
          int inLo0 = 0, inLo2 = 0, above = 0, spanPen = 0;
          for (int k = 0; k < 64; k++) {
            int diff = ns.alt[k] - lo;
            if (diff == 0) inLo0++;
            else if (diff == 2) inLo2++;
            if (diff > 2) above += diff - 2;
            if (diff > 4) spanPen += (diff - 4) * 5;
          }
          int ah = ns.alt[H8];
          // Strong penalty if h8 drifted far above lo+2 in late merge
          int h8pen = max(0, ah - (lo + 2)) * 40;
          // Penalty if knight itself is stuck far below or above
          int kpen = max(0, ns.alt[ns.pos] - (lo + 4)) * 10;
          // Exact total mass lowered: T + 64*(-lo) is roughly 2*T_prefix, so balance with stranded height `above`!
          // Notice: T_prefix - above = 421 + 64*(-lo) + R_pre - Psi_lo2!
          // Better yet: estimate exact dance entry value = T - 22*(64 - inLo0 - inLo2) - 4*above + wFloor*(-lo)
          if (mode == 0) {
            sc = (double)ns.T + wFloor * (-lo) + wGrp * (inLo0 + inLo2) - 8.0 * above - spanPen - wDancePen * dvis - h8pen - kpen;
          } else if (mode == 1) {
            // Floor-first: reward deeper lo while keeping BOTH groups balanced and un-stranded
            int bal = min(inLo0, inLo2);
            sc = (double)ns.T + wFloor * (-lo) + wGrp * (inLo0 + inLo2) + 8.0 * bal - 10.0 * above - spanPen - wDancePen * dvis - h8pen * 2;
          } else {
            // Mode 3: opening/climb - reward h8 proximity + big group around h8 + low lo
            int h8g = 0;
            for (int k = 0; k < 64; k++) if (abs(ns.alt[k] - ah) <= 2) h8g++;
            sc = (double)ns.T + wFloor * (-lo) + 12.0 * h8g - 20.0 * abs(ns.alt[ns.pos] - ah) - wDancePen * dvis;
          }
        }

        uint64_t h = hashS(ns, true);
        auto it = seen.find(h);
        if (it != seen.end()) {
          Node& old = nextLayer[it->second];
          if (ns.T > old.s.T || (ns.T == old.s.T && sc > old.score)) {
            old = {ns, idx, {(int16_t)d, (uint8_t)q}, sc};
          }
        } else {
          seen[h] = (int)nextLayer.size();
          nextLayer.push_back({ns, idx, {(int16_t)d, (uint8_t)q}, sc});
        }
      }
    }

    if ((int)nextLayer.size() > width) {
      std::nth_element(nextLayer.begin(), nextLayer.begin() + width, nextLayer.end(),
                       [](const Node& a, const Node& b) { return a.score > b.score; });
      nextLayer.resize(width);
    }
    int minLo = 999, maxT = 0;
    for (auto& n : nextLayer) {
      int lo = n.s.alt[0];
      for (int k = 1; k < 64; k++) lo = min<int>(lo, n.s.alt[k]);
      minLo = min(minLo, lo);
      maxT = max(maxT, n.s.T);
    }
    printf("ply %2d: beam=%zu minLo=%d maxT=%d oracleHits=%lld bestT=%lld bestF=%d\n",
           ply + 1, nextLayer.size(), minLo, maxT, oracleHits, bestT, bestF);
    fflush(stdout);
    layers[ply + 1] = std::move(nextLayer);
  }

  printf("DONE: bestT=%lld bestF=%d checked=%lld\n", bestT, bestF, checked);
  for (auto& [F, T] : bestByF) printf("  F=%d -> best T=%lld\n", F, T);
  return 0;
}
