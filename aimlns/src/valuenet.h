// A small network that guesses what `predict` would say about a board and a family, in half a microsecond.
// Input: group and visits left of every square, together with its role in the dance; the same for every pair of
// opposite squares; the knight; the last square of the dance. The search trains it on its own walk searches while it
// runs.
#pragma once
#include "board.h"
#include "simd.h"

struct Sample {
  uint8_t code[64];   // Board::code
  u64 squares, flip;  // dance squares; those before a break in the path
  float y;            // (predicted minutes - minutes so far - DANCE) / 300
  uint8_t pos, offset, last, breaks;
  // A dance with a pair that is played early (families.h, addPairs): breaks is PAIRS + 1, or PAIRS + 2 if the pair stands in the groups the other way round; `flip` has the
  // two squares and `squares` all 30. The board network sees it without the pair, or with the pair flipped.
  static const int PAIRS = 100;
  u64 seenSquares() const { return breaks == PAIRS + 1 ? squares & ~flip : squares; }
  u64 seenFlip() const { return breaks == PAIRS + 1 ? 0 : flip; }
};

struct ValueNet {
  static const int D1 = 64, D2 = 32, INPUTS = 99;
  static const int PAIRS = 64 * 16 * 3, KNIGHT_ = PAIRS + 31 * 256 * 5, OFFSET = KNIGHT_ + 128, LAST = OFFSET + 2,
                   ROWS = LAST + 64;
  vector<float> e;  // one row of D1 numbers per input
  float b1[D1], w2[D2][D1], b2[D2], w3[D2], b3 = 0;
  alignas(64) float byColumn[D1][D2];  // w2 transposed, see finish()

  ValueNet() : e((size_t)ROWS * D1) {}
  void init(unsigned seed) {
    mt19937 r(seed);
    normal_distribution<float> g(0, 1);
    for (auto& x : e) x = g(r) * .02f;
    fill(b1, b1 + D1, .1f);
    fill(b2, b2 + D2, .1f);
    for (int j = 0; j < D2; j++) {
      w3[j] = g(r) * .2f;
      for (int i = 0; i < D1; i++) w2[j][i] = g(r) * .18f;
    }
  }
  // The colour of the last square tells in which group a dance square must stand; before a break it is the other one.
  static void inputs(const uint8_t* code, u64 squares, u64 flip, int last, int knight, int offset, int* f) {
    int n = 0, side = (last % 8 + last / 8) % 2;
    auto of = [&](int q) { return side ^ (int)(flip >> q & 1); };
    for (int i = 0; i < 64; i++) f[n++] = (i * 3 + (squares >> i & 1 ? 1 + of(i) : 0)) * 16 + code[i];
    for (int k = 1; k < 32; k++) {
      int role = squares >> k & 1 ? 1 + of(k) : squares >> (63 - k) & 1 ? 3 + of(63 - k) : 0;
      f[n++] = PAIRS + (((k - 1) * 5 + role) * 16 + code[k]) * 16 + code[63 - k];
    }
    f[n++] = KNIGHT_ + knight + 64 * (code[knight] >> 2 == 1);
    f[n++] = OFFSET + (offset == 2);
    f[n++] = LAST + last;
  }
  float forward(const int* f, int n, float* h1, float* h2) const {
    float a[D1];
    memcpy(a, b1, sizeof a);
    for (int k = 0; k < n; k++) {
      const float* row = &e[(size_t)f[k] * D1];
      for (int i = 0; i < D1; i++) a[i] += row[i];
    }
    for (int i = 0; i < D1; i++) h1[i] = max(0.f, a[i]);
    float y = b3;
    for (int j = 0; j < D2; j++) {
      float s = b2[j];
      for (int i = 0; i < D1; i++) s += w2[j][i] * h1[i];
      h2[j] = max(0.f, s);
      y += w3[j] * h2[j];
    }
    return y;
  }
  // minutes from the board to the end of the tour, without the constant DANCE
  float eval(const uint8_t* code, u64 squares, u64 flip, int last, int knight, int offset) const {
    int f[INPUTS];
    float h1[D1], h2[D2];
    inputs(code, squares, flip, last, knight, offset, f);
    return forward(f, COUNT, h1, h2) * 300;
  }
  static const int COUNT = 64 + 31 + 3;

  // Many families for one board: the sum of the first layer is put together from one vector per pair of squares.
  struct Table {
    int side = -1;
    float base[D1], pair[32][5][D1];  // by Families::Family::choice
  };
  void addRow(float* a, int row) const { addTo(a, &e[(size_t)row * D1], D1); }
  // everything that a pair of opposite squares adds; c: Families::Family::choice, ck and co: codes of k and 63 - k
  void addPair(float* a, int k, int c, int side, int ck, int co, float sign) const {
    const int o = 63 - k, own = c > 2 ? !side : side, use = c > 2 ? c - 3 : c;
    for (int row : {(k * 3 + (use == 0 ? 1 + own : 0)) * 16 + ck, (o * 3 + (use == 1 ? 1 + own : 0)) * 16 + co,
                    PAIRS + (((k - 1) * 5 + (use == 2 ? 0 : use * 2 + 1 + own)) * 16 + ck) * 16 + co}) {
      const float* r = &e[(size_t)row * D1];
      sign > 0 ? addTo(a, r, D1) : subFrom(a, r, D1);
    }
  }
  void prepare(const uint8_t* code, int side, int knight, int offset, Table& t) const {
    t.side = side;
    memcpy(t.base, b1, sizeof b1);
    addRow(t.base, code[0]);
    addRow(t.base, 63 * 3 * 16 + code[63]);
    addRow(t.base, KNIGHT_ + knight + 64 * (code[knight] >> 2 == 1));
    addRow(t.base, OFFSET + (offset == 2));
    for (int k = 1; k < 32; k++)
      for (int c = 0; c < 5; c++) {
        memset(t.pair[k][c], 0, sizeof t.pair[k][c]);
        addPair(t.pair[k][c], k, c, side, code[k], code[63 - k], 1);
      }
  }
  float eval(const Table& t, const uint8_t* choice, int last) const {
    float a[D1];
    memcpy(a, t.base, sizeof a);
    addRow(a, LAST + last);
    for (int k = 1; k < 32; k++) { addTo(a, t.pair[k][choice[k]], D1); }
    return rest(a);
  }
  // the same for a few families: `a` is the first-layer sum for a family; changes it to that of another one
  void change(float* a, const uint8_t* code, int side, const uint8_t* from, const uint8_t* to, int lastFrom,
              int lastTo) const {
    if (lastFrom != lastTo) subFrom(a, &e[(size_t)(LAST + lastFrom) * D1], D1), addRow(a, LAST + lastTo);
    for (int k = 1; k < 32; k++)
      if (from[k] != to[k]) {
        addPair(a, k, from[k], side, code[k], code[63 - k], -1);
        addPair(a, k, to[k], side, code[k], code[63 - k], 1);
      }
  }
  void firstLayer(const uint8_t* code, u64 squares, u64 flip, int last, int knight, int offset, float* a) const {
    int f[INPUTS];
    inputs(code, squares, flip, last, knight, offset, f);
    memcpy(a, b1, sizeof b1);
    for (int k = 0; k < COUNT; k++) addRow(a, f[k]);
  }
  void finish() {  // to be called after the weights have changed, before rest() is used
    for (int j = 0; j < D2; j++)
      for (int i = 0; i < D1; i++) byColumn[i][j] = w2[j][i];
  }
  float rest(const float* a) const { return lastLayers<D1, D2>(a, &byColumn[0][0], b2, w3, b3) * 300; }
  static int sideOf(int last) { return (last % 8 + last / 8) % 2; }

  bool save(const string& fn) const {
    ofstream f(fn, ios::binary);
    auto put = [&](const float* x, size_t n) { f.write((const char*)x, n * 4); };
    put(e.data(), e.size()), put(b1, D1), put(&w2[0][0], D1 * D2), put(b2, D2), put(w3, D2), put(&b3, 1);
    return f.good();
  }
  bool load(const string& fn) {
    ifstream f(fn, ios::binary);
    if (!f) return false;
    auto get = [&](float* x, size_t n) { f.read((char*)x, n * 4); };
    get(e.data(), e.size()), get(b1, D1), get(&w2[0][0], D1 * D2), get(b2, D2), get(w3, D2), get(&b3, 1);
    finish();
    return f.good() && f.peek() == EOF;
  }
};

// Adam; only the rows that occur in a batch are updated
struct Trainer {
  static const int D1 = ValueNet::D1, D2 = ValueNet::D2, ROWS = ValueNet::ROWS;
  ValueNet net;
  long steps = 0;

  Trainer() : me((size_t)ROWS * D1), ve(me.size()), ge(me.size()), used(ROWS) {}

  // one batch; returns the sum of squared errors
  double batch(const Sample* x, int n, float rate) {
    float g1[D1] = {}, g2[D2] = {}, g3[D2] = {}, gb = 0, h1[D1], h2[D2];
    memset(gw, 0, sizeof gw);
    rows.clear();
    double sum = 0;
    int f[ValueNet::INPUTS];
    for (int q = 0; q < n; q++) {
      ValueNet::inputs(x[q].code, x[q].seenSquares(), x[q].seenFlip(), x[q].last, x[q].pos, x[q].offset, f);
      float d = net.forward(f, ValueNet::COUNT, h1, h2) - x[q].y;
      sum += d * d;
      d = max(-1.f, min(1.f, d)) / n;
      gb += d;
      float d1[D1] = {};
      for (int j = 0; j < D2; j++) {
        if (h2[j] <= 0) continue;
        g3[j] += d * h2[j];
        float z = d * net.w3[j];
        g2[j] += z;
        for (int i = 0; i < D1; i++) {
          gw[j][i] += z * h1[i];
          d1[i] += z * net.w2[j][i];
        }
      }
      for (int i = 0; i < D1; i++) {
        if (h1[i] <= 0) d1[i] = 0;
        g1[i] += d1[i];
      }
      for (int k = 0; k < ValueNet::COUNT; k++) {
        if (!used[f[k]]) {
          used[f[k]] = 1;
          rows.push_back(f[k]);
        }
        float* g = &ge[(size_t)f[k] * D1];
        for (int i = 0; i < D1; i++) g[i] += d1[i];
      }
    }
    steps++;
    float c1 = 1 - pow(.9f, min(steps, 1000L)), c2 = 1 - pow(.999f, min(steps, 20000L)), lr = rate * sqrt(c2) / c1;
    auto update = [&](float* w, const float* g, float* m, float* v, int k, float decay) {
      for (int i = 0; i < k; i++) {
        m[i] = .9f * m[i] + .1f * g[i];
        v[i] = .999f * v[i] + .001f * g[i] * g[i];
        w[i] -= lr * (m[i] / (sqrtf(v[i]) + 1e-8f) + decay * w[i]);
      }
    };
    for (int r : rows) {
      size_t o = (size_t)r * D1;
      update(&net.e[o], &ge[o], &me[o], &ve[o], D1, .02f);
      memset(&ge[o], 0, D1 * 4);
      used[r] = 0;
    }
    update(net.b1, g1, m1, v1, D1, 0);
    update(&net.w2[0][0], &gw[0][0], &mw[0][0], &vw[0][0], D1 * D2, .01f);
    update(net.b2, g2, m2, v2, D2, 0);
    update(net.w3, g3, m3, v3, D2, .01f);
    update(&net.b3, &gb, &mb, &vb, 1, 0);
    return sum;
  }

 private:
  vector<float> me, ve, ge;
  vector<char> used;
  vector<int> rows;
  float m1[D1] = {}, v1[D1] = {}, m2[D2] = {}, v2[D2] = {}, m3[D2] = {}, v3[D2] = {}, mb = 0, vb = 0;
  float mw[D2][D1] = {}, vw[D2][D1] = {}, gw[D2][D1];
};
