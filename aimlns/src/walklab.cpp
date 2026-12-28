// walklab: trains the network that ranks positions of the walk (data/walknet.bin).
//
//   walklab gen BOARDS OUT --seconds 300 [--net data/walknet.bin] [--width 30] [--threads N] [--seed S]
//   walklab train FILES.. --out NET [--epochs 12]
//   walklab rank BOARDS OUT --seconds 300 --net NET [--width 1000] [--min .8]
//   walklab tune FILES.. --net NET --out NEW [--epochs 6]
//   walklab test BOARDS [--net NET] [--boards 150] [--min -.5]
//
// BOARDS is a samples2.bin of a `boards` run. There are two ways to train:
//   gen + train: `gen` picks random positions of the beam and searches on from each with a narrow beam; the label is
//   what
//     that brings. This gives a first network from nothing (four rounds of 2 to 3 million positions).
//   rank + tune: `rank` finds the best walk of a board with a wide search and stores, for every position of it, how it
//     compares with its rivals in a narrow search. `tune` improves a network so that the good positions stay ahead.
//     This is what made width 25 good enough (three rounds of 100,000 to 200,000 positions).
// `test` compares widths and scores: how far they stay below the best walk known for each board.
#include "boardvalue.h"
#include "valuenet.h"

struct Position {
  int32_t row[44];
  int16_t n, unused;
  float y;  // minutes still to come / 100
};
struct Rival {  // a position of the best walk, or one of its competitors in the beam
  int32_t row[44];
  int16_t n, unused;
  float known, weight;  // minutes / 100 that the score adds to the network; how many positions it stands for
};
struct Task {
  Sample s;
  int family;
};

struct Lab {
  static bool setup(Walk& w, const Families& F, const Task& t) {
    int16_t z[64];
    int visits[64];
    u64 out = 0;
    for (int i = 0; i < 64; i++) {
      int g = t.s.code[i] >> 2;
      z[i] = g == 0 ? t.s.offset : g == 1 ? 0 : g == 2 ? 1 : 5;
      visits[i] = t.s.code[i] & 3;
      if (g == 3 && i) out |= 1ULL << i;
    }
    const auto& f = F.list[t.family];
    const Families::Family::Pass* way = nullptr;
    if (f.breaks && !waysToPass(F, z, visits, t.s.offset, 0, 0, f, &way, 1)) return false;
    return w.setup(F, t.family, z, t.s.offset, 0, t.s.pos, visits, out, 900, way);
  }
  static void positions(Walk& w, int wide, int narrow, u64 seed, vector<Position>& result) {
    vector<Walk::Pos> found;
    w.sink = &found;
    w.sinkCount = 3;
    w.weights.noise = 20;
    w.run(wide, seed);
    w.sink = nullptr;
    w.weights.noise = 3;
    if (found.size() > 60) found.resize(60);
    for (auto s : found) {
      Position x;
      memset(&x, 0, sizeof x);
      const u64 gone = s.gone >= 0 ? 1ULL << s.gone : 0;
      for (u64 t = w.enter & ~gone; t; t &= t - 1) x.row[x.n++] = w.rowOf(s, __builtin_ctzll(t));
      x.row[x.n++] = WalkNet::place(s.pos, s.offset, s.swapped, s.waited);
      if (s.stray) x.row[x.n++] = WalkNet::stray(s.strayAt, s.stray);
      s.parent = -1;
      s.act = 0;
      double best = w.search({s}, narrow, 1);
      double y = best < -1e8 ? -900 : best + w.loss + w.fixedLoss - s.value - w.known(s);
      x.y = max(-900.0, y) / 100;
      result.push_back(x);
    }
  }

  static vector<Walk::Pos> bestWalk(const Walk& w) {  // its positions after every wait
    vector<Walk::Pos> r;
    for (int l = w.bestLevel, i = w.bestIndex; l >= 0 && i >= 0; l--) {
      r.push_back(w.levels[l][i]);
      i = r.back().parent;
    }
    reverse(r.begin(), r.end());
    return r;
  }
  static bool same(const Walk::Pos& a, const Walk::Pos& b) {
    return a.v0 == b.v0 && a.v1 == b.v1 && a.w0 == b.w0 && a.w1 == b.w1 && a.pos == b.pos && a.offset == b.offset &&
           a.swapped == b.swapped && a.waited == b.waited && a.gone == b.gone && a.kind == b.kind && a.stray == b.stray && a.strayAt == b.strayAt;
  }
  static Rival rival(const Walk& w, const Walk::Pos& s, float weight) {
    Rival x;
    memset(&x, 0, sizeof x);
    const u64 gone = s.gone >= 0 ? 1ULL << s.gone : 0;
    for (u64 t = w.enter & ~gone; t; t &= t - 1) x.row[x.n++] = w.rowOf(s, __builtin_ctzll(t));
    x.row[x.n++] = WalkNet::place(s.pos, s.offset, s.swapped, s.waited);
    if (s.stray) x.row[x.n++] = WalkNet::stray(s.strayAt, s.stray);
    x.known = (s.value + w.known(s)) / 100;
    x.weight = weight;
    return x;
  }
  // A narrow search along a known good walk: at every level the good position (first) and a sample of its rivals.
  // Returns how many levels the walk would have survived without help.
  static int follow(Walk& w, const vector<Walk::Pos>& path, int width, u64& r, vector<vector<Rival>>* out) {
    const int perWaits = width < 100 ? 2 : width < 400 ? 3 : 5;
    vector<Walk::Pos> cur{path[0]};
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
      if (good < 0) break;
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
      vector<Walk::Pos> kept;
      map<tuple<u64, u64, int>, int> sameWaits;
      bool in = false;
      for (auto& o : order) {
        if ((int)kept.size() >= width) break;
        const auto& s = next[o.second];
        bool twice = false;
        for (auto& k : kept) twice |= same(s, k);
        if (twice || sameWaits[{s.w0, s.w1, s.offset + 4 * s.swapped + 8 * (s.gone + 1) + 1024 * s.stray}]++ >= perWaits) continue;
        in |= same(s, path[l + 1]);
        kept.push_back(s);
      }
      alive &= in;
      survived += alive;
      if (!in) kept.push_back(next[good]);
      cur.swap(kept);
    }
    return alive ? 999 : survived;
  }
};

struct WalkTrainer {
  static const int D1 = WalkNet::D1, D2 = WalkNet::D2;
  WalkNet net;
  vector<char> used = vector<char>(WalkNet::ROWS);

  WalkTrainer() {
    mt19937 r(5);
    normal_distribution<float> g(0, 1);
    for (auto& x : net.rows) x = g(r) * .02f;
    fill(net.b1, net.b1 + D1, .1f);
    fill(net.b2, net.b2 + D2, .1f);
    for (int j = 0; j < D2; j++) {
      net.w3[j] = g(r) * .25f;
      for (int i = 0; i < D1; i++) net.w2[j][i] = g(r) * .18f;
    }
  }
  float forward(const Position& x, float* h1, float* h2) const { return forward(x.row, x.n, h1, h2); }
  float forward(const int32_t* row, int n, float* h1, float* h2) const {
    float a[D1], y = net.b3;
    memcpy(a, net.b1, sizeof a);
    for (int k = 0; k < n; k++) net.add(a, row[k]);
    for (int i = 0; i < D1; i++) h1[i] = max(0.f, a[i]);
    for (int j = 0; j < D2; j++) {
      float s = net.b2[j];
      for (int i = 0; i < D1; i++) s += net.w2[j][i] * h1[i];
      h2[j] = max(0.f, s);
      y += net.w3[j] * h2[j];
    }
    return y;
  }
  double batch(const Position* const* x, int n, float rate) {
    float h1[D1], h2[D2];
    double sum = 0;
    for (int q = 0; q < n; q++) {
      const float d = forward(*x[q], h1, h2) - x[q]->y;
      sum += d * d;
      learn(x[q]->row, x[q]->n, h1, h2, max(-1.5f, min(1.5f, d)) / n);
    }
    update(rate);
    return sum;
  }
  // d: how the loss changes with the output of the network
  void learn(const int32_t* row, int n, const float* h1, const float* h2, float d) {
    float d1[D1] = {};
    gb += d;
    for (int j = 0; j < D2; j++) {
      if (h2[j] <= 0) continue;
      g3[j] += d * h2[j];
      const float z = d * net.w3[j];
      g2[j] += z;
      for (int i = 0; i < D1; i++) {
        gw[j][i] += z * h1[i];
        d1[i] += z * net.w2[j][i];
      }
    }
    for (int i = 0; i < D1; i++) {
      if (h1[i] <= 0) d1[i] = 0;
      g1[i] += d1[i];
    }
    for (int k = 0; k < n; k++) {
      const int r = row[k];
      if (!mark[r]) {
        mark[r] = used[r] = 1;
        touched.push_back(r);
      }
      for (int i = 0; i < D1; i++) ge[(size_t)r * D1 + i] += d1[i];
    }
  }
  void update(float rate) {
    steps++;
    const float lr = rate * sqrt(1 - pow(.999f, min(steps, 20000L))) / (1 - pow(.9f, min(steps, 1000L)));
    auto part = [&](float* w, float* g, float* m, float* v, int k, float decay) {
      for (int i = 0; i < k; i++) {
        m[i] = .9f * m[i] + .1f * g[i];
        v[i] = .999f * v[i] + .001f * g[i] * g[i];
        w[i] -= lr * (m[i] / (sqrtf(v[i]) + 1e-8f) + decay * w[i]);
        g[i] = 0;
      }
    };
    for (int r : touched) {
      const size_t o = (size_t)r * D1;
      part(&net.rows[o], &ge[o], &me[o], &ve[o], D1, .01f);
      mark[r] = 0;
    }
    touched.clear();
    part(net.b1, g1, m1, v1, D1, 0);
    part(&net.w2[0][0], &gw[0][0], &mw[0][0], &vw[0][0], D1 * D2, .01f);
    part(net.b2, g2, m2, v2, D2, 0);
    part(net.w3, g3, m3, v3, D2, .01f);
    part(&net.b3, &gb, &mb, &vb, 1, 0);
  }

 private:
  long steps = 0;
  vector<float> me = vector<float>(net.rows.size()), ve = me, ge = me;
  vector<char> mark = vector<char>(WalkNet::ROWS);
  vector<int> touched;
  float m1[D1] = {}, v1[D1] = {}, m2[D2] = {}, v2[D2] = {}, m3[D2] = {}, v3[D2] = {}, mb = 0, vb = 0;
  float mw[D2][D1] = {}, vw[D2][D1] = {}, gw[D2][D1] = {}, g1[D1] = {}, g2[D2] = {}, g3[D2] = {}, gb = 0;
};

template <class T>
static vector<T> readAll(const string& fn) {
  vector<T> r;
  ifstream f(fn, ios::binary);
  for (T x; f.read((char*)&x, sizeof x);) r.push_back(x);
  return r;
}

int main(int argc, char** argv) {
  map<string, string> o;
  vector<string> files;
  for (int i = 1; i < argc; i++) {
    string a = argv[i];
    if (a.compare(0, 2, "--") || i + 1 >= argc)
      files.push_back(a);
    else
      o[a.substr(2)] = argv[++i];
  }
  auto num = [&](const string& k, double d) { return o.count(k) ? stod(o[k]) : d; };
  auto text = [&](const string& k, const string& d) { return o.count(k) ? o[k] : d; };
  if (files.size() < 2) {
    cerr << "usage: walklab gen|train|test ... (see src/walklab.cpp)\n";
    return 1;
  }
  const string mode = files[0];
  initTables();
  initDance();
  Families F;
  F.build();
  const int threads = num("threads", thread::hardware_concurrency());
  const u64 seed = num("seed", 1);

  if (mode == "train") {
    vector<Position> x;
    for (size_t i = 1; i < files.size(); i++) {
      auto y = readAll<Position>(files[i]);
      x.insert(x.end(), y.begin(), y.end());
    }
    const size_t nt = min<size_t>(20000, x.size() / 10);
    vector<const Position*> p;
    for (size_t i = 0; i + nt < x.size(); i++) p.push_back(&x[i]);
    auto t = make_unique<WalkTrainer>();
    mt19937_64 r(3);
    const int epochs = num("epochs", 12);
    for (int e = 0; e < epochs; e++) {
      shuffle(p.begin(), p.end(), r);
      double a = 0, b = 0;
      const float rate = 1.5e-3f * (e < epochs * .5 ? 1 : e < epochs * .8 ? .35f : .1f);
      for (size_t i = 0; i + 64 <= p.size(); i += 64) a += t->batch(&p[i], 64, rate);
      for (size_t i = x.size() - nt; i < x.size(); i++) {
        float h1[WalkNet::D1], h2[WalkNet::D2], d = t->forward(x[i], h1, h2) - x[i].y;
        b += d * d;
      }
      printf("epoch %d: error %.1f minutes, on new positions %.1f\n", e + 1, 100 * sqrt(a / p.size()),
             100 * sqrt(b / nt));
      fflush(stdout);
      t->net.save(o.count("out") ? o["out"] : "walknet.bin", t->used);
    }
    return 0;
  }

  if (mode == "tune") {  // starts from --net and makes the best walks survive in narrow searches
    vector<Rival> x;
    vector<pair<size_t, int>> groups;
    for (size_t i = 1; i < files.size(); i++) {
      ifstream f(files[i], ios::binary);
      for (int32_t n; f.read((char*)&n, sizeof n);) {
        groups.push_back({x.size(), n});
        x.resize(x.size() + n);
        f.read((char*)&x[x.size() - n], n * sizeof(Rival));
      }
    }
    auto t = make_unique<WalkTrainer>();
    if (!t->net.load(text("net", "data/walknet.bin"))) return 1;
    for (int r = 0; r < WalkNet::ROWS; r++)
      for (int i = 0; i < WalkNet::D1; i++) t->used[r] |= t->net.rows[(size_t)r * WalkNet::D1 + i] != 0;
    const size_t nt = min<size_t>(10000, groups.size() / 10), n = groups.size() - nt;
    const float soft = num("soft", 10) / 100, enough = num("enough", 5);
    mt19937_64 r(3);
    const int epochs = num("epochs", 6);
    vector<array<float, WalkNet::D1>> h1(64);
    vector<array<float, WalkNet::D2>> h2(64);
    auto rank = [&](size_t from, size_t to) {  // of the good positions: geometric mean and share below 25
      double sum = 0, low = 0;
      for (size_t i = from; i < to; i++) {
        const Rival* g = &x[groups[i].first];
        const float good = g[0].known + t->forward(g[0].row, g[0].n, h1[0].data(), h2[0].data());
        double k = 1;
        for (int j = 1; j < groups[i].second; j++)
          if (g[j].known + t->forward(g[j].row, g[j].n, h1[0].data(), h2[0].data()) > good) k += g[j].weight;
        sum += log(k);
        low += k <= 25;
      }
      return make_pair(exp(sum / (to - from)), 100 * low / (to - from));
    };
    auto p0 = rank(n, groups.size());
    printf("%zu good positions; before: rank %.2f, %.1f%% up to 25\n", groups.size(), p0.first, p0.second);
    for (int e = 0; e < epochs; e++) {
      shuffle(groups.begin(), groups.begin() + n, r);
      const float rate = num("rate", 4e-4) * (e < epochs * .5 ? 1 : e < epochs * .8 ? .3f : .1f);
      double loss = 0;
      for (size_t i = 0; i < n; i++) {
        const Rival* g = &x[groups[i].first];
        const int m = min(64, groups[i].second);
        float out[64];
        double d[64] = {}, k = 0;
        for (int j = 0; j < m; j++) out[j] = g[j].known + t->forward(g[j].row, g[j].n, h1[j].data(), h2[j].data());
        for (int j = 1; j < m; j++) {
          const double z = 1 / (1 + exp((double)max(-30.f, min(30.f, (out[0] - out[j]) / soft))));
          k += g[j].weight * z;
          d[j] = g[j].weight * z * (1 - z) / soft;
          d[0] -= d[j];
        }
        loss += log(1 + k / enough);
        for (int j = 0; j < m; j++)
          if (fabs(d[j]) > 1e-9) t->learn(g[j].row, g[j].n, h1[j].data(), h2[j].data(), .1 * d[j] / (enough + k) / 32);
        if (i % 32 == 31) t->update(rate);
      }
      auto p = rank(n, groups.size());
      printf("epoch %d: loss %.4f; new positions: rank %.2f, %.1f%% up to 25\n", e + 1, loss / n, p.first, p.second);
      fflush(stdout);
      t->net.save(text("out", "walknet.bin"), t->used);
    }
    return 0;
  }

  vector<Task> tasks;
  const auto samples = readAll<Sample>(files[1]);
  set<tuple<u64, int, int>> broken;
  for (auto& s : samples)
    if (s.breaks) broken.insert({s.squares, s.last, s.breaks});
  F.addBreaks({broken.begin(), broken.end()}, threads);
  for (auto& s : samples) {
    const int family = F.find(s.squares, s.last, s.flip, s.breaks);
    if (family >= 0) tasks.push_back({s, family});
  }
  mt19937_64 mix(1);
  shuffle(tasks.begin(), tasks.end(), mix);
  WalkNet net;
  const bool learned = o.count("net") && net.load(o["net"]);
  printf("%zu boards, %s\n", tasks.size(), learned ? "with network" : "without a network");
  fflush(stdout);

  if (mode == "rank") {  // the best walk of a wide search against its rivals in a narrow one
    ofstream f(files.at(2), ios::binary | ios::app);
    mutex mu;
    long total = 0, whole = 0, walks = 0;
    const double start = seconds(), limit = num("seconds", 300);
    const float least = num("min", .8);
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, t] {
        u64 r = seed * 100 + t + 1;
        for (int i = 0; i < 5; i++) rng(r);
        auto w = make_unique<Walk>();
        w->net = &net;
        while (seconds() - start < limit) {
          const Task& x = tasks[400 + rng(r) % (tasks.size() - 400)];
          if (x.s.y < least || !Lab::setup(*w, F, x)) continue;
          if (w->run(num("width", 1000), 1) < -1e8) continue;
          const auto path = Lab::bestWalk(*w);
          vector<vector<Rival>> groups;
          const int widths[] = {12, 25, 25, 50, 120};
          const int kept = Lab::follow(*w, path, widths[rng(r) % 5], r, &groups);
          lock_guard<mutex> g(mu);
          for (auto& y : groups) {
            const int32_t n = y.size();
            f.write((const char*)&n, sizeof n);
            f.write((const char*)y.data(), n * sizeof(Rival));
          }
          total += groups.size();
          walks++;
          whole += kept == 999;
        }
      });
    for (auto& x : th) x.join();
    printf("%ld good positions from %ld walks; %.1f%% of the walks survive a narrow search\n", total, walks,
           100. * whole / max(1L, walks));
    return 0;
  }
  if (mode == "gen") {
    ofstream f(files.at(2), ios::binary | ios::app);
    mutex mu;
    long n = 0;
    const double start = seconds(), limit = num("seconds", 300);
    vector<thread> th;
    for (int t = 0; t < threads; t++)
      th.emplace_back([&, t] {
        mt19937_64 r(seed * 100 + t);
        auto w = make_unique<Walk>();
        w->net = learned ? &net : nullptr;
        vector<Position> result;
        while (seconds() - start < limit) {
          const Task& x = tasks[400 + r() % (tasks.size() - 400)];  // the first 400 stay out, for tests
          w->weights = Walk::Weights();
          if (!Lab::setup(*w, F, x)) continue;
          Lab::positions(*w, 60 + r() % 200, num("width", 30), r(), result);
          if (result.size() < 5000) continue;
          lock_guard<mutex> g(mu);
          f.write((const char*)result.data(), result.size() * sizeof(Position));
          n += result.size();
          result.clear();
        }
      });
    for (auto& x : th) x.join();
    printf("%ld positions\n", n);
    return 0;
  }

  // test
  vector<Task> t;
  for (auto& x : tasks)
    if (x.s.y > num("min", -.5) && t.size() < (size_t)num("boards", 150)) t.push_back(x);
  auto w = make_unique<Walk>();
  auto run = [&](const Task& x, int kind, int width) {  // 0: hand-made score, 1: the plain one, 2: network
    w->weights = kind == 1 ? Walk::plain() : Walk::Weights();
    w->net = kind == 2 ? &net : nullptr;
    return Lab::setup(*w, F, x) ? (float)w->run(width, 1) : -1e9f;
  };
  vector<float> best(t.size(), -1e9f);
  for (size_t i = 0; i < t.size(); i++)
    for (int kind = 0; kind < (learned ? 3 : 2); kind++)
      best[i] = max(best[i], run(t[i], kind, kind == 2 ? 6000 : 12000));
  struct Result {
    int kind, width;
    double ms;
    vector<float> v;
  };
  vector<Result> all;
  for (int kind = 0; kind < (learned ? 3 : 2); kind++)
    for (int width : {30, 100, 300, 1000, 3000}) {
      Result r{kind, width, seconds(), {}};
      for (size_t i = 0; i < t.size(); i++) {
        r.v.push_back(run(t[i], kind, width));
        best[i] = max(best[i], r.v.back());
      }
      r.ms = (seconds() - r.ms) * 1000 / t.size();
      all.push_back(r);
    }
  for (auto& r : all) {
    double gap = 0;
    int n = 0, same = 0;
    for (size_t i = 0; i < t.size(); i++) {
      if (best[i] < -1e8) continue;
      n++;
      gap += min(400.f, best[i] - r.v[i]);
      same += best[i] - r.v[i] < 3;
    }
    printf("%-9s width %4d: %6.2f ms, on average %5.1f minutes below the best known walk, equal for %d of %d\n",
           r.kind == 0   ? "hand-made"
           : r.kind == 1 ? "plain"
                         : "network",
           r.width, r.ms, gap / n, same, n);
  }
}
