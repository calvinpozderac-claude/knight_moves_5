// valuetrain: trains the network that judges boards (net.bin of a boards run) on lessons with fair values: boards of all kinds, each played with a wide
// walk search (lab/bigbeam.cpp --census N --lessons FILE). In a run most lessons come from searches of width 25, which are 100 to 250 minutes too low for
// unusual boards.
//   ./build/valuetrain NET_IN NET_OUT LESSONS.. [--epochs 6] [--rate 0.001] [--test 0.1] [--good 3]
// --good: how many times lessons above the median count.
#include "../src/families.h"
#include "../src/valuenet.h"
int main(int c, char** a) {
  vector<string> files; int epochs = 6, good = 3; float rate = 1e-3f, test = .1f;
  for (int i = 1; i < c; i++) { const string k = a[i]; if (k == "--epochs") epochs = atoi(a[++i]); else if (k == "--rate") rate = atof(a[++i]); else if (k == "--test") test = atof(a[++i]); else if (k == "--good") good = atoi(a[++i]); else files.push_back(k); }
  if (files.size() < 3) return printf("valuetrain NET_IN NET_OUT LESSONS..\n"), 1;
  auto t = make_unique<Trainer>(); if (!t->net.load(files[0])) return printf("cannot read %s\n", files[0].c_str()), 1;
  vector<Sample> all; for (size_t i = 2; i < files.size(); i++) { ifstream f(files[i], ios::binary); Sample x; while (f.read((char*)&x, sizeof x)) all.push_back(x); }
  mt19937 r(7); shuffle(all.begin(), all.end(), r); const size_t held = all.size() * test; printf("%zu lessons, %zu held back\n", all.size(), held); if (all.size() < 1000) return 1;
  auto report = [&](const char* name) {  // error on the lessons held back: all possible boards, and the best tenth; how many of the best 1 % are ranked among the best 5 %
    vector<pair<float, float>> v; for (size_t i = 0; i < held; i++) { const auto& x = all[i]; if (x.y < -4.9f) continue; v.push_back({x.y * 300, t->net.eval(x.code, x.squares, x.flip, x.last, x.pos, x.offset)}); }
    sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.first > y.first; }); double e = 0, e10 = 0, b10 = 0; const size_t n = v.size(), n10 = n / 10, n1 = max<size_t>(1, n / 100); for (size_t i = 0; i < n; i++) { const double d = v[i].second - v[i].first; e += d * d; if (i < n10) e10 += d * d, b10 += d; }
    vector<float> g; for (auto& x : v) g.push_back(x.second); sort(g.rbegin(), g.rend()); const float limit = g[n / 20]; int hit = 0; for (size_t i = 0; i < n1; i++) hit += v[i].second >= limit;
    printf("%-10s error %.0f minutes; best tenth %.0f, on average %+.0f; %.0f%% of the best 1%% are ranked in the top 5%%\n", name, sqrt(e / n), sqrt(e10 / max<size_t>(1, n10)), b10 / max<size_t>(1, n10), 100. * hit / n1); fflush(stdout); };
  report("before");
  vector<Sample> set(all.begin() + held, all.end()); vector<float> ys; for (auto& x : set) if (x.y > -4.9f) ys.push_back(x.y); nth_element(ys.begin(), ys.begin() + ys.size() / 2, ys.end()); const float middle = ys[ys.size() / 2]; const size_t base = set.size(); for (size_t i = 0; i < base; i++) if (set[i].y > middle) for (int k = 1; k < good; k++) set.push_back(set[i]);
  for (int e = 0; e < epochs; e++) { shuffle(set.begin(), set.end(), r); double sum = 0; const float now = rate * (e < epochs * 2 / 3 ? 1 : .2f); for (size_t i = 0; i + 64 <= set.size(); i += 64) sum += t->batch(&set[i], 64, now); char name[40]; snprintf(name, sizeof name, "epoch %d", e + 1); report(name); }
  if (!t->net.save(files[1])) return 1; printf("written: %s\n", files[1].c_str());
}
