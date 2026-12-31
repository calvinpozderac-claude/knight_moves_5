// Systematic repair: all plans within BUD changes of a near-solution, with legal walks only (limited discrepancy search).
// A change: another depth (1), another square level with the wait (2), one more wait (2), a wait left out (2).
// usage: lds seconds threads X budget [nodes per plan]   reads runs/elite.txt and runs/plans.txt (tours one level lower), appends finds to runs/plans.txt
#define LIB2
#include "plan.cpp"
int main(int c, char** v) {
  init(); SEC = atof(v[1]); int th = atoi(v[2]), X = atoi(v[3]), BUD = atoi(v[4]); long cap = c > 5 ? atol(v[5]) : 3000000; T0 = now(); memset(START.v, 3, 64); for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) START.h[x + 8 * (7 - r)] = RAW[r][x]; START.v[63] = 1; START.v[0] = 2; START.p = 0;
  struct It { double V; vector<Sit> w; }; vector<It> L; set<vector<pair<int, int>>> had; auto add = [&](double V, vector<Sit>& w) { vector<pair<int, int>> k; for (auto& z : w) k.push_back({z.P, z.d}); if (had.insert(k).second) L.push_back({V, w}); };
  { ifstream f("runs/elite.txt"); string l; while (getline(f, l)) { istringstream g(l); int x, n; double V; g >> x >> V >> n; if (x != X) continue; vector<Sit> w; for (int i = 0; i < n; i++) { int a, b; g >> a >> b; w.push_back({(u8)a, (u8)b}); } add(V, w); } }
  sort(L.begin(), L.end(), [](auto& a, auto& b) { return a.V < b.V; }); printf("%zu near-solutions at %d\n", L.size(), X); fflush(stdout); set<vector<int>> fams; atomic<int> next(0); atomic<long> tot(0), full(0), won(0); mutex m;
  auto work = [&](int id) { mt19937_64 R(id + 1); for (int i; (i = next++) < (int)L.size() && now() - T0 < SEC;) { Lds D; D.w = &L[i].w; D.X = X; D.nodes = 0; D.cap = cap; D.R = &R; for (int b = 1; b <= BUD && !D.won && D.nodes < cap; b++) { D.memo.clear(); D.mv.clear(); D.go(0, START, 0, b, 0); } tot += D.nodes; if (D.nodes < cap) full++;
      if (D.won) { won++; string o; int t = 0; vector<int> f; S s = START; for (auto& x : D.mv) { if (x.q == 255) { t = x.t; if (f.size() < 8) f.push_back(s.p), f.push_back(x.d); } else { o += (o.empty() ? "(" : ", (") + to_string(t) + ", " + nm(x.q) + ")"; t = 0; s.p = x.q; } } lock_guard<mutex> g(m); fams.insert(f); ofstream("runs/lds.txt", ios::app) << X << ' ' << o << '\n'; if (X > 23) { printf("FOUND %d (%d minutes) from near-solution %d (%.1f): %s\n", X, D.T, i, L[i].V, o.c_str()); fflush(stdout); } } } };
  vector<thread> t; for (int i = 0; i < th; i++) t.emplace_back(work, i); for (auto& x : t) x.join(); printf("%.0fs: %d plans tried, %ld searched completely, %ld won in %zu families, %.0fM nodes\n", now() - T0, min((int)next, (int)L.size()), full.load(), won.load(), fams.size(), tot / 1e6);
}
