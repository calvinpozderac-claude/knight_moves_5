// The learned scores for positions of the merge. A candidate is described by 48 numbers (minutes, terms of the older
// hand-made score, heights around the knight, what the look ahead says) and by all squares with their heights and
// visits. A small network turns that into a score. It is trained by mergelab.cpp so that the positions of good lines
// rank high among their competitors in the beam.
#pragma once
#include "groups.h"
#include "simd.h"

struct MergeScore {
  static const int NF = 48;
  static const int LOOK = 21;  // features LOOK to LOOK + 3 come from the look ahead

  static u64 around(u64 m) { return (m << 8) | (m >> 8) | ((m & ~FH) << 1) | ((m & ~FA) >> 1); }
  // sum of z - level over the squares of m, all above the level
  static int sumAbove(const int16_t* z, u64 m, int level) {
#if defined(__AVX512BW__)
    const __m512i a = _mm512_set1_epi16(level), one = _mm512_set1_epi16(1);
    const __m512i x = _mm512_maskz_sub_epi16((__mmask32)m, _mm512_loadu_si512(z), a);
    const __m512i y = _mm512_maskz_sub_epi16((__mmask32)(m >> 32), _mm512_loadu_si512(z + 32), a);
    return _mm512_reduce_add_epi32(_mm512_madd_epi16(_mm512_add_epi16(x, y), one));
#else
    int s = 0;
    for (; m; m &= m - 1) s += z[__builtin_ctzll(m)] - level;
    return s;
#endif
  }

  // pp: the position before; the group waits D levels, then the knight jumps to q. After that: T minutes, groups o,
  // altitudes z, visits b0 and b1. dance: squares of the family aimed at. The look ahead is filled in later.
  static void features(const State& pp, int j, int D, int q, bool inGroup, int T, const Groups& o, const int16_t* z,
                       u64 b0, u64 b1, u64 dance, float* f) {
    const u64 v = o.e0 | o.e1, M = o.X | o.Y, HM = dance & M & v;
    u64 B = (o.X ^ C) & HM;  // squares in the wrong group, for the better way round
    int pb = PC(B), ph = PC(HM);
    if (2 * pb > ph) B = HM & ~B, pb = ph - pb;
    const bool lx = o.l1 < o.l2;
    const u64 lo = lx ? o.X : o.Y, hi = lx ? o.Y : o.X, fixable = B & o.rv;
    const int pf = PC(fixable), pl = PC(fixable & lo), av = PC(o.e0 & dance) + 2 * PC(o.e1 & dance);
    const u64 even = HM & ~B & o.r1, one = B & (o.r0 ^ o.r1), three = B & o.r0 & o.r1;
    const u64 spare = v & ~dance & ~ENDS, sl = spare & lo, su = spare & hi;
    const int vl = PC(sl & o.e0) + 2 * PC(sl & o.e1), vu = PC(su & o.e0) + 2 * PC(su & o.e1);
    const int type = jumpType[(int)pp.pos][q], zq = z[q];
    const u64 a0 = aboveLevel(z, zq), a1 = aboveLevel(z, zq + 1), a2 = aboveLevel(z, zq + 2);
    const u64 next = ((STEP1[q] & ~a2) | (STEP2[q] & ~a1) | (KNIGHT[q] & ~a0)) & (b0 | b1) & ~(1ULL << 63);
    const float x[NF] = {T * .01f,
                         o.V * .001f,
                         (float)pl,
                         (float)(pf - pl),
                         (float)(pb - pf),
                         (float)PC(dance & ~M & v),
                         (float)(o.U - av),
                         (float)(3 * PC(dance) - av),
                         (float)(63 - o.N),
                         (float)min(vl, vu),
                         (float)max(vl, vu),
                         (float)(o.J - vl - vu),
                         (float)(PC(su & around(sl)) + PC(sl & around(su))),
                         (float)(2 * PC(even & lo) + PC(one & lo) + 3 * PC(three & lo)),
                         (float)(2 * PC(even & ~lo) + PC(one & ~lo) + 3 * PC(three & ~lo)),
                         (float)(zq < max(o.l1, o.l2) - 2),
                         (float)max(-8, min(8, zq - max(o.l1, o.l2))),
                         (float)min(8, abs(o.l1 - o.l2)),
                         (float)o.n1,
                         (float)o.n2,
                         (float)o.n3,
                         0,
                         0,
                         0,
                         0,
                         (float)(j - 36),
                         (float)D,
                         (float)inGroup,
                         (float)(type == 1),
                         (float)(type == 2),
                         (float)(dance >> q & 1),
                         (float)((b0 >> q & 1) + 2 * (b1 >> q & 1)),
                         (float)PC(next),
                         (float)PC(next & ~dance),
                         (float)PC(a0 & o.act),
                         (float)PC(a2 & o.act),
                         (float)sumAbove(z, a0 & o.act, zq),
                         (float)PC(M),
                         (float)PC(atLevel(z, zq)),
                         (float)(j <= 30),
                         (float)(j <= 34),
                         (float)(j <= 38),
                         (float)(j <= 42),
                         (float)(j <= 46),
                         (float)(pp.in != 0),
                         (float)(o.act >> 63 & 1)};
    memcpy(f, x, sizeof x);
  }
  // y: minutes so far + merge still to come + value of the best imagined board; levels: levels left; knight: what the
  // knight's square adds; up: squares of its upper group
  static void addLook(float* f, float y, int levels, float knight, u64 up) {
    f[LOOK] = y * .01f;
    f[LOOK + 1] = levels;
    f[LOOK + 2] = knight * .01f;
    f[LOOK + 3] = PC(up);
  }
};

// The networks that rank the candidates: the 48 numbers above and a first layer that sees every square with its height
// above the lowest level, its visits and its role in the dance.
struct MergeNet {
  static const int NF = MergeScore::NF, D1 = 64, H1 = 32, H2 = 16, HEIGHTS = 24;
  static const int SQUARES = 64 * 3 * HEIGHTS * 4, ROWS = SQUARES + 64 * HEIGHTS;
  float mean[NF], scale[NF], b0[D1], wa[D1][H1], wb[NF][H1], b1[H1], w2[H1][H2], b2[H2], w3[H2];
  vector<float> rows = vector<float>((size_t)ROWS * D1);

  // role of a square: 0 not danced, 1 danced from the upper final group, 2 from the lower one
  static void roles(u64 dance, u64 wanted, int* base) {
    for (int i = 0; i < 64; i++) base[i] = (i * 3 + (dance >> i & 1 ? (wanted >> i & 1 ? 1 : 2) : 0)) * HEIGHTS * 4;
  }
  // height above the lowest level (at most 23) * 4 + visits left
  static void codes(const int16_t* z, u64 b0, u64 b1, uint8_t* code) {
    int low = z[0];
    for (int i = 1; i < 64; i++) low = min<int>(low, z[i]);
    for (int i = 0; i < 64; i++)
      code[i] = min(HEIGHTS - 1, z[i] - low) * 4 + (int)(b0 >> i & 1) + 2 * (int)(b1 >> i & 1);
  }
  static int knightRow(int q, const uint8_t* code) { return SQUARES + q * HEIGHTS + (code[q] >> 2); }
  void squares(const int* base, const uint8_t* code, float* a) const {  // first layer without the knight
    memcpy(a, b0, sizeof b0);
    for (int i = 0; i < 64; i++) addTo(a, &rows[(size_t)(base[i] + code[i]) * D1], D1);
  }
  // f: the 48 numbers, a: first layer from squares(), knight: from knightRow()
  float eval(const float* f, const float* a, int knight) const {
    alignas(64) float x[NF], y[D1], h[H1];
    for (int i = 0; i < NF; i += 16) {
      V16 v = (load16(f + i) - load16(mean + i)) * load16(scale + i);
      v = v > 6 ? all16(6) : v;
      store16(x + i, v < -6 ? all16(-6) : v);
    }
    const float* k = &rows[(size_t)knight * D1];
    for (int i = 0; i < D1; i += 16) store16(y + i, positive(load16(a + i) + load16(k + i)));
    V16 p[4] = {}, q[4] = {}, c[4] = {};  // several sums side by side, see lastLayers
    for (int i = 0; i < NF; i += 4)
      for (int g = 0; g < 4; g++) {
        const V16 v = all16(x[i + g]);
        p[g] += v * load16(wb[i + g]);
        q[g] += v * load16(wb[i + g] + 16);
      }
    for (int i = 0; i < D1; i += 4)
      for (int g = 0; g < 4; g++) {
        const V16 v = all16(y[i + g]);
        p[g] += v * load16(wa[i + g]);
        q[g] += v * load16(wa[i + g] + 16);
      }
    store16(h, positive(load16(b1) + p[0] + p[1] + p[2] + p[3]));
    store16(h + 16, positive(load16(b1 + 16) + q[0] + q[1] + q[2] + q[3]));
    for (int i = 0; i < H1; i += 4)
      for (int g = 0; g < 4; g++) c[g] += all16(h[i + g]) * load16(w2[i + g]);
    return sum16(positive(load16(b2) + c[0] + c[1] + c[2] + c[3]) * load16(w3));
  }

  // file: only the rows that are not zero, as 16-bit numbers
  bool save(const string& fn) const {
    ofstream f(fn, ios::binary);
    auto put = [&](const void* x, size_t n) { f.write((const char*)x, n); };
    vector<int32_t> id;
    float top = 1e-9f;
    for (int r = 0; r < ROWS; r++) {
      float m = 0;
      for (int i = 0; i < D1; i++) m = max(m, fabsf(rows[(size_t)r * D1 + i]));
      if (m > 0) id.push_back(r);
      top = max(top, m);
    }
    const int32_t head[2] = {MAGIC, (int)id.size()};
    const float unit = top / 32000;
    put(head, sizeof head), put(&unit, 4), put(id.data(), id.size() * 4);
    for (int r : id) {
      int16_t v[D1];
      for (int i = 0; i < D1; i++) v[i] = lrintf(rows[(size_t)r * D1 + i] / unit);
      put(v, sizeof v);
    }
    put(mean, sizeof mean), put(scale, sizeof scale), put(b0, sizeof b0), put(wa, sizeof wa), put(wb, sizeof wb);
    put(b1, sizeof b1), put(w2, sizeof w2), put(b2, sizeof b2), put(w3, sizeof w3);
    return f.good();
  }
  bool load(const string& fn) {
    ifstream f(fn, ios::binary);
    auto get = [&](void* x, size_t n) { return (bool)f.read((char*)x, n); };
    int32_t head[2];
    float unit;
    if (!get(head, sizeof head) || head[0] != MAGIC || head[1] < 0 || head[1] > ROWS || !get(&unit, 4)) return false;
    vector<int32_t> id(head[1]);
    if (!get(id.data(), id.size() * 4)) return false;
    fill(rows.begin(), rows.end(), 0.f);
    for (int r : id) {
      int16_t v[D1];
      if (r < 0 || r >= ROWS || !get(v, sizeof v)) return false;
      for (int i = 0; i < D1; i++) rows[(size_t)r * D1 + i] = v[i] * unit;
    }
    return get(mean, sizeof mean) && get(scale, sizeof scale) && get(b0, sizeof b0) && get(wa, sizeof wa) &&
           get(wb, sizeof wb) && get(b1, sizeof b1) && get(w2, sizeof w2) && get(b2, sizeof b2) && get(w3, sizeof w3);
  }

 private:
  static const int32_t MAGIC = 0x4D4E4731;
};
