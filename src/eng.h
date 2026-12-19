// Shared engine for the swamp-knight puzzle (integer altitudes).
// -DHS=K (2026-12-18, user: waits stay whole minutes but heights may become fractional): altitudes are stored in
// units of 1/HS (HS=720720 = lcm(1..16)); a move is legal only if its wait n*delta/HS is a whole number of minutes.
// HS=1 (default) is the original integer engine, bit for bit.
#pragma once
#ifndef HS
#define HS 1
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <numeric>
#include <random>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
using namespace std;
#if HS > 1
typedef int32_t AT;
#else
typedef int16_t AT;
#endif
static const int H8 = 63, A1 = 0;
static int ALT0[64];
static int NBN[64], NBQ[64][16], NBT[64][16];  // type 0 knight(dz 0) 1 adjacent(dz +-2) 2 two-away(dz +-1)

static const int ROWS[8][8] = {
    {9, 8, 10, 12, 11, 8, 10, 17}, {7, 9, 11, 9, 10, 12, 14, 12}, {4, 7, 5, 8, 8, 6, 13, 10},
    {4, 10, 7, 9, 6, 8, 7, 9},     {2, 6, 4, 2, 5, 9, 8, 11},     {0, 3, 1, 4, 2, 7, 10, 7},
    {1, 2, 0, 1, 2, 5, 7, 6},      {0, 2, 4, 3, 5, 6, 2, 4}};

static inline string nm(int i) { string s; s += char('a' + i % 8); s += char('1' + i / 8); return s; }

static void init_board() {
  for (int r = 0; r < 8; r++)
    for (int x = 0; x < 8; x++) ALT0[x + 8 * (7 - r)] = ROWS[r][x] * HS;
  for (int i = 0; i < 64; i++) {
    NBN[i] = 0;
    int x = i % 8, y = i / 8;
    for (int dx = -2; dx <= 2; dx++)
      for (int dy = -2; dy <= 2; dy++) {
        int a = abs(dx), b = abs(dy);
        int t;
        if ((a == 1 && b == 2) || (a == 2 && b == 1)) t = 0;
        else if (a + b == 1) t = 1;
        else if ((a == 2 && b == 0) || (a == 0 && b == 2)) t = 2;
        else continue;
        int X = x + dx, Y = y + dy;
        if (X < 0 || X > 7 || Y < 0 || Y > 7) continue;
        NBQ[i][NBN[i]] = X + 8 * Y; NBT[i][NBN[i]] = t; NBN[i]++;
      }
  }
}

// dz in stored units (HS per height unit)
static inline bool legal_dz(int t, long long dz) {
  if (t == 0) return dz == 0;
  if (t == 1) return dz == 2LL * HS || dz == -2LL * HS;
  return dz == HS || dz == -HS;
}
static inline bool legal_dzU(int t, int dz) { return legal_dz(t, (long long)dz * HS); }  // dz in height units
// a sink of delta stored units on a group of n squares takes a whole number of minutes
static inline bool whole_wait(int n, long long delta) { return HS == 1 || ((long long)n * delta) % HS == 0; }

struct S {
  AT alt[64];
  uint8_t vis[64];
  uint8_t pos;
  int32_t T;
};

static inline uint64_t hashS(const S& s, bool withVis = true) {
  uint64_t h = 1469598103934665603ULL ^ s.pos;
  const uint64_t* p = (const uint64_t*)s.alt;
  for (int i = 0; i < (int)(sizeof(s.alt) / 8); i++) { h ^= p[i] + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); }
  if (withVis) {
    const uint64_t* v = (const uint64_t*)s.vis;
    for (int i = 0; i < 8; i++) { h ^= v[i] + 0x7f4a7c159e3779b9ULL + (h << 7) + (h >> 3); }
  }
  return h;
}

// group size n at position p (excluding opposite if equal)
static inline int group_n(const S& s, int p) {
  AT a = s.alt[p]; int O = 63 - p, n = 0;
  for (int i = 0; i < 64; i++) if (s.alt[i] == a && i != O) n++;
  return n;
}

// Pinned moves: (delta, q). delta>=0 is the sink that makes the jump to q legal.
static inline void pinned_moves(const S& s, int cap, bool allowH8, vector<pair<int, int>>& out) {
  out.clear();
  int p = s.pos; AT a = s.alt[p]; int O = 63 - p;
#if HS > 1
  int n_ = -1;
#endif
  for (int k = 0; k < NBN[p]; k++) {
    int q = NBQ[p][k], t = NBT[p][k];
    if (q == H8) { if (!allowH8) continue; }
    else if (s.vis[q] >= cap) continue;
    if (s.alt[q] == a && q != O) { if (t == 0) out.push_back({0, q}); continue; }
    int diff = s.alt[q] - a;
#if HS > 1
    if (n_ < 0) n_ = group_n(s, p);
    if (t == 0) { if (-diff >= 0 && whole_wait(n_, -diff)) out.push_back({-diff, q}); }
    else if (t == 1) { for (int dz : {2 * HS, -2 * HS}) if (dz - diff >= 0 && whole_wait(n_, dz - diff)) out.push_back({dz - diff, q}); }
    else { for (int dz : {HS, -HS}) if (dz - diff >= 0 && whole_wait(n_, dz - diff)) out.push_back({dz - diff, q}); }
#else
    if (t == 0) { if (-diff >= 0) out.push_back({-diff, q}); }
    else if (t == 1) { for (int dz : {2, -2}) if (dz - diff >= 0) out.push_back({dz - diff, q}); }
    else { for (int dz : {1, -1}) if (dz - diff >= 0) out.push_back({dz - diff, q}); }
#endif
  }
}

// apply sink delta at s.pos then jump to q; returns minutes waited
static inline int apply_move(S& s, int delta, int q) {
  int waited = 0;
  if (delta > 0) {
    int p = s.pos; AT a = s.alt[p]; int O = 63 - p;
    bool rise = s.alt[O] != a;
    int n = 0;
    for (int i = 0; i < 64; i++) if (s.alt[i] == a && i != O) { s.alt[i] -= delta; n++; }
    if (rise) s.alt[O] += delta;
    waited = (int)(((long long)n * delta) / HS);
    s.T += waited;
  }
  s.vis[q]++; s.pos = q;
  return waited;
}

static inline bool jump_ok(const S& s, int p, int q, int t) { return legal_dz(t, s.alt[q] - s.alt[p]); }

// static BFS from s.pos; returns reachable mask (excluding H8), sets h8reach
static inline uint64_t static_reach(const S& s, int cap, bool& h8reach, int& maxAlt) {
  uint64_t seen = 1ULL << s.pos;
  int st[64], sp = 0; st[sp++] = s.pos;
  h8reach = false; maxAlt = s.alt[s.pos];
  while (sp) {
    int u = st[--sp];
    for (int k = 0; k < NBN[u]; k++) {
      int q = NBQ[u][k];
      if (!jump_ok(s, u, q, NBT[u][k])) continue;
      if (q == H8) { h8reach = true; continue; }
      if (seen >> q & 1) continue;
      if (s.vis[q] >= cap) continue;
      seen |= 1ULL << q; st[sp++] = q;
      if (s.alt[q] > maxAlt) maxAlt = s.alt[q];
    }
  }
  return seen;
}

static S start_state() {
  S s; for (int i = 0; i < 64; i++) { s.alt[i] = ALT0[i]; s.vis[i] = 0; }
  s.vis[A1] = 1; s.pos = A1; s.T = 0; return s;
}

// Bounded exhaustive lookahead (pinned moves, at most 3 visits per point): depth-first over distinct positions.
// Returns 0 if a finish was found, 1 if the position is proven dead (every position reachable from it was
// expanded within `budget` and none can jump to h8), 2 if the budget ran out first. Exact: "dead" is never
// wrong. Uses a per-thread open-addressing table cleared by a generation stamp, so a call allocates nothing.
static int dead_lookahead(const S& s0, int budget) {
  static const int LG = 14, SZ = 1 << LG;  // supports budgets up to ~1000 (children per node <= 16)
  static thread_local uint64_t key[SZ]; static thread_local uint32_t gen[SZ]; static thread_local uint32_t G = 0;
  static thread_local S stk[SZ]; static thread_local vector<pair<int, int>> mv;
  if (++G == 0) { memset(gen, 0, sizeof gen); G = 1; }
  int sp = 0, nodes = 0, stored = 0; stk[sp++] = s0;
  while (sp) {
    S c = stk[--sp];
    if (++nodes > budget) return 2;
    pinned_moves(c, 3, true, mv);
    for (auto& [d, q] : mv) if (q == H8) return 0;
    for (auto& [d, q] : mv) {
      S n = c; apply_move(n, d, q); n.T = 0;
      uint64_t h = hashS(n, true); if (!h) h = 1;
      uint32_t i = (uint32_t)(h >> (64 - LG));
      bool fresh = true;
      while (gen[i] == G) { if (key[i] == h) { fresh = false; break; } i = (i + 1) & (SZ - 1); }
      if (!fresh) continue;
      if (++stored > SZ / 2 || sp >= SZ) return 2;
      gen[i] = G; key[i] = h; stk[sp++] = n;
    }
  }
  return 1;
}
