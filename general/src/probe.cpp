// Small tests of the general search.
//   probe check FILE..                      replays tours: minutes, jumps, legal or not
//   probe keep NET FILE.. [--width 100,300] how often a beam that starts on a tour still holds it 20 jumps later and at the end
//   probe speed NET FILE                    positions per second on one thread
//   probe wide NET FILE --width 100000 [--runs 8] [--whim .2] [--noise .1] [--cut 0]    one wide beam per run, from the start or from a cut of the first tour
//   probe finish NET FILE --width 300 --out OUT [--least 10300]    plays openings to the end: rows of FILE end with the moves of an opening;
//                                           OUT gets every tour of `least` minutes or more
#include "beam.h"
#include <atomic>
#include <mutex>
#include <thread>

int main(int argc, char** argv) {
  initRules();
  const string what = argc > 1 ? argv[1] : "";
  if (what == "check") {
    for (int i = 2; i < argc; i++) {
      ifstream f(argv[i]);
      string t;
      while (getline(f, t)) {
        if (t.empty() || t[0] != '(') continue;
        Line l;
        const bool ok = parse(t, l);
        cout << argv[i] << ": " << (ok ? "ok " : "NOT a legal gt tour in whole levels, ") << l.T << " minutes, " << l.m.size() << " jumps" << endl;
        break;
      }
    }
    return 0;
  }
  if (argc < 4) { cerr << "see the head of probe.cpp\n"; return 1; }
  Net net;
  if (!net.load(argv[2])) { cerr << "cannot read " << argv[2] << "\n"; return 1; }
  vector<int> widths = {100, 300, 1000};
  vector<string> files;
  int most = 1000, threads = 12, runs = 8, cut = 0, least = 10300;
  double whim = 0, noise = 0, alike = .15;
  string out;
  for (int i = 3; i < argc; i++) {
    if (string(argv[i]) == "--width") {
      widths.clear();
      stringstream s(argv[++i]);
      for (string x; getline(s, x, ',');) widths.push_back(stoi(x));
    } else if (string(argv[i]) == "--most") most = stoi(argv[++i]);
    else if (string(argv[i]) == "--threads") threads = stoi(argv[++i]);
    else if (string(argv[i]) == "--runs") runs = stoi(argv[++i]);
    else if (string(argv[i]) == "--cut") cut = stoi(argv[++i]);
    else if (string(argv[i]) == "--least") least = stoi(argv[++i]);
    else if (string(argv[i]) == "--whim") whim = stod(argv[++i]);
    else if (string(argv[i]) == "--noise") noise = stod(argv[++i]);
    else if (string(argv[i]) == "--alike") alike = stod(argv[++i]);
    else if (string(argv[i]) == "--out") out = argv[++i];
    else files.push_back(argv[i]);
  }
  if (what == "finish") {
    vector<Line> open;
    unordered_set<u64> seen;
    vector<Pos> s;
    long rows = 0;
    for (auto& f : files) {
      ifstream in(f);
      for (string t; getline(in, t);) {
        Line l;
        const size_t at = t.find('(');
        if (at == string::npos || !parse(t.substr(at), l, true) || l.m.empty() || l.m.back().q == 63) continue;
        rows++;
        replay(l.m, s);
        if (seen.insert(key(s.back(), heightsKey(s.back()))).second) open.push_back(l);
      }
    }
    printf("%ld openings, %zu different positions\n", rows, open.size());
    fflush(stdout);
    atomic<size_t> next{0};
    mutex mu;
    map<int, int, greater<int>> count;
    int best = 0;
    const double t0 = seconds();
    vector<thread> th;
    for (int k = 0; k < threads; k++)
      th.emplace_back([&, k] {
        this_thread::sleep_for(chrono::seconds(k));
        Beam b;
        vector<Pos> s;
        for (size_t i; (i = next++) < open.size();) {
          replay(open[i].m, s);
          Settings p;
          p.width = widths[0], p.seed = i + 1;
          b.run(net, p, open[i], s, open[i].m.size());
          lock_guard<mutex> g(mu);
          if (!b.found.empty()) {
            const Line l = b.tour(b.found[0], open[i]);
            count[l.T / 25 * 25]++;
            if (l.T > best) best = l.T, printf("best %d from opening %zu (%zu jumps)\n", best, i, open[i].m.size()), fflush(stdout);
            if (l.T >= least && !out.empty()) ofstream(out, ios::app) << text(l) << "\n";
          }
          if (i % 5000 == 4999) {
            printf("%zu done, %.1f min:", i + 1, (seconds() - t0) / 60);
            int n = 0;
            for (auto& [v, c] : count) if (n++ < 9) printf(" %d+: %d", v, c);
            printf("\n"), fflush(stdout);
          }
        }
      });
    for (auto& t : th) t.join();
    return 0;
  }
  vector<Line> lines;
  for (auto& f : files)
    for (auto& l : readTours(f, most)) lines.push_back(l);
  if (what == "speed") {
    Beam b;
    vector<Pos> s;
    replay(lines[0].m, s);
    for (int w : widths) {
      b.scored = 0;
      const double t = seconds();
      int runs = 0;
      while (seconds() - t < 2) {
        Settings p;
        p.width = w, p.seed = ++runs;
        b.run(net, p, lines[0], s, 0);
      }
      printf("width %d: %.2fM positions/s, %.1f ms per beam from the start, %.1f moves per position\n", w, b.scored / (seconds() - t) * 1e-6, (seconds() - t) / runs * 1e3, (double)b.scored / runs / w / 185);
    }
    return 0;
  }
  if (what == "wide") {
    vector<Pos> s;
    replay(lines[0].m, s);
    mutex mu;
    for (int w : widths) {
      atomic<int> next{0};
      vector<thread> th;
      map<int, int> seen;
      for (int k = 0; k < threads; k++)
        th.emplace_back([&, k] {
          this_thread::sleep_for(chrono::seconds(k));
          auto b = make_unique<Beam>();
          for (int i; (i = next++) < runs;) {
            Settings p;
            p.width = w, p.seed = i + 1 + w, p.whim = i ? whim : 0, p.noise = i ? noise : 0, p.alike = alike;
            const double t = seconds();
            b->run(net, p, lines[0], s, cut);
            lock_guard<mutex> g(mu);
            printf("  width %d run %d: ", w, i);
            for (size_t j = 0; j < min<size_t>(6, b->found.size()); j++) printf(" %d", b->found[j].T), seen[b->found[j].T]++;
            printf("  (%.0f s)\n", seconds() - t);
            fflush(stdout);
            if (!out.empty() && !b->found.empty()) ofstream(out, ios::app) << text(b->tour(b->found[0], lines[0])) << "\n";
          }
        });
      for (auto& t : th) t.join();
    }
    return 0;
  }
  // keep
  printf("%zu tours, %d to %d minutes\n", lines.size(), lines.empty() ? 0 : lines.back().T, lines.empty() ? 0 : lines[0].T);
  for (int w : widths) {
    vector<array<atomic<long>, 4>> sum(8);   // by the jump of the cut: tries, kept 20 jumps, kept to the end, tours at least as long
    for (auto& x : sum) for (auto& y : x) y = 0;
    vector<atomic<long>> lost(MOST + 2), seen(MOST + 2);
    for (auto& x : lost) x = 0;
    for (auto& x : seen) x = 0;
    atomic<int> next{0};
    vector<thread> th;
    for (int k = 0; k < threads; k++)
      th.emplace_back([&] {
        Beam b;
        vector<Pos> s;
        for (int i; (i = next++) < (int)lines.size() * 8;) {
          const Line& l = lines[i / 8];
          replay(l.m, s);
          const int c = i % 8, cut = c * (int)l.m.size() / 8;
          Settings p;
          p.width = w, p.seed = i + 1;
          b.run(net, p, l, s, cut);
          sum[c][0]++;
          // is the line still in the beam? found again through the best tour
          int best = b.found.empty() ? 0 : b.found[0].T;
          sum[c][3] += best >= l.T;
          vector<Lesson> none;
          b.run(net, p, l, s, cut, &none);   // follows the line and notes its ranks
          bool all = true;
          for (int n = cut + 1; n < (int)l.m.size(); n++) {
            if (b.rank[n] < 0) break;
            seen[n]++;
            if (b.rank[n] >= w) lost[n]++, all = false;
            if (n == min(cut + 20, (int)l.m.size() - 1)) sum[c][1] += all;
          }
          sum[c][2] += all;
        }
      });
    for (auto& t : th) t.join();
    printf("width %4d:", w);
    for (int c = 0; c < 8; c++) printf("  cut %d/8: %2.0f%% %2.0f%% %2.0f%%", c, 100. * sum[c][1] / sum[c][0], 100. * sum[c][2] / sum[c][0], 100. * sum[c][3] / sum[c][0]);
    printf("   (kept 20 jumps, kept to the end, as long again)\n   lost per 100 jumps:");
    for (int n = 1; n < MOST; n += 12) {
      long a = 0, b = 0;
      for (int k = n; k < min(MOST, n + 12); k++) a += lost[k], b += seen[k];
      if (b) printf(" %d:%.1f", n, 100. * a / b);
    }
    printf("\n");
  }
}
