// The learned score of the general walk search (walk2.h): the minutes that the rest of a walk will still bring. Built like walknet.h, but every
// square is described relative to the present: is it in the upper group, is its opposite, where must the opposite end, visits left, exchanges
// still to come. So one network serves walks with any number of exchanges.
#pragma once
#include "walknet.h"

#ifndef WALKNET_D1   // other sizes for plans/twosides.cpp; files of smaller networks can be read too
#define WALKNET_D1 64
#define WALKNET_D2 16
#endif
struct WalkNet2 {
  static const int D1 = WALKNET_D1, D2 = WALKNET_D2, TYPES = 14, SQUARES = 64 * TYPES * 4 * 4, PLACES = 64 * 2 * 2 * 2 * 4, FREE = SQUARES + PLACES + 128;
  // For searches in which every visit has its price (plans/twosides.cpp) there are more sets of rows, one for each price in KNOT, for up to one exchange. `mixed` makes the rows
  // for given prices: those of the two next knots, in the right proportion.
  static const int CLASSES = 6, PRICED = 64 * TYPES * 2 * 4, ROWS = FREE + CLASSES * PRICED;
  float KNOT[CLASSES] = {0, 8, 18, 30, 45, 62};   // files may have others
  // Where every number of a visit has its own price (`step`), the price of the next visit is not all: these rows say what those of the second and the third one still left add. In FILE.more.
  vector<float> later;   // [second, third][class][row among PRICED]
  bool loadLater(const string& fn) {
    ifstream f(fn + ".more", ios::binary);
    int32_t head[4];
    if (!f.read((char*)head, sizeof head) || head[0] != 0x4D4F5245 || head[1] != D1 || head[2] != PRICED || head[3] != CLASSES) return false;
    later.resize((size_t)2 * CLASSES * PRICED * D1);
    if (!f.read((char*)later.data(), later.size() * 4)) later.clear();
    return !later.empty();
  }
  float between(float p, int& k) const {   // p lies so far on the way from knot k to the next one
    for (k = 0; k < CLASSES - 2 && p >= KNOT[k + 1]; k++);
    return max(0.f, min(1.f, (p - KNOT[k]) / (KNOT[k + 1] - KNOT[k])));
  }
  // with: prices for the types 4 and 5 (a visit with a wait that settles an open group, see walk2.h)
  // step instead of price: the price of the next visit, by the number of visits left; `with` is then what such a wait costs more
  void mixed(const float* price, u64 squares, vector<float>& to, const float* with = nullptr, const float (*step)[4] = nullptr) const {
    if (to.size() != (size_t)FREE * D1) to.assign((size_t)FREE * D1, 0);
    memcpy(&to[(size_t)SQUARES * D1], &rows[(size_t)SQUARES * D1], (size_t)(FREE - SQUARES) * D1 * sizeof(float));
    for (u64 s = squares; s; s &= s - 1) {
      const int q = __builtin_ctzll(s);
      int ks[2][4];
      float bs[2][4];
      for (int v = 0; v < 4; v++) {
        const float p = step ? step[q][v] : price[q];
        bs[0][v] = between(p, ks[0][v]), bs[1][v] = with ? between(step ? p + with[q] : with[q], ks[1][v]) : bs[0][v];
        if (!with) ks[1][v] = ks[0][v];
      }
      for (int t = 0; t < TYPES; t++) for (int more = 0; more < 2; more++) for (int v = 0; v < 4; v++) {
        const int own = t % 7 == 4 || t % 7 == 5, k = ks[own][v];
        const float b = bs[own][v], a = 1 - b;
        const float *x = &rows[(size_t)row(q, t, v, more, k + 1) * D1], *y = &rows[(size_t)row(q, t, v, more, k + 2) * D1];
        float* z = &to[(size_t)row(q, t, v, more) * D1];
        for (int i = 0; i < D1; i++) z[i] = a * x[i] + b * y[i];
        if (step && !later.empty()) for (int nth = 0; nth + 2 <= v; nth++) {   // the visits after the next one
          int k2;
          const float b2 = between(step[q][v - 1 - nth], k2), a2 = 1 - b2;
          const float *x2 = &later[(size_t)((nth * CLASSES + k2) * PRICED + ((q * TYPES + t) * 2 + more) * 4 + v) * D1], *y2 = x2 + (size_t)PRICED * D1;
          for (int i = 0; i < D1; i++) z[i] += a2 * x2[i] + b2 * y2[i];
        }
        memcpy(&to[(size_t)row(q, t, v, more + 2) * D1], z, D1 * sizeof(float));   // two exchanges more: nothing else is known about them
      }
    }
  }
  float b1[D1], w2[D2][D1], b2[D2], w3[D2], b3 = 0;
  vector<float> rows = vector<float>((size_t)ROWS * D1);
  alignas(64) float byColumn[D1][D2];
  void finish() { for (int j = 0; j < D2; j++) for (int i = 0; i < D1; i++) byColumn[i][j] = w2[j][i]; }
  // Type: 7 if the square is in the upper group, plus 0 / 1: its opposite is in the lower / upper group and must end in the lower one, 2 / 3:
  // the same but must end in the upper one, 4 / 5: may end anywhere, 6: is out of play. more: exchanges still to come.
  static int row(int q, int t, int visits, int more, int price = 0) {
    return price ? FREE + (price - 1) * PRICED + ((q * TYPES + t) * 2 + (more & 1)) * 4 + visits : ((q * TYPES + t) * 4 + more) * 4 + visits;
  }
  void spreadPrices() {   // a first guess: like without prices
    for (int p = 1; p <= CLASSES; p++) for (int q = 0; q < 64; q++) for (int t = 0; t < TYPES; t++) for (int more = 0; more < 2; more++) for (int v = 0; v < 4; v++)
      memcpy(&rows[(size_t)row(q, t, v, more, p) * D1], &rows[(size_t)row(q, t, v, more) * D1], D1 * sizeof(float));
  }
  static int place(int pos, int offset, int waited, int mid, int more) { return SQUARES + (((pos * 2 + offset - 1) * 2 + waited) * 2 + mid) * 4 + more; }
  static int stray(int at, int levels) { return SQUARES + PLACES + at * 2 + levels - 1; }
  void add(float* a, int r) const { addTo(a, &rows[(size_t)r * D1], D1); }
  void sub(float* a, int r) const { subFrom(a, &rows[(size_t)r * D1], D1); }
  float out(const float* a) const { return lastLayers<D1, D2>(a, &byColumn[0][0], b2, w3, b3) * 100; }
  // start from a network of walk.h, which knows one exchange: more = 1 before it, 0 after it; 2 and 3 begin as copies of 0 and 1
  void from(const WalkNet& o) {
    if (D1 != WalkNet::D1 || D2 != WalkNet::D2) return;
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
    int32_t size[2] = {64, 16};
    if (!get(head, 8) || (head[0] != MAGIC && head[0] != MAGIC + 1 && head[0] != MAGIC + 2) || head[1] < 0 || head[1] > ROWS || !get(&scale, 4)) return false;
    if (head[0] >= MAGIC + 1 && !get(size, 8)) return false;
    if (head[0] == MAGIC + 2 && !get(KNOT, sizeof KNOT)) return false;
    const int A = size[0], B = size[1];
    if (A > D1 || B > D2) return false;
    vector<uint16_t> id(head[1]); if (!get(id.data(), id.size() * 2)) return false;
    fill(rows.begin(), rows.end(), 0.f);
    for (int r : id) { int16_t v[D1]; if (r >= ROWS || !get(v, A * 2)) return false; for (int i = 0; i < A; i++) rows[(size_t)r * D1 + i] = v[i] * scale; }
    fill(b1, b1 + D1, -1.f), fill(&w2[0][0], &w2[0][0] + D1 * D2, 0.f), fill(b2, b2 + D2, 0.f), fill(w3, w3 + D2, 0.f);   // what a smaller network does not have stays silent
    bool all = get(b1, A * 4);
    for (int j = 0; j < B; j++) all = all && get(w2[j], A * 4);
    all = all && get(b2, B * 4) && get(w3, B * 4) && get(&b3, 4);
    finish();
    if (none_of(id.begin(), id.end(), [](int r) { return r >= FREE; })) spreadPrices();
    loadLater(fn);
    return all;
  }
  bool save(const string& fn) const {
    vector<uint16_t> id; float top = 1e-9f;
    for (int r = 0; r < ROWS; r++) { bool any = false; for (int i = 0; i < D1; i++) { const float x = fabsf(rows[(size_t)r * D1 + i]); any |= x > 0, top = max(top, x); } if (any) id.push_back(r); }
    ofstream f(fn, ios::binary); const int32_t head[2] = {D1 == 64 && D2 == 16 ? MAGIC : MAGIC + 1, (int)id.size()}; const float scale = top / 32000; auto put = [&](const void* x, size_t n) { f.write((const char*)x, n); };
    const int32_t size[2] = {D1, D2};
    put(head, 8), put(&scale, 4);
    if (head[0] != MAGIC) put(size, 8);
    put(id.data(), id.size() * 2);
    for (int r : id) { int16_t v[D1]; for (int i = 0; i < D1; i++) v[i] = lrintf(rows[(size_t)r * D1 + i] / scale); put(v, sizeof v); }
    put(b1, sizeof b1), put(w2, sizeof w2), put(b2, sizeof b2), put(w3, sizeof w3), put(&b3, 4); return f.good();
  }
 private:
  static const int32_t MAGIC = 0x574E4732;
};
