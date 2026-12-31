// What walklab2.cpp and plans/twosides.cpp need to teach the network of walk2.h: positions of a good walk next to their rivals in a narrow search, and the training step.
#pragma once
#include "boardvalue2.h"
#include "valuenet.h"

struct Rival { int32_t row[44]; int16_t n, more; float known, weight; };

struct Lab2 {
  static void board(const Sample& s, int16_t* z, int* visits, u64& out) {
    out = 0;
    for (int i = 0; i < 64; i++) {
      const int g = s.code[i] >> 2;
      z[i] = g == 0 ? s.offset : g == 1 ? 0 : g == 2 ? 1 : 5, visits[i] = s.code[i] & 3;
      if (g == 3 && i) out |= 1ULL << i;
    }
  }
  static Walk2::Pos begin(const Walk2& w, int exchanges) { Walk2::Pos s = w.s0; s.more = exchanges; return s; }
  static vector<Walk2::Pos> own(const Walk2& w) {
    vector<Walk2::Pos> r;
    for (int l = w.bestLevel, i = w.bestIndex; l >= 0 && i >= 0; l--) r.push_back(w.levels[l][i]), i = r.back().parent;
    reverse(r.begin(), r.end());
    return r;
  }
  static inline thread_local int lostFrom = 0, lostTo = 0;   // steps of the first move that translate() did not know
  // positions of a walk given as steps (levels to wait, next square); false if some part of it is not a move of walk2.h
  static bool translate(Walk2& w, const vector<pair<int, int>>& st, int p0, int exchanges, vector<Walk2::Pos>& path, u64 low = 0) {   // low: dance squares that start in the lower group, for open groups
    vector<int> a{p0}, wait;
    for (auto& x : st) wait.push_back(x.first), a.push_back(x.second);
    Walk2::Pos s = begin(w, exchanges);
    if (w.entryPrice) {
      bool there = false;
      for (auto& x : w.starts_(exchanges)) if (x.pos == p0 && !((x.y ^ low) & w.doubled)) { s = x, there = true; break; }
      if (!there) return false;
    }
    path.assign(1, s);
    w.acts.clear();
    int k = 0;
    bool waited = false;
    for (int level = 0; level < 60; level++) {
      int j = k;
      while (j < (int)st.size() && !(wait[j] > 0 && (j > k || !waited))) j++;
      if (j >= (int)st.size()) return true;
      u64 v0 = s.v0, v1 = s.v1;
      for (int i = k + 1; i <= j; i++) useVisit(v0, v1, a[i]);
      u64 x0 = v0, x1 = v1;
      useVisit(x0, x1, a[j + 1]);
      w.next.clear();
      w.expand(s, 0, level);
      int hit = -1;
      for (int i = 0; i < (int)w.next.size(); i++) {
        auto& n = w.next[i];
        if ((n.waited && n.pos == a[j] && n.v0 == v0 && n.v1 == v1 && wait[j] == 1) || (!n.waited && n.pos == a[j + 1] && n.v0 == x0 && n.v1 == x1 && w.acts[n.act].levels == wait[j]))
          if (hit < 0 || n.score > w.next[hit].score) hit = i;
      }
      if (hit < 0) { lostFrom = k, lostTo = j; return false; }
      s = w.next[hit], waited = s.waited, k = waited ? j : j + 1;
      path.push_back(s);
    }
    return false;
  }
  static bool same(const Walk2::Pos& a, const Walk2::Pos& b) {
    return a.v0 == b.v0 && a.v1 == b.v1 && a.y == b.y && a.pos == b.pos && a.offset == b.offset && a.more == b.more && a.waited == b.waited && a.mids == b.mids && a.stray == b.stray && a.strayAt == b.strayAt && a.extra == b.extra && a.fresh == b.fresh && a.lost == b.lost && a.did == b.did && a.late == b.late && a.up == b.up;
  }
  static Rival rival(const Walk2& w, const Walk2::Pos& s, float weight) {
    Rival x;
    memset(&x, 0, sizeof x);
    w.rows(s, [&](int r) { x.row[x.n++] = r; });
    x.known = (s.value + w.known(s) + (w.guide && w.guideAdds ? w.guideShare * (max(-2000.f, w.guide->total(s)) - s.value - w.known(s)) : 0) - (w.toll ? w.toll->at(w.nowLevel, s.v0 & ~w.H, s.v1 & ~w.H) : 0)) / 100, x.weight = weight, x.more = s.more;
    return x;
  }
  static int follow(Walk2& w, const vector<Walk2::Pos>& path, int width, u64& r, vector<vector<Rival>>* out) {
    const int perWaits = Walk2::alikeFor(width);
    vector<Walk2::Pos> cur{path[0]};
    if (w.entryPrice) cur = w.starts_(path[0].more);   // open groups: all starts compete
    w.acts.clear();
    int survived = 0;
    bool alive = true;
    for (size_t l = 0; l + 1 < path.size(); l++) {
      w.next.clear();
      for (int i = 0; i < (int)cur.size(); i++) w.expand(cur[i], i, l);
      auto& next = w.next;
      vector<pair<float, int>> order;
      int good = -1;
      for (int i = 0; i < (int)next.size(); i++) {
        order.push_back({-next[i].score, i});
        if (same(next[i], path[l + 1]) && (good < 0 || next[i].score > next[good].score)) good = i;
      }
      if (good < 0) return alive ? survived : survived;
      sort(order.begin(), order.end());
      if (out) {
        vector<Rival> g{rival(w, next[good], 0)};
        const int n = order.size(), a = min(n, 2 * width), b = min(n, 10 * width) - a, c = n - a - b;
        auto put = [&](int from, int size, int count) {
          for (int k = 0; k < count && size > 0; k++) {
            const auto& s = next[order[from + rng(r) % size].second];
            if (!same(s, path[l + 1])) g.push_back(rival(w, s, size / (float)count));
          }
        };
        put(0, a, 12), put(a, b, 8), put(a + b, c, 4);
        out->push_back(g);
      }
      vector<Walk2::Pos> kept;
      unordered_map<u64, int> groups;
      bool in = false;
      for (auto& o : order) {
        if ((int)kept.size() >= width) break;
        const auto& s = next[o.second];
        const u64 key = Walk2::groupKey(s);
        auto it = groups.find(key);
        if (it != groups.end()) {
          if (it->second >= perWaits) continue;
          bool twice = false;
          for (auto& k : kept) twice |= same(s, k);
          if (twice) continue;
        }
        groups[key]++;
        in |= same(s, path[l + 1]);
        kept.push_back(s);
      }
      alive &= in, survived += alive;
      if (!in) kept.push_back(next[good]);
      cur.swap(kept);
    }
    return alive ? 999 : survived;
  }
};

struct Trainer2 {
  static const int D1 = WalkNet2::D1, D2 = WalkNet2::D2;
  WalkNet2 net;
  float forward(const int32_t* row, int n, float* h1, float* h2) const {
    float a[D1], y = net.b3;
    memcpy(a, net.b1, sizeof a);
    for (int k = 0; k < n; k++) net.add(a, row[k]);
    for (int i = 0; i < D1; i++) h1[i] = max(0.f, a[i]);
    for (int j = 0; j < D2; j++) {
      float s = net.b2[j];
      for (int i = 0; i < D1; i++) s += net.w2[j][i] * h1[i];
      h2[j] = max(0.f, s), y += net.w3[j] * h2[j];
    }
    return y;
  }
  void learn(const int32_t* row, int n, const float* h1, const float* h2, float d) {
    float d1[D1] = {};
    gb += d;
    for (int j = 0; j < D2; j++) {
      if (h2[j] <= 0) continue;
      g3[j] += d * h2[j];
      const float z = d * net.w3[j];
      g2[j] += z;
      for (int i = 0; i < D1; i++) gw[j][i] += z * h1[i], d1[i] += z * net.w2[j][i];
    }
    for (int i = 0; i < D1; i++) { if (h1[i] <= 0) d1[i] = 0; g1[i] += d1[i]; }
    for (int k = 0; k < n; k++) {
      const int r = row[k];
      if (!mark[r]) mark[r] = 1, touched.push_back(r);
      for (int i = 0; i < D1; i++) ge[(size_t)r * D1 + i] += d1[i];
    }
  }
  void update(float rate) {
    steps++;
    const float lr = rate * sqrt(1 - pow(.999f, min(steps, 20000L))) / (1 - pow(.9f, min(steps, 1000L)));
    auto part = [&](float* w, float* g, float* m, float* v, int k, float decay) {
      for (int i = 0; i < k; i++) m[i] = .9f * m[i] + .1f * g[i], v[i] = .999f * v[i] + .001f * g[i] * g[i], w[i] -= lr * (m[i] / (sqrtf(v[i]) + 1e-8f) + decay * w[i]), g[i] = 0;
    };
    for (int r : touched) { const size_t o = (size_t)r * D1; part(&net.rows[o], &ge[o], &me[o], &ve[o], D1, .01f); mark[r] = 0; }
    touched.clear();
    part(net.b1, g1, m1, v1, D1, 0), part(&net.w2[0][0], &gw[0][0], &mw[0][0], &vw[0][0], D1 * D2, .01f), part(net.b2, g2, m2, v2, D2, 0), part(net.w3, g3, m3, v3, D2, .01f), part(&net.b3, &gb, &mb, &vb, 1, 0);
  }
 private:
  long steps = 0;
  vector<float> me = vector<float>(net.rows.size()), ve = me, ge = me;
  vector<char> mark = vector<char>(WalkNet2::ROWS);
  vector<int> touched;
  float m1[D1] = {}, v1[D1] = {}, m2[D2] = {}, v2[D2] = {}, m3[D2] = {}, v3[D2] = {}, mb = 0, vb = 0, mw[D2][D1] = {}, vw[D2][D1] = {}, gw[D2][D1] = {}, g1[D1] = {}, g2[D2] = {}, g3[D2] = {}, gb = 0;
};
