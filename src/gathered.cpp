// gathered (2026-12-25): from tour pools, the first board of every tour where all live squares are on two levels (the start of the merge
// phase that build/mitm searches). Output: one tour per distinct board, best tours first, as "# T cut T0 visits_left" + tour line.
// usage: gathered OUT MIN_T FILE...
#include "rule.h"
#include <unordered_map>
#include <map>
int main(int argc, char** argv) {
  init_board(); rule::rinit(); int minT = atoi(argv[2]); struct R { int T, cut, T0, left; string l; }; std::unordered_map<string, R> best; std::unordered_set<string> seen; long long nt = 0, bad = 0;
  for (int a = 3; a < argc; a++) { std::ifstream in(argv[a]); string l; while (getline(in, l)) { if (l.empty() || l[0] == '#' || std::count(l.begin(), l.end(), '(') < 100) continue; if (!seen.insert(l).second) continue; auto X = rule::parse(l); if (X.empty()) continue; vector<S> st; int T = rule::replay(X, &st); if (T < minT) continue; nt++;
      const S& z = st.back(); int lo = 1 << 20; for (int i = 0; i < 64; i++) lo = min<int>(lo, z.alt[i]); uint64_t xs = 0; for (int i = 1; i < 63; i++) if (z.alt[i] <= lo + 3 && z.alt[63 - i] > lo + 3) xs |= 1ULL << i;
      int cut = -1; for (int c = 28; c < (int)st.size() && c < 80; c++) { const S& s = st[c]; std::map<int, int> n; for (int i = 0; i < 64; i++) n[s.alt[i]]++; int m1 = 0, m2 = 0; for (auto& k : n) { if (!m1 || k.second > n[m1 - 1000]) { m2 = m1; m1 = k.first + 1000; } else if (!m2 || k.second > n[m2 - 1000]) m2 = k.first + 1000; } if (!m2) continue; int A = m1 - 1000, B = m2 - 1000, U = max(A, B), L = min(A, B); if (U - L > 2) continue; int mid = 0; bool ok = true;
        for (int i = 0; i < 64 && ok; i++) { int h = s.alt[i]; if (h == U || h == L) continue; if (U - L == 2 && h == L + 1) { mid++; continue; } if (xs >> i & 1) ok = false; else if (h < U) ok = false; } if (ok && mid <= 1) { cut = c; break; } }
      if (cut < 0) { bad++; continue; } const S& s = st[cut]; string k((const char*)s.vis, 64); k += (char)s.pos; for (int i = 0; i < 64; i++) k += (char)(s.alt[i] - s.alt[s.pos] + 100); int left = 0; for (int i = 1; i < 63; i++) if (!(xs >> i & 1)) left += 3 - s.vis[i];
      auto it = best.find(k); if (it == best.end() || it->second.T < T) best[k] = {T, cut, s.T, left, l}; } }
  vector<R> v; for (auto& k : best) v.push_back(k.second); std::sort(v.begin(), v.end(), [](const R& a, const R& b) { return a.T > b.T; }); FILE* o = fopen(argv[1], "w"); for (auto& r : v) fprintf(o, "# %d %d %d %d\n%s\n", r.T, r.cut, r.T0, r.left, r.l.c_str()); fclose(o);
  printf("%lld tours, %zu distinct gathered boards, %lld tours without one\n", nt, v.size(), bad); std::map<int, int> h; for (auto& r : v) h[r.T / 50 * 50]++; for (auto& k : h) printf(" %d:%d", k.first, k.second); printf("\n"); for (int i = 0; i < 12 && i < (int)v.size(); i++) printf("T %d cut %d T0 %d visits left %d\n", v[i].T, v[i].cut, v[i].T0, v[i].left); }
