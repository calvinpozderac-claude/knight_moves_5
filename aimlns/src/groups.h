// What matters about a position: its two main groups, the visits left, and the ideal value of the dance.
//
// "Useful" visits are the ones the dance can use: for each pair of opposite squares, the visits left on the better of
// the two. All other visits are "spare" and can pay for repositioning and for loss-free waits before the dance.
#pragma once
#include "board.h"

struct Groups {
  u64 X, Y, Z3, act, e0, e1, rv, r0, r1;
  int N, Us, c3, c2, c1, U, J;
  float V;
  int zq, l1, l2, l3, n1, n2, n3;
};

// Ideal length of the rest of the tour if every useful visit is a 4-level sit and nothing is lost:
// N squares still in play, Us visits on squares whose opposite is gone, c3/c2/c1 pairs with 3/2/1 useful visits.
static inline float idealDance(int N, int Us, int c3, int c2, int c1) {
  float V = 2.f * N * Us;
  int k = 1;
  const int m[3] = {3, 2, 1}, c[3] = {c3, c2, c1};
  for (int i = 0; i < 3; i++) {
    V += 2.f * m[i] * (c[i] * N - (c[i] * (2 * k + c[i] - 1)) * .5f);
    k += c[i];
  }
  return V;
}
static inline float idealDanceInt(int N, int Us, int c3, int c2, int c1) {
  int k1 = 1, k2 = 1 + c3, k3 = 1 + c3 + c2;
  int v = 2 * N * Us + 3 * (2 * c3 * N - c3 * (2 * k1 + c3 - 1)) + 2 * (2 * c2 * N - c2 * (2 * k2 + c2 - 1)) +
          (2 * c1 * N - c1 * (2 * k3 + c1 - 1));
  return (float)v;
}

// only altitudes from 6 below to 4 above the knight are looked at
static const int DLO = -6, DHI = 4, NDL = DHI - DLO + 1;
// the two main groups are the two largest ones in that window
static inline void readGroups(const int16_t* z, u64 b0, u64 b1, int q, Groups& o) {
  int zq = z[q];
  o.zq = zq;
  u64 m[NDL];
  int n[NDL];
  for (int d = 0; d < NDL; d++) {
    m[d] = atLevel(z, zq + d + DLO);
    n[d] = PC(m[d]);
  }
  int a = -1, b = -1, e = -1;
  for (int d = 0; d < NDL; d++) {
    if (a < 0 || n[d] > n[a]) {
      e = b;
      b = a;
      a = d;
    } else if (b < 0 || n[d] > n[b]) {
      e = b;
      b = d;
    } else if (e < 0 || n[d] > n[e])
      e = d;
  }
  o.X = m[a];
  o.Y = m[b];
  o.l1 = zq + a + DLO;
  o.l2 = zq + b + DLO;
  o.n1 = n[a];
  o.n2 = n[b];
  o.Z3 = 0;
  o.n3 = 0;
  o.l3 = 0;
  int top = max(zq, o.l1);
  for (int d = -DLO; d < NDL; d++)
    if (n[d] >= 5) top = max(top, zq + d + DLO);
  if (n[e] >= 2 && zq + e + DLO <= top + 1) {
    o.Z3 = m[e];
    o.n3 = n[e];
    o.l3 = zq + e + DLO;
  }
  o.act = ~aboveLevel(z, top + 1);
  u64 e0 = b0 & o.act, e1 = b1 & o.act;
  o.e0 = e0;
  o.e1 = e1;
  u64 r0 = rev64(e0), r1 = rev64(e1);
  o.rv = r0 | r1;
  u64 ra = rev64(o.act);
  o.N = PC(o.act);
  u64 S_ = o.act & ~ra & ~ENDS;
  o.Us = PC(e0 & S_) + 2 * PC(e1 & S_);
  u64 F = o.act & ra & LOW;
  u64 m1 = e1 | r1, m0 = ((e1 & ~r1) & e0) | ((r1 & ~e1) & r0) | (~(e1 ^ r1) & (e0 | r0));
  o.c3 = PC(m1 & m0 & F);
  o.c2 = PC(m1 & ~m0 & F);
  o.c1 = PC(~m1 & m0 & F);
  o.U = o.Us + 3 * o.c3 + 2 * o.c2 + o.c1;
  o.J = PC(e0 & ~ENDS) + 2 * PC(e1 & ~ENDS) - o.U;
  o.V = idealDance(o.N, o.Us, o.c3, o.c2, o.c1);
  if (!(o.act >> 63 & 1)) o.V -= 3000;
}

// Same result as readGroups, but for all children of one position: the level masks of the parent are built once.
// `aimlns selftest` checks that both agree.
struct ParentLevels {
  static const int NL = 56, OFF = 28;
  u64 eq[NL], gt[NL];
  int base;
  u64 rb0, rb1;
  void init(const int16_t* z, int A, u64 b0, u64 b1) {
    base = A - OFF;
    memset(eq, 0, sizeof eq);
    u64 hi = 0;
    for (int i = 0; i < 64; i++) {
      int k = z[i] - base;
      if ((unsigned)k < (unsigned)NL)
        eq[k] |= 1ULL << i;
      else if (k >= NL)
        hi |= 1ULL << i;
    }
    gt[NL - 1] = hi;
    for (int k = NL - 1; k > 0; k--) gt[k - 1] = gt[k] | eq[k];
    rb0 = rev64(b0);
    rb1 = rev64(b1);
  }
};
static inline void readGroupsFast(const ParentLevels& pv, const int16_t* z, u64 b0, u64 b1, int A, int D, u64 g,
                                  bool og, int O, int q, Groups& o) {
  int zq = (g >> q & 1) ? A - D : z[q];
  o.zq = zq;
  static const int PAD = 26;
  alignas(64) u64 mm[NDL + 2 * PAD];
  u64* m = mm + PAD;
  int lb = zq + DLO;
  const u64* src = pv.eq + (lb - pv.base);
  memcpy(m, src, NDL * sizeof(u64));
  int zO = z[O];
  {
    m[A - lb] &= ~g;
    m[A - D - lb] |= g;
    u64 ob = og ? 0 : 1ULL << O;
    int k = min(max(zO - lb, -PAD), NDL + PAD - 1);
    m[k] &= ~ob;
    k = min(max(zO + D - lb, -PAD), NDL + PAD - 1);
    if (k >= 0 && k < NDL) m[k] |= ob;
  }
  int a1 = 0, a2 = 0, a3 = 0;
  int n[NDL];
  for (int d = 0; d < NDL; d++) {
    n[d] = PC(m[d]);
    int x = n[d] << 4 | (15 - d);
    int t = max(a1, x);
    x = min(a1, x);
    a1 = t;
    t = max(a2, x);
    x = min(a2, x);
    a2 = t;
    a3 = max(a3, x);
  }
  int a = 15 - (a1 & 15), b = 15 - (a2 & 15), e = 15 - (a3 & 15);
  o.X = m[a];
  o.Y = m[b];
  o.l1 = lb + a;
  o.l2 = lb + b;
  o.n1 = n[a];
  o.n2 = n[b];
  int top = max(zq, o.l1);
  for (int d = -DLO; d < NDL; d++) top = n[d] >= 5 ? max(top, lb + d) : top;
  bool z3 = n[e] >= 2 && lb + e <= top + 1;
  o.Z3 = z3 ? m[e] : 0;
  o.n3 = z3 ? n[e] : 0;
  o.l3 = z3 ? lb + e : 0;
  {
    int t = top + 1, k = t - pv.base;
    u64 G = k < 0 ? ~0ULL : k >= ParentLevels::NL ? 0 : pv.gt[k];
    if (k < 0 || k >= ParentLevels::NL) G = aboveLevel(z, t);
    u64 ob = og ? 0 : 1ULL << O;
    G = A > t ? G & ~g : G;
    G = A - D > t ? G | g : G;
    G = (G & ~ob) | (zO + D > t ? ob : 0);
    o.act = ~G;
  }
  u64 e0 = b0 & o.act, e1 = b1 & o.act;
  o.e0 = e0;
  o.e1 = e1;
  u64 ra = rev64(o.act);
  u64 r0 = pv.rb0 & ra, r1 = pv.rb1 & ra;
  o.rv = r0 | r1;
  o.r0 = r0;
  o.r1 = r1;
  o.N = PC(o.act);
  u64 S_ = o.act & ~ra & ~ENDS;
  o.Us = PC(e0 & S_) + 2 * PC(e1 & S_);
  u64 F = o.act & ra & LOW;
  u64 m1 = e1 | r1, m0 = ((e1 & ~r1) & e0) | ((r1 & ~e1) & r0) | (~(e1 ^ r1) & (e0 | r0));
  o.c3 = PC(m1 & m0 & F);
  o.c2 = PC(m1 & ~m0 & F);
  o.c1 = PC(~m1 & m0 & F);
  o.U = o.Us + 3 * o.c3 + 2 * o.c2 + o.c1;
  o.J = PC(e0 & ~ENDS) + 2 * PC(e1 & ~ENDS) - o.U;
  o.V = idealDanceInt(o.N, o.Us, o.c3, o.c2, o.c1);
  o.V -= (o.act >> 63 & 1) ? 0 : 3000;
}

// During the dance only the two main groups count, so treat every other square as gone.
static inline void keepTwoGroups(const State& s, Groups& o) {
  o.act = o.X | o.Y;
  o.Z3 = 0;
  o.n3 = 0;
  u64 e0 = s.b0 & o.act, e1 = s.b1 & o.act;
  o.e0 = e0;
  o.e1 = e1;
  u64 r0 = rev64(e0), r1 = rev64(e1), ra = rev64(o.act);
  o.rv = r0 | r1;
  o.N = PC(o.act);
  u64 S_ = o.act & ~ra & ~ENDS;
  o.Us = PC(e0 & S_) + 2 * PC(e1 & S_);
  u64 F = o.act & ra & LOW;
  u64 m1 = e1 | r1, m0 = ((e1 & ~r1) & e0) | ((r1 & ~e1) & r0) | (~(e1 ^ r1) & (e0 | r0));
  o.c3 = PC(m1 & m0 & F);
  o.c2 = PC(m1 & ~m0 & F);
  o.c1 = PC(~m1 & m0 & F);
  o.U = o.Us + 3 * o.c3 + 2 * o.c2 + o.c1;
  o.J = PC(e0 & ~ENDS) + 2 * PC(e1 & ~ENDS) - o.U;
  o.V = idealDance(o.N, o.Us, o.c3, o.c2, o.c1);
  if (!(o.act >> 63 & 1)) o.V -= 3000;
}

// open-addressing hash table with a small counter per key
struct HashCount {
  vector<u64> k;
  vector<int> v;
  u64 msk = 0;
  void reset(size_t cap) {
    size_t c = 1024;
    while (c < cap * 2) c <<= 1;
    if (k.size() != c) {
      k.assign(c, 0);
      v.assign(c, 0);
    } else {
      fill(k.begin(), k.end(), 0);
    }
    msk = c - 1;
  }
  int* at(u64 h, bool& isnew) {
    h |= 1;
    size_t i = (h * 0x9E3779B97F4A7C15ULL) >> 20 & msk;
    while (k[i] && k[i] != h) i = (i + 1) & msk;
    isnew = !k[i];
    if (isnew) {
      k[i] = h;
      v[i] = 0;
    }
    return &v[i];
  }
};
