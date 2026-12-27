// The learned score of the walk search (walk.h): how many minutes the rest of the walk will still bring. A small
// network whose first layer is a sum over squares, so a position differs from its parent by a few rows only. Trained by
// walklab.cpp on positions whose value came from short searches. The file keeps only the rows that occur, with 16 bits.
#pragma once
#include "board.h"
#include "simd.h"

struct WalkNet {
  static const int D1 = 64, D2 = 16, TYPES = 14, STRAY = 64 * TYPES * 2 * 16 + 64 * 8, ROWS = STRAY + 128;
  float b1[D1], w2[D2][D1], b2[D2], w3[D2], b3 = 0;
  vector<float> rows = vector<float>((size_t)ROWS * D1);
  alignas(64) float byColumn[D1][D2];  // w2 transposed, see finish()

  void finish() {  // to be called after the weights have changed, before out() is used
    for (int j = 0; j < D2; j++)
      for (int i = 0; i < D1; i++) byColumn[i][j] = w2[j][i];
  }

  // square q of type t (see Walk::setup), visits left, wait done before / after the exchange, part of the walk
  static int row(int q, int t, int visits, int w0, int w1, int swapped) {
    return ((q * TYPES + t) * 2 + swapped) * 16 + visits * 4 + w0 * 2 + w1;
  }
  static int place(int pos, int offset, int swapped, int waited) {
    return 64 * TYPES * 2 * 16 + pos * 8 + (offset - 1) * 4 + swapped * 2 + waited;
  }
  // square left behind by an exchange, and how far above the upper group it stands (1 or 2)
  static int stray(int at, int levels) { return STRAY + at * 2 + levels - 1; }
  void add(float* a, int r) const { addTo(a, &rows[(size_t)r * D1], D1); }
  void sub(float* a, int r) const { subFrom(a, &rows[(size_t)r * D1], D1); }
  float out(const float* a) const { return lastLayers<D1, D2>(a, &byColumn[0][0], b2, w3, b3) * 100; }
  bool load(const string& fn) {
    ifstream f(fn, ios::binary);
    int32_t head[2];
    float scale;
    auto get = [&](void* x, size_t bytes) { return (bool)f.read((char*)x, bytes); };
    if (!get(head, 8) || head[0] != MAGIC || head[1] < 0 || head[1] > ROWS || !get(&scale, 4)) return false;
    vector<uint16_t> id(head[1]);
    if (!get(id.data(), id.size() * 2)) return false;
    fill(rows.begin(), rows.end(), 0.f);
    for (int r : id) {
      int16_t v[D1];
      if (r >= ROWS || !get(v, sizeof v)) return false;
      for (int i = 0; i < D1; i++) rows[(size_t)r * D1 + i] = v[i] * scale;
    }
    const bool all =
        get(b1, sizeof b1) && get(w2, sizeof w2) && get(b2, sizeof b2) && get(w3, sizeof w3) && get(&b3, 4);
    finish();
    return all;
  }
  bool save(const string& fn, const vector<char>& used) const {
    vector<uint16_t> id;
    float top = 1e-9f;
    for (int r = 0; r < ROWS; r++) {
      if (!used[r]) continue;
      id.push_back(r);
      for (int i = 0; i < D1; i++) top = max(top, fabsf(rows[(size_t)r * D1 + i]));
    }
    ofstream f(fn, ios::binary);
    const int32_t head[2] = {MAGIC, (int)id.size()};
    const float scale = top / 32000;
    auto put = [&](const void* x, size_t bytes) { f.write((const char*)x, bytes); };
    put(head, 8), put(&scale, 4), put(id.data(), id.size() * 2);
    for (int r : id) {
      int16_t v[D1];
      for (int i = 0; i < D1; i++) v[i] = lrintf(rows[(size_t)r * D1 + i] / scale);
      put(v, sizeof v);
    }
    put(b1, sizeof b1), put(w2, sizeof w2), put(b2, sizeof b2), put(w3, sizeof w3), put(&b3, 4);
    return f.good();
  }

 private:
  static const int32_t MAGIC = 0x574E4731;
};
