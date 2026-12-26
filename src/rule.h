// Exact check of the user's necessity rule (2026-12-24): every sink t > 0 must have a longer t' > t that makes the tour
// illegal ("gt"). Port of nec_ok (--rule gt) from src/rulelns.cpp for a tour given as (delta, target) moves.
// A sink whose own jump is not level with the knight's group is pinned by construction; only free sinks (a wait before a
// knight move inside the group) are probed.
#pragma once
#include "eng.h"
namespace rule {
typedef __int128 LL;
struct Mv { int d; int q; };
static int TYPR[64][64]; static bool RINIT = false;
static inline void rinit() { if (RINIT) return; RINIT = true;
  for (int i = 0; i < 64; i++) for (int j = 0; j < 64; j++) TYPR[i][j] = -1;
  for (int i = 0; i < 64; i++) for (int k = 0; k < NBN[i]; k++) TYPR[i][NBQ[i][k]] = NBT[i][k]; }
static inline LL gcdL(LL a, LL b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { LL t = a % b; a = b; b = t; } return a; }
static int probe(const vector<Mv>& X, const vector<int>& W, const vector<S>& st, int i, long long tn, long long td) {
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
    int q = X[j].q, t = TYPR[pos][q]; if (t < 0) return 1;
    LL dz = alt[q] - alt[pos];
    bool ok = t == 0 ? dz == 0 : t == 1 ? (dz == 2 * D || dz == -2 * D) : (dz == D || dz == -D);
    if (!ok) return 1;
    pos = q;
    bool same = true; for (int k = 0; k < 64; k++) if (alt[k] != (LL)st[j + 1].alt[k] * D) { same = false; break; }
    if (same) return 0;
  }
  return 0;
}
// legal tour? returns final T or -1. mv: (delta, target)
static long long replay(const vector<Mv>& X, vector<S>* st = nullptr) {
  rinit(); S s = start_state(); if (st) { st->clear(); st->push_back(s); }
  for (size_t i = 0; i < X.size(); i++) {
    int p = s.pos, q = X[i].q, t = TYPR[p][q]; if (t < 0 || X[i].d < 0) return -1;
    if (q == H8 && i + 1 != X.size()) return -1;
    if (q != H8 && s.vis[q] >= 3) return -1;
    apply_move(s, X[i].d, q);
    if (!legal_dz(t, s.alt[q] - s.alt[p])) return -1;
    if (st) st->push_back(s);
  }
  return s.pos == H8 ? s.T : -1;
}
static bool gt_ok(const vector<Mv>& X, int* bad = nullptr) {
  vector<S> st; if (replay(X, &st) < 0) return false;
  vector<int> W(X.size()); for (size_t i = 0; i < X.size(); i++) W[i] = st[i + 1].T - st[i].T;
  for (size_t i = 0; i < X.size(); i++) {
    if (W[i] <= 0) continue;
    int p = st[i].pos, q = X[i].q; if (st[i].alt[q] != st[i].alt[p] || q == 63 - p) continue;  // pinned
    long long t = W[i]; bool broken = false;
    auto pb = [&](long long tn, long long td) { return probe(X, W, st, (int)i, tn, td) == 1; };
    if (pb(997 * t + 1, 997)) broken = true;
    else if (pb(997 * t + 997LL * 100000 + 1, 997) && pb(7 * t + 7LL * 1000000 + 3, 7)) broken = true;
    else {
      const S& s0 = st[i]; int A = s0.alt[s0.pos], O = 63 - s0.pos, n = group_n(s0, s0.pos); bool rise = s0.alt[O] != A;
      int c[64]; for (int k = 0; k < 64; k++) c[k] = (s0.alt[k] == A && k != O) ? -1 : (k == O && rise) ? 1 : 0;
      vector<long long> cand;
      for (size_t j = i + 1; j < X.size(); j++) { if (W[j] <= 0) continue; int kp = st[j].pos;
        for (int x = 0; x < 64; x++) { int dc = c[kp] - c[x]; if (!dc) continue;
          long long d = (long long)st[j].alt[x] - st[j].alt[kp]; long long num = 2LL * n * d; if (num % dc) continue;
          long long del2 = num / dc; if (del2 > 0) cand.push_back(2 * t + del2); } }
      std::sort(cand.begin(), cand.end()); cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
      for (size_t k = 0; k < cand.size() && k < 96 && !broken; k++) if (pb(cand[k], 2)) broken = true;
    }
    if (!broken) { if (bad) *bad = (int)i; return false; }
  }
  return true;
}
// parse "(w, sq), ..." into (delta, q) moves; empty on failure
static vector<Mv> parse(const string& line) {
  rinit(); vector<Mv> out; S s = start_state(); size_t k = 0;
  while ((k = line.find('(', k)) != string::npos) {
    int w; char sq[3]; if (sscanf(line.c_str() + k, "(%d, %2s)", &w, sq) != 2) return {};
    k++; int q = (sq[0] - 'a') + 8 * (sq[1] - '1'), p = s.pos, n = group_n(s, p);
    if (w % n) return {}; int d = w / n; if (TYPR[p][q] < 0) return {};
    apply_move(s, d, q); if (!legal_dz(TYPR[p][q], s.alt[q] - s.alt[p])) return {};
    out.push_back({d, q});
  }
  return out;
}
static string fmt(const vector<Mv>& X) {
  S s = start_state(); string o;
  for (size_t i = 0; i < X.size(); i++) { int T0 = s.T; apply_move(s, X[i].d, X[i].q);
    char b[32]; snprintf(b, sizeof b, "%s(%d, %s)", i ? ", " : "", s.T - T0, nm(X[i].q).c_str()); o += b; }
  return o;
}
static vector<vector<Mv>> load(const string& fn) {
  vector<vector<Mv>> out; std::ifstream in(fn); string l;
  while (getline(in, l)) if (!l.empty() && l[0] != '#' && l.find('(') != string::npos) { auto X = parse(l); if (!X.empty()) out.push_back(X); }
  return out;
}
}  // namespace rule
