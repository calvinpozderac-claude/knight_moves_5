// openings: finds openings that bring the knight level with h8 in few jumps. Output: rows for `aimlns improve --openings`.
//
//   openings OUTFILE [beam 250000] [jumps 26] [lambda 25] [noise 6] [seed 1] [max depth 12] [keep within 70]
//
// h8 starts at 17 and can only come down together with a square at the same altitude. Good openings first raise f8 and
// g8 by waiting on their opposites c1 and b1, then climb to f8. The beam ranks positions by
//   minutes so far + 68 * dance visits left - lambda * (jumps still needed to climb level with h8),
// where the last term ignores visits and sinking. A row is kept if it is within `keep within` minutes of the best
// opening with the same number of jumps. The record tour uses one with 24 jumps, 110 minutes and 92 visits left.
#include "groups.h"

struct Pos {
  int8_t z[64];
  u64 b0, b1;
  int16_t T;
  int8_t pos;
  int par;
};
struct Back {
  int par;
  uint8_t w, q;
};
struct Child {
  float sc;
  int par;
  int8_t D;
  uint8_t q;
};
static int usefulVisits(u64 b0, u64 b1) {
  int u = 0;
  for (int k = 1; k < 32; k++) {
    int a = (b0 >> k & 1) + 2 * (b1 >> k & 1), b = (b0 >> (63 - k) & 1) + 2 * (b1 >> (63 - k) & 1);
    u += max(a, b);
  }
  return u;
}
// Jumps needed to reach a square at least as high as h8 if heights stayed as they are; if it cannot be reached, the
// jumps to the highest reachable square plus 3 per missing level.
static float climb(const Pos& s) {
  const int target = s.z[63];
  u64 le[64] = {};
  for (int q = 0; q < 63; q++)
    if ((s.b0 | s.b1) >> q & 1) le[min(63, max(0, s.z[q] + 20))] |= 1ULL << q;
  for (int a = 1; a < 64; a++) le[a] |= le[a - 1];
  auto upTo = [&](int a) { return le[min(63, max(0, a + 20))]; };
  u64 seen = 1ULL << s.pos, front = seen;
  int top = s.z[s.pos], topAt = 0;
  if (top >= target) return 0;
  for (int d = 1; d < 24 && front; d++) {
    u64 nf = 0;
    for (u64 t = front; t; t &= t - 1) {
      int p = __builtin_ctzll(t), A = s.z[p];
      nf |= (STEP1[p] & upTo(A + 2)) | (STEP2[p] & upTo(A + 1)) | (KNIGHT[p] & upTo(A));
    }
    nf &= ~seen;
    seen |= nf;
    for (u64 t = nf; t; t &= t - 1) {
      int p = __builtin_ctzll(t);
      if (s.z[p] >= target) return d;
      if (s.z[p] > top) {
        top = s.z[p];
        topAt = d;
      }
    }
    front = nf;
  }
  return topAt + 3.0f * (target - top);
}
// wait D levels, then jump to q (the caller has checked the jump)
static Pos after(const Pos& s, int D, int q) {
  Pos o = s;
  int P = s.pos, A = s.z[P], O = 63 - P, n = 0;
  for (int i = 0; i < 64; i++)
    if (s.z[i] == A && i != O) {
      o.z[i] -= D;
      n++;
    }
  if (s.z[O] != A) o.z[O] += D;
  useVisit(o.b0, o.b1, P);
  o.pos = q;
  o.T = s.T + n * D;
  return o;
}
int main(int c, char** a) {
  if (c < 2) {
    fprintf(stderr, "openings OUTFILE [beam] [jumps] [lambda] [noise] [seed] [max depth] [keep within]\n");
    return 1;
  }
  const size_t W = c > 2 ? atol(a[2]) : 250000;
  const int jumps = c > 3 ? atoi(a[3]) : 26;
  const float lambda = c > 4 ? atof(a[4]) : 25, noise = c > 5 ? atof(a[5]) : 6;
  const u64 seed = c > 6 ? atoll(a[6]) : 1;
  const int maxDepth = c > 7 ? atoi(a[7]) : 12;
  const float within = c > 8 ? atof(a[8]) : 70;
  const int threads = max(1u, thread::hardware_concurrency());
  initTables();
  State s0 = startState();
  Pos p0;
  memset(&p0, 0, sizeof p0);
  for (int i = 0; i < 64; i++) p0.z[i] = s0.z[i];
  p0.b0 = p0.b1 = ~0ULL;
  p0.par = -1;
  vector<Pos> cur{p0}, nx;
  vector<vector<Back>> hist(jumps + 1);
  ofstream out(a[1]);
  out << "# Openings that bring the knight level with h8 quickly, one per row, from src/openings.cpp\n";
  long rows = 0;
  for (int j = 1; j <= jumps; j++) {
    vector<vector<Child>> part(threads);
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, t] {
        u64 r = seed * 31 + j * 977 + t + 1;
        for (int i = 0; i < 5; i++) rng(r);
        for (size_t ci = t; ci < cur.size(); ci += threads) {
          const Pos& s = cur[ci];
          int P = s.pos, A = s.z[P], O = 63 - P, n = 0;
          for (int i = 0; i < 64; i++) n += s.z[i] == A && i != O;
          for (int q : neighbours[P]) {
            if (q == 63 || !((s.b0 | s.b1) >> q & 1)) continue;
            int k = jumpType[P][q] == 1 ? 2 : jumpType[P][q] == 2 ? 1 : 0;
            int ds[2], nd = 0;
            if (s.z[q] == A) {
              if (k) continue;
              ds[nd++] = 0;
            } else {
              for (int d : {A + k - s.z[q], A - k - s.z[q]})
                if (d >= 0 && (nd == 0 || k)) ds[nd++] = d;
            }
            for (int y = 0; y < nd; y++) {
              int D = ds[y];
              if (D > maxDepth || s.T + n * D > 400) continue;
              Pos o = after(s, D, q);
              if (o.z[O] > 40 || o.z[P] < -19) continue;
              float sc = o.T + 68.f * usefulVisits(o.b0, o.b1) - lambda * climb(o);
              if (noise > 0) sc += noise * ((rng(r) >> 40) / (float)(1 << 24));
              part[t].push_back({sc, (int)ci, (int8_t)D, (uint8_t)q});
            }
          }
        }
      });
    for (auto& x : th) x.join();
    vector<Child> v;
    for (auto& x : part) v.insert(v.end(), x.begin(), x.end());
    if (v.empty()) break;
    auto better = [](const Child& x, const Child& y) { return x.sc > y.sc; };
    size_t keep = min(v.size(), W * 3);
    nth_element(v.begin(), v.begin() + keep - 1, v.end(), better);
    v.resize(keep);
    sort(v.begin(), v.end(), better);
    nx.clear();
    unordered_set<u64> seen;
    unordered_map<u64, int> shape;
    for (auto& x : v) {
      if (nx.size() >= W) break;
      const Pos& s = cur[x.par];
      Pos o = after(s, x.D, x.q);
      o.par = x.par;
      u64 h = 0;
      for (int i = 0; i < 64; i++) h = (h ^ (u64)(o.z[i] + 100)) * 0x100000001B3ULL;
      h ^= ZP[o.pos];
      int& k = shape[h];
      if (k >= 6) continue;
      u64 full = (h ^ o.b0 * 0xC2B2AE3D27D4EB4FULL) + (o.b1 << 17 | o.b1 >> 47) * 0x165667B19E3779F9ULL;
      if (!seen.insert(full).second) continue;
      k++;
      hist[j].push_back({x.par, (uint8_t)(o.T - s.T), x.q});
      nx.push_back(o);
    }
    swap(cur, nx);
    // positions level with h8
    vector<pair<float, int>> ev;
    for (int i = 0; i < (int)cur.size(); i++)
      if (cur[i].z[cur[i].pos] == cur[i].z[63] && cur[i].T < 250)
        ev.push_back({cur[i].T - 68.f * (93 - usefulVisits(cur[i].b0, cur[i].b1)), i});
    sort(ev.rbegin(), ev.rend());
    set<string> kinds;
    for (auto& e : ev) {
      const Pos& x = cur[e.second];
      if (j < 20 || e.first < ev[0].first - within || kinds.size() >= 400) break;
      if (!kinds.insert(nm(x.pos) + to_string(x.T) + "/" + to_string(usefulVisits(x.b0, x.b1))).second) continue;
      vector<Move> m;
      for (int l = j, i = e.second; l > 0; l--) {
        m.push_back({hist[l][i].w, hist[l][i].q});
        i = hist[l][i].par;
      }
      reverse(m.begin(), m.end());
      out << movesText(m) << "\n";
      rows++;
    }
    printf("jump %d: %zu positions, %zu level with h8", j, cur.size(), ev.size());
    if (!ev.empty()) {
      const Pos& x = cur[ev[0].second];
      printf(", best %d minutes with %d dance visits left at %s", x.T, usefulVisits(x.b0, x.b1), nm(x.pos).c_str());
    }
    printf("\n");
    fflush(stdout);
  }
  printf("%ld openings written to %s\n", rows, a[1]);
}
