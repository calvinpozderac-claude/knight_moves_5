// climbs: openings of many different kinds. Like src/openings.cpp, but the beam keeps room for every plan, a plan being
// the set of squares on which the knight has waited two or more levels so far (their opposites are the raised squares).
//
//   climbs OUTFILE [beam 400000] [jumps 32] [per plan 400] [lambda 25] [noise 6] [seed 1] [most minutes 420] [min visits 84] [threads 16] [few] [per level of depth 0] [longest open wait 0]
//
// Output: per plan and jump count the best few openings that end level with h8, best plans first.
#include "../src/groups.h"

struct Pos {
  int8_t z[64];
  u64 b0, b1, plan;
  int16_t T;
  int8_t pos;
  int8_t lv[64];  // levels waited so far, per square
  int par;
};
struct Back { int par; uint16_t w; uint8_t q; };
struct Child { float sc; int par; int8_t D; uint8_t q; u64 plan; };
static int usefulVisits(u64 b0, u64 b1) {
  int u = 0;
  for (int k = 1; k < 32; k++) {
    int a = (b0 >> k & 1) + 2 * (b1 >> k & 1), b = (b0 >> (63 - k) & 1) + 2 * (b1 >> (63 - k) & 1);
    u += max(a, b);
  }
  return u;
}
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
      if (s.z[p] > top) top = s.z[p], topAt = d;
    }
    front = nf;
  }
  return topAt + 3.0f * (target - top);
}
static Pos after(const Pos& s, int D, int q) {
  Pos o = s;
  int P = s.pos, A = s.z[P], O = 63 - P, n = 0;
  for (int i = 0; i < 64; i++)
    if (s.z[i] == A && i != O) o.z[i] -= D, n++;
  if (s.z[O] != A) o.z[O] += D;
  o.lv[P] = min(100, o.lv[P] + D);
  if (o.lv[P] >= 2) o.plan |= 1ULL << P;
  useVisit(o.b0, o.b1, P);
  o.pos = q;
  o.T = s.T + n * D;
  return o;
}
static string planText(u64 plan) {
  string r;
  for (u64 t = plan; t; t &= t - 1) r += (r.empty() ? "" : " ") + nm(__builtin_ctzll(t));
  return r;
}
int main(int c, char** a) {
  if (c < 2) return fprintf(stderr, "climbs OUTFILE [beam] [jumps] [per plan] [lambda] [noise] [seed] [most minutes] [min visits] [threads]\n"), 1;
  const size_t W = c > 2 ? atol(a[2]) : 400000;
  const int jumps = c > 3 ? atoi(a[3]) : 32, perPlan = c > 4 ? atoi(a[4]) : 400;
  const float lambda = c > 5 ? atof(a[5]) : 25, noise = c > 6 ? atof(a[6]) : 6;
  const u64 seed = c > 7 ? atoll(a[7]) : 1;
  const int mostT = c > 8 ? atoi(a[8]) : 420, minVisits = c > 9 ? atoi(a[9]) : 84, threads = c > 10 ? atoi(a[10]) : 16;
  const float deep = c > 12 ? atof(a[12]) : 0;  // reward for every level of the lowest point below 0
  const int open = c > 13 ? atoi(a[13]) : 0;    // longest wait before a jump inside the sinking group
  // squares whose opposite may not be raised much, for example "c1 b4": at most 4 levels of waiting there
  u64 few = 0;
  for (string t = c > 11 ? a[11] : ""; t.size() >= 2; t = t.size() > 3 ? t.substr(3) : "") few |= 1ULL << ((t[1] - '1') * 8 + t[0] - 'a');
  // LIMITS in the environment: most visits of single squares, and a set of dance squares (hex) that may not be used unless named, for example
  // LIMITS=dance=3f3f3f0f0f030300,f8=1,a1=2
  int limit[64];
  fill(limit, limit + 64, 3);
  if (const char* e = getenv("LIMITS")) {
    stringstream ss(e);
    for (string x; getline(ss, x, ',');) {
      const string v = x.substr(x.find('=') + 1);
      if (x.compare(0, 6, "dance=") == 0) { for (u64 t = strtoull(v.c_str(), nullptr, 16); t; t &= t - 1) limit[__builtin_ctzll(t)] = 0; }
      else limit[(x[1] - '1') * 8 + x[0] - 'a'] = stoi(v);
    }
  }
  initTables();
  State s0 = startState();
  Pos p0;
  memset(&p0, 0, sizeof p0);
  for (int i = 0; i < 64; i++) p0.z[i] = s0.z[i];
  p0.b0 = p0.b1 = ~0ULL;
  p0.par = -1;
  vector<Pos> cur{p0}, nx;
  vector<vector<Back>> hist(jumps + 1);
  struct Found { float v; int jumps, T, visits, at, low; vector<Move> m; };
  map<u64, vector<Found>> found;
  for (int j = 1; j <= jumps; j++) {
    vector<vector<Child>> part(threads);
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, t] {
        u64 r = seed * 31 + j * 977 + t + 1;
        for (int i = 0; i < 5; i++) rng(r);
        for (size_t ci = t; ci < cur.size(); ci += threads) {
          const Pos& s = cur[ci];
          if (s.z[s.pos] >= s.z[63]) continue;  // has arrived: the climb ends here
          int P = s.pos, A = s.z[P], O = 63 - P, n = 0;
          for (int i = 0; i < 64; i++) n += s.z[i] == A && i != O;
          for (int q : neighbours[P]) {
            if (q == 63 || !((s.b0 | s.b1) >> q & 1)) continue;
            if (limit[q] < 3 && 3 - (int)(s.b0 >> q & 1) - 2 * (int)(s.b1 >> q & 1) >= limit[q]) continue;
            int k = jumpType[P][q] == 1 ? 2 : jumpType[P][q] == 2 ? 1 : 0, ds[20], nd = 0;
            if (s.z[q] == A) {
              if (k) continue;
              for (int d = 0; d <= open; d++) ds[nd++] = d;  // a wait before a jump inside the sinking group: a later jump fixes its length
            } else
              for (int d : {A + k - s.z[q], A - k - s.z[q]})
                if (d >= 0 && (nd == 0 || k)) ds[nd++] = d;
            for (int y = 0; y < nd; y++) {
              int D = ds[y];
              if (D > 14 || s.T + n * D > mostT) continue;
              if ((few >> P & 1) && s.lv[P] + D > 4) continue;
              Pos o = after(s, D, q);
              if (o.z[O] > 40 || o.z[P] < -19) continue;
              const int useful = usefulVisits(o.b0, o.b1);
              if (useful < minVisits) continue;
              float sc = o.T + 68.f * useful - lambda * climb(o);
              if (deep > 0) sc -= deep * *min_element(o.z, o.z + 64);
              if (noise > 0) sc += noise * ((rng(r) >> 40) / (float)(1 << 24));
              part[t].push_back({sc, (int)ci, (int8_t)D, (uint8_t)q, o.plan});
            }
          }
        }
      });
    for (auto& x : th) x.join();
    vector<Child> v;
    for (auto& x : part) v.insert(v.end(), x.begin(), x.end());
    if (v.empty()) break;
    sort(v.begin(), v.end(), [](const Child& x, const Child& y) { return x.sc > y.sc; });
    nx.clear();
    hist[j].clear();
    unordered_set<u64> seen;
    unordered_map<u64, int> shape, plans;
    for (auto& x : v) {
      if (nx.size() >= W) break;
      int& np = plans[x.plan];
      if (np >= perPlan) continue;
      const Pos& s = cur[x.par];
      Pos o = after(s, x.D, x.q);
      o.par = x.par;
      u64 h = 0;
      for (int i = 0; i < 64; i++) h = (h ^ (u64)(o.z[i] + 100)) * 0x100000001B3ULL;
      h ^= ZP[o.pos];
      int& k = shape[h];
      if (k >= 4) continue;
      u64 full = (h ^ o.b0 * 0xC2B2AE3D27D4EB4FULL) + (o.b1 << 17 | o.b1 >> 47) * 0x165667B19E3779F9ULL;
      if (!seen.insert(full).second) continue;
      k++, np++;
      hist[j].push_back({x.par, (uint16_t)(o.T - s.T), x.q});
      nx.push_back(o);
    }
    swap(cur, nx);
    int level = 0;
    for (int i = 0; i < (int)cur.size(); i++) {
      const Pos& x = cur[i];
      if (x.z[x.pos] != x.z[63]) continue;
      level++;
      const int useful = usefulVisits(x.b0, x.b1);
      Found f{x.T - 68.f * (93 - useful) - (deep > 0 ? 19.5f : 12.f) * j - deep * *min_element(x.z, x.z + 64), j, x.T, useful, x.pos, *min_element(x.z, x.z + 64), {}};
      auto& list = found[x.plan];
      if (list.size() >= 12 && list.back().v >= f.v) continue;
      for (int l = j, y = i; l > 0; l--) f.m.push_back({hist[l][y].w, hist[l][y].q}), y = hist[l][y].par;
      reverse(f.m.begin(), f.m.end());
      list.push_back(f);
      sort(list.begin(), list.end(), [](const Found& p, const Found& q) { return p.v > q.v; });
      if (list.size() > 12) list.pop_back();
    }
    printf("jump %d: %zu positions, %zu plans, %d level with h8, %zu plans have arrived\n", j, cur.size(), plans.size(), level, found.size());
    fflush(stdout);
  }
  vector<pair<float, u64>> order;
  for (auto& f : found) order.push_back({-f.second[0].v, f.first});
  sort(order.begin(), order.end());
  ofstream out(a[1]);
  int n = 0;
  for (auto& [v, plan] : order) {
    const auto& b = found[plan][0];
    if (n < 60)
      printf("%3d  value %6.0f  jumps %d  minutes %3d  visits %d  at %s  lowest %3d  waits on %s\n", n, b.v, b.jumps, b.T, b.visits, nm(b.at).c_str(), b.low, planText(plan).c_str());
    out << "# plan " << n << " value " << (int)b.v << " waits on " << planText(plan) << "\n";
    for (auto& f : found[plan]) out << movesText(f.m) << "\n";
    n++;
  }
  printf("%zu plans written to %s\n", order.size(), a[1]);
}
