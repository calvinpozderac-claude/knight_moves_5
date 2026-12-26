// mergelab: trains and tests the two networks that steer the beam in the merge (data/merge1.bin, data/merge2.bin).
//
//   mergelab gen LINES.. --out FILE --net NET [--seconds 300] [--min 9900] [--threads N] [--seed S]
//   mergelab train FILES.. [--out1 merge1.bin] [--out2 merge2.bin] [--epochs 12]
//   mergelab test LINES.. --net NET [--width 300] [--keep 3] [--cut 26] [--lines 200] [--all 1]
//
// LINES are niches.tsv files of `boards` runs, NET is the net.bin of a run. All three read the present networks from
// --first and --second (data/merge1.bin and data/merge2.bin if not given).
// `gen` runs beams around good lines and stores, for every jump, the numbers that describe the good position and about
// 30 of its competitors. `train` makes the good positions rank high: it minimizes log(1 + rank / 300). Because better
// networks meet other competitors, repeat gen and train a few times and train on all files together.
// `test` tells how often a beam would keep a good line. Lines are grouped by their first 28 jumps; one group in five is
// never used for training, and the test takes only those unless --all is set.
#include "boardvalue.h"
#include "mergebeam.h"
#include "mergetrain.h"
#include "valuenet.h"

struct Line {
  float value;
  int family, group;
  vector<Move> moves;
  vector<int> depth;
  int kind = 0;  // of its board: family, minutes for the number of jumps
};
struct Head {
  int group, jump, rows;
  float value;
  u64 dance, wanted;  // squares of the family; those that belong into the upper group
};
static bool heldOut(int group) { return (group * 2654435761u >> 16) % 5 == 0; }

// the lines of niches.tsv files up to their first complete board
static vector<Line> readLines(const Families& F, const vector<string>& files, float least) {
  vector<Line> r;
  set<vector<int>> seen;
  for (auto& file : files) {
    ifstream f(file);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || c[2].size() != 2 || stof(c[0]) < least) continue;
      Line l{stof(c[0]), F.find(c[1], c[2]), 0, {}, {}};
      if (l.family < 0) continue;
      State s = startState(), t;
      u64 h = 7;
      vector<int> key{l.family};
      for (auto& m : parseMoves(c[3])) {
        const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos)));
        if (m.w % n || !step(s, m.w / n, m.q, t)) break;
        s = t;
        l.moves.push_back(m);
        l.depth.push_back(m.w / n);
        key.push_back(m.w * 64 + m.q);
        if (l.moves.size() <= 28) h = (h ^ (m.w * 64 + m.q)) * 1099511628211ULL;
        if (l.moves.size() == 28) h = (h ^ (u64)l.family) * 1099511628211ULL;
        int up, low;
        if (l.moves.size() > 36 && !s.in && twoLevels(s.z, up, low) && *max_element(s.z, s.z + 64) <= up &&
            (s.z[s.pos] == up || s.z[s.pos] == low))
          break;
      }
      l.group = h % 1000003;
      int up, low;
      if (twoLevels(s.z, up, low))
        l.kind = l.family * 16 + max(0, min(9, (s.T - 28 * ((int)l.moves.size() - 47) - 660) / 30));
      if (l.moves.size() >= 40 && seen.insert(key).second) r.push_back(l);
    }
  }
  return r;
}

struct Sampled {
  int group, jump, rows;
  size_t at;
  int roles[64];
};
// ranks of the good positions in the stored samples: geometric mean, median, 80% and 95% point
static string ranks(const TrainNet& net, const vector<Sampled>& g, const vector<MergeBeam::Row>& rows) {
  vector<double> r;
  double sum = 0;
  TrainNet::Layers l;
  for (auto& x : g) {
    const float good = net.forward(rows[x.at], x.roles, l);
    double rank = 1;
    for (int k = 1; k < x.rows; k++)
      if (net.forward(rows[x.at + k], x.roles, l) > good) rank += rows[x.at + k].weight;
    r.push_back(rank);
    sum += log(rank);
  }
  if (r.empty()) return "no samples";
  sort(r.begin(), r.end());
  char t[120];
  snprintf(t, sizeof t, "rank %.1f on average, half below %.0f, 80%% below %.0f, 95%% below %.0f", exp(sum / r.size()),
           r[r.size() / 2], r[r.size() * 4 / 5], r[r.size() * 19 / 20]);
  return t;
}
// rows are changed: their numbers are brought to one scale, and changed back at the end
static void trainOne(vector<MergeBeam::Row>& rows, const vector<Sampled>& groups, bool withLook, int epochs,
                     float decay, const string& file) {
  const int NF = MergeNet::NF;
  auto s = make_unique<MergeNet>();
  vector<double> a(NF), b(NF);
  for (auto& r : rows)
    for (int i = 0; i < NF; i++) a[i] += r.f[i], b[i] += (double)r.f[i] * r.f[i];
  for (int i = 0; i < NF; i++) {
    a[i] /= rows.size();
    b[i] = sqrt(max(0., b[i] / rows.size() - a[i] * a[i]));
    s->mean[i] = a[i];
    s->scale[i] = b[i] > 1e-4 && (withLook || i < MergeScore::LOOK || i > MergeScore::LOOK + 3) ? 1 / b[i] : 0;
  }
  vector<array<float, 4>> look(rows.size());
  for (size_t k = 0; k < rows.size(); k++) {
    auto& f = rows[k].f;
    memcpy(&look[k], f + MergeScore::LOOK, sizeof look[k]);
    for (int i = 0; i < NF; i++) f[i] = max(-6.f, min(6.f, (f[i] - s->mean[i]) * s->scale[i]));
  }
  vector<Sampled> train, test;
  for (auto& g : groups) (heldOut(g.group) ? test : train).push_back(g);
  auto net = make_unique<TrainNet>();
  net->decay = decay;
  vector<TrainNet::Layers> l(256);
  for (int e = 0; e < epochs; e++) {
    shuffle(train.begin(), train.end(), net->random);
    const float rate = 1e-3f * (e < epochs * .5 ? 1 : e < epochs * .8 ? .3f : .1f);
    double loss = 0;
    int n = 0;
    for (size_t i = 0; i < train.size(); i++) {
      const Sampled& g = train[i];
      const MergeBeam::Row* r = &rows[g.at];
      loss += rankLoss(*net, [&](int k) -> const MergeBeam::Row& { return r[k]; }, g.rows, g.roles, l);
      if (++n == 32 || i + 1 == train.size()) net->update(rate, n), n = 0;
    }
    printf("epoch %d: loss %.4f; held-out groups: %s\n", e + 1, loss / train.size(), ranks(*net, test, rows).c_str());
    fflush(stdout);
  }
  net->copyTo(*s);
  s->save(file);
  for (size_t k = 0; k < rows.size(); k++) {
    auto& f = rows[k].f;
    for (int i = 0; i < NF; i++)
      if (s->scale[i] > 0) f[i] = f[i] / s->scale[i] + s->mean[i];
    memcpy(f + MergeScore::LOOK, &look[k], sizeof look[k]);
  }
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
    cerr << "usage: mergelab gen|train|test ... (see src/mergelab.cpp)\n";
    return 1;
  }
  const string mode = files[0];
  files.erase(files.begin());
  initTables();
  initDance();

  if (mode == "train") {
    vector<MergeBeam::Row> rows;
    vector<Sampled> groups;
    size_t bytes = 0;  // reserve all memory at once, because growing would need twice as much
    for (auto& file : files) bytes += ifstream(file, ios::binary | ios::ate).tellg();
    rows.reserve(bytes / sizeof(MergeBeam::Row) + 1);
    for (auto& file : files) {
      ifstream f(file, ios::binary);
      for (Head h; f.read((char*)&h, sizeof h);) {
        const size_t at = rows.size();
        rows.resize(at + h.rows);
        if (!f.read((char*)&rows[at], h.rows * sizeof(MergeBeam::Row))) {
          rows.resize(at);
          break;
        }
        if (h.rows > 256) continue;
        groups.push_back({h.group, h.jump, h.rows, at, {}});
        MergeNet::roles(h.dance, h.wanted, groups.back().roles);
      }
    }
    printf("%zu good positions with %zu competitors\n", groups.size(), rows.size() - groups.size());
    const int only = num("only", 0);  // 1 or 2: train just that network (two processes can share the work)
    if (only != 2) {
      printf("first network, without the look ahead\n");
      trainOne(rows, groups, false, num("epochs", 6), num("decay", .01), text("out1", "merge1.bin"));
    }
    if (only != 1) {
      printf("second network\n");
      trainOne(rows, groups, true, num("epochs", 6), num("decay", .01), text("out2", "merge2.bin"));
    }
    return 0;
  }

  Families F;
  F.build();
  ValueNet net;
  MergeNet first, second;
  if (!net.load(text("net", "net.bin")) || !first.load(text("first", "data/merge1.bin")) ||
      !second.load(text("second", "data/merge2.bin"))) {
    cerr << "cannot read --net, --first or --second\n";
    return 1;
  }
  vector<tuple<u64, int, int>> broken;
  for (auto& x : Families::dancesOf(files))
    if (x.second.second)
      for (int k : {1, 2}) broken.push_back({x.first.first, x.first.second, k});
  F.addBreaks(broken, (int)num("threads", thread::hardware_concurrency()));
  auto lines = readLines(F, files, num("min", 9900));
  map<int, vector<int>> byGroup;
  for (int i = 0; i < (int)lines.size(); i++) byGroup[lines[i].group].push_back(i);
  printf("%zu lines in %zu groups\n", lines.size(), byGroup.size());
  auto follow = [&](const Line& l, int cut, const MergeBeam::Settings& p, MergeBeam::Follow& t, Work& w,
                    LookAhead& look) {
    t.line = l.moves;
    t.depth = l.depth;
    vector<vector<Move>> start;
    for (int k = cut; k < (int)l.moves.size(); k++) start.push_back(vector<Move>(l.moves.begin(), l.moves.begin() + k));
    look.set(net, F.list[l.family]);
    MergeBeam::run(p, first, second, look, F.list[l.family].squares, start, w, &t);
  };

  if (mode == "gen") {
    vector<vector<int>> groups;
    for (auto& g : byGroup) groups.push_back(g.second);
    map<int, vector<int>> families;  // groups that have lines of a family
    for (int i = 0; i < (int)groups.size(); i++) families[lines[groups[i][0]].family].push_back(i);
    vector<vector<int>> byFamily;
    for (auto& f : families) byFamily.push_back(f.second);
    const int even = num("even", 0);  // 1: every family equally often, 2: every kind of board
    if (even == 2) {
      map<int, vector<int>> kinds;  // one group per line, collected by the kind of its board
      groups.clear();
      byFamily.clear();
      for (int i = 0; i < (int)lines.size(); i++) {
        groups.push_back({i});
        kinds[lines[i].kind].push_back(i);
      }
      for (auto& k : kinds) byFamily.push_back(k.second);
      printf("%zu kinds of boards\n", kinds.size());
    }
    ofstream out(text("out", "samples.rank"), ios::binary | ios::app);
    mutex mu;
    long total = 0;
    const double began = seconds(), limit = num("seconds", 300);
    vector<thread> th;
    for (int t = 0; t < (int)num("threads", thread::hardware_concurrency()); t++)
      th.emplace_back([&, t] {
        u64 r = (u64)num("seed", 1) * 1000 + t + 1;
        for (int i = 0; i < 5; i++) rng(r);
        LookAhead look;
        Work w;
        while (seconds() - began < limit) {
          const auto& some = byFamily[rng(r) % byFamily.size()];
          const auto& g = groups[even ? some[rng(r) % some.size()] : rng(r) % groups.size()];
          const Line& l = lines[g[rng(r) % g.size()]];
          MergeBeam::Settings p;
          const int widths[] = {100, 200, 400, 1000}, keeps[] = {2, 3, 4};
          const float noises[] = {.1f, .3f, 1};
          p.width = widths[rng(r) % 4];
          p.keep = keeps[rng(r) % 3];
          p.noise = noises[rng(r) % 3];
          p.seed = rng(r) >> 20;
          p.lastJump = l.moves.size();
          MergeBeam::Follow f;
          f.samples = 32;
          f.r = rng(r);
          follow(l, 18 + rng(r) % 16, p, f, w, look);
          lock_guard<mutex> lock(mu);
          for (size_t k = 0; k < f.groups.size(); k++) {
            const Head h{l.group, f.jump[k], (int)f.groups[k].size(), l.value, F.list[l.family].squares, look.wanted};
            out.write((const char*)&h, sizeof h);
            out.write((const char*)f.groups[k].data(), h.rows * sizeof(MergeBeam::Row));
          }
          total += f.groups.size();
        }
      });
    for (auto& x : th) x.join();
    printf("%ld good positions\n", total);
    return 0;
  }

  // test: one line per beginning of 36 jumps, the best lines first
  sort(lines.begin(), lines.end(), [](const Line& x, const Line& y) { return x.value > y.value; });
  MergeBeam::Settings p;
  p.width = num("width", 300);
  p.keep = num("keep", 3);
  p.noise = num("noise", .3);
  LookAhead look;
  Work w;
  set<vector<int>> seen;
  int n = 0, kept = 0, first1 = 0;
  const int cut = num("cut", 26);
  double sum = 0, time = 0;
  vector<vector<int>> ranks(80);  // of the good position, by the distance from the board
  for (auto& l : lines) {
    if (n >= (int)num("lines", 200)) break;
    if ((!heldOut(l.group) && num("all", 0) == 0) || (int)l.moves.size() < cut + 6) continue;
    vector<int> key;
    for (int k = 0; k < 36; k++) key.push_back(l.moves[k].w * 64 + l.moves[k].q);
    if (!seen.insert(key).second) continue;
    MergeBeam::Follow f;
    p.lastJump = l.moves.size();
    const double began = seconds();
    follow(l, cut, p, f, w, look);
    time += seconds() - began;
    double worst = 1;
    bool in1 = true, in2 = true;
    for (int j = cut + 1; j <= (int)l.moves.size(); j++) {
      in1 &= f.rank1[j] >= 0 && f.rank1[j] < p.width * p.keep;
      in2 &= f.rank2[j] >= 0 && f.rank2[j] < p.width;
      worst = max(worst, f.rank2[j] < 0 ? 1e6 : f.rank2[j] + 1.);
      ranks[j].push_back(f.rank2[j] < 0 ? 999999 : f.rank2[j] + 1);
    }
    n++;
    kept += in1 && in2;
    first1 += in1;
    sum += log(worst);
  }
  if (num("by-jump", 0) > 0)
    for (int j = 0; j < 80; j++) {
      auto& r = ranks[j];
      if (r.size() < 10) continue;
      sort(r.begin(), r.end());
      const auto over = [&](int x) { return 100. * (r.end() - upper_bound(r.begin(), r.end(), x)) / r.size(); };
      printf(
          "jump %d: %zu lines, rank below %d for half, %d for 80%%; above 100: %.0f%%, above 300: %.0f%%, above 1000: "
          "%.0f%%\n",
          j, r.size(), r[r.size() / 2], r[r.size() * 4 / 5], over(100), over(300), over(1000));
    }
  if (!n) {
    printf("no lines to test\n");
    return 1;
  }
  printf(
      "width %d, first network keeps %d x: %d of %d good lines kept (%.1f%%; %.1f%% by the first network), %.3f s "
      "each, "
      "%.0f kept per 100 s; second network: rank up to %.0f on average\n",
      p.width, p.keep, kept, n, 100. * kept / n, 100. * first1 / n, time / n, 100 * kept / time, exp(sum / n));
}
