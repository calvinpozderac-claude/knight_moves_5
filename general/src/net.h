// The network that ranks positions. It sees a position as it is and knows nothing about how tours are built:
//   - every square with its height above the knight and its visits left,
//   - every pair of opposite squares together (a wait on one moves the other),
//   - the knight's square,
//   - and the number of jumps, which chooses one of 24 sets of small last layers.
// The score of a position is minutes / 100 + the network's output. Only scores of positions with equally many jumps are compared.
#pragma once
#include "rules.h"

struct Net {
  static const int D = 128, H1 = 32, H2 = 32, SETS = 24, FAR = 21, HEIGHTS = 2 * FAR + 1, NEAR = 4, ROLES = (2 * NEAR + 1) * 4;
  static const int R1 = 64 * HEIGHTS * 4, R2 = 32 * ROLES * ROLES, ROWS = R1 + R2 + 64;
  static constexpr float UNIT = 1.f / 256;
  i16* rows = nullptr;                       // ROWS x D
  alignas(64) float b0[D], w1[SETS][D][H1], b1[SETS][H1], w2[SETS][H1][H2], b2[SETS][H2], w3[SETS][H2], b3[SETS];
  float power = 1;                           // 0: only minutes and chance count (before there is anything to learn from)
  Net() { rows = (i16*)aligned_alloc(2 << 20, ((size_t)ROWS * D * 2 + (2 << 20) - 1) / (2 << 20) * (2 << 20)); memset(rows, 0, (size_t)ROWS * D * 2); }
  ~Net() { free(rows); }
  Net(const Net&) = delete;

  // codes of all squares: height and visits, exactly and roughly
  static void codes(__m512i h, u64 v0, u64 v1, u8* fine, u8* rough) {
    const __m512i one = _mm512_set1_epi8(1);
    const __m512i v = _mm512_or_si512(_mm512_maskz_mov_epi8(_cvtu64_mask64(v0), one), _mm512_maskz_mov_epi8(_cvtu64_mask64(v1), _mm512_set1_epi8(2)));
    const auto code = [&](int most) {
      __m512i x = _mm512_min_epi8(_mm512_max_epi8(h, _mm512_set1_epi8(-most)), _mm512_set1_epi8(most));
      x = _mm512_add_epi8(x, _mm512_set1_epi8(most));
      x = _mm512_add_epi8(x, x), x = _mm512_add_epi8(x, x);
      return _mm512_or_si512(x, v);
    };
    _mm512_store_si512(fine, code(FAR));
    _mm512_store_si512(rough, code(NEAR));
  }
  // first layer without the knight's square
  void squares(const u8* fine, const u8* rough, i16* acc) const {
    int id[96];
    for (int i = 0; i < 64; i++) id[i] = i * HEIGHTS * 4 + fine[i];
    for (int i = 0; i < 32; i++) id[64 + i] = R1 + (i * ROLES + rough[i]) * ROLES + rough[63 - i];
    const int V = D / 32;
    __m512i a[V];
    for (int k = 0; k < V; k++) a[k] = _mm512_setzero_si512();
    for (int i = 0; i < 96; i++) {
      if (i + 8 < 96) for (int k = 0; k < V; k++) _mm_prefetch((const char*)(rows + (size_t)id[i + 8] * D + k * 32), _MM_HINT_T0);
      const i16* r = rows + (size_t)id[i] * D;
      for (int k = 0; k < V; k++) a[k] = _mm512_adds_epi16(a[k], _mm512_load_si512(r + k * 32));
    }
    for (int k = 0; k < V; k++) _mm512_store_si512(acc + k * 32, a[k]);
  }
  float eval(const i16* acc, int q, int n) const {
    const i16* r = rows + (size_t)(R1 + R2 + q) * D;
    const int s = min(SETS - 1, n / 8);
    alignas(64) float x[D], h1[H1];
    const __m512 unit = _mm512_set1_ps(UNIT), zero = _mm512_setzero_ps();
    for (int k = 0; k < D; k += 32) {
      const __m512i y = _mm512_adds_epi16(_mm512_load_si512(acc + k), _mm512_load_si512(r + k));
      _mm512_store_ps(x + k, _mm512_max_ps(zero, _mm512_fmadd_ps(_mm512_cvtepi32_ps(_mm512_cvtepi16_epi32(_mm512_castsi512_si256(y))), unit, _mm512_load_ps(b0 + k))));
      _mm512_store_ps(x + k + 16, _mm512_max_ps(zero, _mm512_fmadd_ps(_mm512_cvtepi32_ps(_mm512_cvtepi16_epi32(_mm512_extracti64x4_epi64(y, 1))), unit, _mm512_load_ps(b0 + k + 16))));
    }
    layer<D, H1>(x, &w1[s][0][0], b1[s], h1);
    alignas(64) float h2[H2];
    layer<H1, H2>(h1, &w2[s][0][0], b2[s], h2);
    __m512 t = _mm512_mul_ps(_mm512_load_ps(h2), _mm512_load_ps(w3[s]));
    t = _mm512_fmadd_ps(_mm512_load_ps(h2 + 16), _mm512_load_ps(w3[s] + 16), t);
    return b3[s] + _mm512_reduce_add_ps(t);
  }

  bool load(const string& fn) {
    ifstream f(fn, ios::binary);
    int32_t head[8];
    if (!f.read((char*)head, sizeof head) || head[0] != 0x4E4F5042 || head[1] != D || head[2] != H1 || head[3] != H2 || head[4] != SETS || head[5] != ROWS) return false;
    const auto get = [&](void* p, size_t n) { return (bool)f.read((char*)p, n); };
    return get(rows, (size_t)ROWS * D * 2) && get(b0, sizeof b0) && get(w1, sizeof w1) && get(b1, sizeof b1) && get(w2, sizeof w2) && get(b2, sizeof b2) && get(w3, sizeof w3) && get(b3, sizeof b3);
  }

 private:
  template <int A, int B>
  static void layer(const float* x, const float* w, const float* b, float* y) {
    __m512 s0 = _mm512_load_ps(b), s1 = _mm512_load_ps(b + 16), t0 = _mm512_setzero_ps(), t1 = t0, u0 = t0, u1 = t0, z0 = t0, z1 = t0;
    static_assert(B == 32);
    for (int i = 0; i < A; i += 4) {
      const __m512 a = _mm512_set1_ps(x[i]), c = _mm512_set1_ps(x[i + 1]), d = _mm512_set1_ps(x[i + 2]), e = _mm512_set1_ps(x[i + 3]);
      const float* p = w + (size_t)i * B;
      s0 = _mm512_fmadd_ps(a, _mm512_load_ps(p), s0), s1 = _mm512_fmadd_ps(a, _mm512_load_ps(p + 16), s1);
      t0 = _mm512_fmadd_ps(c, _mm512_load_ps(p + 32), t0), t1 = _mm512_fmadd_ps(c, _mm512_load_ps(p + 48), t1);
      u0 = _mm512_fmadd_ps(d, _mm512_load_ps(p + 64), u0), u1 = _mm512_fmadd_ps(d, _mm512_load_ps(p + 80), u1);
      z0 = _mm512_fmadd_ps(e, _mm512_load_ps(p + 96), z0), z1 = _mm512_fmadd_ps(e, _mm512_load_ps(p + 112), z1);
    }
    const __m512 zero = _mm512_setzero_ps();
    _mm512_store_ps(y, _mm512_max_ps(zero, _mm512_add_ps(_mm512_add_ps(s0, t0), _mm512_add_ps(u0, z0))));
    _mm512_store_ps(y + 16, _mm512_max_ps(zero, _mm512_add_ps(_mm512_add_ps(s1, t1), _mm512_add_ps(u1, z1))));
  }
};
