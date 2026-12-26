// Vectors of 16 floats for the inner loops of the networks. The compiler splits them if the processor has shorter ones.
#pragma once
#include <cstring>

typedef float V16 __attribute__((vector_size(64)));

static inline V16 load16(const float* a) {
  V16 v;
  memcpy(&v, a, 64);
  return v;
}
static inline void store16(float* a, V16 v) { memcpy(a, &v, 64); }
static inline V16 all16(float x) { return x - V16{}; }
static inline V16 positive(V16 v) { return v > 0 ? v : V16{}; }
static inline float sum16(V16 v) {
  float s = 0;
  for (int i = 0; i < 16; i++) s += v[i];
  return s;
}
// a += x, a -= x, a += x - y for n floats, n a multiple of 16
static inline void addTo(float* a, const float* x, int n) {
  for (int i = 0; i < n; i += 16) store16(a + i, load16(a + i) + load16(x + i));
}
static inline void subFrom(float* a, const float* x, int n) {
  for (int i = 0; i < n; i += 16) store16(a + i, load16(a + i) - load16(x + i));
}
static inline void exchange(float* a, const float* out, const float* in, int n) {
  for (int i = 0; i < n; i += 16) store16(a + i, load16(a + i) - load16(out + i) + load16(in + i));
}
// Last two layers of a small network: b3 + w3 * relu(b2 + W * relu(a)). `columns`: W by columns, D1 x D2.
// Several sums side by side, because one long chain of additions would wait for itself.
template <int D1, int D2>
static inline float lastLayers(const float* a, const float* columns, const float* b2, const float* w3, float b3) {
  const int B = D2 / 16;
  V16 s0[B] = {}, s1[B] = {}, s2[B] = {}, s3[B] = {};
  for (int i = 0; i < D1; i += 4) {
    const V16 h0 = all16(a[i] > 0 ? a[i] : 0), h1 = all16(a[i + 1] > 0 ? a[i + 1] : 0);
    const V16 h2 = all16(a[i + 2] > 0 ? a[i + 2] : 0), h3 = all16(a[i + 3] > 0 ? a[i + 3] : 0);
    const float* c = columns + i * D2;
    for (int b = 0; b < B; b++) {
      s0[b] += h0 * load16(c + b * 16);
      s1[b] += h1 * load16(c + D2 + b * 16);
      s2[b] += h2 * load16(c + 2 * D2 + b * 16);
      s3[b] += h3 * load16(c + 3 * D2 + b * 16);
    }
  }
  V16 y = {};
  for (int b = 0; b < B; b++) y += load16(w3 + b * 16) * positive(load16(b2 + b * 16) + s0[b] + s1[b] + s2[b] + s3[b]);
  return b3 + sum16(y);
}
