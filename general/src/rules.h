// The rules of Knight Moves 5 and nothing else: positions, legal moves, minutes, and the gt rule for waits.
//
// Squares are numbered rank * 8 + file (a1 = 0, h8 = 63), so the point opposite q is 63 - q. A move is (levels, square): the
// knight waits until its group has sunk so many whole levels, then it jumps to the square.
#pragma once
#include <bits/stdc++.h>
#include <immintrin.h>
using namespace std;
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t u8;
typedef int8_t i8;
typedef int16_t i16;
typedef uint16_t u16;
#define PC(x) __builtin_popcountll(x)

// starting heights, rank 8 first
static const int RAW[8][8] = {{9, 8, 10, 12, 11, 8, 10, 17}, {7, 9, 11, 9, 10, 12, 14, 12}, {4, 7, 5, 8, 8, 6, 13, 10}, {4, 10, 7, 9, 6, 8, 7, 9},
                              {2, 6, 4, 2, 5, 9, 8, 11},     {0, 3, 1, 4, 2, 7, 10, 7},     {1, 2, 0, 1, 2, 5, 7, 6},   {0, 2, 4, 3, 5, 6, 2, 4}};

static u64 STEP1[64], STEP2[64], KNIGHT[64];  // one step (needs 2 levels), two steps in a line (1 level), knight move (0 levels)
static i8 TYPE[64][64];                       // 1, 2, 3 for these, 0: never a jump
static const int GONE = 127;                  // a point more than 100 levels above the knight: it cannot be reached any more
static const int MOST = 190;                  // no tour has more jumps: 63 squares three times, h8 once, minus the start

struct Move {
  i8 d;  // levels to wait
  u8 q;  // square to jump to
  bool operator==(const Move& o) const { return d == o.d && q == o.q; }
};

struct alignas(64) Pos {
  i8 h[64];    // height of every point above the knight's
  u64 v0, v1;  // visits left on every square (0 to 3), low and high bit; a stay is counted when the knight leaves
  u64 open;    // gt: points that sank in a wait whose length no later jump has fixed yet; 0: none
  int T;       // minutes so far
  float extra;  // what the whims of this run add to its scores so far
  u8 p, n;     // the knight's square; jumps so far
  i8 down;     // levels that h8 has sunk so far
  u8 gifts;    // visits bought so far, see GIFT
};
// Bought visits (KM5_GIFT=40 in the environment, KM5_GIFTS=3): a square without visits left may be entered all the same, for so many minutes, at most so often. Such a tour is not legal, and
// everywhere in the search its minutes are those less the price. So a search can come near to a longer tour, and then try to do without the bought visits. (0: the real game)
// KM5_GIFTON: the squares (hex) where that is possible. Dance squares have to be left out: there a visit brings 130 minutes, and the search would buy nothing else.
// One mask for every thread (plans/fitter.h asks about several sets of dance squares side by side); a new thread takes the one of the environment with giftSquares().
static inline thread_local u64 GIFTON = ~0ULL;
static inline void giftSquares() { static const u64 e = getenv("KM5_GIFTON") ? strtoull(getenv("KM5_GIFTON"), nullptr, 16) : ~0ULL; GIFTON = e; }
static inline const int GIFT = getenv("KM5_GIFT") ? atoi(getenv("KM5_GIFT")) : 0, MOSTGIFTS = getenv("KM5_GIFTS") ? atoi(getenv("KM5_GIFTS")) : 3;

static inline u64 bit(int q) { return 1ULL << q; }
#ifdef ANYWHERE
// An easier game, to see what the board itself costs (build with -DANYWHERE): every square is one jump away if it is at most 2 levels higher or lower.
// Squares are interchangeable then, only a1 and h8 are not. So the other 31 pairs of opposite squares are kept sorted by height and visits.
static inline u32 codeOf(int h, int v) { return (u32)(h + 128) * 4 + v; }
static inline void inOrder(Pos& s) {
  u64 k[31];
  for (int i = 1; i < 32; i++) {
    const int j = 63 - i;
    const u32 a = codeOf(s.h[i], (s.v0 >> i & 1) + 2 * (s.v1 >> i & 1)) * 4 + 2 * (s.p == i) + (s.open >> i & 1), b = codeOf(s.h[j], (s.v0 >> j & 1) + 2 * (s.v1 >> j & 1)) * 4 + 2 * (s.p == j) + (s.open >> j & 1);
    const u32 lo = min(a, b), hi = max(a, b);
    k[i - 1] = (u64)(lo >> 2) << 40 | (u64)(hi >> 2) << 20 | ((lo | hi) & 2) << 2 | (lo & 3) << 6 | (hi & 3) << 4 | (lo & 1) << 1 | (hi & 1);
  }
  sort(k, k + 31);
  const u64 ends = bit(0) | bit(63);
  u64 v0 = s.v0 & ends, v1 = s.v1 & ends, open = s.open & ends;
  int p = s.p == 0 || s.p == 63 ? s.p : -1;
  for (int i = 1; i < 32; i++) {
    const u32 a = k[i - 1] >> 40 & 0xFFFFF, b = k[i - 1] >> 20 & 0xFFFFF;
    const int j = 63 - i;
    s.h[i] = (int)(a >> 2) - 128, s.h[j] = (int)(b >> 2) - 128;
    v0 |= (u64)(a & 1) << i | (u64)(b & 1) << j, v1 |= (u64)(a >> 1 & 1) << i | (u64)(b >> 1 & 1) << j;
    if (k[i - 1] >> 7 & 1) p = i;
    if (k[i - 1] >> 5 & 1) p = j;
    open |= (u64)(k[i - 1] >> 1 & 1) << i | (u64)(k[i - 1] & 1) << j;
  }
  s.v0 = v0, s.v1 = v1, s.open = open, s.p = p;
}
#endif
static inline __m512i heights(const Pos& s) { return _mm512_load_si512(s.h); }
static inline u64 level0(const Pos& s) { return _cvtmask64_u64(_mm512_cmpeq_epi8_mask(heights(s), _mm512_setzero_si512())); }
// the points that sink with the knight: all level with it, but not the opposite one
static inline u64 groupOf(const Pos& s) { return level0(s) & ~bit(63 - s.p); }
static inline void useVisit(u64& v0, u64& v1, int q) {
  const u64 m = bit(q);
  if (!((v0 | v1) & m)) return;   // a bought visit
  if (v0 & m) v0 &= ~m;
  else v0 |= m, v1 &= ~m;
}
// No wait of more than two levels on a bought visit: so no wait of the dance can be bought, whatever squares the tour dances on.
static const int GIFTWAIT = 2;
// KM5_GIFTNEAR=4: only squares that stand at most so many levels from their opposite. That says without naming any squares where visits may be bought: once the knight dances on a square, the
// opposite one is far above, so no wait of the dance can be bought.
static inline const int GIFTNEAR = getenv("KM5_GIFTNEAR") ? atoi(getenv("KM5_GIFTNEAR")) : 0;
static inline u64 nearOpposite(const Pos& s) {
  const __m512i x = _mm512_load_si512(s.h), turn = _mm512_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63);
  return _cvtmask64_u64(_mm512_cmple_epi8_mask(_mm512_abs_epi8(_mm512_subs_epi8(x, _mm512_permutexvar_epi8(turn, x))), _mm512_set1_epi8(GIFTNEAR)));
}
static inline u64 mayEnter(const Pos& s) {
  const u64 v = s.v0 | s.v1;
  if (!GIFT || s.gifts >= MOSTGIFTS) return v;
  return v | (GIFTON & (GIFTNEAR ? nearOpposite(s) : ~0ULL) & ~(bit(63) | bit(s.p)));
}
// heights after the group m has sunk d levels, still relative to the old level of the knight
static inline __m512i sunk(const Pos& s, u64 m, int d) {
  __m512i x = heights(s);
  if (!d) return x;
  const __m512i D = _mm512_set1_epi8(d);
  const int o = 63 - s.p;
  x = _mm512_mask_subs_epi8(x, _cvtu64_mask64(m), x, D);
  if (s.h[o]) x = _mm512_mask_adds_epi8(x, _cvtu64_mask64(bit(o)), x, D);  // the opposite point rises unless it is level with the knight
  return x;
}
// the same relative to a new level
static inline __m512i rebase(__m512i x, int level) {
  const __m512i top = _mm512_set1_epi8(GONE);
  const __mmask64 gone = _mm512_cmpeq_epi8_mask(x, top);
  __m512i y = _mm512_subs_epi8(x, _mm512_set1_epi8(level));
  return _mm512_mask_mov_epi8(y, _kor_mask64(gone, _mm512_cmpgt_epi8_mask(y, _mm512_set1_epi8(100))), top);
}
static inline int heightAfter(const Pos& s, u64 m, int d, int q) { return s.h[q] - (m >> q & 1 ? d : 0); }   // q is never the opposite point

// is the jump p -> q legal after a wait of d levels?
static inline bool legal(const Pos& s, u64 m, int d, int q) {
#ifdef ANYWHERE
  return d >= 0 && q != s.p && ((s.v0 | s.v1) >> q & 1) && abs(heightAfter(s, m, d, q) + d) <= 2 && q != 63 - s.p;
#endif
  const int t = TYPE[s.p][q];
  if (!t || d < 0 || !(mayEnter(s) >> q & 1) || (d > GIFTWAIT && !((s.v0 | s.v1) >> s.p & 1))) return false;
  return abs(heightAfter(s, m, d, q) + d) == 3 - t;
}
// plays a legal move
static inline void play(const Pos& s, u64 m, int d, int q, Pos& o) {
  const int level = heightAfter(s, m, d, q);
  _mm512_store_si512(o.h, rebase(sunk(s, m, d), level));
  o.v0 = s.v0, o.v1 = s.v1;
  useVisit(o.v0, o.v1, s.p);
  o.open = s.open;
  if (o.open && ((o.open >> s.p ^ o.open >> q) & 1)) o.open = 0;    // this jump leaves or enters the group: its height is fixed now
  if (d && (m >> q & 1) && !o.open) o.open = m;                     // a jump inside the group fixes nothing
  const bool bought = !((s.v0 | s.v1) >> q & 1);
  o.T = s.T + PC(m) * d - (bought ? GIFT : 0);
  o.p = q, o.n = s.n + 1, o.extra = s.extra, o.gifts = s.gifts + bought;
  o.down = s.down + (m >> 63 & 1 ? d : s.p == 0 && s.h[63] ? -d : 0);
#ifdef ANYWHERE
  inOrder(o);
#endif
}

// For experiments ("what would visits be worth later on?") the game may begin in the middle: KM5_START names a file with a tour, the number of jumps to play,
// and visits to change, like h5=3 g4=2. All lines then begin there.
static bool otherStart = false;
static Pos theStart;
static inline Pos startPos() {
  if (otherStart) return theStart;
  Pos s;
  memset(&s, 0, sizeof s);
  for (int r = 0; r < 8; r++)
    for (int c = 0; c < 8; c++) s.h[r * 8 + c] = RAW[7 - r][c];   // a1 has height 0
  s.v0 = s.v1 = ~0ULL;
#ifdef ANYWHERE
  inOrder(s);
#endif
  return s;
}

static inline u64 mum(u64 a, u64 b) { unsigned __int128 r = (unsigned __int128)a * b; return (u64)r ^ (u64)(r >> 64); }
static inline u64 heightsKey(const Pos& s) {
  u64 x[8];
  memcpy(x, s.h, 64);
  return mum(x[0] ^ 0x9E3779B97F4A7C15ULL, x[1] ^ 0xC2B2AE3D27D4EB4FULL) ^ mum(x[2] ^ 0x165667B19E3779F9ULL, x[3] ^ 0xD6E8FEB86659FD93ULL) * 3 ^
         mum(x[4] ^ 0xA0761D6478BD642FULL, x[5] ^ 0xE7037ED1A0B428DBULL) * 5 ^ mum(x[6] ^ 0x8EBC6AF09C88C6E3ULL, x[7] ^ 0x589965CC75374CC3ULL) * 7;
}
static inline u64 key(const Pos& s, u64 heights) { return mum(heights ^ s.v0 ^ (u64)s.p << 57, mum(s.v1 ^ 0x1D8E4E27C47D124FULL, heights | 1) ^ (s.open ? 0xEB44ACCAB455D165ULL : 0x9C6E6877736C46E3ULL)); }

// lowest height among the squares of a mask (100 if it is empty)
static inline int lowest(const Pos& s, u64 mask) {
  const __m512i x = _mm512_mask_blend_epi8(_cvtu64_mask64(mask), _mm512_set1_epi8(100), heights(s));
  const __m256i a = _mm256_min_epi8(_mm512_castsi512_si256(x), _mm512_extracti64x4_epi64(x, 1));
  __m128i b = _mm_min_epi8(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1));
  b = _mm_min_epi8(b, _mm_srli_si128(b, 8)), b = _mm_min_epi8(b, _mm_srli_si128(b, 4)), b = _mm_min_epi8(b, _mm_srli_si128(b, 2)), b = _mm_min_epi8(b, _mm_srli_si128(b, 1));
  return (i8)_mm_extract_epi8(b, 0);
}
// All legal moves of a position. free: longest wait before a jump inside the group (a later jump has to fix it, so some
// other point must stay in reach).
struct Options {
#ifdef ANYWHERE
  static const int MOST = 1600;
#else
  static const int MOST = 400;
#endif
  Move m[MOST];
  int n = 0;
};
static inline void options(const Pos& s, u64 m, int free, Options& o) {
  o.n = 0;
  const u64 left = mayEnter(s);
#ifdef ANYWHERE
  const int own = min<int>(s.p, 63 - s.p), top = min(free, 2 - lowest(s, left & ~m));
  for (int i = 0; i < 32; i++) {
    const int j = 63 - i;
    const auto like = [&](int a, int b) { return s.h[a] == s.h[b] && !(((s.v0 >> a ^ s.v0 >> b) | (s.v1 >> a ^ s.v1 >> b) | (s.open >> a ^ s.open >> b)) & 1); };
    if (i == own || (i > 1 && i - 1 != own && like(i, i - 1) && like(j, j + 1))) continue;   // the same as the pair before
    for (int k = 0; k < 2; k++) {
      const int q = k ? j : i, x = -s.h[q];
      if (!(left >> q & 1) || (k && i && like(i, j))) continue;
      if (m >> q & 1) for (int d = 0; d <= max(0, top); d++) o.m[o.n++] = {(i8)d, (u8)q};
      else for (int d = max(0, x - 2); d <= x + 2; d++) o.m[o.n++] = {(i8)d, (u8)q};
    }
  }
  return;
#endif
  for (u64 t = STEP1[s.p] & left & ~m; t; t &= t - 1) {
    const int q = __builtin_ctzll(t), x = -s.h[q];
    if (x >= 2) o.m[o.n++] = {(i8)(x - 2), (u8)q};
    if (x >= -2) o.m[o.n++] = {(i8)(x + 2), (u8)q};
  }
  for (u64 t = STEP2[s.p] & left & ~m; t; t &= t - 1) {
    const int q = __builtin_ctzll(t), x = -s.h[q];
    if (x >= 1) o.m[o.n++] = {(i8)(x - 1), (u8)q};
    if (x >= -1) o.m[o.n++] = {(i8)(x + 1), (u8)q};
  }
  for (u64 t = KNIGHT[s.p] & left & ~m; t; t &= t - 1) {
    const int q = __builtin_ctzll(t), x = -s.h[q];
    if (x >= 0) o.m[o.n++] = {(i8)x, (u8)q};
  }
  if (const u64 in = KNIGHT[s.p] & left & m) {
    const int low = lowest(s, left & ~m);  // of the other points that the knight may still visit
    const int top = min(free, 2 - low);
    for (u64 t = in; t; t &= t - 1)
      for (int d = 0; d <= max(0, top); d++) o.m[o.n++] = {(i8)d, (u8)__builtin_ctzll(t)};
  }
  if (!((s.v0 | s.v1) >> s.p & 1)) { int n = 0; for (int i = 0; i < o.n; i++) if (o.m[i].d <= GIFTWAIT) o.m[n++] = o.m[i]; o.n = n; }   // the knight stands on a bought visit
}

static string nm(int q) { return string() + (char)('a' + q % 8) + (char)('1' + q / 8); }

struct Line {  // a complete tour
  vector<Move> m;
  int T = 0;      // less the price of bought visits
  int worth = 0;  // what it is ranked by, see Population
  int gifts = 0;  // bought visits (filled in by replay of the population and by parse)
};
// plays a line; states[k] is the position after k jumps. False if a move is illegal.
static inline bool replay(const vector<Move>& m, vector<Pos>& states) {
  states.resize(m.size() + 1);
  states[0] = startPos();
  for (size_t k = 0; k < m.size(); k++) {
    const u64 g = groupOf(states[k]);
    if (!legal(states[k], g, m[k].d, m[k].q) || states[k].p == 63) return false;
    play(states[k], g, m[k].d, m[k].q, states[k + 1]);
  }
  return true;
}
static inline string text(const Line& l) {
  vector<Pos> s;
  if (!replay(l.m, s)) return "illegal";
  string r;
  for (size_t k = 0; k < l.m.size(); k++) r += (k ? ", (" : "(") + to_string(PC(groupOf(s[k])) * l.m[k].d) + ", " + nm(l.m[k].q) + ")";
  return r;
}
// a tour in the puzzle's form, "(minutes, square), ..."; false if it is no legal tour in whole levels. part: its beginning will do
static inline bool parse(const string& t, Line& l, bool part = false) {
  l.m.clear();
  Pos s = startPos(), o;
  for (size_t i = t.find('('); i != string::npos; i = t.find('(', i + 1)) {
    int w;
    char f, r;
    if (sscanf(t.c_str() + i, "(%d , %c%c )", &w, &f, &r) != 3 || f < 'a' || f > 'h' || r < '1' || r > '8') return false;
    const int q = (r - '1') * 8 + f - 'a';
    const u64 g = groupOf(s);
    if (w % PC(g) || !legal(s, g, w / PC(g), q)) return false;
    l.m.push_back({(i8)(w / PC(g)), (u8)q});
    play(s, g, w / PC(g), q, o);
    s = o;
    if (q == 63) break;
  }
  l.T = s.T, l.gifts = s.gifts;
  return part || (s.p == 63 && !s.open);
}
static inline vector<Line> readTours(const string& fn, size_t most = SIZE_MAX) {
  vector<Line> r;
  ifstream f(fn);
  string t;
  while (r.size() < most && getline(f, t)) {
    if (t.empty() || t[0] == '#') continue;
    Line l;
    if (parse(t, l)) r.push_back(l);
  }
  return r;
}

static inline void readStart() {
  const char* fn = getenv("KM5_START");
  if (!fn || !*fn) return;
  ifstream f(fn);
  string t, x;
  while (getline(f, t) && (t.empty() || t[0] == '#')) {}
  Line l;
  vector<Pos> s;
  int cut = 0;
  if (!parse(t, l) || !(f >> cut) || !replay(l.m, s) || cut >= (int)s.size()) { cerr << "KM5_START: cannot use " << fn << "\n"; exit(1); }
  theStart = s[cut];
  while (f >> x) {
    const int q = (x[1] - '1') * 8 + x[0] - 'a', v = x[3] - '0';
    theStart.v0 = (theStart.v0 & ~bit(q)) | (u64)(v & 1) << q, theStart.v1 = (theStart.v1 & ~bit(q)) | (u64)(v >> 1) << q;
  }
  otherStart = true;
}

static inline void initRules() {
  giftSquares();
  for (int p = 0; p < 64; p++)
    for (int q = 0; q < 64; q++) {
      int x = abs(p % 8 - q % 8), y = abs(p / 8 - q / 8);
      if (x > y) swap(x, y);
      const int t = x == 0 && y == 1 ? 1 : x == 0 && y == 2 ? 2 : x == 1 && y == 2 ? 3 : 0;
      TYPE[p][q] = t;
      if (t == 1) STEP1[p] |= bit(q);
      if (t == 2) STEP2[p] |= bit(q);
      if (t == 3) KNIGHT[p] |= bit(q);
    }
  readStart();
}
static inline u64 rng(u64& s) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
static inline double uniform(u64& s) { return (rng(s) >> 11) * 0x1p-53; }
static inline double seconds() { return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }
