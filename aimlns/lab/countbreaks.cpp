// countbreaks: how many dance paths with breaks a set of dance squares has, how many patterns of flipped squares, and how many ways to pass.
//   ./build/countbreaks SQUARES:LAST BREAKS [seconds]
#include "../src/families.h"
int main(int argc, char** argv) {
  initTables(), initDance(); const string x = argv[1]; const u64 squares = strtoull(x.c_str(), nullptr, 16); const int last = (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a', breaks = atoi(argv[2]); const double limit = argc > 3 ? atof(argv[3]) : 60;
  const int m = PC(squares); u64 linked[64] = {}; for (int b = 0; b < 63; b++) for (int c = 0; c < 63; c++) if (b != c && (squares >> b & squares >> c & 1) && (Families::passing(b, c) & ~squares)) linked[b] |= 1ULL << c;
  int way[32]; long nodes = 0, paths = 0, passable = 0; unordered_map<u64, long> flips, combos; const double t0 = seconds(); bool out = false; map<int, long> firstCut;
  auto go = [&](auto& self, int q, u64 used, int length, int done, u64 flip) -> void {
    if (out || (!(++nodes & 0xFFFFF) && seconds() - t0 > limit)) { out = true; return; }
    if (used == squares) { if (done < breaks) return; paths++; // ways to pass
      u64 combo = 1; bool ok = true; int k = 0; for (int i = 0; i + 1 < m; i++) { const int b = way[m - 1 - i], c = way[m - 2 - i]; if (jumpType[b][c] == 1) continue; if (!k++) firstCut[i + 1]++; u64 gone = squares | 1ULL | 1ULL << 63; for (int j = 0; j <= i; j++) gone |= 1ULL << (63 - way[m - 1 - j]); const u64 p = Families::passing(b, c) & ~gone; ok &= p != 0; combo = combo * 0x9E3779B97F4A7C15ULL + p; }
      if (ok) passable++, flips[flip]++, combos[combo ^ flip * 0xD1342543DE82EF95ULL]++; return; }
    const u64 open = squares & ~used; int parts = 0;
    for (u64 rest = open; rest;) { u64 seen = rest & -rest; for (u64 l = 0; l != seen;) { l = seen; for (u64 t = seen; t; t &= t - 1) seen |= STEP1[__builtin_ctzll(t)] & open; } rest &= ~seen; if (++parts > breaks - done + 1) return; }
    for (u64 t = STEP1[q] & open; t; t &= t - 1) { const int n = __builtin_ctzll(t); way[length] = n; self(self, n, used | 1ULL << n, length + 1, done, done % 2 ? flip | 1ULL << n : flip); }
    if (done < breaks) for (u64 t = linked[q] & open; t; t &= t - 1) { const int n = __builtin_ctzll(t); way[length] = n; self(self, n, used | 1ULL << n, length + 1, done + 1, done % 2 ? flip : flip | 1ULL << n); } };
  way[0] = last; go(go, last, 1ULL << last, 1, 0, 0);
  printf("%s with %d breaks: %ld nodes in %.1f s%s, %ld paths, %ld passable, %zu flip patterns, %zu ways to pass\n", x.c_str(), breaks, nodes, seconds() - t0, out ? " (not finished)" : "", paths, passable, flips.size(), combos.size());
  for (auto& [k, n] : firstCut) printf(" %d:%ld", k, n); printf("  (paths by squares before the first break)\n");
}
