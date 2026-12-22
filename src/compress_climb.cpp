// compress_climb.cpp: Fast C++ beam compressor from h8=+6..+8 down to h8=-4..-8
// Enforces the NO-LOCK invariant (never lets a Group-A dance square with vis[opp]==3
// fall to <= h8) and maximizes remaining sink/raise visit budget for c8d8_hunter.
#include "eng.h"
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

struct Mv { int16_t d; uint8_t q; bool fr; };
struct Node { S s; int parent; Mv mv; double sc; };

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

int main(int argc, char** argv) {
  init_board();
  string prefixFile = "runs/super30_fw_a2.txt";
  string seedFile = "runs/exp1/rules_9499.txt";
  string outPrefix = "runs/nl30fw";
  int width = 40000;
  int plies = 26;
  int freek = 4;
  bool stdMode = false;
  for (int i = 1; i < argc; i++) {
    string a = argv[i]; auto nx = [&]() { return string(argv[++i]); };
    if (a == "--prefix-file") prefixFile = nx();
    else if (a == "--out") outPrefix = nx();
    else if (a == "--width") width = stoi(nx());
    else if (a == "--plies") plies = stoi(nx());
    else if (a == "--free-k") freek = stoi(nx());
    else if (a == "--std") stdMode = true;
  }

  auto base = load_tour(seedFile.c_str());
  S tgt = start_state();
  for (int i = 0; i < 95; i++) apply_move(tgt, base[i].d, base[i].q);
  int tgtA = tgt.alt[tgt.pos]; // -9

  int dv[64] = {0};
  bool needInDance[64] = {false};
  needInDance[tgt.pos] = true;
  for (size_t i = 95; i < base.size(); i++) {
    needInDance[base[i].q] = true;
    if (base[i].q != H8) dv[base[i].q]++;
  }
  int cap[64];
  for (int i = 0; i < 64; i++) cap[i] = 3 - dv[i];
  cap[H8] = 0;

  int wantGrp[64];
  for (int i = 0; i < 64; i++) wantGrp[i] = (tgt.alt[i] == tgtA) ? 1 : 0;
  int C8 = sqi("c8"), D8 = sqi("d8"), D7 = sqi("d7");
  if (!stdMode) { wantGrp[C8] = 0; wantGrp[D8] = 1; }
  else { wantGrp[C8] = 1; wantGrp[D8] = 0; }

  auto pref = load_tour(prefixFile.c_str());
  S s0 = start_state();
  for (auto& m : pref) apply_move(s0, m.d, m.q);
  printf("compress_climb: pref=%s len=%zu @%s h8=%d std=%d width=%d plies=%d\n",
         prefixFile.c_str(), pref.size(), nm(s0.pos).c_str(), s0.alt[H8], (int)stdMode, width, plies);
  fflush(stdout);

  const int KEY_SQ[] = {
    sqi("c1"), sqi("d1"), sqi("e1"), sqi("f1"), sqi("g1"), sqi("h1"),
    sqi("c2"), sqi("d2"), sqi("e2"), sqi("f2"), sqi("g2"), sqi("h2"),
    sqi("e3"), sqi("f3"), sqi("h3"), sqi("g4"), sqi("f5"), sqi("g6")
  };

  vector<vector<Node>> layers(plies + 1);
  layers[0].push_back({s0, -1, {0, 0, false}, 0.0});

  auto reconstruct = [&](int ply, int idx) {
    vector<Mv> seq = pref, rev;
    int p = ply, cur = idx;
    while (p > 0) { rev.push_back(layers[p][cur].mv); cur = layers[p][cur].parent; p--; }
    std::reverse(rev.begin(), rev.end());
    seq.insert(seq.end(), rev.begin(), rev.end());
    return seq;
  };

  struct Saved { double sc; int ply, idx, ah, mx, keyRem, md; S s; vector<Mv> seq; };
  // Keep best per ah bucket (-4, -5, -6, -7, -8)
  vector<Saved> bestPerAh[5]; // idx = -ah - 4

  vector<pair<int, int>> mv;
  for (int ply = 0; ply < plies; ply++) {
    const auto& cur = layers[ply];
    if (cur.empty()) break;

    unordered_map<uint64_t, int> seen;
    seen.reserve(min((size_t)width * 8, (size_t)1500000));
    vector<Node> nxt;
    nxt.reserve(min((size_t)width * 4, (size_t)800000));

    for (int idx = 0; idx < (int)cur.size(); idx++) {
      const S& s = cur[idx].s;
      int curLo = s.alt[0]; for (int k = 1; k < 64; k++) curLo = min<int>(curLo, s.alt[k]);
      pinned_moves(s, 6, false, mv);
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
        if (ah < -10) continue;

        int C1 = 2, E2 = 12, A2 = 8, E7 = 4 + 8 * 6;
        // 3-TIER BRIDGE INVARIANT: keep c1 separate from h8, and separate from a2 once ah <= -4, with vis[c1] <= 1!
        if (ns.vis[C1] > 1) continue;
        if (ns.alt[C1] == ah || (ah <= -4 && (ns.alt[C1] < ah + 1 || ns.alt[C1] == ns.alt[A2]))) continue;
        // Compute maxUsable = max altitude of any square with usable visits (or current pos)
        int maxUsable = -100;
        for (int k = 0; k < 64; k++) {
          if (ns.vis[k] < cap[k] || k == ns.pos) {
            if (ns.alt[k] > maxUsable) maxUsable = ns.alt[k];
          }
        }
        // STRICT NO-LOCK + ZERO-ORPHAN INVARIANT!
        bool bad = false;
        int nGrpAOver = 0, hiB = 0, hiBsum = 0, loDance = 0, mx = -100, mxA = -100;
        for (int k = 0; k < 64; k++) {
          int ak = ns.alt[k];
          if (ak > mx) mx = ak;
          if (!needInDance[k]) continue;
          // ZERO-ORPHAN: a dance square (cap==0) strictly above maxUsable can NEVER sink again (unless raised to, impossible if > maxUsable)!
          if (cap[k] == 0 && ak > maxUsable && ak > ah + 2) { bad = true; break; }
          if (ak < ah - 2) loDance++;
          if (wantGrp[k]) {
            if (ak > mxA) mxA = ak;
            if (ak == ah && ns.vis[63 - k] >= 3 && ns.pos != 63 - k) { bad = true; break; }
            if (ak != ah && ak >= ah - 1 && ak <= ah + 3) nGrpAOver++;
          } else {
            int limB = (k == D7 || k == C8 || k == D8) ? (ah + 1) : ah;
            if (ak > limB) { hiB++; hiBsum += (ak - limB); }
          }
        }
        if (bad) continue;

        int keyRem = 0;
        for (int sq : KEY_SQ) keyRem += (3 - ns.vis[sq]);
        int totVis = 0; for (int k = 0; k < 64; k++) totVis += ns.vis[k];

        int md = 0;
        for (int k = 0; k < 64; k++) if (needInDance[k] && ns.alt[k] == (wantGrp[k] ? ah + 2 : ah)) md++;
        int bridgeBonus = (ns.alt[C1] == ns.alt[E2] ? 220 : 0) + (ns.alt[C1] >= ah + 1 ? 140 : 0)
                        + (ns.alt[A2] == ns.alt[E7] ? 150 : 0) + (ns.alt[A2] > ah ? 120 : 0);
        int span = mx - ah;

        // Score: FIRST compress hiB -> 0 and shrink span = (mx - ah), THEN sink ah while keeping keyRem HIGH!
        double sc = -320.0 * hiBsum - 180.0 * hiB - 130.0 * span - 45.0 * ah - 180.0 * loDance
                  + 65.0 * keyRem + 40.0 * md + 25.0 * nGrpAOver + bridgeBonus - 10.0 * totVis + 0.08 * ns.T;

        uint64_t vh = (uint64_t)ns.vis[2] | ((uint64_t)ns.vis[4] << 2) | ((uint64_t)ns.vis[5] << 4)
                    | ((uint64_t)ns.vis[11] << 6) | ((uint64_t)ns.vis[15] << 8) | ((uint64_t)ns.vis[23] << 10);
        uint64_t h = hashS(ns, false) ^ (vh * 0x9e3779b97f4a7c15ULL);
        auto it = seen.find(h);
        if (it != seen.end()) {
          if (sc > nxt[it->second].sc)
            nxt[it->second] = {ns, idx, {(int16_t)d, (uint8_t)q, dl < 0}, sc};
        } else {
          seen[h] = (int)nxt.size();
          nxt.push_back({ns, idx, {(int16_t)d, (uint8_t)q, dl < 0}, sc});
        }
      }
    }

    // Stratify by (hiB==0, ah): preserve clean hiB==0 states at EVERY altitude tier!
    // 0: hiB>0 (ah>=3), 1: hiB>0 (ah<3), 2: hiB==0 (ah>=3), 3: hiB==0 (2..-1), 4: hiB==0 (-2..-3), 5: hiB==0 (-4..-5), 6: hiB==0 (-6..-8), 7: other
    constexpr int NB = 8;
    vector<vector<Node>> bkts(NB);
    for (auto& nd : nxt) {
      int ah = nd.s.alt[H8];
      int hiB = 0;
      for (int k = 0; k < 64; k++) {
        if (!needInDance[k] || wantGrp[k]) continue;
        int limB = (k == D7 || k == C8 || k == D8) ? (ah + 1) : ah;
        if (nd.s.alt[k] > limB) { hiB = 1; break; }
      }
      int b = hiB ? (ah >= 3 ? 0 : 1) :
              (ah >= 3 ? 2 : ah >= -1 ? 3 : ah >= -3 ? 4 : ah >= -5 ? 5 : ah >= -8 ? 6 : 7);
      bkts[b].push_back(nd);
    }
    int perB[NB] = { width/4, width/6, width/4, width/4, width/4, width/3, width/3, width/6 };
    nxt.clear();
    for (int b = 0; b < NB; b++) {
      auto& bk = bkts[b];
      if ((int)bk.size() > perB[b]) {
        std::nth_element(bk.begin(), bk.begin() + perB[b], bk.end(),
                         [](const Node& u, const Node& v) { return u.sc > v.sc; });
        bk.resize(perB[b]);
      }
      for (auto& nd : bk) nxt.push_back(nd);
    }

    int minMx = 99, minAh = 99, ready = 0;
    for (int j = 0; j < (int)nxt.size(); j++) {
      const S& ns = nxt[j].s;
      int ah = ns.alt[H8];
      int mx = -100, mxA = -100, hiB = 0, loD = 0, md = 0;
      for (int k = 0; k < 64; k++) {
        int ak = ns.alt[k];
        if (ak > mx) mx = ak;
        if (!needInDance[k]) continue;
        if (ak < ah - 1) loD++;
        if (wantGrp[k]) { if (ak > mxA) mxA = ak; if (ak == ah + 2) md++; }
        else {
          int limB = (k == D7 || k == C8 || k == D8) ? (ah + 1) : ah;
          if (ak > limB) hiB++;
          if (ak == ah) md++;
        }
      }
      if (mx < minMx) minMx = mx;
      if (ah < minAh) minAh = ah;
      // Ready for c8d8_hunter: ah in [-8, -4], hiB == 0, loD == 0, mxA <= ah + 7, c1 >= ah + 1, a2 != ah!
      if (ah <= -4 && ah >= -8 && hiB == 0 && loD == 0 && mxA <= ah + 7 && ns.alt[2] >= ah + 1 && ns.alt[8] != ah) {
        ready++;
        int bi = -ah - 4;
        int keyRem = 0; for (int sq : KEY_SQ) keyRem += (3 - ns.vis[sq]);
        int br = (ns.alt[2] == ns.alt[12] ? 250 : 0) + (ns.alt[2] != ns.alt[8] ? 350 : 0)
               + (ns.alt[8] == ns.alt[4+8*6] ? 200 : 0) + (ns.alt[8] == ah + 2 ? 150 : 0);
        double ssc = 70.0 * keyRem + 40.0 * md + br - 25.0 * mxA - 10.0 * (ply + 1) + 0.05 * ns.T;
        if (bestPerAh[bi].size() < 3 || ssc > bestPerAh[bi].back().sc) {
          // Check position diversity (different pos or different alt hash)
          bool dup = false;
          for (auto& sv : bestPerAh[bi]) {
            if (sv.s.pos == ns.pos && sv.keyRem == keyRem && sv.md == md) { dup = true; break; }
          }
          if (!dup) {
            vector<Mv> seq = pref, rev;
            rev.push_back(nxt[j].mv);
            int p2 = ply, c2 = nxt[j].parent;
            while (p2 > 0) { rev.push_back(layers[p2][c2].mv); c2 = layers[p2][c2].parent; p2--; }
            std::reverse(rev.begin(), rev.end());
            seq.insert(seq.end(), rev.begin(), rev.end());
            bestPerAh[bi].push_back({ssc, ply + 1, j, ah, mx, keyRem, md, ns, seq});
            std::sort(bestPerAh[bi].begin(), bestPerAh[bi].end(),
                      [](const Saved& a, const Saved& b) { return a.sc > b.sc; });
            if (bestPerAh[bi].size() > 3) bestPerAh[bi].pop_back();
          }
        }
      }
    }
    if ((ply + 1) % 4 == 0 || ready > 0) {
      printf("  ply %2d: beam=%zu minMx=%d minAh=%d ready=%d\n", ply + 1, nxt.size(), minMx, minAh, ready);
      fflush(stdout);
    }
    layers[ply + 1] = std::move(nxt);
  }

  int savedCnt = 0;
  for (int bi = 0; bi < 5; bi++) {
    int ah = -(bi + 4);
    for (int k = 0; k < (int)bestPerAh[bi].size(); k++) {
      auto& sv = bestPerAh[bi][k];
      string fn = outPrefix + "_ah" + to_string(-ah) + "_" + to_string(k) + ".txt";
      FILE* f = fopen(fn.c_str(), "w");
      if (f) { fprintf(f, "%d\n%s\n", sv.s.T, tour_text(sv.seq).c_str()); fclose(f); }
      printf("SAVED %s: len=%zu @%s ah=%d mx=%d md=%d/33 keyRem=%d T=%d | rem: c1=%d e1=%d f1=%d d2=%d h2=%d f3=%d h3=%d g4=%d g6=%d | a2=%d e7=%d\n",
             fn.c_str(), sv.seq.size(), nm(sv.s.pos).c_str(), sv.ah, sv.mx, sv.md, sv.keyRem, sv.s.T,
             3-sv.s.vis[sqi("c1")], 3-sv.s.vis[sqi("e1")], 3-sv.s.vis[sqi("f1")], 3-sv.s.vis[sqi("d2")],
             3-sv.s.vis[sqi("h2")], 3-sv.s.vis[sqi("f3")], 3-sv.s.vis[sqi("h3")], 3-sv.s.vis[sqi("g4")], 3-sv.s.vis[sqi("g6")],
             sv.s.alt[sqi("a2")], sv.s.alt[sqi("e7")]);
      savedCnt++;
    }
  }
  printf("TOTAL SAVED: %d\n", savedCnt);
  return 0;
}
