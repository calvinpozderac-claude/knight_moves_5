// The value of a board with the general walk search (walk2.h): any number of exchanges.
#pragma once
#include "boardvalue.h"
#include "walk2.h"

static float DANCE2 = 8620;  // like DANCE in boardvalue.h
// exchanges a family needs on this board: 1 if odd, 0 if even, 2 if both will do. At the start of the dance h8 must stand in the group that the last
// dance square does not stand in. A wait on a1 moves h8 to the other group, so with a visit left there both will do (until 2026-12-27 that was forgotten).
static inline int parityOf(const Board& b, const Families::Family& f) { return f.end == 3 || b.visits[0] > 0 ? 2 : b.h8low == !f.lastUp; }
// Predicted minutes of the whole tour with exactly `exchanges` exchanges, or -1e9.
// `set`: points that stand together 1 or 2 levels above the upper group and are still to be gathered (setAbove), or 0 to count them as lost.
static inline u64 setAbove(const State& s, const Board& b) {
  int z = 0;
  for (u64 t = b.out; t; t &= t - 1) { const int q = __builtin_ctzll(t); if (s.z[q] > b.up + 2 || (z && s.z[q] != z + b.up)) return 0; z = s.z[q] - b.up; }
  return b.out;
}
// Like readBoard, but up to 12 points may still stand below the two groups (walk2.h takes them along). False if there are none of those.
static bool readDeep(const State& s, Board& b) {
  int n[600] = {}, low = 1000, up = -1000, big = 0, below = 0;
  for (int i = 0; i < 64; i++) { const int k = s.z[i] + 400; if (k < 0 || k >= 600) return false; n[k]++; }
  for (int k = 0; k < 600; k++) if (n[k] >= 8) big++, low = min(low, k - 400), up = max(up, k - 400);
  if (big != 2 || up - low > 2 || s.in) return false;
  for (int i = 0; i < 64; i++) { if (s.z[i] > up) return false; below += s.z[i] < low; }
  if (!below || below > 12 || s.z[63] < low || (s.z[63] != low && s.z[63] != up) || (s.z[s.pos] != up && s.z[s.pos] != low)) return false;
  if (up - low == 2 && n[low + 401] > 6) return false;
  b.up = up, b.low = low, b.minute = s.T, b.pos = s.pos, b.h8low = s.z[63] == low, b.out = 0;
  for (int i = 0; i < 64; i++) {
    int v = visitsLeft(s, i);
    if (i == s.pos) v = max(0, v - 1);
    b.visits[i] = v, b.missing[i] = 3 - v, b.code[i] = (s.z[i] <= low ? 1 : s.z[i] == up ? 0 : 2) * 4 + v;
  }
  b.hash = mixKey(s.b0, s.b1, hashShape(s) ^ ZP[s.pos]);
  return true;
}
static float predict2(Walk2& w, const Families& F, const State& s, const Board& b, int family, int width, int exchanges, u64 set = 0) {
  const auto& f = F.list[family];
  auto run = [&](const Families::Family::Pass* keep) {
    return w.setup(F, family, s.z, b.up, b.low, s.pos, b.visits, b.out & ~set, 700 + 380 * PC(b.out & ~set), keep, set) ? w.run(width, 1, exchanges) : -1e9;
  };
  if (!f.breaks) {
    if (run(nullptr) < -1e8) return -1e9;
  } else {
    const Families::Family::Pass* way[4];
    const int n = waysToPass(F, s.z, b.visits, b.up, b.low, b.out, f, way, width < 60 ? 1 : 3);
    int at = 0;
    double best = -1e9;
    for (int i = 0; i < n; i++) { const double v = run(way[i]); if (v > best) best = v, at = i; }
    if (best < -1e8) return -1e9;
    if (at != n - 1) run(way[at]);
  }
  int same = 0;
  const int colour = Families::lowerColour(f);
  for (u64 t = f.squares; t; t &= t - 1) {
    const int q = __builtin_ctzll(t);
    same += (((q % 8 + q / 8) & 1) == colour) != (f.flip >> q & 1) && s.z[63 - q] == b.up;
  }
  const bool h8up = b.h8low == (exchanges & 1);  // at the start of the dance
  return DANCE2 + b.minute + w.best - 4 * (same - 7) - (f.end == 3 && f.lastUp == h8up ? Families::SAME_GROUP : 0);
}

// walk2.h with the interface of walk.h: `predict` tries the numbers of exchanges that suit the family, and the best walk is kept.
struct WalkAny {
  struct Weights { bool plain = false; };  // plain: a second opinion, the same search with a random part in its score
  Weights weights;
  static Weights plain() { return {true}; }
  const WalkNet2 *net = nullptr, *second = nullptr;  // second: another network, for a second opinion (boards.cpp)
  static inline int most = getenv("WALK_EXCHANGES") ? atoi(getenv("WALK_EXCHANGES")) : 1;  // exchanges allowed
  static inline int only = getenv("WALK_ONLY") ? atoi(getenv("WALK_ONLY")) : 0;  // if set: exactly so many exchanges (or one less, if the family needs an even number)
  // WALK_ONLY may also be a list like 3,5,1: then all of them are tried and the best one counts
  static inline vector<int> list = [] { vector<int> r; stringstream ss(getenv("WALK_ONLY") ? getenv("WALK_ONLY") : ""); for (string x; getline(ss, x, ',');) r.push_back(stoi(x)); return r; }();
  static inline int from = 100;  // width from which on more than the usual number of exchanges is tried
  Walk2 part[2];
  int at = 0, exchanges = 0;
  double best = -1e9;
  int first = -1;
  float bonus = 0;  // see --relax in boards.cpp
  vector<pair<int, int>> steps() { auto r = part[at].steps(); first = part[at].first; return r; }
  int gifts() const { return part[at].gifts; }  // visits bought by the best walk, see walk2.h
};
static float predict(WalkAny& w, const Families& F, const State& s, const Board& b, int family, int width) {
  const int par = parityOf(b, F.list[family]);
  static const bool strict = getenv("WALK_STRICT") != nullptr;  // with WALK_ONLY: no families that need the other parity
  if (strict && par != 2 && (WalkAny::only & 1) != par) return w.best = -1e9;
  float top = -1e9;
  int now = 0;
  w.best = -1e9;
  const int usual = WalkAny::only ? WalkAny::only - (par != 2 && (WalkAny::only & 1) != par) : par == 0 ? min(2, WalkAny::most) & ~1 : 1;
  for (int k = 0; k < (WalkAny::only ? (int)WalkAny::list.size() : 4); k++) {
    const int e = WalkAny::only ? WalkAny::list[k] - (par != 2 && (WalkAny::list[k] & 1) != par) : k == 0 ? usual : k - 1 < usual ? k - 1 : k;
    if (WalkAny::only && e < 0) continue;
    if ((!WalkAny::only && e > max(1, WalkAny::most)) || (par != 2 && (e & 1) != par) || (k && !WalkAny::only && width < WalkAny::from)) continue;
    Walk2& x = w.part[now];
    x.net = w.net;
    x.noise = w.weights.plain ? 50 : 0;
    float v = predict2(x, F, s, b, family, width, e);
    // points that stand together just above the groups may also be gathered later
    static const bool later = BoardLimits::read("WALK_ABOVE", 0);
    if (const u64 set = later && b.out ? setAbove(s, b) : 0) {
      static thread_local Walk2 y;
      y.net = x.net, y.noise = x.noise;
      const float u = predict2(y, F, s, b, family, width, e, set);
      if (u > v) v = u, swap(x, y);
    }
    if (v > top) top = v, w.at = now, w.exchanges = e, w.best = x.best, now = 1 - now;
  }
  return top;
}
// playExact for walks that may have bought visits (walk2.h, `gift`): the exact minutes with these visits, less what they cost. `line`: moves up to the board, becomes
// the whole tour. bought: how many visits are too many
static float playBought(WalkAny& w, const Families& F, const State& s, int family, vector<Move>& line, int tries, int& bought) {
  State more = s;
  if (Walk2::gift > 0)
    for (int q = 1; q < 63; q++)
      if (!(F.list[family].squares >> q & 1)) {
        const int v = min(3, visitsLeft(s, q) + 1);
        more.b0 = (more.b0 & ~(1ULL << q)) | (u64)(v & 1) << q, more.b1 = (more.b1 & ~(1ULL << q)) | (u64)(v >> 1) << q;
      }
  const int T = playExact(w, F, more, family, line, tries);
  int visits[64] = {};
  bought = 0;
  if (T <= 0) return T;
  for (auto& y : line) visits[y.q]++;
  for (int q = 0; q < 63; q++) bought += max(0, visits[q] - 3 + (q == 0));
  return T - Walk2::gift * bought;
}
#ifdef GENERAL
using AnyWalk = WalkAny;
using AnyNet = WalkNet2;
static const char* const WALKNET = "/walknet2.bin";
#endif
