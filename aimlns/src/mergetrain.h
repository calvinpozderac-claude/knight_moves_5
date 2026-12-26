// Training of the two networks that steer the merge beam (mergescore.h). mergelab uses it for training from files, and
// `boards` keeps training them while it searches: better networks meet other competitors, so this never quite ends.
#pragma once
#include "mergebeam.h"

struct TrainNet {  // MergeNet with its trainer (Adam)
  static const int NF = MergeNet::NF, D1 = MergeNet::D1, H1 = MergeNet::H1, H2 = MergeNet::H2, ROWS = MergeNet::ROWS;
  struct Part {
    vector<float> w, m, v, g;
    Part(size_t n, float spread, mt19937& r) : w(n), m(n), v(n), g(n) {
      normal_distribution<float> d(0, 1);
      for (auto& x : w) x = spread * d(r);
    }
  };
  mt19937 random{5};
  Part rows{(size_t)ROWS * D1, .01f, random}, b0{D1, .02f, random}, wa{D1 * H1, .1f, random}, wb{NF * H1, .15f, random},
      b1{H1, .05f, random}, w2{H1 * H2, .2f, random}, b2{H2, .05f, random}, w3{H2, .3f, random};
  vector<char> used = vector<char>(ROWS), mark = used;
  vector<int> touched;
  long steps = 0;
  float decay = 1e-2f;

  struct Layers {
    float a[D1], h1[H1], h2[H2];
    int row[65];
  };
  float forward(const MergeBeam::Row& x, const int* roles, Layers& l, bool squares = true) const {
    memcpy(l.a, b0.w.data(), sizeof l.a);
    if (squares) {
      for (int i = 0; i < 64; i++) l.row[i] = roles[i] + x.code[i];
      l.row[64] = MergeNet::knightRow(x.q, x.code);
      for (int r : l.row) {
        const float* w = &rows.w[(size_t)r * D1];
        for (int i = 0; i < D1; i++) l.a[i] += w[i];
      }
    }
    for (int i = 0; i < D1; i++) l.a[i] = max(0.f, l.a[i]);
    memcpy(l.h1, b1.w.data(), sizeof l.h1);
    for (int i = 0; i < NF; i++)
      for (int k = 0; k < H1; k++) l.h1[k] += x.f[i] * wb.w[i * H1 + k];
    for (int i = 0; i < D1; i++)
      for (int k = 0; k < H1; k++) l.h1[k] += l.a[i] * wa.w[i * H1 + k];
    for (int k = 0; k < H1; k++) l.h1[k] = max(0.f, l.h1[k]);
    memcpy(l.h2, b2.w.data(), sizeof l.h2);
    for (int i = 0; i < H1; i++)
      for (int k = 0; k < H2; k++) l.h2[k] += l.h1[i] * w2.w[i * H2 + k];
    float r = 0;
    for (int k = 0; k < H2; k++) {
      l.h2[k] = max(0.f, l.h2[k]);
      r += l.h2[k] * w3.w[k];
    }
    return r;
  }
  void backward(const MergeBeam::Row& x, const Layers& l, float d) {
    float g1[H1] = {}, ga[D1] = {};
    for (int k = 0; k < H2; k++) {
      if (l.h2[k] <= 0) continue;
      w3.g[k] += d * l.h2[k];
      const float z = d * w3.w[k];
      b2.g[k] += z;
      for (int i = 0; i < H1; i++) {
        w2.g[i * H2 + k] += z * l.h1[i];
        if (l.h1[i] > 0) g1[i] += z * w2.w[i * H2 + k];
      }
    }
    for (int i = 0; i < H1; i++) b1.g[i] += g1[i];
    for (int i = 0; i < NF; i++)
      for (int k = 0; k < H1; k++) wb.g[i * H1 + k] += x.f[i] * g1[k];
    for (int i = 0; i < D1; i++) {
      if (l.a[i] <= 0) continue;
      for (int k = 0; k < H1; k++) {
        wa.g[i * H1 + k] += l.a[i] * g1[k];
        ga[i] += g1[k] * wa.w[i * H1 + k];
      }
    }
    for (int i = 0; i < D1; i++) b0.g[i] += ga[i];
    for (int r : l.row) {
      if (!mark[r]) mark[r] = used[r] = 1, touched.push_back(r);
      float* g = &rows.g[(size_t)r * D1];
      for (int i = 0; i < D1; i++) g[i] += ga[i];
    }
  }
  void update(float rate, int n) {
    steps++;
    const float lr = rate * sqrt(1 - pow(.999, min(steps, 20000L))) / (1 - pow(.9, min(steps, 1000L)));
    auto step = [&](Part& p, size_t from, size_t to, float less) {
      for (size_t i = from; i < to; i++) {
        const float g = p.g[i] / n;
        p.m[i] = .9f * p.m[i] + .1f * g;
        p.v[i] = .999f * p.v[i] + .001f * g * g;
        p.w[i] -= lr * (p.m[i] / (sqrtf(p.v[i]) + 1e-8f) + less * p.w[i]);
        p.g[i] = 0;
      }
    };
    for (int r : touched) {
      step(rows, (size_t)r * D1, (size_t)(r + 1) * D1, decay);
      mark[r] = 0;
    }
    touched.clear();
    for (Part* p : {&b0, &wa, &wb, &b1, &w2, &b2, &w3}) step(*p, 0, p->w.size(), 3e-3f);
  }
  void copyFrom(const MergeNet& s) {
    memcpy(b0.w.data(), s.b0, sizeof s.b0);
    memcpy(wa.w.data(), s.wa, sizeof s.wa);
    memcpy(wb.w.data(), s.wb, sizeof s.wb);
    memcpy(b1.w.data(), s.b1, sizeof s.b1);
    memcpy(w2.w.data(), s.w2, sizeof s.w2);
    memcpy(b2.w.data(), s.b2, sizeof s.b2);
    memcpy(w3.w.data(), s.w3, sizeof s.w3);
    for (int r = 0; r < ROWS; r++) {
      const float* x = &s.rows[(size_t)r * D1];
      used[r] = any_of(x, x + D1, [](float y) { return y != 0; });
      if (used[r]) memcpy(&rows.w[(size_t)r * D1], x, sizeof(float) * D1);
    }
  }
  void copyTo(MergeNet& s) const {
    memcpy(s.b0, b0.w.data(), sizeof s.b0);
    memcpy(s.wa, wa.w.data(), sizeof s.wa);
    memcpy(s.wb, wb.w.data(), sizeof s.wb);
    memcpy(s.b1, b1.w.data(), sizeof s.b1);
    memcpy(s.w2, w2.w.data(), sizeof s.w2);
    memcpy(s.b2, b2.w.data(), sizeof s.b2);
    memcpy(s.w3, w3.w.data(), sizeof s.w3);
    for (int r = 0; r < ROWS; r++)
      for (int i = 0; i < D1; i++) s.rows[(size_t)r * D1 + i] = used[r] ? rows.w[(size_t)r * D1 + i] : 0;
  }
};

// One group: a good position (row 0) and its competitors. The loss is log(1 + rank / 100) with a smooth rank: every
// competitor counts by how clearly it is ahead. Returns the loss; adds the gradient to the network.
// x(k): row k with its numbers brought to one scale.
template <class Rows>
static double rankLoss(TrainNet& net, const Rows& x, int n, const int* roles, vector<TrainNet::Layers>& l) {
  float out[256], d[256];
  if (l.size() < 256) l.resize(256);
  for (int k = 0; k < n; k++) out[k] = net.forward(x(k), roles, l[k]);
  double rank = 0;
  d[0] = 0;
  for (int k = 1; k < n; k++) {
    const double z = 1 / (1 + exp((double)max(-30.f, min(30.f, out[0] - out[k]))));
    rank += x(k).weight * z;
    d[k] = x(k).weight * z * (1 - z);
    d[0] -= d[k];
  }
  for (int k = 0; k < n; k++)
    if (fabsf(d[k]) > 1e-6f) net.backward(x(k), l[k], d[k] / (100 + rank));
  return log(1 + rank / 100);
}

// Keeps both networks learning during a search. Groups go into a ring; every one is used about `repeats` times.
struct MergeTrainer {
  static const int ROWS = 34;  // most rows of a group: the good position, 32 competitors
  struct Group {
    MergeBeam::Row row[ROWS];
    int n, roles[64];
  };
  vector<Group> ring;
  size_t made = 0, steps = 0;
  int repeats = 6;
  float rate = 2.5e-4f;
  mutex mu;                 // guards ring and made
  MergeNet scale1, scale2;  // for their mean and scale, which stay as they are
  TrainNet net1, net2;
  double loss1 = 0, loss2 = 0;
  long count = 0;

  MergeTrainer(size_t groups, const MergeNet& first, const MergeNet& second)
      : ring(groups), scale1(first), scale2(second) {
    net1.copyFrom(first);
    net2.copyFrom(second);
  }
  void add(const MergeBeam::Follow& f, const int* roles) {
    lock_guard<mutex> g(mu);
    for (auto& x : f.groups) {
      Group& y = ring[made++ % ring.size()];
      y.n = min<int>(ROWS, x.size());
      memcpy(y.row, x.data(), y.n * sizeof x[0]);
      memcpy(y.roles, roles, sizeof y.roles);
    }
  }
  bool due() const { return made > 2000 && steps * 32 < made * repeats; }
  void step(u64& r) {  // one update of both networks with 32 groups, half of them from the latest quarter
    static const int BATCH = 32;
    vector<Group> x(BATCH);
    {
      lock_guard<mutex> g(mu);
      const size_t have = min(made, ring.size());
      for (int k = 0; k < BATCH; k++) {
        const size_t back = rng(r) % (k % 2 ? have : max<size_t>(1, have / 4));
        x[k] = ring[(made - 1 - back) % ring.size()];
      }
    }
    learn(net1, scale1, x, loss1);
    learn(net2, scale2, x, loss2);
    count += BATCH;
    steps++;
  }

 private:
  vector<TrainNet::Layers> layers;
  void learn(TrainNet& net, const MergeNet& s, const vector<Group>& x, double& loss) {
    MergeBeam::Row scaled[ROWS];
    for (auto& g : x) {
      for (int k = 0; k < g.n; k++) {
        scaled[k] = g.row[k];
        for (int i = 0; i < MergeNet::NF; i++)
          scaled[k].f[i] = max(-6.f, min(6.f, (scaled[k].f[i] - s.mean[i]) * s.scale[i]));
      }
      loss += rankLoss(net, [&](int k) -> const MergeBeam::Row& { return scaled[k]; }, g.n, g.roles, layers);
    }
    net.update(rate, x.size());
  }
};
