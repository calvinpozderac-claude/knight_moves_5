// Board, rules, moves and hashing for Knight Moves 5.
//
// Squares are numbered rank * 8 + file (a1 = 0, h8 = 63), so the point opposite q is 63 - q.
// Altitudes are whole numbers. The engine only uses waits of a whole number of levels ("depth" D: the group sinks D,
// which takes D * n minutes for a group of n points), so every altitude stays whole.
#pragma once
#include <bits/stdc++.h>
#include <immintrin.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
using namespace std;
typedef unsigned long long u64;
typedef uint32_t u32;
#define PC(x) __builtin_popcountll(x)

// starting altitudes, rank 8 first
static const int RAW[8][8] = {{9, 8, 10, 12, 11, 8, 10, 17}, {7, 9, 11, 9, 10, 12, 14, 12}, {4, 7, 5, 8, 8, 6, 13, 10},
                              {4, 10, 7, 9, 6, 8, 7, 9},     {2, 6, 4, 2, 5, 9, 8, 11},     {0, 3, 1, 4, 2, 7, 10, 7},
                              {1, 2, 0, 1, 2, 5, 7, 6},      {0, 2, 4, 3, 5, 6, 2, 4}};

// One position of the search.
struct alignas(32) State {
  int16_t z[64];  // altitudes
  u64 b0, b1;     // visits left per square (0-3), low and high bit; the current stay is counted when the knight leaves
  u64 in;         // group of an open wait, see step()
  int T;          // minutes so far
  float sc;       // beam score
  int8_t pos;     // where the knight stands
  int8_t ex, pd;  // age and total depth of the open wait
  uint8_t jj;     // jumps so far
  int16_t pat;    // start line it came from
  int8_t dn;      // dance sits already done before the dance proper
  u64 up;         // look ahead: squares of the upper final group in the best imagined board
};
struct Move {
  int w, q;
};

static int8_t jumpType[64][64];  // 1: one step (needs dz = 2), 2: two steps in line (dz = 1), 3: knight move (dz = 0)
static vector<int> neighbours[64];
static u64 STEP1[64], STEP2[64], KNIGHT[64];  // the same three jump types as bitboards
static u64 C;                                 // squares of one board colour
static u64 ZP[64], WK1[16], WK2[16];          // hashing constants
static const u64 FA = 0x0101010101010101ULL, FH = 0x8080808080808080ULL, ENDS = (1ULL << 63) | 1ULL,
                 LOW = 0xFFFFFFFEULL;

static inline u64 rng(u64& s) {
  s ^= s << 13;
  s ^= s >> 7;
  s ^= s << 17;
  return s;
}
// maps the bit of every square to the bit of its opposite square
static inline u64 rev64(u64 x) {
  x = __builtin_bswap64(x);
  x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4);
  x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2);
  x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1);
  return x;
}

// squares at altitude A / above altitude A
#if defined(__AVX512BW__)
// The two 32-bit masks are joined by kunpckdq on purpose. With shifts and ors, g++ 13 can spill such a mask as 4 bytes
// and read back 8, which gives garbage (seen with -fsanitize=thread). `aimlns selftest` would notice it.
static inline u64 joinMasks(__mmask32 low, __mmask32 high) { return _cvtmask64_u64(_mm512_kunpackd(high, low)); }
static inline u64 atLevel(const int16_t* z, int A) {
  __m512i a = _mm512_set1_epi16(A);
  return joinMasks(_mm512_cmpeq_epi16_mask(_mm512_loadu_si512(z), a),
                   _mm512_cmpeq_epi16_mask(_mm512_loadu_si512(z + 32), a));
}
static inline u64 aboveLevel(const int16_t* z, int A) {
  __m512i a = _mm512_set1_epi16(A);
  return joinMasks(_mm512_cmpgt_epi16_mask(_mm512_loadu_si512(z), a),
                   _mm512_cmpgt_epi16_mask(_mm512_loadu_si512(z + 32), a));
}
#else  // slower fallback for processors without AVX-512
static inline u64 atLevel(const int16_t* z, int A) {
  u64 r = 0;
  for (int i = 0; i < 64; i++) r |= (u64)(z[i] == A) << i;
  return r;
}
static inline u64 aboveLevel(const int16_t* z, int A) {
  u64 r = 0;
  for (int i = 0; i < 64; i++) r |= (u64)(z[i] > A) << i;
  return r;
}
#endif

static State startState() {
  State s;
  memset(&s, 0, sizeof s);
  static const bool reflected = getenv("REFLECT") != nullptr;  // the same puzzle with ranks and files exchanged
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 8; c++) s.z[r * 8 + c] = reflected ? RAW[7 - c][r] : RAW[7 - r][c];
  s.b0 = s.b1 = ~0ULL;
  s.pat = -1;
  return s;
}
static inline int visitsLeft(const State& s, int q) { return (int)(s.b0 >> q & 1) + 2 * (int)(s.b1 >> q & 1); }
// one visit of q is used up (visits are a two-bit counter spread over b0 and b1)
static inline void useVisit(u64& b0, u64& b1, int q) {
  u64 m = 1ULL << q;
  if (b0 & m)
    b0 &= ~m;
  else {
    b0 |= m;
    b1 &= ~m;
  }
}  // count-1 (count>=1)

// Wait until the knight's group has sunk D levels, then jump to q. Returns false if the jump is illegal.
// A wait before a jump inside the sinking group is "open": nothing fixes its length yet. `in` then holds the group, and
// the wait counts as pinned once a later jump leaves or enters that group, because that jump needs an exact height
// difference. Positions with an open wait are never used as the start of a dance.
static inline bool step(const State& s, int D, int q, State& o) {
  int P = s.pos, O = 63 - P, A = s.z[P], tp = jumpType[P][q];
  if (!tp || !visitsLeft(s, q) || q == P) return false;
  u64 m = atLevel(s.z, A);
  bool og = m >> O & 1;
  m &= ~(1ULL << O);
  int n = PC(m);
  bool ing = m >> q & 1;
  if (D < 0) return false;
  o = s;
  if (D) {
    for (u64 t = m; t; t &= t - 1) o.z[__builtin_ctzll(t)] -= D;
    if (!og) o.z[O] += D;
  }
  int dz = abs(o.z[q] - o.z[P]);
  if (dz != (tp == 1 ? 2 : tp == 2 ? 1 : 0)) return false;
  useVisit(o.b0, o.b1, P);
  u64 pin = s.in;
  int ex = s.ex, pd = s.pd;
  if (pin && (((pin >> P) ^ (pin >> q)) & 1)) { pin = 0; }
  if (!pin) {
    ex = 0;
    pd = 0;
  }
  if (ing && D > 0) {
    if (!pin) {
      pin = m;
      ex = 0;
      pd = 0;
    }
    pd += D;
  }
  o.in = pin;
  o.ex = pin ? ex + 1 : 0;
  o.pd = pin ? pd : 0;
  o.pos = q;
  o.T = s.T + n * D;
  o.jj = s.jj + 1;
  return true;
}

// What counts as a board, that is a position where all points stand on two levels: at least `group` points on each, at most `mids` between levels that are
// 2 apart, and at most `above` points above them. From the environment, so that other limits can be tried quickly.
struct BoardLimits {
  static int read(const char* name, int usual) { const char* e = getenv(name); return e ? atoi(e) : usual; }
  static inline const int group = read("BOARD_GROUP", 8), mids = read("BOARD_MIDS", 6), above = read("BOARD_ABOVE", 3);
};
// A key for two masks (for example the visits left on all squares, as bits 0 and 1 of a count) and more. A plain sum or exclusive or of products is not good
// enough: a difference in the top bits of a mask only reaches the top bits of its product. Until 2026-12-27 one and two visits left on g8 (bit 62) had the
// same key for half of all patterns, on f8 for one in eight.
static inline u64 mixKey(u64 a, u64 b, u64 h = 0) {
  h = (h ^ a) * 0x9E3779B97F4A7C15ULL, h ^= h >> 32;
  h = (h ^ b) * 0xC2B2AE3D27D4EB4FULL, h ^= h >> 29;
  h *= 0x165667B19E3779F9ULL;
  return h ^ h >> 32;
}
static inline u64 hashHeights(const int16_t* z) {
  u64 h = 0;
  const u64* w = (const u64*)z;
  for (int i = 0; i < 16; i++) {
    u64 x;
    memcpy(&x, w + i, 8);
    h += (x ^ WK1[i]) * WK2[i];
  }
  h ^= h >> 29;
  h *= 0xBF58476D1CE4E5B9ULL;
  h ^= h >> 32;
  return h;
}
// identical positions
static inline u64 hashState(const State& s) {
  u64 h = hashHeights(s.z) ^ ZP[s.pos] ^ (s.in ? 0x1234567ULL : 0);
  h = (h ^ s.b0) * 0x9E3779B97F4A7C15ULL;
  h ^= h >> 31;
  h = (h ^ s.b1) * 0xC2B2AE3D27D4EB4FULL;
  h ^= h >> 29;
  return h;
}
// positions whose heights differ only by a constant shift (used to keep the beam varied)
static inline u64 hashShape(const State& s) {
  alignas(64) int16_t t[64];
  for (int i = 0; i < 64; i++) t[i] = s.z[i] - s.z[0];
  return hashHeights(t);
}

static string nm(int q) {
  string r;
  r += (char)('a' + q % 8);
  r += (char)('1' + q / 8);
  return r;
}
// "(t, sq), (t, sq), ..." as used by the puzzle and by data/tours
static inline string movesText(const vector<Move>& m) {
  string r;
  for (auto& x : m) r += (r.empty() ? "(" : ", (") + to_string(x.w) + ", " + nm(x.q) + ")";
  return r;
}
static inline vector<Move> parseMoves(const string& l) {
  vector<Move> m;
  for (size_t i = l.find('('); i != string::npos; i = l.find('(', i + 1)) {
    int t;
    char f, r;
    if (sscanf(l.c_str() + i, "(%d , %c%c )", &t, &f, &r) == 3 && f >= 'a' && f <= 'h' && r >= '1' && r <= '8')
      m.push_back({t, (r - '1') * 8 + f - 'a'});
  }
  return m;
}
// first tour in a file; lines that start with # are comments
static inline vector<Move> readTour(const string& fn) {
  ifstream f(fn);
  string l;
  while (getline(f, l))
    if (!l.empty() && l[0] != '#') {
      auto m = parseMoves(l);
      if (!m.empty()) return m;
    }
  return {};
}
static inline bool replay(const vector<Move>& m, State& s) {
  s = startState();
  for (auto& x : m) {
    State o;
    u64 g = atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos));
    int n = PC(g);
    if (x.w % n) return false;
    if (!step(s, x.w / n, x.q, o)) return false;
    s = o;
  }
  return true;
}

static void initTables() {
  for (int p = 0; p < 64; p++) {
    if (((p & 7) + (p >> 3)) & 1) C |= 1ULL << p;
    for (int q = 0; q < 64; q++) {
      int dx = abs(p % 8 - q % 8), dy = abs(p / 8 - q / 8);
      if (dx > dy) swap(dx, dy);
      int t = dx == 0 && dy == 1 ? 1 : dx == 0 && dy == 2 ? 2 : dx == 1 && dy == 2 ? 3 : 0;
      jumpType[p][q] = t;
      if (t) neighbours[p].push_back(q);
      if (t == 1) STEP1[p] |= 1ULL << q;
      if (t == 2) STEP2[p] |= 1ULL << q;
      if (t == 3) KNIGHT[p] |= 1ULL << q;
    }
  }
  u64 r = 777;
  for (int i = 0; i < 64; i++) {
    rng(r);
    ZP[i] = rng(r);
  }
  u64 r2 = 424243;
  for (int i = 0; i < 8; i++) rng(r2);
  for (int i = 0; i < 16; i++) {
    WK1[i] = rng(r2);
    WK2[i] = rng(r2) | 1;
  }
}

static inline bool sameMoves(const vector<Move>& a, const vector<Move>& b) {
  return a.size() == b.size() && !memcmp(a.data(), b.data(), sizeof(Move) * a.size());
}
static inline double seconds() {
  return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count();
}
static inline void writeTour(const string& fn, const vector<Move>& m, const string& note) {
  ofstream f(fn);
  f << "# " << note << "\n" << movesText(m) << "\n";
}
