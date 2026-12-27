// The learned score of the general walk search (walk2.h): the minutes that the rest of a walk will still bring. Built like walknet.h, but every
// square is described relative to the present: is it in the upper group, is its opposite, where must the opposite end, visits left, exchanges
// still to come. So one network serves walks with any number of exchanges.
#pragma once
#include "walknet.h"

struct WalkNet2 {
  static const int D1 = 64, D2 = 16, TYPES = 14, SQUARES = 64 * TYPES * 4 * 4, PLACES = 64 * 2 * 2 * 2 * 4, ROWS = SQUARES + PLACES + 128;
  float b1[D1], w2[D2][D1], b2[D2], w3[D2], b3 = 0;
  vector<float> rows = vector<float>((size_t)ROWS * D1);
  alignas(64) float byColumn[D1][D2];
  void finish() { for (int j = 0; j < D2; j++) for (int i = 0; i < D1; i++) byColumn[i][j] = w2[j][i]; }
  // Type: 7 if the square is in the upper group, plus 0 / 1: its opposite is in the lower / upper group and must end in the lower one, 2 / 3:
  // the same but must end in the upper one, 4 / 5: may end anywhere, 6: is out of play. more: exchanges still to come.
  static int row(int q, int t, int visits, int more) { return ((q * TYPES + t) * 4 + more) * 4 + visits; }
  static int place(int pos, int offset, int waited, int mid, int more) { return SQUARES + (((pos * 2 + offset - 1) * 2 + waited) * 2 + mid) * 4 + more; }
  static int stray(int at, int levels) { return SQUARES + PLACES + at * 2 + levels - 1; }
  void add(float* a, int r) const { addTo(a, &rows[(size_t)r * D1], D1); }
  void sub(float* a, int r) const { subFrom(a, &rows[(size_t)r * D1], D1); }
  float out(const float* a) const { return lastLayers<D1, D2>(a, &byColumn[0][0], b2, w3, b3) * 100; }
  // start from a network of walk.h, which knows one exchange: more = 1 before it, 0 after it; 2 and 3 begin as copies of 0 and 1
  void from(const WalkNet& o) {
    memcpy(b1, o.b1, sizeof b1), memcpy(w2, o.w2, sizeof w2), memcpy(b2, o.b2, sizeof b2), memcpy(w3, o.w3, sizeof w3), b3 = o.b3;
    auto put = [&](int r, int s) { memcpy(&rows[(size_t)r * D1], &o.rows[(size_t)s * D1], D1 * sizeof(float)); };
    for (int more = 0; more < 4; more++) {
      const int swapped = !(more & 1);  // then the upper group is the one with label 1
      static const int BEFORE[7] = {0, 6, 1, 2, 3, 4, 5}, AFTER[7] = {6, 0, 2, 1, 4, 3, 5};
      for (int q = 0; q < 64; q++) for (int t = 0; t < TYPES; t++) for (int v = 0; v < 4; v++) {
        const int upper = t / 7, label = swapped ? upper : !upper;
        put(row(q, t, v, more), WalkNet::row(q, label * 7 + (swapped ? AFTER : BEFORE)[t % 7], v, 0, 0, swapped));
      }
      for (int q = 0; q < 64; q++) for (int f = 1; f <= 2; f++) for (int w = 0; w < 2; w++) for (int m = 0; m < 2; m++) put(place(q, f, w, m, more), WalkNet::place(q, f, swapped, w));
    }
    for (int q = 0; q < 64; q++) for (int l = 1; l <= 2; l++) put(stray(q, l), WalkNet::stray(q, l));
    finish();
  }
  bool load(const string& fn) {
    ifstream f(fn, ios::binary); int32_t head[2]; float scale; auto get = [&](void* x, size_t n) { return (bool)f.read((char*)x, n); };
    if (!get(head, 8) || head[0] != MAGIC || head[1] < 0 || head[1] > ROWS || !get(&scale, 4)) return false;
    vector<uint16_t> id(head[1]); if (!get(id.data(), id.size() * 2)) return false;
    fill(rows.begin(), rows.end(), 0.f);
    for (int r : id) { int16_t v[D1]; if (r >= ROWS || !get(v, sizeof v)) return false; for (int i = 0; i < D1; i++) rows[(size_t)r * D1 + i] = v[i] * scale; }
    const bool all = get(b1, sizeof b1) && get(w2, sizeof w2) && get(b2, sizeof b2) && get(w3, sizeof w3) && get(&b3, 4); finish(); return all;
  }
  bool save(const string& fn) const {
    vector<uint16_t> id; float top = 1e-9f;
    for (int r = 0; r < ROWS; r++) { bool any = false; for (int i = 0; i < D1; i++) { const float x = fabsf(rows[(size_t)r * D1 + i]); any |= x > 0, top = max(top, x); } if (any) id.push_back(r); }
    ofstream f(fn, ios::binary); const int32_t head[2] = {MAGIC, (int)id.size()}; const float scale = top / 32000; auto put = [&](const void* x, size_t n) { f.write((const char*)x, n); };
    put(head, 8), put(&scale, 4), put(id.data(), id.size() * 2);
    for (int r : id) { int16_t v[D1]; for (int i = 0; i < D1; i++) v[i] = lrintf(rows[(size_t)r * D1 + i] / scale); put(v, sizeof v); }
    put(b1, sizeof b1), put(w2, sizeof w2), put(b2, sizeof b2), put(w3, sizeof w3), put(&b3, 4); return f.good();
  }
 private:
  static const int32_t MAGIC = 0x574E4732;
};
