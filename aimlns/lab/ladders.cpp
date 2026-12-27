// ladders: which raised squares make it possible to get level with h8 (17)? A wait of k levels on a square raises its opposite by k. For every combination
// of up to MOST squares with together up to SUM levels: can the knight, on the original heights plus these raises, still climb to a square at 17?
// Optimistic: it may step down to any lower square at any time (a wait would do that), a raised square may be used at any level up to its raise, and
// nothing else ever sinks. So every real climb needs at least one
// of the printed combinations (the minimal ones: none of them contains another one).
//   ./build/ladders [MOST 4] [SUM 14] [EACH 10] [THREADS 8]
#include "../src/groups.h"
#include <atomic>
#include <mutex>
static int8_t Z0[64];
// Highest level at which every square can be reached; a raised square may be used at any level up to its raise.
static int reach(const int8_t* z, int target, int* rungs = nullptr, int8_t* at = nullptr) {  // jumps from a1 to a square at `target` or higher, 0 if impossible
  int8_t best[64]; int from[64]; memset(best, -100, sizeof best); best[0] = Z0[0]; from[0] = -1;
  u64 front = 1;
  for (int d = 1; d < 40 && front; d++) {
    int8_t old[64]; memcpy(old, best, 64);
    u64 nf = 0;
    for (u64 t = front; t; t &= t - 1) {
      const int p = __builtin_ctzll(t), A = old[p];
      auto go = [&](u64 to, int step) { for (; to; to &= to - 1) { const int q = __builtin_ctzll(to); const int h = min<int>(z[q], A + step); if (h >= Z0[q] && h > best[q] && q != 63) best[q] = h, from[q] = p, nf |= 1ULL << q; } };
      go(STEP1[p], 2), go(STEP2[p], 1), go(KNIGHT[p], 0);
    }
    for (u64 t = nf; t; t &= t - 1) { const int p = __builtin_ctzll(t); if (best[p] >= target) { if (rungs) { int n = 0; for (int q = p; q >= 0 && n < 60; q = from[q]) rungs[n++] = q; rungs[n] = -1; memcpy(at, best, 64); } return d; } }
    front = nf;
  }
  return 0;
}
int main(int c, char** a) {
  const int most = c > 1 ? atoi(a[1]) : 4, sum = c > 2 ? atoi(a[2]) : 14, each = c > 3 ? atoi(a[3]) : 10, threads = c > 4 ? atoi(a[4]) : 8;
  initTables(); State s = startState(); for (int i = 0; i < 64; i++) Z0[i] = s.z[i];
  const int target = Z0[63];
  vector<array<int8_t, 12>> good;  // pairs (square, levels), ended by -1
  auto contains = [&](const vector<pair<int, int>>& r) { for (auto& g : good) { bool in = true; for (int i = 0; g[i] >= 0 && in; i += 2) { bool has = false; for (auto& [q, k] : r) has |= q == g[i] && k >= g[i + 1]; in = has; } if (in) return true; } return false; };
  for (int n = 1; n <= most; n++) {
    vector<vector<int>> sets; vector<int> pick; function<void(int)> choose = [&](int from) { if ((int)pick.size() == n) { sets.push_back(pick); return; } for (int q = from; q < 63; q++) if (Z0[63 - q] >= 5 || n <= 2) pick.push_back(q), choose(q + 1), pick.pop_back(); }; choose(1);
    vector<vector<array<int8_t, 12>>> found(threads); atomic<size_t> next{0}; vector<thread> th;
    for (int t = 0; t < threads; t++) th.emplace_back([&, t] { for (size_t i; (i = next++) < sets.size();) { auto& q = sets[i]; int8_t z[64]; memcpy(z, Z0, 64); for (int x : q) z[63 - x] = min(100, Z0[63 - x] + each); if (!reach(z, target)) continue;
        vector<int> k(n, 1); function<void(int, int)> levels = [&](int at, int left) { if (at == n) { vector<pair<int, int>> r; for (int j = 0; j < n; j++) r.push_back({q[j], k[j]}); for (int j = 0; j < n; j++) z[63 - q[j]] = Z0[63 - q[j]] + k[j]; if (!reach(z, target)) return; for (int j = 0; j < n; j++) { bool still = false; z[63 - q[j]]--; still = reach(z, target); z[63 - q[j]]++; if (still) return; } if (contains(r)) return; array<int8_t, 12> g; g.fill(-1); for (int j = 0; j < n; j++) g[2 * j] = q[j], g[2 * j + 1] = k[j]; found[t].push_back(g); return; } for (k[at] = 1; k[at] <= min(each, left - (n - 1 - at)); k[at]++) levels(at + 1, left - k[at]); };
        levels(0, sum); } });
    for (auto& x : th) x.join();
    size_t before = good.size(); for (auto& f : found) good.insert(good.end(), f.begin(), f.end());
    printf("%d squares: %zu sets, %zu minimal combinations\n", n, sets.size(), good.size() - before); fflush(stdout);
  }
  auto total = [](const array<int8_t, 12>& g) { int r = 0; for (int i = 0; i < 12 && g[i] >= 0; i += 2) r += g[i + 1]; return r; };
  sort(good.begin(), good.end(), [&](auto& x, auto& y) { return total(x) < total(y); });
  for (auto& g : good) { int8_t z[64]; memcpy(z, Z0, 64); printf("%2d:", total(g)); for (int i = 0; i < 12 && g[i] >= 0; i += 2) printf(" %s-%d", nm(g[i]).c_str(), g[i + 1]), z[63 - g[i]] += g[i + 1]; int r[64]; int8_t h[64]; const int d = reach(z, target, r, h); int n = 0; while (r[n] >= 0) n++; printf(" | %d jumps:", d); for (int i = n - 1; i >= 0; i--) printf(" %s@%d", nm(r[i]).c_str(), h[r[i]]); printf("\n"); }
}
