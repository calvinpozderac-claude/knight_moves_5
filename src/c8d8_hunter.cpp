// c8d8_hunter.cpp: Targeted prefix/merge searcher for the chessboard-flipped (c8=B, d8=A) dance
// (and also the standard rules_9499 dance + other top-row flips), worth ~9,577 (F=184)!
// Uses BOTH wide beam search (state-deduplicated, scored for flipping c8->B and d8->A while
// merging into two groups 2 apart) AND exact __int128 ceil+gt verification!
#include "eng.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <vector>

struct Mv { int16_t d; uint8_t q; bool fr; };
struct TM { uint8_t q; int8_t dz; };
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
    LL a = alt[pos]; int O = 63 - pos;
    LL num = (j == i) ? tn : W[j], den = (j == i) ? td : 1;
    if (num > 0) {
      bool rise = alt[O] != a; int n = 0;
      for (int k = 0; k < 64; k++) if (alt[k] == a && k != O) n++;
      LL need = den * n, g = gcdL(num * D, need), f = need / g;
      if (f > 1) {
        if (D > ((LL)1 << 90) / f) return -1;
        D *= f; for (int k = 0; k < 64; k++) alt[k] *= f; a = alt[pos];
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
  vector<S> st(m + 1); vector<int> W(m); vector<char> fr(m, 0); bool any = false;
  S s = start_state(); st[0] = s;
  for (size_t i = 0; i < m; i++) {
    int p = s.pos, q = X[i].q, t = TYP[p][q];
    if (t < 0 || (q == H8 && i + 1 != m) || (q != H8 && s.vis[q] >= 3)) return false;
    if (X[i].d > 0 && q != 63 - p && s.alt[q] == s.alt[p]) { fr[i] = 1; any = true; }
    long long T0 = s.T; apply_move(s, X[i].d, q);
    if (!legal_dz(t, s.alt[q] - s.alt[p])) return false;
    W[i] = (int)(s.T - T0); st[i + 1] = s;
  }
  if (s.pos != H8) return false;
  if (outT) *outT = s.T;
  if (outF) { int lo = s.alt[0]; for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]); *outF = -lo; }
  if (!any) return true;
  for (size_t i = 0; i < m; i++) {
    if (!fr[i]) continue;
    long long t = W[i];
    if (probe_mv(X, W, st, (int)i, 997 * t + 997LL * 100000 + 1, 997) != 1 ||
        probe_mv(X, W, st, (int)i, 7 * t + 7LL * 1000000 + 3, 7) != 1) return false;
  }
  return true;
}

static int sqi(const char* s) { return (s[0] - 'a') + 8 * (s[1] - '1'); }

static vector<Mv> load_tour(const char* f) {
  std::ifstream in(f); string l, line;
  while (getline(in, l)) { if (!l.empty() && l[0] == '#') continue; if (l.find('(') != string::npos) { line = l; break; } }
  vector<Mv> out; S s = start_state(); size_t k = 0;
  while ((k = line.find('(', k)) != string::npos) {
    int w; char sq[3]; if (sscanf(line.c_str() + k, "(%d, %2s)", &w, sq) != 2) break; k++;
    int q = sqi(sq), p = s.pos, n = group_n(s, p), d = w ? w / n : 0;
    bool fr = (d > 0 && q != 63 - p && s.alt[q] == s.alt[p]);
    out.push_back({(int16_t)d, (uint8_t)q, fr}); apply_move(s, d, q);
  }
  return out;
}

static string tour_text(const vector<Mv>& X) {
  string out; S s = start_state(); char buf[32];
  for (size_t i = 0; i < X.size(); i++) {
    int w = apply_move(s, X[i].d, X[i].q);
    snprintf(buf, sizeof buf, "%s(%d, %s)", i ? ", " : "", w, nm(X[i].q).c_str()); out += buf;
  }
  return out;
}

static vector<vector<TM>> TAILS;
static vector<int> TAIL_START;
static vector<string> TAIL_NAME;

static bool replay_tail(const S& s0, int tid, vector<Mv>& out, long long& Tfin, int& Ffin) {
  const auto& tail = TAILS[tid];
  S s = s0; out.clear();
  for (auto& tm : tail) {
    int p = s.pos, q = tm.q, t = TYP[p][q];
    if (t < 0 || !legal_dz(t, tm.dz) || (q != H8 && s.vis[q] >= 3)) return false;
    int a = s.alt[p], d = 0;
    if (s.alt[q] == a && q != 63 - p) { if (tm.dz != 0) return false; d = 0; }
    else { d = tm.dz - (s.alt[q] - a); if (d < 0) return false; }
    apply_move(s, d, q);
    out.push_back({(int16_t)d, (uint8_t)q, false});
  }
  if (s.pos != H8) return false;
  Tfin = s.T;
  int lo = s.alt[0]; for (int k = 1; k < 64; k++) lo = min<int>(lo, s.alt[k]);
  Ffin = -lo;
  return true;
}

struct Node { S s; int parent; Mv mv; double sc; };

int main(int argc, char** argv) {
  init_board();
  for (int i = 0; i < 64; i++) {
    for (int j = 0; j < 64; j++) TYP[i][j] = -1;
    for (int k = 0; k < NBN[i]; k++) TYP[i][NBQ[i][k]] = NBT[i][k];
  }
  int anchor = 62;
  int width = 50000;
  int plies = 38;
  int freek = 3;
  bool spliceFW = false;
  string outDir = "runs/c8d8";
  string seedFile = "runs/exp1/rules_9499.txt";
  string prefixFile = "";
  bool stdMode = false;
  int cutAt = 95;
  for (int i = 1; i < argc; i++) {
    string a = argv[i]; auto nx = [&]() { return string(argv[++i]); };
    if (a == "--anchor") anchor = stoi(nx());
    else if (a == "--width") width = stoi(nx());
    else if (a == "--plies") plies = stoi(nx());
    else if (a == "--free-k") freek = stoi(nx());
    else if (a == "--splice-fw") spliceFW = true;
    else if (a == "--std") stdMode = true;
    else if (a == "--prefix-file") prefixFile = nx();
    else if (a == "--out") outDir = nx();
    else if (a == "--seed") seedFile = nx();
    else if (a == "--cut") cutAt = stoi(nx());
  }

  auto base = load_tour(seedFile.c_str());
  // Build target state at cutAt (95 for rules_9499, 93 for rules_9499_181)
  S tgt = start_state();
  for (int i = 0; i < cutAt; i++) apply_move(tgt, base[i].d, base[i].q);
  int tgtA = tgt.alt[tgt.pos];  // -9 (Group A)
  int tgtB = tgtA - 2;          // -11 (Group B)

  // Compute remaining visits needed by the dance (moves cutAt..end)
  int dv[64] = {0};
  for (size_t i = cutAt; i < base.size(); i++) if (base[i].q != H8) dv[base[i].q]++;
  int cap[64];
  for (int i = 0; i < 64; i++) cap[i] = 3 - dv[i];
  cap[H8] = 0;

  // Build Tail 0: standard rules_9499 dance from cutAt (starts at a2)
  {
    vector<TM> tl; S s = tgt;
    for (size_t i = cutAt; i < base.size(); i++) {
      int p = s.pos, q = base[i].q; apply_move(s, base[i].d, q);
      tl.push_back({(uint8_t)q, (int8_t)(s.alt[q] - s.alt[p])});
    }
    TAILS.push_back(tl); TAIL_START.push_back(tgt.pos); TAIL_NAME.push_back("std");
  }
  // Build Tail 1: CHESSBOARD-FLIPPED (c8=B, d8=A) dance!! (+78 min -> ~9,577!)
  {
    vector<TM> tl; S s = tgt;
    // Keep moves cutAt .. base.size()-18 (up to landing on b8, 71 moves!)
    int splitIdx = (int)base.size() - 17;
    for (int i = cutAt; i < splitIdx; i++) {
      int p = s.pos, q = base[i].q; apply_move(s, base[i].d, q);
      tl.push_back({(uint8_t)q, (int8_t)(s.alt[q] - s.alt[p])});
    }
    // Replace ending from b8 with chessboard c8=B, d8=A sequence!
    const char* endSeq[] = {"c8","d8","c8","d8","c8","d8","e8","e7","e8","e7","e8","e7","f7","f8","g8","f8","h8"};
    for (int i = 0; i < 17; i++) {
      tl.push_back({(uint8_t)sqi(endSeq[i]), (int8_t)(i == 16 ? 1 : 2)});
    }
    TAILS.push_back(tl); TAIL_START.push_back(tgt.pos); TAIL_NAME.push_back("c8B_d8A");
  }
  // Build Tail 2: c8=B, d8=A AND h8=A (g8->h8 dz=+2 instead of f8->h8!)
  {
    vector<TM> tl = TAILS[1];
    tl.pop_back(); // remove f8->h8
    tl.pop_back(); // remove g8->f8
    tl.push_back({(uint8_t)H8, 2}); // g8(B) -> h8(A) dz=+2!
    TAILS.push_back(tl); TAIL_START.push_back(tgt.pos); TAIL_NAME.push_back("c8B_d8A_h8A");
  }

  // Desired target relative group: Group A = 1, Group B = 0
  int wantGrp[64];
  for (int i = 0; i < 64; i++) wantGrp[i] = (tgt.alt[i] == tgtA) ? 1 : 0;
  int C8 = sqi("c8"), D8 = sqi("d8");
  if (!stdMode) {
    wantGrp[C8] = 0; // WANT c8 in Group B!
    wantGrp[D8] = 1; // WANT d8 in Group A!
  } else {
    wantGrp[C8] = 1; // WANT c8 in Group A (standard dance)!
    wantGrp[D8] = 0; // WANT d8 in Group B!
  }

  // Build prefix
  vector<Mv> prefix;
  S s0 = start_state();
  if (!prefixFile.empty()) {
    auto pf = load_tour(prefixFile.c_str());
    for (auto& m : pf) { prefix.push_back(m); apply_move(s0, m.d, m.q); }
  } else if (spliceFW) {
    auto fw = load_tour("data/tours/freewait_9947.txt");
    for (int i = 0; i < 15; i++) { prefix.push_back(fw[i]); apply_move(s0, fw[i].d, fw[i].q); }
    for (int i = 17; i < anchor; i++) { prefix.push_back(base[i]); apply_move(s0, base[i].d, base[i].q); }
  } else {
    for (int i = 0; i < anchor; i++) { prefix.push_back(base[i]); apply_move(s0, base[i].d, base[i].q); }
  }
  printf("c8d8_hunter: prefLen=%zu (%s, T=%d, h8=%d) std=%d width=%d plies=%d freek=%d\n",
         prefix.size(), nm(s0.pos).c_str(), s0.T, s0.alt[H8], (int)stdMode, width, plies, freek);
  fflush(stdout);

  vector<vector<Node>> layers(plies + 1);
  layers[0].push_back({s0, -1, {0, 0, false}, 0.0});

  auto reconstruct = [&](int ply, int idx) {
    vector<Mv> seq = prefix; vector<Mv> rev;
    int p = ply, cur = idx;
    while (p > 0) { rev.push_back(layers[p][cur].mv); cur = layers[p][cur].parent; p--; }
    std::reverse(rev.begin(), rev.end());
    seq.insert(seq.end(), rev.begin(), rev.end());
    return seq;
  };

  // Mark which squares are actually visited/needed in the dance (31 sitters + e4 + h8)
  bool needInDance[64] = {false};
  needInDance[tgt.pos] = true;
  for (auto& tm : TAILS[1]) needInDance[tm.q] = true;

  long long bestT = 9499;
  long long bestFlipT = 7000;
  int bestF = 182;
  long long checked = 0;
  vector<pair<int, int>> mv;
  vector<Mv> tailBuf;

  for (int ply = 0; ply < plies; ply++) {
    const auto& cur = layers[ply];
    if (cur.empty()) break;

    // Check splice at a2 for all tails!
    for (int idx = 0; idx < (int)cur.size(); idx++) {
      const S& s = cur[idx].s;
      if (s.pos != tgt.pos) continue;
      for (int tid = 0; tid < (int)TAILS.size(); tid++) {
        long long Tfin = 0; int Ffin = 0;
        if (!replay_tail(s, tid, tailBuf, Tfin, Ffin)) continue;
        bool wantCheck = (Tfin > bestT) || (Ffin > bestF) || (tid >= 1 && Tfin > bestFlipT);
        if (!wantCheck) continue;
        vector<Mv> full = reconstruct(ply, idx);
        full.insert(full.end(), tailBuf.begin(), tailBuf.end());
        checked++;
        int Fv = 0; long long Tv = 0;
        if (rule_ok_full(full, &Fv, &Tv)) {
          if (tid >= 1 && Tv > bestFlipT) {
            bestFlipT = Tv;
            printf("  *** VALID FLIPPED [%s] ply=%d T=%lld F=%d moves=%zu ***\n",
                   TAIL_NAME[tid].c_str(), ply, Tv, Fv, full.size());
            fflush(stdout);
            string fn = outDir + "/FLIP_" + TAIL_NAME[tid] + "_T" + to_string(Tv) + "_F" + to_string(Fv) + ".txt";
            FILE* f = fopen(fn.c_str(), "w");
            if (f) { fprintf(f, "%lld\n%s\n", Tv, tour_text(full).c_str()); fclose(f); }
          }
          if (Tv > bestT || Fv > bestF) {
            if (Tv > bestT) bestT = Tv;
            if (Fv > bestF) bestF = Fv;
            printf("  *** RECORD HIT [%s] ply=%d T=%lld F=%d moves=%zu ***\n",
                   TAIL_NAME[tid].c_str(), ply, Tv, Fv, full.size());
            fflush(stdout);
            string fn = outDir + "/REC_" + TAIL_NAME[tid] + "_T" + to_string(Tv) + "_F" + to_string(Fv) + ".txt";
            FILE* f = fopen(fn.c_str(), "w");
            if (f) { fprintf(f, "%lld\n%s\n", Tv, tour_text(full).c_str()); fclose(f); }
          }
        }
      }
    }

    unordered_map<uint64_t, int> seen;
    seen.reserve(min((size_t)width * 8, (size_t)2000000));
    vector<Node> nxt;
    nxt.reserve(min((size_t)width * 4, (size_t)1000000));

    for (int idx = 0; idx < (int)cur.size(); idx++) {
      const S& s = cur[idx].s;
      int curLo = s.alt[0]; for (int k = 1; k < 64; k++) curLo = min<int>(curLo, s.alt[k]);
      pinned_moves(s, 5, false, mv);
      int p = s.pos, a = s.alt[p];
      if (freek > 0) {
        for (int k = 0; k < NBN[p]; k++) {
          int q = NBQ[p][k];
          if (NBT[p][k] != 0 || q == H8 || q == 63 - p || s.vis[q] + 1 > cap[q] || s.alt[q] != a) continue;
          for (int u = 1; u <= freek; u++) {
            if (a - u < curLo - 2) break;
            mv.push_back({-u, q});
          }
        }
      }
      for (auto& [dl, q] : mv) {
        if (q == H8 || s.vis[q] + 1 > cap[q]) continue;
        int d = abs(dl);
        S ns = s; apply_move(ns, d, q);

        int ah = ns.alt[H8];
        if (ah < -14) continue;
        static const int D7 = 3 + 8 * 6;
        int sumHiB = 0, sumHiA = 0;
        if (ah <= -4) {
          int maxUsable = -100;
          for (int k = 0; k < 64; k++) if (ns.vis[k] < cap[k] || k == ns.pos) maxUsable = max<int>(maxUsable, ns.alt[k]);
          bool dead = false;
          int maxA = ah + 7;
          for (int k = 0; k < 64; k++) {
            if (!needInDance[k]) continue;
            int ak = ns.alt[k];
            if (ak < ah - 2) { dead = true; break; }
            if (cap[k] == 0 && ak > maxUsable && ak > ah + 2) { dead = true; break; } // ZERO-ORPHAN!
            if (!wantGrp[k]) {
              int limB = (k == D7 || k == C8 || k == D8) ? (ah + 1) : ah;
              if (ak > limB) { dead = true; break; }
              if (ak > ah) sumHiB += (ak - ah);
            } else {
              if (ak == ah && ns.vis[63 - k] >= 3 && ns.pos != 63 - k) { dead = true; break; } // NO-LOCK INVARIANT!
              if (ak > maxA) { dead = true; break; }
              if (ak > ah + 3) sumHiA += (ak - (ah + 3));
            }
          }
          if (dead) continue;
        }

        // Pick best gap in {1, 2} ONLY (both gap=1 and gap=2 at ah<=-10 work!)
        int matchDance = -1, matchOther = 0, distDance = 1000, distOther = 1000, bestGap = 2;
        for (int gap = 1; gap <= 2; gap++) {
          int md = 0, mo = 0, dd = 0, do_ = 0;
          for (int k = 0; k < 64; k++) {
            int wantAlt = wantGrp[k] ? (ah + gap) : ah;
            int diff = ns.alt[k] - wantAlt;
            if (needInDance[k]) {
              if (diff == 0) md++;
              else dd += abs(diff) + (diff < 0 ? 3 * (-diff) : 0);
            } else {
              if (diff == 0) mo++;
              else do_ += abs(diff);
            }
          }
          int gTie = (ah <= -10) ? 0 : (gap == 2 ? 25 : 0);
          int bgTie = (ah <= -10) ? 0 : (bestGap == 2 ? 25 : 0);
          if (md * 100 - dd * 35 + gTie > matchDance * 100 - distDance * 35 + bgTie) {
            matchDance = md; matchOther = mo; distDance = dd; distOther = do_; bestGap = gap;
          }
        }
        int hiSq = stdMode ? C8 : D8;
        int loSq = stdMode ? D8 : C8;
        int flipBonus = (ns.alt[hiSq] > ns.alt[loSq]) ? 260 : (ns.alt[hiSq] == ns.alt[loSq] ? 40 : -180);
        if (ns.alt[hiSq] == ah + bestGap && ns.alt[loSq] == ah) flipBonus += 340;
        int RISERS[6] = {0+8*6, 1+8*4, 1+8*2, 5+8*7, 2+8*6, hiSq};
        int raised = 0;
        for (int r : RISERS) if (ns.alt[r] >= ah + bestGap) raised += 2; else if (ns.alt[r] >= ah + 1) raised += 1;
        int totVis = 0; for (int k = 0; k < 64; k++) totVis += ns.vis[k];
        int atA2 = (ns.pos == tgt.pos && matchDance >= 30) ? 400 : 0;
        int nearWin = (matchDance == 33 ? 900 : (matchDance == 32 ? 400 : (matchDance == 31 ? 150 : 0)));
        int bridgeOk = (ns.vis[2] <= 2 && ns.alt[2] > ah) ? 120 : 0;
        double sc = (double)ns.T * 0.12 + 130.0 * matchDance + 16.0 * matchOther - 45.0 * distDance - 5.0 * distOther
                  - 180.0 * sumHiB - 60.0 * sumHiA + flipBonus + 35.0 * raised + (ah > -10 && bestGap == 2 ? 45.0 : 0.0)
                  - 3.0 * totVis + atA2 + nearWin + bridgeOk;

        // Clean 6-square bottleneck visit hash (c1=2, d1=3, e1=4, f1=5, e2=12, f2=13)
        uint64_t vh = (uint64_t)ns.vis[2] | ((uint64_t)ns.vis[3] << 2) | ((uint64_t)ns.vis[4] << 4)
                    | ((uint64_t)ns.vis[5] << 6) | ((uint64_t)ns.vis[12] << 8) | ((uint64_t)ns.vis[13] << 10);
        uint64_t h = hashS(ns, false) ^ (vh * 0x9e3779b97f4a7c15ULL);
        auto it = seen.find(h);
        if (it != seen.end()) {
          int oldVis = 0; for (int k = 0; k < 64; k++) oldVis += nxt[it->second].s.vis[k];
          if (totVis < oldVis || (totVis == oldVis && ns.T > nxt[it->second].s.T))
            nxt[it->second] = {ns, idx, {(int16_t)d, (uint8_t)q, dl < 0}, sc};
        } else {
          seen[h] = (int)nxt.size();
          nxt.push_back({ns, idx, {(int16_t)d, (uint8_t)q, dl < 0}, sc});
        }
      }
    }

    // Stratify across deep merge ah buckets:
    // 0: >=-6, 1: -7, 2: -8, 3: -9, 4: -10, 5: -11, 6: -12, 7: -13..-14
    constexpr int NB = 8;
    vector<vector<Node>> buckets(NB);
    for (auto& nd : nxt) {
      int ah = nd.s.alt[H8];
      int b = (ah >= -6) ? 0 : (ah == -7) ? 1 : (ah == -8) ? 2 : (ah == -9) ? 3 :
              (ah == -10) ? 4 : (ah == -11) ? 5 : (ah == -12) ? 6 : 7;
      buckets[b].push_back(nd);
    }
    int perB[NB] = {
      max(8000, width / 8),  // >=-6
      max(10000, width / 6), // -7
      max(12000, width / 5), // -8
      max(15000, width / 4), // -9
      max(20000, width / 3), // -10 (9513)
      max(30000, width / 2), // -11 (9580!)
      max(40000, width / 2), // -12 (9645+! F=185!)
      max(15000, width / 4)  // -13..-14 (9710+! F=186!)
    };
    nxt.clear();
    for (int b = 0; b < NB; b++) {
      auto& bk = buckets[b];
      if ((int)bk.size() > perB[b]) {
        std::nth_element(bk.begin(), bk.begin() + perB[b], bk.end(),
                         [](const Node& u, const Node& v) { return u.sc > v.sc; });
        bk.resize(perB[b]);
      }
      for (auto& nd : bk) nxt.push_back(nd);
    }

    int bestD = 0, bestIdx = -1, bestG = 2, nFlipped = 0, nAtA2 = 0;
    int bestD11 = 0, bestIdx11 = -1, bestG11 = 2;
    int bestD12 = 0, bestIdx12 = -1, bestG12 = 2;
    for (int j = 0; j < (int)nxt.size(); j++) {
      const S& ns = nxt[j].s;
      int ah = ns.alt[H8], md = 0, mg = 2;
      for (int gap = 1; gap <= 2; gap++) {
        int c = 0;
        for (int k = 0; k < 64; k++) if (needInDance[k] && ns.alt[k] == (wantGrp[k] ? ah + gap : ah)) c++;
        if (c > md) { md = c; mg = gap; }
      }
      if (md > bestD) { bestD = md; bestIdx = j; bestG = mg; }
      if (ah == -11 && md > bestD11) { bestD11 = md; bestIdx11 = j; bestG11 = mg; }
      if (ah <= -12 && md > bestD12) { bestD12 = md; bestIdx12 = j; bestG12 = mg; }
      if (ns.alt[D8] > ns.alt[C8]) nFlipped++;
      if (ns.pos == tgt.pos) nAtA2++;
    }
    auto fmtMiss = [&](int j, int bg) {
      string s;
      if (j < 0) return s;
      const S& ns = nxt[j].s; int ah = ns.alt[H8];
      for (int k = 0; k < 64; k++) if (needInDance[k] && ns.alt[k] != (wantGrp[k] ? ah + bg : ah)) {
        s += " " + nm(k) + "(" + to_string(ns.alt[k] - (wantGrp[k] ? ah + bg : ah)) + ")";
      }
      s += " @" + nm(ns.pos) + "(ah=" + to_string(ah) + ",g=" + to_string(bg) + ")";
      return s;
    };
    string miss;
    if (bestIdx12 >= 0 && bestD12 >= 29) miss = " |12:" + fmtMiss(bestIdx12, bestG12);
    else if (bestIdx11 >= 0 && bestD11 >= 30) miss = " |11:" + fmtMiss(bestIdx11, bestG11);
    else if (bestIdx >= 0 && bestD >= 30) miss = " |all:" + fmtMiss(bestIdx, bestG);
    printf("ply %2d: beam=%zu bestD=%d/33(ah11:%d ah12:%d) flip=%d atA2=%d bestFlip=%lld bestT=%lld bestF=%d%s\n",
           ply + 1, nxt.size(), bestD, bestD11, bestD12, nFlipped, nAtA2, bestFlipT, bestT, bestF, miss.c_str());
    fflush(stdout);
    layers[ply + 1] = std::move(nxt);
  }
  printf("DONE: bestFlipT=%lld bestT=%lld bestF=%d checked=%lld\n", bestFlipT, bestT, bestF, checked);
  return 0;
}
