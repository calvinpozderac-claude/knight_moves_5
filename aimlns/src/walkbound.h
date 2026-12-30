// An upper bound for the walks of walk2.h with one exchange of the groups, and what every position of such a walk may still bring.
//
// A walk is a path through few kinds of places: before or after the exchange, the distance of the groups, the square of the knight. What makes the search hard is what the walk must
// remember: visits left, and the squares opposite which it has waited already. Here every such condition gets a price instead (Lagrange). For given prices the best walk is a longest path,
// found in microseconds, and its value plus the prices of all conditions is an upper bound for every legal walk. The prices are then moved until the bound is as low as it gets: a square
// that the best path visits too often becomes dearer, one that it leaves alone cheaper.
//
// The same numbers guide the search itself: value so far + prices of what is left + longest path from here is an upper bound for every position of the beam (`Guide` in walk2.h).
//
// Left out: walks with no exchange or more than one, pieces of the dance in the walk, points above or below the two groups, exchanges at offset 2 after the first wait.
#pragma once
#include "walk2.h"

struct WalkBound : Walk2::Guide {
  static constexpr int M = 48, VEC = 3;
  static constexpr float NO = -1e6f, FAR = 1e6f, EPS = 1e-3f;
  static inline int rounds = 11;       // pairs of waits in each half of the walk
  struct alignas(64) Row { float x[M]; };
  // what a wait on a square does to its opposite O: O's group at the start (L or U), and where it must end (top, bottom, free). ALONE: O is out of play
  enum Type : int8_t { ALONE, LT, LB, LF, UT, UB, UF };
  int n = 0, start = -1, offset = 1, lastUp0 = 0;
  int8_t sq[M], at[64];
  Type type[M];
  float left[M], mean = 0, sizeUp = 0;
  u64 nodes = 0, U0 = 0, L0 = 0;       // as sets of node numbers from here on
  u64 KN[M], S1[M], S2[M];
  struct Swap {                        // an exchange with the knight on A
    int8_t A, O, node;                 // node of A, or -1 if A is a dance square
    int8_t levels, d2, high;           // high: levels of the stray above the upper group, 0: no stray
    int8_t with;                       // node that joins the upper group with the fetch, -1: none
    int8_t variant;                    // number in `variants`
    int8_t counts;                     // node whose second wait this stands for, -1: none
    int8_t strayNode;                  // node of O, or -1 if it is a dance square
    u64 from, exits;                   // nodes from which A is one jump away (if it is a dance square); nodes to go on to
    float gain;                        // minutes less losses
    float now = 0;
  };
  vector<Swap> swaps;
  struct alignas(64) Variant {         // what comes after an exchange depends on the node that joins the upper group with the fetch and on the dance square that lost a visit
    int with = -1, m = -1, gone = -1;  // gone: a square given up
    float end[3][M];                   // minutes of the best dance that begins one jump away: ends without a visit of g8 or h7, over g8, over h7
  };
  vector<Variant> variants;            // the first one: nobody joins, no visit is lost
  // prices
  float mu[M], a[M], b[M], c[M];
  double bound = 1e9;                  // for `best` of walk2.h
  // tables of the last evaluation
  Row D0[2][M], D1[2][M];              // [offset - 1]: cheapest way with at least one jump, before / after the exchange (nobody has joined)
  Row V0[2][2];                        // [levels 3 or 2][offset - 1]
  struct Half { Row V[2], end; Row D[2][M]; double top = 1e9; } half[2 * M];   // after the exchange, for every variant
  struct Stray { Row S22, S21, S12, S11, F21, F11; } stray[5 * M];
  float gain0[M], gain1[M];
  int evaluations = 0;

  static inline float maxOver(const float* d, const float* g, int& arg, int count) {   // max of g - d
    float best = NO * 2;
    arg = -1;
    for (int j = 0; j < count; j++) if (const float v = g[j] - d[j]; v > best) best = v, arg = j;
    return best;
  }
  static inline float maxOver(const float* d, const float* g) {
    __m512 m = _mm512_sub_ps(_mm512_load_ps(g), _mm512_load_ps(d));
    m = _mm512_max_ps(m, _mm512_sub_ps(_mm512_load_ps(g + 16), _mm512_load_ps(d + 16)));
    m = _mm512_max_ps(m, _mm512_sub_ps(_mm512_load_ps(g + 32), _mm512_load_ps(d + 32)));
    return _mm512_reduce_max_ps(m);
  }
  u64 go(int i, u64 U, u64 L, int d) const {
    const u64 S = d == 1 ? S2[i] : S1[i];
    return (U >> i & 1 ? (KN[i] & U) | (S & L) : 0) | (L >> i & 1 ? (KN[i] & L) | (S & U) : 0);
  }
  // cheapest ways with at least one jump; every square on the way and the last one are paid
  void ways(u64 U, u64 L, int d, Row* D) const {
    alignas(64) float cost[M];
    for (int j = 0; j < M; j++) cost[j] = j < n && left[j] > 0 ? mu[j] + EPS : FAR;
    const __m512 far = _mm512_set1_ps(FAR), c0 = _mm512_load_ps(cost), c1 = _mm512_load_ps(cost + 16), c2 = _mm512_load_ps(cost + 32);
    for (int i = 0; i < n; i++) {
      const u64 g = go(i, U, L, d);
      _mm512_store_ps(D[i].x, _mm512_mask_blend_ps((__mmask16)g, far, c0));
      _mm512_store_ps(D[i].x + 16, _mm512_mask_blend_ps((__mmask16)(g >> 16), far, c1));
      _mm512_store_ps(D[i].x + 32, _mm512_mask_blend_ps((__mmask16)(g >> 32), far, c2));
    }
    for (int k = 0; k < n; k++) {
      if (left[k] <= 0) continue;
      const __m512 k0 = _mm512_load_ps(D[k].x), k1 = _mm512_load_ps(D[k].x + 16), k2 = _mm512_load_ps(D[k].x + 32);
      for (int i = 0; i < n; i++) {
        const float t = D[i].x[k];
        if (t > 1e5f) continue;
        const __m512 v = _mm512_set1_ps(t);
        _mm512_store_ps(D[i].x, _mm512_min_ps(_mm512_load_ps(D[i].x), _mm512_add_ps(v, k0)));
        _mm512_store_ps(D[i].x + 16, _mm512_min_ps(_mm512_load_ps(D[i].x + 16), _mm512_add_ps(v, k1)));
        _mm512_store_ps(D[i].x + 32, _mm512_min_ps(_mm512_load_ps(D[i].x + 32), _mm512_add_ps(v, k2)));
      }
    }
  }
  bool may0(int i) const { return type[i] <= LF; }
  bool may1(int i) const { return type[i] == ALONE || type[i] == LT || type[i] == LF || type[i] == UT || type[i] == UF; }

  // w has been set up for a board and a family. False if this kind of walk is not covered
  bool setup(Walk2& w) {
    if (!w.ready || w.above || w.deepCount || w.fam->pairA >= 0) return false;
    n = 0, memset(at, -1, sizeof at), nodes = U0 = L0 = 0, swaps.clear(), variants.clear();
    const Walk2::Pos& s = w.s0;
    const u64 up = ~s.y & w.play, lo = s.y & w.play;
    for (u64 t = w.enter | 1ULL << w.p0; t; t &= t - 1) {
      const int q = __builtin_ctzll(t);
      if (n >= M) return false;
      at[q] = n, sq[n++] = q;
    }
    start = at[w.p0], offset = w.offset0, mean = w.half - PC(s.lost) / 2.f, sizeUp = w.sizes[0];
    const u64 noVisit = rev64(w.H & ~(s.v0 | s.v1));
    u64 moves = 0;   // squares that may change their group because somebody can wait opposite them
    for (int i = 0; i < n; i++) if (at[63 - sq[i]] >= 0 || w.p0 == 63 - sq[i]) moves |= 1ULL << sq[i];
    for (int i = 0; i < n; i++) {
      const int q = sq[i];
      const u64 b = 1ULL << q;
      left[i] = w.enter >> q & 1 ? Walk2::left(s, q) : 0;
      nodes |= 1ULL << i;
      if (up >> q & 1) U0 |= 1ULL << i;
      if (lo >> q & 1) L0 |= 1ULL << i;
      if (lo >> q & 1 && moves >> q & 1) U0 |= 1ULL << i;    // lifted by a wait on the opposite square: then it stands in both, for the bound
      if (up >> q & 1 && moves >> q & 1) L0 |= 1ULL << i;
      const bool low = lo >> (63 - q) & 1, limited = w.limited >> q & 1 && !(noVisit >> q & 1), top = w.top >> q & 1;
      type[i] = w.lone & b ? ALONE : low ? (limited ? top ? LT : LB : LF) : limited ? top ? UT : UB : UF;
      KN[i] = S1[i] = S2[i] = 0;
    }
    auto set = [&](u64 x) { u64 r = 0; for (x &= w.enter; x; x &= x - 1) if (const int k = at[__builtin_ctzll(x)]; k >= 0) r |= 1ULL << k; return r; };
    for (int i = 0; i < n; i++) KN[i] = set(KNIGHT[(int)sq[i]]), S1[i] = set(STEP1[(int)sq[i]]), S2[i] = set(STEP2[(int)sq[i]]);
    // the variants: the dance begins on f in the upper group, which is the lower one of the start
    auto variantOf = [&](int with, int m, int gone) {
      for (int k = 0; k < (int)variants.size(); k++) if (variants[k].with == with && variants[k].m == m && variants[k].gone == gone) return k;
      Variant v;
      v.with = with, v.m = m, v.gone = gone;
      for (auto& e : v.end) fill(e, e + M, NO);
      u64 v0 = s.v0, v1 = s.v1;
      if (m >= 0) useVisit(v0, v1, m);
      const u64 lost = gone >= 0 ? 1ULL << gone : 0, x = with < 0 ? 0 : 1ULL << with, U1 = L0 | x, L1 = U0 & ~x, first = w.starts & rev64(w.top);
      auto put = [&](const float* cost0, int kind) {
        for (u64 t = first; t; t &= t - 1) {
          const int f = __builtin_ctzll(t);
          if (cost0[f] > 1e5) continue;
          for (int i = 0; i < n; i++) if ((U1 >> i & 1 && KNIGHT[f] >> sq[i] & 1) || (L1 >> i & 1 && STEP2[f] >> sq[i] & 1)) v.end[kind][i] = max(v.end[kind][i], -cost0[f]);
        }
      };
      const Walk2::Losses& L = w.losses(v0, v1, lost);
      put(L.cost0, 0);
      for (auto& al : w.also) {
        const int via = al.f->via;
        int kind = 0;
        if (via > 0 && via != w.fam->via) {
          const int k = at[via];
          if (k < 0 || !((al.f->lastUp ? U1 : L1) >> k & 1)) continue;
          kind = via == 62 ? 1 : 2;
        }
        put(w.lossesOf(al, v0, v1, lost).cost0, kind);
      }
      if (variants.size() >= 2 * M) return -1;
      variants.push_back(v);
      return (int)variants.size() - 1;
    };
    variantOf(-1, -1, -1);
    // exchanges at offset 1
    const float base = 3 * w.sizes[0] + 3;
    const u64 visits = s.v0 | s.v1;
    auto addSwap = [&](Swap x, int m, int gone = -1) {
      const int A = x.A;
      const u64 lower = U0, higher = L0;
      x.exits = (set(KNIGHT[A]) & lower) | (set(x.d2 == 2 ? STEP1[A] : STEP2[A]) & higher);
      if (x.high && x.strayNode >= 0) x.exits &= ~(1ULL << x.strayNode);
      if (!x.exits || swaps.size() >= 5 * M) return;
      const int v = variantOf(x.with, m, gone);
      if (v < 0) return;
      x.variant = v;
      swaps.push_back(x);
    };
    const float lossNow = w.losses(s.v0, s.v1, 0).loss;
    auto extra = [&](int m) { return w.lossWithout(s, m) - lossNow; };
    const int upCount = PC(up);
    for (int i = 0; i < n; i++) {   // the knight waits on a square off the dance
      if (!(U0 >> i & 1) || !(Walk2::swapOn >> sq[i] & 1)) continue;
      const int A = sq[i], O = 63 - A;
      Swap x{};
      x.A = A, x.O = O, x.node = i, x.with = x.counts = x.strayNode = -1;
      if (type[i] == ALONE) {
        for (int levels = 3; levels >= 2; levels--) x.levels = levels, x.d2 = levels - 1, x.high = 0, x.gain = base + (levels - 3) * upCount, addSwap(x, -1);
        continue;
      }
      if (!(visits >> O & 1) || O == 63 || type[i] == LB || type[i] == UB) continue;
      const int m = w.H >> O & 1 ? O : -1;
      if (m >= 0 && extra(O) > 200) continue;
      x.strayNode = at[O], x.with = i;
      x.counts = i;
      for (int levels = 3; levels >= 2; levels--) x.levels = levels, x.d2 = levels - 1, x.high = 1, x.gain = base + (levels - 3) * (upCount - 1), addSwap(x, m);
      if (type[i] == LT || type[i] == LF) x.levels = 2, x.d2 = 1, x.high = 2, x.counts = -1, x.gain = base - upCount, addSwap(x, m);
    }
    for (u64 t = w.H & w.play & visits; t; t &= t - 1) {   // the knight waits on a dance square
      const int A = __builtin_ctzll(t), O = 63 - A;
      if (!(Walk2::swapOn >> A & 1)) continue;
      if (extra(A) > 200) continue;
      const int j = at[O];
      const bool alive = w.play >> O & 1;
      if (!alive) continue;
      Swap x{};
      x.A = A, x.O = O, x.node = -1, x.with = x.counts = x.strayNode = -1;
      u64 from = 0;
      for (int i = 0; i < n; i++) if ((U0 >> i & 1 && KNIGHT[A] >> sq[i] & 1) || (L0 >> i & 1 && STEP2[A] >> sq[i] & 1)) from |= 1ULL << i;
      x.from = from;
      if (!from) continue;
      const bool lowA = lo >> A & 1, limited = w.limited >> O & 1, top = w.top >> O & 1;
      if (lowA && j < 0) continue;     // nobody can lift it
      if (j >= 0 && left[j] > 0 && !(limited && !top)) {   // O is fetched
        x.strayNode = j, x.counts = j;
        if (up >> O & 1) { x.with = j; for (int levels = 3; levels >= 2; levels--) x.levels = levels, x.d2 = levels - 1, x.high = 1, x.gain = base + (levels - 3) * (upCount - 1), addSwap(x, A); }
        else x.levels = 2, x.d2 = 1, x.high = 2, x.gain = base - upCount, addSwap(x, A);
      }
      if (!(limited && top) && O != 63 && Walk2::mostLost > 0) {   // O is given up
        x.high = 0, x.with = x.counts = -1, x.strayNode = j;
        for (int levels = 3; levels >= 2; levels--) x.levels = levels, x.d2 = levels - 1, x.gain = base + (levels - 3) * (upCount - (int)(up >> O & 1)), addSwap(x, A, O);
      }
    }
    for (int i = 0; i < M; i++) mu[i] = a[i] = b[i] = c[i] = 0;
    return !swaps.empty();
  }

  // W: the knight has just come to node i and may wait there
  float fresh(const Row* V, const float* gain, u64 waitU, u64 waitL, int d, int i) const {
    float v = V[d - 1].x[i];
    if ((d == 2 ? waitU : waitL) >> i & 1) v = max(v, gain[i] + V[2 - d].x[i]);
    return v;
  }
  void after(const Variant& va, Half& h) const {   // everything after the exchange (and the fetch)
    const u64 x = va.with < 0 ? 0 : 1ULL << va.with, U = L0 | x, L = U0 & ~x;
    ways(U, L, 1, h.D[0]), ways(U, L, 2, h.D[1]);
    alignas(64) float e[M], gU[M], gL[M], t[M];
    for (int j = 0; j < M; j++) {
      const bool ok = j < n && may1(j) && !(x >> j & 1);
      gU[j] = ok && U >> j & 1 ? gain1[j] : NO, gL[j] = ok && L >> j & 1 ? gain1[j] : NO;
    }
    const float g8 = at[62] < 0 ? FAR : mu[(int)at[62]] + EPS, h7 = at[55] < 0 ? FAR : mu[(int)at[55]] + EPS;
    float* e1 = h.end.x;
    for (int j = 0; j < M; j++) e1[j] = max(va.end[0][j], max(va.end[1][j] - g8, va.end[2][j] - h7));
    for (int i = 0; i < M; i++) e[i] = i < n ? max(e1[i], maxOver(h.D[0][i].x, e1)) : NO;
    for (int i = 0; i < M; i++) h.V[0].x[i] = e[i], h.V[1].x[i] = NO;
    for (int k = 0; k < rounds; k++) {
      bool any = false;
      for (int j = 0; j < M; j++) t[j] = gU[j] + h.V[0].x[j];
      for (int i = 0; i < n; i++) { const float v = maxOver(h.D[1][i].x, t); if (v > h.V[1].x[i] + 1e-4f) h.V[1].x[i] = v, any = true; }
      if (!any) break;
      any = false;
      for (int j = 0; j < M; j++) t[j] = gL[j] + h.V[1].x[j];
      for (int i = 0; i < n; i++) { const float v = maxOver(h.D[0][i].x, t); if (v > h.V[0].x[i] + 1e-4f) h.V[0].x[i] = v, any = true; }
      if (!any) break;
    }
  }
  struct Move1 { int kind, at, down, exit; float v; };   // a fetch: from node `at`, sinks `down` levels, then to `exit`
  // best fetch from a stray state: z is the node from which the knight steps on O
  float fetchAt(const Swap& x, const Half& h, int d, int high, int z, int& down, int& exit) const {
    const u64 j = x.with < 0 ? 0 : 1ULL << x.with, U = L0 | j, L = U0 & ~j;   // groups after the fetch
    const bool upper = L0 >> z & 1, lower = U0 >> z & 1;
    const u64 one = STEP1[x.O], two = STEP2[x.O];
    const bool can = d == 2 ? upper && ((high == 2 ? one : two) >> sq[z] & 1) : high == 1 && ((upper && two >> sq[z] & 1) || (lower && one >> sq[z] & 1));
    if (!can) return NO;
    float best = NO;
    const u64 waitU = waits(U, j), waitL = waits(L, j);
    for (int k = high; k <= (d == 2 && high == 1 ? 2 : high); k++) {
      u64 to = 0;
      for (int i = 0; i < n; i++) {
        if (left[i] <= 0 || i == x.strayNode || i == x.node) continue;
        const u64 bq = 1ULL << sq[i];
        if (k > high ? (two & bq) != 0 : ((KNIGHT[x.O] & bq) && (L0 >> i & 1)) || (((d == 2 ? one : two) & bq) && (U0 >> i & 1))) to |= 1ULL << i;
      }
      for (; to; to &= to - 1) {
        const int i = __builtin_ctzll(to);
        const float v = k - mu[i] - EPS + fresh(h.V, gain1, waitU, waitL, d, i);
        if (v > best) best = v, down = k, exit = i;
      }
    }
    if (x.strayNode >= 0) best -= mu[(int)x.strayNode] + EPS;
    return best;
  }
  u64 waits(u64 group, u64 without) const { u64 r = 0; for (u64 t = group & ~without & nodes; t; t &= t - 1) if (may1(__builtin_ctzll(t))) r |= t & -t; return r; }
  float valueOf(const Swap& x, int k, int* exitTo = nullptr) {   // the exchange x and all that follows
    float best = NO;
    const Half &h0 = half[0], &h = half[(int)x.variant];
    const float gain = x.gain + (x.counts >= 0 ? gain1[(int)x.counts] - mean : 0);
    if (!x.high) {
      const u64 wU = waits(L0, 0), wL = waits(U0, 0);
      for (u64 t = x.exits; t; t &= t - 1) { const int i = __builtin_ctzll(t); const float v = -mu[i] - EPS + fresh(h.V, gain1, wU, wL, x.d2, i); if (v > best) { best = v; if (exitTo) *exitTo = i; } }
      return best < NO / 2 ? NO : best + gain;
    }
    Stray& s = stray[k];
    // squares of the pair get no wait before the fetch
    const u64 pair = (x.node >= 0 ? 1ULL << x.node : 0) | (x.strayNode >= 0 ? 1ULL << x.strayNode : 0), wU = waits(L0, pair), wL = waits(U0, pair);
    alignas(64) float f[M], g[M];
    int d0, e0;
    auto fetches = [&](int d, int high, Row& to) {
      for (int j = 0; j < M; j++) f[j] = j < n ? fetchAt(x, h, d, high, j, d0, e0) : NO;
      for (int i = 0; i < M; i++) to.x[i] = i < n ? max(f[i], maxOver(h0.D[d - 1][i].x, f)) : NO;
    };
    auto wait = [&](int d, u64 on, const Row& next, Row& to, bool add) {
      for (int j = 0; j < M; j++) g[j] = j < n && on >> j & 1 ? gain1[j] + next.x[j] : NO;
      for (int i = 0; i < n; i++) { const float v = maxOver(h0.D[d - 1][i].x, g); to.x[i] = add ? max(to.x[i], v) : v; }
    };
    fetches(2, 2, s.S22);
    wait(1, wL, s.S22, s.S12, false);
    if (x.high == 2) {          // offset 1, two levels above
      for (u64 t = x.exits; t; t &= t - 1) {
        const int i = __builtin_ctzll(t);
        float v = s.S12.x[i];
        if (wL >> i & 1) v = max(v, gain1[i] + s.S22.x[i]);
        if (v - mu[i] - EPS > best) { best = v - mu[i] - EPS; if (exitTo) *exitTo = i; }
      }
      return best < NO / 2 ? NO : best + gain;
    }
    fetches(2, 1, s.F21);
    s.S21 = s.F21;
    wait(2, wU, s.S12, s.S21, true);
    if (x.d2 == 2) {
      for (u64 t = x.exits; t; t &= t - 1) {
        const int i = __builtin_ctzll(t);
        float v = s.S21.x[i];
        if (wU >> i & 1) v = max(v, gain1[i] + s.S12.x[i]);
        if (v - mu[i] - EPS > best) { best = v - mu[i] - EPS; if (exitTo) *exitTo = i; }
      }
      return best < NO / 2 ? NO : best + gain;
    }
    fetches(1, 1, s.F11);
    s.S11 = s.F11;
    wait(1, wL, s.S21, s.S11, true);
    for (u64 t = x.exits; t; t &= t - 1) {
      const int i = __builtin_ctzll(t);
      float v = s.S11.x[i];
      if (wL >> i & 1) v = max(v, gain1[i] + s.S21.x[i]);
      if (v - mu[i] - EPS > best) { best = v - mu[i] - EPS; if (exitTo) *exitTo = i; }
    }
    return best < NO / 2 ? NO : best + gain;
  }
  void gains() {
    for (int i = 0; i < M; i++) gain0[i] = gain1[i] = NO;
    for (int i = 0; i < n; i++) {
      gain0[i] = mean + 3 - (type[i] == ALONE ? 0 : a[i] + c[i]);
      gain1[i] = mean + (type[i] == LT || type[i] == LF ? c[i] : type[i] == UT || type[i] == UF ? -b[i] : 0);
    }
  }
  double constant() const {
    double r = 0;
    for (int i = 0; i < n; i++) r += (double)mu[i] * left[i] + (type[i] >= LT && type[i] <= LF ? a[i] : type[i] == UT || type[i] == UF ? b[i] : 0);
    return r;
  }
  // the longest path at these prices. only: variants to look at (the others keep their old values, then the result is no bound)
  double evaluate(const vector<char>* only = nullptr) {
    evaluations++;
    gains();
    ways(U0, L0, 1, D0[0]), ways(U0, L0, 2, D0[1]);
    for (int v = 0; v < (int)variants.size(); v++) if (!only || !v || (*only)[v]) after(variants[v], half[v]);
    for (int k = 0; k < (int)swaps.size(); k++) if (auto& x = swaps[k]; !only || (*only)[(int)x.variant]) x.now = valueOf(x, k);
    alignas(64) float gU[M], gL[M], X[M], Y[M], t[M];
    for (int j = 0; j < M; j++) gU[j] = j < n && U0 >> j & 1 && may0(j) ? gain0[j] : NO, gL[j] = j < n && L0 >> j & 1 && may0(j) ? gain0[j] : NO;
    double best = NO;
    for (int v = 0; v < 2; v++) {   // the exchange sinks 3 levels or 2; in the second case every wait before it costs a minute
      const int levels = 3 - v;
      for (int j = 0; j < M; j++) X[j] = Y[j] = NO;
      for (auto& x : swaps) if (x.levels == levels) {
        if (x.node >= 0) X[(int)x.node] = max(X[(int)x.node], x.now);
        else for (u64 f = x.from; f; f &= f - 1) { const int j = __builtin_ctzll(f); Y[j] = max(Y[j], x.now); }
      }
      Row* V = V0[v];
      alignas(64) float e[M];
      for (int j = 0; j < M; j++) t[j] = max(X[j], Y[j]);
      for (int i = 0; i < M; i++) e[i] = i < n ? max(Y[i], maxOver(D0[0][i].x, t)) : NO;
      for (int i = 0; i < M; i++) V[0].x[i] = e[i], V[1].x[i] = NO;
      for (int k = 0; k < rounds; k++) {
        bool any = false;
        for (int j = 0; j < M; j++) t[j] = gU[j] - v + V[0].x[j];
        for (int i = 0; i < n; i++) { const float y = maxOver(D0[1][i].x, t); if (y > V[1].x[i] + 1e-4f) V[1].x[i] = y, any = true; }
        if (!any && k) break;
        any = false;
        for (int j = 0; j < M; j++) t[j] = gL[j] - v + V[1].x[j];
        for (int i = 0; i < n; i++) { const float y = maxOver(D0[0][i].x, t); if (y > V[0].x[i] + 1e-4f) V[0].x[i] = y, any = true; }
        if (!any) break;
      }
      float r = V[offset - 1].x[start];
      if (offset == 1) r = max(r, X[start]);
      if ((offset == 2 ? gU : gL)[start] > NO / 2) r = max(r, (offset == 2 ? gU : gL)[start] - v + V[2 - offset].x[start]);
      if (r > best) best = r, bestKind = v;
    }
    return best;
  }
  int bestKind = 0;
  // what the longest path uses
  float used[M];
  int8_t x0[M], x1[M];
  int waitsUsed = 0;
  void walkTo(const Row* D, u64 U, u64 L, int d, int i, int j) {   // counts the visits on the cheapest way from i to j
    for (int k = 0; k < 40; k++) {
      int next = -1;
      float best = FAR;
      for (u64 t = go(i, U, L, d); t; t &= t - 1) {
        const int q = __builtin_ctzll(t);
        if (left[q] <= 0) continue;
        const float v = mu[q] + EPS + (q == j ? 0 : D[q].x[j]);
        if (v < best) best = v, next = q;
      }
      if (next < 0) return;
      used[next]++;
      if (next == j) return;
      i = next;
    }
  }
  void trace() {
    for (int i = 0; i < M; i++) used[i] = 0, x0[i] = x1[i] = 0;
    waitsUsed = 0;
    const int v = bestKind, levels = 3 - v;
    const Row* V = V0[v];
    alignas(64) float gU[M], gL[M], X[M], Y[M], t[M];
    for (int j = 0; j < M; j++) gU[j] = j < n && U0 >> j & 1 && may0(j) ? gain0[j] - v : NO, gL[j] = j < n && L0 >> j & 1 && may0(j) ? gain0[j] - v : NO, X[j] = Y[j] = NO;
    int xs[M], ys[M];
    for (int k = 0; k < (int)swaps.size(); k++) if (auto& x = swaps[k]; x.levels == levels) {
      if (x.node >= 0) { if (x.now > X[(int)x.node]) X[(int)x.node] = x.now, xs[(int)x.node] = k; }
      else for (u64 f = x.from; f; f &= f - 1) { const int j = __builtin_ctzll(f); if (x.now > Y[j]) Y[j] = x.now, ys[j] = k; }
    }
    int i = start, d = offset, swap = -1;
    bool freshHere = true;
    for (int guard = 0; guard < 60; guard++) {
      // choices: exchange (offset 1), wait
      float best = NO;
      int kind = -1, to = -1, arg;
      if (d == 1) {
        if (freshHere && X[i] > best) best = X[i], kind = 0, to = i;
        if (Y[i] > best) best = Y[i], kind = 1, to = i;
        for (int j = 0; j < M; j++) t[j] = max(X[j], Y[j]);
        const float y = maxOver(D0[0][i].x, t, arg, n);
        if (y > best) best = y, kind = X[arg] >= Y[arg] ? 2 : 3, to = arg;
      }
      const float* g = d == 2 ? gU : gL;
      for (int j = 0; j < M; j++) t[j] = g[j] + V[2 - d].x[j];
      if (freshHere && t[i] > best) best = t[i], kind = 4, to = i;
      const float y = maxOver(D0[d - 1][i].x, t, arg, n);
      if (y > best) best = y, kind = 5, to = arg;
      if (kind < 0 || best < NO / 2) return;
      if (kind == 2 || kind == 3 || kind == 5) walkTo(D0[d - 1], U0, L0, d, i, to);
      if (kind < 4) { swap = kind == 0 || kind == 2 ? xs[to] : ys[to]; break; }
      i = to, x0[i]++, waitsUsed++, d = 3 - d, freshHere = false;
    }
    if (swap < 0) return;
    const Swap& x = swaps[swap];
    int exit = -1;
    valueOf(x, swap, &exit);
    if (exit < 0) return;
    used[exit]++, i = exit, freshHere = true, d = x.d2;
    if (x.counts >= 0) x1[(int)x.counts]++;
    const Half& h0 = half[0];
    const Half& h = half[(int)x.variant];
    if (x.high) {
      const Stray& s = stray[swap];
      const u64 pair = (x.node >= 0 ? 1ULL << x.node : 0) | (x.strayNode >= 0 ? 1ULL << x.strayNode : 0), wU = waits(L0, pair), wL = waits(U0, pair);
      int high = x.high;
      for (int guard = 0; guard < 4; guard++) {
        // fetch now, or wait once more
        float best = NO;
        int kind = -1, to = -1, down = 0, out = -1;
        if (!(d == 1 && high == 2)) {
          float f[M];
          int dn[M], ex[M];
          for (int j = 0; j < n; j++) f[j] = fetchAt(x, h, d, high, j, dn[j], ex[j]);
          if (f[i] > best) best = f[i], kind = 0, to = i, down = dn[i], out = ex[i];
          for (int j = 0; j < n; j++) if (const float y = f[j] - h0.D[d - 1][i].x[j]; y > best) best = y, kind = 1, to = j, down = dn[j], out = ex[j];
        }
        if (!(d == 2 && high == 2)) {
          const Row& next = d == 2 ? s.S12 : high == 2 ? s.S22 : s.S21;
          const u64 on = d == 2 ? wU : wL;
          if (freshHere && on >> i & 1 && gain1[i] + next.x[i] > best) best = gain1[i] + next.x[i], kind = 2, to = i;
          for (int j = 0; j < n; j++) if (on >> j & 1) if (const float y = gain1[j] + next.x[j] - h0.D[d - 1][i].x[j]; y > best) best = y, kind = 3, to = j;
        }
        if (kind < 0 || best < NO / 2) return;
        if (kind & 1) walkTo(h0.D[d - 1], L0, U0, d, i, to);
        if (kind < 2) {
          if (x.strayNode >= 0) used[(int)x.strayNode]++;
          used[out]++, i = out, freshHere = true;
          (void)down;
          break;
        }
        i = to, x1[i]++, waitsUsed++, freshHere = false;
        if (d == 2) high++;
        d = 3 - d;
      }
    }
    const u64 xb = x.with < 0 ? 0 : 1ULL << x.with, U = L0 | xb, L = U0 & ~xb;
    const u64 wU = waits(U, xb), wL = waits(L, xb);
    for (int guard = 0; guard < 60; guard++) {
      float best = NO;
      int kind = -1, to = -1;
      if (d == 1) {
        if (h.end.x[i] > best) best = h.end.x[i], kind = 0;
        for (int j = 0; j < n; j++) if (const float y = h.end.x[j] - h.D[0][i].x[j]; y > best) best = y, kind = 1, to = j;
      }
      const u64 on = d == 2 ? wU : wL;
      if (freshHere && on >> i & 1 && gain1[i] + h.V[2 - d].x[i] > best) best = gain1[i] + h.V[2 - d].x[i], kind = 2, to = i;
      for (int j = 0; j < n; j++) if (on >> j & 1) if (const float y = gain1[j] + h.V[2 - d].x[j] - h.D[d - 1][i].x[j]; y > best) best = y, kind = 3, to = j;
      if (kind < 0 || best < NO / 2) return;
      if (kind & 1) walkTo(h.D[d - 1], U, L, d, i, to);
      if (kind < 2) {   // an ending over g8 or h7 takes a visit there
        const int e = kind ? to : i;
        const Variant& va = variants[x.variant];
        if (at[62] >= 0 && h.end.x[e] == va.end[1][e] - (mu[(int)at[62]] + EPS)) used[(int)at[62]]++;
        else if (at[55] >= 0 && h.end.x[e] == va.end[2][e] - (mu[(int)at[55]] + EPS)) used[(int)at[55]]++;
        return;
      }
      i = to, x1[i]++, waitsUsed++, freshHere = false, d = 3 - d;
    }
  }
  // ---- the bound of every position of the search ----
  const Walk2* walk = nullptr;
  float visitTable[8][256];              // prices of the visits left, by bytes of a bitboard
  float statusTable[2][8][256];          // before / after the exchange: prices of the conditions, by bytes of `y`
  float statusBase[2];
  float lossGap[2 * M];                  // what the dance loses in every variant
  int8_t variantAt[M], variantOfDance[64], swapAt[64];
  int lowStart = 0;
  void prepare(Walk2& w) {   // after solve()
    walk = &w;
    float m[64] = {}, in[2][64] = {}, out[2][64] = {};   // of a square; of the condition for q if its opposite is in `y` / is not
    statusBase[0] = statusBase[1] = 0;
    for (int i = 0; i < n; i++) {
      m[(int)sq[i]] = mu[i];
      const int O = 63 - sq[i];
      switch (type[i]) {
        case LT: case LF: in[0][O] = a[i], out[0][O] = -c[i], out[1][O] = -c[i]; break;
        case LB: in[0][O] = a[i]; break;
        case UT: case UF: statusBase[0] += b[i], out[1][O] = b[i]; break;
        default: break;
      }
    }
    for (int k = 0; k < 8; k++) for (int x = 0; x < 256; x++) {
      float v = 0, s0 = 0, s1 = 0;
      for (int j = 0; j < 8; j++) { const int q = 8 * k + j; if (x >> j & 1) v += m[q], s0 += in[0][q], s1 += in[1][q]; else s0 += out[0][q], s1 += out[1][q]; }
      visitTable[k][x] = v, statusTable[0][k][x] = s0, statusTable[1][k][x] = s1;
    }
    memset(variantAt, 0, sizeof variantAt), memset(variantOfDance, 0, sizeof variantOfDance), memset(swapAt, -1, sizeof swapAt);
    for (int k = 0; k < (int)variants.size(); k++) {
      const auto& v = variants[k];
      u64 v0 = w.s0.v0, v1 = w.s0.v1;
      if (v.m >= 0) useVisit(v0, v1, v.m);
      lossGap[k] = w.losses(v0, v1, v.gone >= 0 ? 1ULL << v.gone : 0).loss - w.loss;
      if (v.with >= 0) variantAt[v.with] = k;
      else if (v.m >= 0) variantOfDance[v.m] = k;
    }
    for (int k = 0; k < (int)swaps.size(); k++) if (swaps[k].high && (swapAt[(int)swaps[k].O] < 0 || (swaps[k].high == 1 && swaps[k].d2 == 1))) swapAt[(int)swaps[k].O] = k;
    lowStart = PC(w.s0.y);
  }
  float total(const Walk2::Pos& s) const override {
    const int i = at[(int)s.pos], d = s.offset;
    if (i < 0) return s.value - 50;   // on a dance square, on the way to an exchange
    float r = s.value;
    for (int k = 0; k < 8; k++) r += visitTable[k][s.v0 >> 8 * k & 255] + 2 * visitTable[k][s.v1 >> 8 * k & 255];
    const int half1 = s.more ? 0 : 1;
    r += statusBase[half1];
    for (int k = 0; k < 8; k++) r += statusTable[half1][k][s.y >> 8 * k & 255];
    if (s.more) {
      const int waits = lowStart - PC(s.y);
      float v = max(V0[0][d - 1].x[i], V0[1][d - 1].x[i] - waits);
      if (!s.waited && may0(i) && (d == 2 ? U0 : L0) >> i & 1) v = max(v, gain0[i] + max(V0[0][2 - d].x[i], V0[1][2 - d].x[i] - waits - 1));
      return r + v;
    }
    if (s.stray) {
      const int k = swapAt[(int)s.strayAt];
      if (k < 0) return r - 60;
      const Swap& x = swaps[k];
      const Stray& t = stray[k];
      const u64 pair = (x.node >= 0 ? 1ULL << x.node : 0) | (x.strayNode >= 0 ? 1ULL << x.strayNode : 0);
      const bool mayWait = !s.waited && may1(i) && !(pair >> i & 1) && (d == 2 ? L0 : U0) >> i & 1;
      float v;
      if (d == 2) v = s.stray == 2 ? t.S22.x[i] : max(t.S21.x[i], mayWait ? gain1[i] + t.S12.x[i] : NO);
      else v = s.stray == 2 ? max(t.S12.x[i], mayWait ? gain1[i] + t.S22.x[i] : NO) : s.stray == 1 ? max(t.S11.x[i], mayWait ? gain1[i] + t.S21.x[i] : NO) : NO;
      return r + v + lossGap[(int)x.variant];
    }
    // which variant?
    int k = 0;
    const u64 used = ((walk->s0.v0 ^ s.v0) | (walk->s0.v1 ^ s.v1)) & walk->H;
    if (used) { const int m = __builtin_ctzll(used), O = at[63 - m]; k = O >= 0 && variantAt[O] && (walk->upper(s) >> (63 - m) & 1) ? variantAt[O] : variantOfDance[m]; }
    const Half& h = half[k];
    const u64 xb = variants[k].with < 0 ? 0 : 1ULL << variants[k].with;
    float v = h.V[d - 1].x[i];
    if (!s.waited && may1(i) && !(xb >> i & 1) && (d == 2 ? L0 | xb : U0 & ~xb) >> i & 1) v = max(v, gain1[i] + h.V[2 - d].x[i]);
    return r + v + lossGap[k];
  }
  // moves the prices until the bound stops falling. target: minutes of a walk that is known or wanted (`best` of walk2.h): below that the bound is low enough
  double solve(int iterations, double target, double stopBelow = -1e18) {
    float bm[M], ba[M], bb[M], bc[M], gm[M] = {}, ga[M] = {}, gb[M] = {}, gc[M] = {};
    bound = 1e9;
    static const float keep = getenv("WB_KEEP") ? atof(getenv("WB_KEEP")) : 0.6f, shrink = getenv("WB_SHRINK") ? atof(getenv("WB_SHRINK")) : 0.7f, first = getenv("WB_FIRST") ? atof(getenv("WB_FIRST")) : 1.f;
    static const int patience = getenv("WB_PATIENCE") ? atoi(getenv("WB_PATIENCE")) : 12;
    double theta = first;
    int since = 0;
    vector<char> on(2 * M, 1);
    for (int it = 0; it < iterations; it++) {
      const bool full = it % 8 == 0 || variants.size() < 5;
      const double v = evaluate(full ? nullptr : &on), total = v + constant();
      if (v < NO / 2) return bound = v;   // no walk at all
      if (full) {
        double top = NO;
        for (int k = 0; k < (int)variants.size(); k++) { float t = NO; for (auto& x : swaps) if (x.variant == k) t = max(t, x.now); half[k].top = t, top = max(top, (double)t); }
        for (int k = 0; k < (int)variants.size(); k++) on[k] = half[k].top > top - 45;
      }
      if (full || total < bound) {
        const double sure = full ? total : evaluate() + constant();
        if (sure < bound - 0.01) {
          if (sure < bound - 0.3) since = 0; else since++;
          bound = sure, memcpy(bm, mu, sizeof bm), memcpy(ba, a, sizeof ba), memcpy(bb, b, sizeof bb), memcpy(bc, c, sizeof bc);
        } else since++;
      } else since++;
      if (bound < stopBelow) break;
      if (since > patience) { theta *= shrink, since = 0; if (theta < 0.002) break; memcpy(mu, bm, sizeof bm), memcpy(a, ba, sizeof ba), memcpy(b, bb, sizeof bb), memcpy(c, bc, sizeof bc); fill(gm, gm + M, 0.f), fill(ga, ga + M, 0.f), fill(gb, gb + M, 0.f), fill(gc, gc + M, 0.f); continue; }
      trace();
      double norm = 0;
      for (int i = 0; i < n; i++) {
        gm[i] = keep * gm[i] + (left[i] - used[i]);
        if (mu[i] <= 0 && gm[i] > 0) gm[i] = 0;
        norm += gm[i] * gm[i];
        if (type[i] >= LT && type[i] <= LF) {
          ga[i] = keep * ga[i] + (1 - x0[i]);
          if (type[i] != LB && a[i] <= 0 && ga[i] > 0) ga[i] = 0;
          norm += ga[i] * ga[i];
          if (type[i] != LB) { gc[i] = keep * gc[i] + (x1[i] - x0[i]); if (type[i] == LF && c[i] >= 0 && gc[i] < 0) gc[i] = 0; norm += gc[i] * gc[i]; }
        } else if (type[i] == UT || type[i] == UF) {
          gb[i] = keep * gb[i] + (1 - x1[i]);
          if (type[i] == UF && b[i] <= 0 && gb[i] > 0) gb[i] = 0;
          norm += gb[i] * gb[i];
        }
      }
      if (norm < 1e-9) break;   // nothing is violated: the path is a walk
      const float step = theta * max(2.0, total - target) / norm;
      for (int i = 0; i < n; i++) {
        mu[i] = max(0.f, mu[i] - step * gm[i]);
        if (type[i] >= LT && type[i] <= LF) {
          a[i] -= step * ga[i];
          if (type[i] != LB) { a[i] = max(0.f, a[i]), c[i] -= step * gc[i]; if (type[i] == LF) c[i] = min(0.f, c[i]); }
        } else if (type[i] == UT || type[i] == UF) { b[i] -= step * gb[i]; if (type[i] == UF) b[i] = max(0.f, b[i]); }
      }
    }
    memcpy(mu, bm, sizeof bm), memcpy(a, ba, sizeof ba), memcpy(b, bb, sizeof bb), memcpy(c, bc, sizeof bc);
    evaluate();
    return bound;
  }
};
