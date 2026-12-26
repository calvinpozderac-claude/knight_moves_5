// A look ahead for the merge: what the position would be worth if every level that is left could still be sent to
// either of the two final groups. The board network values such an imagined board, and the best choice is found by
// flipping one level at a time. It sees what the walk will need, which the hand-made score of the beam does not.
#pragma once
#include "families.h"
#include "valuenet.h"

struct LookAhead {
  static const int D1 = ValueNet::D1;
  const ValueNet* net;
  int last;
  vector<float> table;  // [pair][visits of k][visits of o][group of k][group of o]: part of the first layer
  float base[D1];
  u64 dance, wanted;  // dance squares that belong into the upper group of the board

  void set(const ValueNet& n, const Families::Family& f) {
    net = &n;
    wanted = 0;
    for (u64 t = f.squares; t; t &= t - 1) {
      int q = __builtin_ctzll(t);
      if ((((q % 8 + q / 8) & 1) == Families::lowerColour(f)) != (f.flip >> q & 1)) wanted |= 1ULL << q;
    }
    dance = f.squares;
    last = f.last;
    const int side = ValueNet::sideOf(f.last);
    table.assign((size_t)32 * 64 * D1 + 16, 0);
    for (int k = 1; k < 32; k++) {
      for (int vk = 0; vk < 4; vk++)
        for (int vo = 0; vo < 4; vo++)
          for (int gk = 0; gk < 2; gk++)
            for (int go = 0; go < 2; go++) {
              n.addPair(at(k, vk, vo, gk, go), k, f.choice[k], side, gk * 4 + vk, go * 4 + vo, 1);
            }
    }
    memcpy(base, n.b1, sizeof base);
    n.addRow(base, ValueNet::OFFSET + 1);
    n.addRow(base, ValueNet::LAST + f.last);
  }
  float* at(int k, int vk, int vo, int gk, int go) {
    return (float*)(((uintptr_t)table.data() + 63) & ~(uintptr_t)63) +
           (size_t)(((k * 4 + vk) * 4 + vo) * 4 + gk * 2 + go) * D1;
  }
  const float* at(int k, int vk, int vo, int gk, int go) const {
    return const_cast<LookAhead*>(this)->at(k, vk, vo, gk, go);
  }

  struct Sum {
    alignas(64) float a[D1];
  };
  // z: altitudes, b0/b1: visits left, up: squares of the upper group to start from, changed to the best choice found.
  // Returns the minutes of the merge still to come plus the value of the best imagined board; levels: how many there
  // are.
  float eval(const int16_t* z, u64 b0, u64 b1, u64& up, int& levels, Sum& s, int passes = 2) const {
    int low = *min_element(z, z + 64), n = 0, total = 0;
    u64 group[64];
    for (int i = 0; i < 64; i++) total += z[i] - low;
    for (u64 t = ~0ULL; t;) {
      group[n] = atLevel(z, z[__builtin_ctzll(t)]);
      t &= ~group[n++];
    }
    levels = n;
    // every level goes as a whole: by the majority of its squares in the choice we start from
    u64 U = 0;
    for (int i = 0; i < n; i++)
      if (2 * PC(group[i] & up) > PC(group[i])) U |= group[i];
    auto code = [&](int q) { return (int)(b0 >> q & 1) + 2 * (int)(b1 >> q & 1); };
    auto part = [&](int k, u64 u) { return at(k, code(k), code(63 - k), !(u >> k & 1), !(u >> (63 - k) & 1)); };
    memcpy(s.a, base, sizeof base);
    addCorner(s.a, 0, code(0), U & 1, 1);
    addCorner(s.a, 63, code(63), U >> 63 & 1, 1);
    for (int k = 1; k < 32; k++) addTo(s.a, part(k, U), D1);
    float best = net->rest(s.a) - 2 * PC(U);
    for (int pass = 0; pass < passes; pass++) {
      bool changed = false;
      for (int i = 0; i < n; i++) {
        const u64 V = U ^ group[i];
        Sum t = s;
        for (u64 m = (group[i] | rev64(group[i])) & LOW; m; m &= m - 1) {
          int k = __builtin_ctzll(m);
          exchange(t.a, part(k, U), part(k, V), D1);
        }
        if (group[i] & 1) addCorner(t.a, 0, code(0), U & 1, -1), addCorner(t.a, 0, code(0), V & 1, 1);
        if (group[i] >> 63) addCorner(t.a, 63, code(63), U >> 63 & 1, -1), addCorner(t.a, 63, code(63), V >> 63 & 1, 1);
        float v = net->rest(t.a) - 2 * PC(V);
        if (v <= best) continue;
        best = v;
        U = V;
        s = t;
        changed = true;
      }
      if (!changed) break;
    }
    up = U;
    return total + best;
  }
  // a first choice for a position without a parent
  u64 fresh(const int16_t* z, u64 b0, u64 b1) const {
    u64 best = 0, start = 0, big = 0;
    for (int i = 0; i < 64; i++) {
      u64 g = atLevel(z, z[i]);
      if (2 * PC(g & wanted) > PC(g & dance)) start |= g;
      if (PC(g) > PC(big)) big = g;
    }
    float top = -1e9;
    for (u64 up : {start, start ^ big, 0ULL, start | big}) {
      Sum s;
      int levels;
      float v = eval(z, b0, b1, up, levels, s, 6);
      if (v > top) top = v, best = up;
    }
    return best;
  }
  // the same board with the knight on square q (its group and visits as chosen)
  float withKnight(const Sum& s, int q, bool upper) const {
    Sum t = s;
    net->addRow(t.a, ValueNet::KNIGHT_ + q + 64 * !upper);
    return net->rest(t.a) - net->rest(s.a);
  }

 private:
  void addCorner(float* a, int q, int visits, bool upper, float sign) const {
    const float* r = &net->e[(size_t)((q * 3) * 16 + (upper ? 0 : 4) + visits) * D1];
    sign > 0 ? addTo(a, r, D1) : subFrom(a, r, D1);
  }
};
