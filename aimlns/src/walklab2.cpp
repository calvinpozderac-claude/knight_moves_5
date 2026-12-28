// walklab2: trains the network of the general walk search (walk2.h).
//
//   walklab2 start OLD.bin OUT.bin                     translate a network of walk.h (only a first guess)
//   walklab2 rank BOARDS.. OUT --net NET --old data/walknet.bin --seconds 300 [--width 1500] [--min .8] [--exchanges 1|3] [--threads 24] [--teach 1]
//        --teachers A.bin,B.bin: the wide search is made with each of these networks (and with NET), and the best walk of all counts
//   walklab2 tune FILES.. --net NET --out NEW [--epochs 6] [--rate 4e-4]
//   walklab2 extend NET OUT                            first guess for walks with 2 and 3 exchanges
//
// rank: finds the best walk of a board with a wide search of walk2.h, and with --teach 1 also with walk.h, whose walks are translated. For every position of
// it a narrow search shows its rivals. tune: moves the good positions ahead of their rivals. BOARDS: samples2.bin of `boards` runs.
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
  // positions of a walk given as steps (levels to wait, next square); false if some part of it is not a move of walk2.h
  static bool translate(Walk2& w, const vector<pair<int, int>>& st, int p0, int exchanges, vector<Walk2::Pos>& path) {
    vector<int> a{p0}, wait;
    for (auto& x : st) wait.push_back(x.first), a.push_back(x.second);
    Walk2::Pos s = begin(w, exchanges);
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
      if (hit < 0) return false;
      s = w.next[hit], waited = s.waited, k = waited ? j : j + 1;
      path.push_back(s);
    }
    return false;
  }
  static bool same(const Walk2::Pos& a, const Walk2::Pos& b) {
    return a.v0 == b.v0 && a.v1 == b.v1 && a.y == b.y && a.pos == b.pos && a.offset == b.offset && a.more == b.more && a.waited == b.waited && a.mids == b.mids && a.stray == b.stray && a.strayAt == b.strayAt && a.lost == b.lost && a.up == b.up;
  }
  static Rival rival(const Walk2& w, const Walk2::Pos& s, float weight) {
    Rival x;
    memset(&x, 0, sizeof x);
    w.rows(s, [&](int r) { x.row[x.n++] = r; });
    x.known = (s.value + w.known(s)) / 100, x.weight = weight, x.more = s.more;
    return x;
  }
  static int follow(Walk2& w, const vector<Walk2::Pos>& path, int width, u64& r, vector<vector<Rival>>* out) {
    const int perWaits = Walk2::alikeFor(width);
    vector<Walk2::Pos> cur{path[0]};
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
template <class T> static vector<T> readAll(const string& fn) { vector<T> r; ifstream f(fn, ios::binary); for (T x; f.read((char*)&x, sizeof x);) r.push_back(x); return r; }

int main(int argc, char** argv) {
  map<string, string> o;
  vector<string> files;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a.compare(0, 2, "--") || i + 1 >= argc) files.push_back(a); else o[a.substr(2)] = argv[++i]; }
  auto num = [&](const string& k, double d) { return o.count(k) ? stod(o[k]) : d; };
  auto text = [&](const string& k, const string& d) { return o.count(k) ? o[k] : d; };
  if (files.empty()) return printf("usage: see the head of src/walklab2.cpp\n"), 1;
  const string mode = files[0];
  initTables(), initDance();
  if (mode == "start") { WalkNet a; auto b = make_unique<WalkNet2>(); if (!a.load(files.at(1))) return 1; b->from(a); return !b->save(files.at(2)); }
  if (mode == "extend") {  // extend NET OUT: what is known about 0 and 1 exchanges to come becomes the first guess for 2 and 3
    auto b = make_unique<WalkNet2>();
    if (!b->load(files.at(1))) return 1;
    const int D = WalkNet2::D1;
    auto copy = [&](int to, int from) { memcpy(&b->rows[(size_t)to * D], &b->rows[(size_t)from * D], D * sizeof(float)); };
    for (int more = 2; more < 4; more++)
      for (int q = 0; q < 64; q++) {
        for (int t = 0; t < WalkNet2::TYPES; t++) for (int v = 0; v < 4; v++) copy(WalkNet2::row(q, t, v, more), WalkNet2::row(q, t, v, more - 2));
        for (int f = 1; f <= 2; f++) for (int w = 0; w < 2; w++) for (int m = 0; m < 2; m++) copy(WalkNet2::place(q, f, w, m, more), WalkNet2::place(q, f, w, m, more - 2));
      }
    return !b->save(files.at(2));
  }
  if (mode == "tune") {
    vector<Rival> x;
    vector<pair<size_t, int>> groups;
    for (size_t i = 1; i < files.size(); i++) { ifstream f(files[i], ios::binary); for (int32_t n; f.read((char*)&n, sizeof n);) groups.push_back({x.size(), n}), x.resize(x.size() + n), f.read((char*)&x[x.size() - n], n * sizeof(Rival)); }
    auto t = make_unique<Trainer2>();
    if (!t->net.load(text("net", "data/walknet2.bin"))) return printf("no network\n"), 1;
    mt19937_64 r(num("seed", 3));
    shuffle(groups.begin(), groups.end(), r);
    const size_t nt = min<size_t>(10000, groups.size() / 10), n = groups.size() - nt;
    const float soft = num("soft", 10) / 100, enough = num("enough", 5);
    const int epochs = num("epochs", 6);
    vector<array<float, WalkNet2::D1>> h1(64);
    vector<array<float, WalkNet2::D2>> h2(64);
    auto rank = [&](size_t from, size_t to) {
      double sum = 0, low = 0;
      for (size_t i = from; i < to; i++) {
        const Rival* g = &x[groups[i].first];
        const float good = g[0].known + t->forward(g[0].row, g[0].n, h1[0].data(), h2[0].data());
        double k = 1;
        for (int j = 1; j < groups[i].second; j++) if (g[j].known + t->forward(g[j].row, g[j].n, h1[0].data(), h2[0].data()) > good) k += g[j].weight;
        sum += log(k), low += k <= 25;
      }
      return make_pair(exp(sum / (to - from)), 100 * low / (to - from));
    };
    auto p0 = rank(n, groups.size());
    printf("%zu good positions; before: rank %.2f, %.1f%% up to 25\n", groups.size(), p0.first, p0.second);
    fflush(stdout);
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
          k += g[j].weight * z, d[j] = g[j].weight * z * (1 - z) / soft, d[0] -= d[j];
        }
        loss += log(1 + k / enough);
        for (int j = 0; j < m; j++) if (fabs(d[j]) > 1e-9) t->learn(g[j].row, g[j].n, h1[j].data(), h2[j].data(), .1 * d[j] / (enough + k) / 32);
        if (i % 32 == 31) t->update(rate);
      }
      auto p = rank(n, groups.size());
      printf("epoch %d: loss %.4f; new positions: rank %.2f, %.1f%% up to 25\n", e + 1, loss / n, p.first, p.second);
      fflush(stdout);
      t->net.save(text("out", "walknet2.bin"));
    }
    return 0;
  }
  Families F;
  F.build();
  const int threads = num("threads", 24), most = num("exchanges", 3), wide = num("width", 1500), teach = num("teach", 1), only = num("only", 0);  // only: exactly so many exchanges
  const float least = num("min", .8);
  vector<Sample> samples;
  const string out = mode == "rank" ? files.back() : "";
  if (mode == "rank") files.pop_back();
  for (size_t i = 1; i < files.size(); i++) { auto y = readAll<Sample>(files[i]); for (auto& s : y) if (s.y >= least) samples.push_back(s); }
  set<tuple<u64, int, int>> broken;
  for (auto& s : samples) if (s.breaks) broken.insert({s.squares, s.last, s.breaks});
  F.addBreaks({broken.begin(), broken.end()}, threads);
  auto net = make_unique<WalkNet2>();
  if (!net->load(text("net", "data/walknet2.bin"))) return printf("no network\n"), 1;
  WalkNet oldNet;
  if (!oldNet.load(text("old", "data/walknet.bin"))) return 1;
  vector<unique_ptr<WalkNet2>> teachers;
  { stringstream ss(text("teachers", "")); for (string x; getline(ss, x, ',');) { teachers.push_back(make_unique<WalkNet2>()); if (!teachers.back()->load(x)) return printf("cannot read %s\n", x.c_str()), 1; } }
  vector<atomic<long>> wins(teachers.size() + 1);
  for (auto& x : wins) x = 0;
  printf("%zu boards\n", samples.size());
  fflush(stdout);
  // families for an even number of exchanges on boards made for an odd one: 31 squares, or another end
  vector<int> longer;
  for (int k = 0; k < (int)F.list.size(); k++) if (F.list[k].lastUp && !F.list[k].breaks) longer.push_back(k);
  ofstream f;
  if (mode == "rank") f.open(out, ios::binary | ios::app);
  const bool autoMix = num("auto", 0) > 0;  // --auto 1: two exchanges if the family needs an even number, else one, sometimes three
  vector<int> mix;  // --mix 3,5: numbers of exchanges, one of them at random for every walk
  { stringstream ss(text("mix", "")); for (string x; getline(ss, x, ',');) mix.push_back(stoi(x)); }
  mutex mu;
  long total = 0, whole = 0, walks = 0, taught = 0, lostT = 0, better[4] = {}, tried[4] = {};
  double gap = 0, sum[4] = {};
  long count[4] = {}, kept3[4] = {};
  const double startTime = seconds(), limit = num("seconds", 300);
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&, t] {
      u64 r = (u64)num("seed", 1) * 100 + t + 1;
      for (int i = 0; i < 5; i++) rng(r);
      auto w = make_unique<Walk2>();
      w->net = net.get();
      auto old = make_unique<Walk>();
      old->net = &oldNet;
      while (seconds() - startTime < limit) {
        const Sample& s = samples[rng(r) % samples.size()];
        int family = F.find(s.squares, s.last, s.flip, s.breaks);
        if (family < 0) continue;
        int16_t z[64];
        int visits[64];
        u64 gone;
        Lab2::board(s, z, visits, gone);
        const bool h8low = z[63] == 0;
        const bool even = F.list[family].end != 3 && h8low != !F.list[family].lastUp;  // the family needs an even number of exchanges on this board
        int e = autoMix ? (even ? 2 : rng(r) % 6 ? 1 : 3) : !mix.empty() ? mix[rng(r) % mix.size()] : only ? only : most > 1 && rng(r) % 3 ? 2 + rng(r) % 2 : 1;
        if (e == 2 && family >= 0 && h8low == !F.list[family].lastUp) {  // the family needs an odd number: take the one of 31 squares that loses least of 40
          float low = 1e9;
          for (int k = 0; k < 40; k++) {
            const int c = longer[rng(r) % longer.size()];
            if (h8low != !F.list[c].lastUp) { float l = 0; for (u64 q = F.list[c].squares; q; q &= q - 1) l += 3 - visits[__builtin_ctzll(q)]; if (l < low) low = l, family = c; }
          }
          if (low > 1e8) continue;
        }
        const auto& fam = F.list[family];
        const Families::Family::Pass* way = nullptr;
        if (fam.breaks && !waysToPass(F, z, visits, s.offset, 0, 0, fam, &way, 1)) continue;
        if (!w->setup(F, family, z, s.offset, 0, s.pos, visits, gone, 900, way)) continue;
        double v = w->run(wide, 1, e);
        vector<Walk2::Pos> path;
        if (v > -1e8) path = Lab2::own(*w);
        if (!teachers.empty()) {
          int who = 0;
          bool right = v > -1e8 && w->playable;
          for (int k = 0; k < (int)teachers.size(); k++) {
            w->net = teachers[k].get();
            const double u = w->run(wide, 1, e);
            if (u > -1e8 && (right ? w->playable && u > v + .5 : w->playable || u > v + .5)) v = u, path = Lab2::own(*w), who = k + 1, right = w->playable;
          }
          w->net = net.get();
          if (!right) continue;   // no walk that puts all dance squares right: nothing to learn from
          wins[who]++;
        }
        bool fromOld = false;
        if (teach && e == 1 && old->setup(F, family, z, s.offset, 0, s.pos, visits, gone, 900, way)) {
          const double u = old->run(wide, 1);
          if (u > v + 1) {
            vector<Walk2::Pos> p;
            if (Lab2::translate(*w, old->steps(), s.pos, 1, p)) path = p, fromOld = true;
            else { lock_guard<mutex> g(mu); lostT++; }
          }
          lock_guard<mutex> g(mu);
          tried[0]++, better[0] += u > v + 1, better[1] += v > u + 1, gap += u - max(v, -500.);
        }
        if (path.size() < 5) continue;
        vector<vector<Rival>> groups;
        const int widths[] = {12, 25, 25, 50, 120};
        const int en = e;
        const int kept = Lab2::follow(*w, path, widths[rng(r) % 5], r, mode == "rank" ? &groups : nullptr);
        lock_guard<mutex> g(mu);
        for (auto& y : groups) { const int32_t n = y.size(); f.write((const char*)&n, sizeof n), f.write((const char*)y.data(), n * sizeof(Rival)); }
        total += groups.size(), walks++, whole += kept == 999, taught += fromOld, count[en & 3]++, kept3[en & 3] += kept == 999, sum[en & 3] += v;
      }
    });
  for (auto& x : th) x.join();
  printf("%ld good positions from %ld walks, %.1f%% survive a narrow search; one exchange: walk.h better in %.1f%%, walk2.h in %.1f%% of %ld, %.1f minutes ahead on average, %ld not translated\n", total, walks, 100. * whole / max(1L, walks), 100. * better[0] / max(1L, tried[0]), 100. * better[1] / max(1L, tried[0]), tried[0], gap / max(1L, tried[0]), lostT);
  if (!teachers.empty()) { printf("best walk from the network itself and its teachers:"); for (auto& x : wins) printf(" %ld", (long)x); printf("\n"); }
  for (int e = 0; e < 4; e++) if (count[e]) printf("  %d exchanges: %ld walks of %.0f minutes on average (losses of the dance taken off), %.1f%% survive\n", e, count[e], sum[e] / count[e], 100. * kept3[e] / count[e]);
}
