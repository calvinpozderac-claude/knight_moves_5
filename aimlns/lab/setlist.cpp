// setlist: all sets of 30 dance squares that leave some climb its squares and that a dance can go over with at most BREAKS hops. Build with -DGENERAL.
//   ./build/setlist OUT.txt CLIMBS[,CLIMBS..] BREAKS [threads]
// A set has one square of 30 pairs of opposite squares. The climb may use f8 once and no other square of the set.
// OUT: set (hex), fewest hops, squares it changes against the usual set, number of climbs (sequences of squares) that fit. The dance may end on f8, or on f6, e7, h6 (over g8), g5, f8, f6 (over h7).
#include "../src/families.h"
#include <atomic>
#include <mutex>
#include <thread>
static bool path(u64 squares, int last, int breaks, long limit) {   // is there one?
  if (!(squares >> last & 1)) return false;
  long nodes = 0;
  static thread_local u64 linked[64];
  memset(linked, 0, sizeof linked);
  if (breaks) for (int b = 1; b < 63; b++) if (squares >> b & 1) for (int c = 1; c < 63; c++) if (b != c && squares >> c & 1) for (auto& h : Families::hops(b, c)) if (!(h.squares & squares)) { linked[b] |= 1ULL << c; break; }
  auto go = [&](auto& self, int q, u64 open, int left) -> bool {
    if (!open) return true;
    if (++nodes > limit) return false;
    int parts = 0;
    for (u64 rest = open; rest;) {
      u64 seen = rest & -rest;
      for (u64 was = 0; was != seen;) { was = seen; for (u64 t = seen; t; t &= t - 1) seen |= STEP1[__builtin_ctzll(t)] & open; }
      rest &= ~seen;
      if (++parts > left + 1) return false;
    }
    u64 to = STEP1[q] & open;
    // squares with few open neighbours first
    vector<pair<int, int>> order;
    for (u64 t = to; t; t &= t - 1) { const int n = __builtin_ctzll(t); order.push_back({PC(STEP1[n] & open), n}); }
    sort(order.begin(), order.end());
    for (auto& [k, n] : order) if (self(self, n, open & ~(1ULL << n), left)) return true;
    if (left) for (u64 t = linked[q] & open; t; t &= t - 1) { const int n = __builtin_ctzll(t); if (self(self, n, open & ~(1ULL << n), left - 1)) return true; }
    return false;
  };
  return go(go, last, squares & ~(1ULL << last), breaks);
}
int main(int argc, char** argv) {
  initTables(), initDance();
  const int breaks = atoi(argv[3]), threads = argc > 4 ? atoi(argv[4]) : 4;
  map<u64, int> masks;   // squares of the climbs
  { stringstream ss(argv[2]); for (string fn; getline(ss, fn, ',');) { ifstream f(fn); for (string l; getline(f, l);) if (l[0] == '(') { u64 m = 0; int f8 = 0; const auto x = parseMoves(l); if (x.empty()) continue; for (auto& y : x) if (y.q == 61) f8++; else m |= 1ULL << y.q; if (f8 == 1) masks[m & ~1ULL]++; } } }
  vector<pair<u64, int>> list;
  for (auto& x : masks) { bool more = false; for (auto& y : masks) if (y.first != x.first && !(y.first & ~x.first)) { more = true; break; } if (!more) list.push_back(x); }   // the smallest ones decide
  printf("%zu different sets of squares of climbs, %zu smallest\n", masks.size(), list.size());
  const u64 usual = 0x3f3f3f0f0f030300ULL;
  vector<u64> sets;
  auto go = [&](auto& self, int k, u64 s, int out, vector<u64>& fit) -> void {
    if (fit.empty()) return;
    if (k == 32) { if (out == 1 && s >> 61 & 1) sets.push_back(s); return; }
    for (int c = 0; c < 3; c++) {
      if (c == 2) { if (!out) self(self, k + 1, s, 1, fit); continue; }
      const u64 b = 1ULL << (c ? 63 - k : k);
      vector<u64> left;
      for (u64 m : fit) if (!(m & b)) left.push_back(m);
      self(self, k + 1, s | b, out, left);
    }
  };
  vector<u64> all;
  for (auto& x : list) all.push_back(x.first);
  go(go, 1, 0, 0, all);
  printf("%zu sets of 30 squares leave a climb its squares\n", sets.size()), fflush(stdout);
  atomic<size_t> next{0};
  mutex mu;
  map<int, int> count;
  vector<tuple<int, int, u64, int>> good;
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&] {
    for (size_t i; (i = next++) < sets.size();) {
      const u64 s = sets[i];
      int least = 99;
      for (int b = 0; b <= breaks && least > 90; b++) {
        for (int last : {61, 45, 52, 47, 38}) if (path(s, last, b, 200000)) { least = b; break; }
      }
      if (least > 90) continue;
      int n = 0;
      for (auto& x : masks) if (!(x.first & s & ~(1ULL << 61))) n += x.second;
      lock_guard<mutex> g(mu);
      count[least]++, good.push_back({least, PC(s ^ usual) / 2, s, n});
    }
  });
  for (auto& t : th) t.join();
  sort(good.begin(), good.end());
  ofstream f(argv[1]);
  for (auto& [b, d, s, n] : good) { char x[20]; snprintf(x, sizeof x, "%016llx", s); f << x << '\t' << b << '\t' << d << '\t' << n << '\n'; }
  for (auto& [b, n] : count) printf("%d hops: %d sets\n", b, n);
}
