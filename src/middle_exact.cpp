// Exhaustive best completion of a tour: keep its first `cut` moves, optionally keep the squares of its last
// `L` moves, and search everything in between (pinned moves, at most 3 visits per point) with a memo over
// exact positions. Reports the true best total for that restriction, or BUDGET if the memo fills up or time runs out.
// usage: middle_exact tour.txt cut L log2_slots max_seconds
#include "eng.h"
#include <chrono>
#include <cstdint>
struct Slot { uint64_t k; int32_t v; };
static Slot* tab; static uint64_t MASK, cnt = 0, CAP; static double maxsec;
static chrono::steady_clock::time_point t0;
static vector<int> suf; static int L, startSq; static int need[64];
static double secs() { return chrono::duration<double>(chrono::steady_clock::now() - t0).count(); }
static inline uint64_t keyOf(const S& s, int idx) {
  uint64_t h = hashS(s, true) ^ ((uint64_t)(idx + 2) * 0x9E3779B97F4A7C15ULL);
  h ^= h >> 29; h *= 0xBF58476D1CE4E5B9ULL; h ^= h >> 32;
  return h ? h : 1;
}
static Slot* find(uint64_t k) {
  uint64_t i = k & MASK;
  while (tab[i].k && tab[i].k != k) i = (i + 1) & MASK;
  return &tab[i];
}
static vector<pair<int, int>> mvs[256];
// best minutes still to come, -1 if h8 can't be reached. idx<0: middle; idx>=0: next square is suf[idx]
static int solve(const S& s, int idx, int depth) {
  uint64_t k = keyOf(s, idx);
  Slot* e = find(k);
  if (e->k) return e->v;
  auto& mv = mvs[depth];
  int best = -1;
  if (idx >= 0) {
    pinned_moves(s, 3, true, mv);
    for (auto [d, q] : mv) if (q == suf[idx]) {
      S n = s; int w = apply_move(n, d, q);
      int f = idx + 1 == L ? 0 : solve(n, idx + 1, depth + 1);
      if (f >= 0 && w + f > best) best = w + f;
    }
  } else {
    pinned_moves(s, 3, L == 0, mv);
    for (auto [d, q] : mv) {
      if (q != H8 && s.vis[q] + need[q] >= 3) continue;
      S n = s; int w = apply_move(n, d, q);
      int f = q == H8 ? 0 : solve(n, -1, depth + 1);
      if (f >= 0 && w + f > best) best = w + f;
    }
    if (L && s.pos == startSq) { int f = solve(s, 0, depth + 1); if (f > best) best = f; }
  }
  if (++cnt > CAP || ((cnt & 0xFFFFF) == 0 && secs() > maxsec)) throw 1;
  e = find(k); e->k = k; e->v = best;
  return best;
}
int main(int ac, char** av) {
  init_board();
  ifstream in(av[1]); string txt((istreambuf_iterator<char>(in)), {});
  vector<pair<int, int>> tour;
  for (size_t p = 0; (p = txt.find('(', p)) != string::npos; p++) {
    int w; char a, b; if (sscanf(txt.c_str() + p, "(%d, %c%c)", &w, &a, &b) == 3) tour.push_back({w, a - 'a' + 8 * (b - '1')});
  }
  int cut = atoi(av[2]); L = atoi(av[3]); int lg = atoi(av[4]); maxsec = atof(av[5]);
  S s = start_state();
  int total = 0, atCut = 0;
  for (int i = 0; i < (int)tour.size(); i++) {
    if (i == cut) atCut = s.T;
    int n = group_n(s, s.pos), w = tour[i].first;
    if (w % max(n, 1)) { printf("non-integer sink at move %d\n", i); return 2; }
    S c = s; apply_move(c, w ? w / n : 0, tour[i].second); s = c; total = s.T;
  }
  if (cut == (int)tour.size()) atCut = s.T;
  int nM = tour.size();
  if (cut > nM - L) { printf("cut overlaps ending\n"); return 2; }
  for (int i = nM - L; i < nM; i++) { int q = tour[i].second; suf.push_back(q); if (q != H8) need[q]++; }
  S c = start_state();
  for (int i = 0; i < cut; i++) { int n = group_n(c, c.pos), w = tour[i].first; apply_move(c, w ? w / n : 0, tour[i].second); }
  startSq = L ? tour[nM - L - 1].second : -1;
  uint64_t SZ = 1ULL << lg; MASK = SZ - 1; CAP = SZ * 7 / 10;
  tab = (Slot*)calloc(SZ, sizeof(Slot));
  t0 = chrono::steady_clock::now();
  int f;
  try { f = solve(c, -1, 0); }
  catch (int) { printf("cut=%d L=%d middle=%d BUDGET states=%.1fM secs=%.0f tour=%d\n", cut, L, nM - L - cut, cnt / 1e6, secs(), total); return 1; }
  printf("cut=%d L=%d middle=%d DONE states=%.2fM secs=%.1f best=%d tour=%d%s\n", cut, L, nM - L - cut, cnt / 1e6, secs(), f < 0 ? -1 : c.T + f, total, f >= 0 && c.T + f > total ? " IMPROVED" : "");
  if (f >= 0 && c.T + f > total) {
    string o; S x = c; int idx = -1;
    for (int i = 0; i < cut; i++) o += "(" + to_string(tour[i].first) + ", " + nm(tour[i].second) + "), ";
    int rem = f;
    while (rem > 0 || x.pos != H8) {
      vector<pair<int, int>> mv; pinned_moves(x, 3, idx >= 0 || L == 0, mv);
      if (idx < 0 && L && x.pos == startSq) { Slot* e = find(keyOf(x, 0)); if (e->k && e->v == rem) { idx = 0; continue; } }
      bool ok = false;
      for (auto [d, q] : mv) {
        if (idx >= 0 && q != suf[idx]) continue;
        if (idx < 0 && q != H8 && x.vis[q] + need[q] >= 3) continue;
        S n = x; int w = apply_move(n, d, q);
        int ni = idx >= 0 ? idx + 1 : -1;
        int fu = (q == H8 || ni == L) ? 0 : find(keyOf(n, ni))->v;
        if (fu >= 0 && w + fu == rem) { o += "(" + to_string(w) + ", " + nm(q) + "), "; x = n; idx = ni; rem = fu; ok = true; break; }
      }
      if (!ok) { o += "RECONSTRUCT_FAILED"; break; }
      if (x.pos == H8) break;
    }
    printf("TOUR %d\n%s\n", c.T + f, o.c_str());
  }
}
