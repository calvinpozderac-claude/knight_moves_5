// The conditions on groups of squares of plans/patterns.cpp (CUTS=1): a way or a walk with more than `most` visits on a group of squares pays its price. While it is only half done, the beams
// have to know what it will probably pay in the end. The good ones that are known already say how many visits on the squares usually come after so many jumps (or waits).
#pragma once
#include <immintrin.h>
struct Toll {
  static constexpr int MOST = 256, LAYERS = 50, STEPS = 16;
  int n = 0;
  alignas(64) uint64_t squares[MOST];
  int64_t aside[MOST] = {};                    // walks: visits that the dance itself makes on the squares (hops, the last step)
  alignas(64) int64_t most[MOST], all[MOST];   // all: visits that there are on the squares; those that are left are taken off
  float price[MOST];
  vector<float> table;                         // [layer][condition][visits so far, STEPS-1: more than `most`]
  float* row(int layer, int c) { return &table[(size_t)(min(layer, LAYERS - 1) * MOST + c) * STEPS]; }
  const float* row(int layer, int c) const { return &table[(size_t)(min(layer, LAYERS - 1) * MOST + c) * STEPS]; }
  int slot(int c, int visits) const { return max(0, min(STEPS - 1, visits - (int)most[c] + STEPS - 2)); }
  // mean and spread of the visits that are still to come after so many jumps
  void set(int layer, int c, float mean, float spread) {
    float* r = row(layer, c);
    const float s = 1.7f / max(.45f, spread);
    for (int i = 0; i < STEPS - 1; i++) r[i] = price[c] / (1 + exp(-(mean - (STEPS - 1 - i) + .5f) * s));
    r[STEPS - 1] = price[c];
  }
  float at(int layer, uint64_t b0, uint64_t b1, int extra = -1) const {   // b0, b1: visits left; extra: a square with one visit less than that
    const __m512i x0 = _mm512_set1_epi64(b0), x1 = _mm512_set1_epi64(b1), low = _mm512_setzero_si512(), high = _mm512_set1_epi64(STEPS - 1), add = _mm512_set1_epi64(STEPS - 2);
    const __m512i one = _mm512_set1_epi64(extra >= 0 ? 1ULL << extra : 0), per = _mm512_set1_epi64(STEPS);
    const float* t = row(layer, 0);
    __m512i at0 = _mm512_setr_epi64(0, STEPS, 2 * STEPS, 3 * STEPS, 4 * STEPS, 5 * STEPS, 6 * STEPS, 7 * STEPS);
    (void)per;
    __m256 sum = _mm256_setzero_ps();
    for (int c = 0; c < n; c += 8) {
      const __m512i A = _mm512_load_si512(squares + c);
      __m512i v = _mm512_sub_epi64(_mm512_load_si512(all + c), _mm512_add_epi64(_mm512_popcnt_epi64(_mm512_and_si512(x0, A)), _mm512_slli_epi64(_mm512_popcnt_epi64(_mm512_and_si512(x1, A)), 1)));
      v = _mm512_add_epi64(v, _mm512_popcnt_epi64(_mm512_and_si512(one, A)));
      v = _mm512_min_epi64(high, _mm512_max_epi64(low, _mm512_add_epi64(_mm512_sub_epi64(v, _mm512_load_si512(most + c)), add)));
      sum = _mm256_add_ps(sum, _mm512_i64gather_ps(_mm512_add_epi64(v, at0), t + (size_t)c * STEPS, 4));
    }
    alignas(32) float r[8];
    _mm256_store_ps(r, sum);
    return r[0] + r[1] + r[2] + r[3] + r[4] + r[5] + r[6] + r[7];
  }
  // the price of a finished walk; via: a square that is visited once more
  float end(uint64_t b0, uint64_t b1, int via = -1) const {
    float r = 0;
    for (int c = 0; c < n; c++) if (all[c] - __builtin_popcountll(b0 & squares[c]) - 2 * __builtin_popcountll(b1 & squares[c]) + aside[c] + (via >= 0 ? (int)(squares[c] >> via & 1) : 0) > most[c]) r += price[c];
    return r;
  }
  // what one more visit of each square would add
  float steps(int layer, uint64_t b0, uint64_t b1, int extra, float* add) const {
    float sum = 0;
    fill(add, add + 64, 0.f);
    for (int c = 0; c < n; c++) {
      const int v = all[c] - __builtin_popcountll(b0 & squares[c]) - 2 * __builtin_popcountll(b1 & squares[c]) + (extra >= 0 ? (int)(squares[c] >> extra & 1) : 0);
      const float *t = row(layer, c), x = t[slot(c, v)], d = t[slot(c, v + 1)] - x;
      sum += x;
      if (d > .005f) for (uint64_t s = squares[c]; s; s &= s - 1) add[__builtin_ctzll(s)] += d;
    }
    return sum;
  }
  void finish() { for (int c = n; c < min(MOST, (n + 7) / 8 * 8); c++) { squares[c] = 0, most[c] = 1000, all[c] = 0, price[c] = 0; for (int l = 0; l < LAYERS; l++) fill(row(l, c), row(l, c) + STEPS, 0.f); } }
};
