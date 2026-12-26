// dance_sets (2026-12-25): which square of each opposite pair dances? Six central pairs are open (c3/f6 d3/e6 d4/e5 d5/e4 d6/e3 c4/f5), the rest is
// fixed by the climb. A set is usable if its 30 squares have a path over neighbours that visits every square once and ends on f8 or f7
// (each two consecutive squares are then danced three times). Prints per set: starts, one route, and the earliest place of every early square.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
using namespace std; typedef uint64_t u64;
static int sq(const char* q) { return (q[0] - 'a') + 8 * (q[1] - '1'); } static string nm(int q) { string s; s += char('a' + q % 8); s += char('1' + q / 8); return s; }
static u64 NB[64]; static long long nodes; static int path[32];
static bool conn(u64 r, int p) { u64 c = NB[p] & r; if (!c) return r == 0; u64 s = c & -c; for (;;) { u64 n = s; for (u64 m = s; m; m &= m - 1) n |= NB[__builtin_ctzll(m)] & r; if (n == s) break; s = n; } return s == r; }
static bool dfs(u64 r, int p, int k, u64 ends) {  // r: squares still to visit
  if (!r) return ends >> p & 1; if (++nodes > 400000) return false; if (!(r & ends)) return false; int leaf = 0; for (u64 m = r; m; m &= m - 1) { int q = __builtin_ctzll(m); int d = __builtin_popcountll(NB[q] & (r | 1ULL << p)); if (d == 0) return false; if (d == 1) { leaf++; if (!(ends >> q & 1) && !(NB[p] >> q & 1)) return false; } } if (leaf > 2) return false; if (!conn(r, p)) return false;
  int c[4], n = 0; for (u64 m = NB[p] & r; m; m &= m - 1) c[n++] = __builtin_ctzll(m); sort(c, c + n, [&](int a, int b) { return __builtin_popcountll(NB[a] & r) < __builtin_popcountll(NB[b] & r); });
  for (int i = 0; i < n; i++) { path[k] = c[i]; if (dfs(r & ~(1ULL << c[i]), c[i], k + 1, ends)) return true; } return false; }
int main() {
  for (int i = 0; i < 64; i++) { NB[i] = 0; int x = i % 8, y = i / 8; if (x) NB[i] |= 1ULL << (i - 1); if (x < 7) NB[i] |= 1ULL << (i + 1); if (y) NB[i] |= 1ULL << (i - 8); if (y < 7) NB[i] |= 1ULL << (i + 8); }
  u64 fix = 0; for (const char* q : {"a2","a3","a4","a5","a6","a7","a8","b2","b3","b4","b5","b6","b7","b8","c5","c6","c7","c8","d7","d8","e7","e8","f7","f8"}) fix |= 1ULL << sq(q);
  const char* P[6][2] = {{"f6", "c3"}, {"e6", "d3"}, {"d4", "e5"}, {"d5", "e4"}, {"d6", "e3"}, {"c4", "f5"}}; u64 ends = 1ULL << sq("f8") | 1ULL << sq("f7");
  for (int t = 0; t < 64; t++) { u64 X = fix; for (int k = 0; k < 6; k++) X |= 1ULL << sq(P[k][t >> k & 1]); string starts, route; map<int, int> pos; int ns = 0;
    for (u64 m = X; m; m &= m - 1) { int s = __builtin_ctzll(m); /* reachable from the other side: some jump from outside the set */ bool ok = false; int x = s % 8, y = s / 8; for (int dx = -2; dx <= 2; dx++) for (int dy = -2; dy <= 2; dy++) { int a = abs(dx), b = abs(dy); if (!((a == 1 && b == 2) || (a == 2 && b == 1) || a + b == 1 || (a == 2 && b == 0) || (a == 0 && b == 2))) continue; int xx = x + dx, yy = y + dy; if (xx < 0 || xx > 7 || yy < 0 || yy > 7) continue; int q = xx + 8 * yy; if (!(X >> q & 1) && q != 0 && q != 63 && q != 1 && q != 62) ok = true; } if (!ok || (1ULL << s & ends)) continue;
      nodes = 0; path[0] = s; if (!dfs(X & ~(1ULL << s), s, 1, ends)) continue; ns++; starts += nm(s) + " "; if (route.empty() || s == sq("d4") || s == sq("d3")) { route.clear(); for (int i = 0; i < 30; i++) route += nm(path[i]) + " "; }
      // earliest places: all beginnings of 5 squares that can still be completed
      struct F { u64 X, ends; map<int, int>* pos; void go(u64 r, int p, int k) { if (k >= 5) return; for (u64 m = NB[p] & r; m; m &= m - 1) { int q = __builtin_ctzll(m); path[k] = q; nodes = 0; int sv[32]; memcpy(sv, path, sizeof sv); if (!dfs(r & ~(1ULL << q), q, k + 1, ends)) { memcpy(path, sv, sizeof sv); continue; } memcpy(path, sv, sizeof sv); auto it = pos->find(q); if (it == pos->end() || it->second > k + 1) (*pos)[q] = k + 1; go(r & ~(1ULL << q), q, k + 1); } } } f{X, ends, &pos}; pos[s] = 1; f.go(X & ~(1ULL << s), s, 1); }
    if (!ns) continue; printf("%d |", t); for (int k = 0; k < 6; k++) printf(" %s", P[k][t >> k & 1]); printf(" | %s| %s|", starts.c_str(), route.c_str()); vector<pair<int, int>> v; for (auto& k : pos) v.push_back({k.second, k.first}); sort(v.begin(), v.end()); for (auto& [k, q] : v) printf(" %s:%d", nm(q).c_str(), k); printf("\n"); fflush(stdout); }
}
