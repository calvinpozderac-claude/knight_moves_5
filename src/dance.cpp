// dance (2026-12-25): the best dance for a board whose merge is finished, solved as a walk on the dance squares.
//
// Two groups 2 apart; the knight always arrives on the upper one, sinks it by 4 (below the other) and steps to a neighbour in the other group.
// The first sit on a square leaves its opposite behind for good, so every later sit of that group is one square smaller. All that matters is
// the walk: which neighbour next, at most three visits per square, and an end next to h8. Beam over the walk; states are ranked by minutes so
// far + the ideal rest (visits left on opened squares first, then new squares one by one; surplus visits of one group and squares cut off from
// the knight do not count). Zero-wait hops over other live squares are allowed (--hops per dance). Every tour is replayed with the real rules
// and passes the exact gt check.
// usage: dance MERGES.txt OUT.txt [--first N] [--W 2000] [--threads 16] [--hops 4] [--min T] [--reps 2] [--seed 1]
#include "dance.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
using rule::Mv;
struct Pre { S s; vector<Mv> X; };
int main(int argc, char** argv) {
  init_board(); rule::rinit(); if (argc < 3) { printf("usage: dance MERGES.txt OUT.txt [options]\n"); return 1; } int first = 1 << 30, TH = 16, hops = 4, minT = 0, reps = 2, seed = 1; size_t W = 2000;
  for (int i = 3; i < argc; i++) { string k = argv[i]; auto nx = [&] { return string(argv[++i]); }; if (k == "--first") first = std::stoi(nx()); else if (k == "--W") W = std::stoul(nx()); else if (k == "--threads") TH = std::stoi(nx()); else if (k == "--hops") hops = std::stoi(nx()); else if (k == "--min") minT = std::stoi(nx()); else if (k == "--reps") reps = std::stoi(nx()); else if (k == "--seed") seed = std::stoi(nx()); }
  dnc::init();
  vector<Pre> P; { std::ifstream in(argv[1]); string l; while (getline(in, l) && (int)P.size() < first) { if (l.find('(') == string::npos || l[0] == '#') continue; auto X = rule::parse(l); if (X.empty()) continue; Pre p; p.X = X; p.s = start_state(); for (auto& m : X) apply_move(p.s, m.d, m.q); P.push_back(p); } }
  std::atomic<int> nx{0}; std::mutex mu; vector<pair<int, string>> out; vector<int> res(P.size(), 0); std::atomic<int> bad{0}, ng{0}; vector<std::thread> tv;
  for (int t = 0; t < TH; t++) tv.emplace_back([&, t] { std::mt19937_64 rg(seed * 1000 + t); for (;;) { int i = nx++; if (i >= (int)P.size()) break; const S& s = P[i].s; dnc::Best b = dnc::finish(s, W, hops, reps, rg); if (!b.T) { bad++; continue; } vector<Mv> X = P[i].X; X.insert(X.end(), b.tail.begin(), b.tail.end()); long long T = rule::replay(X); if (T != b.T) { bad++; if (bad < 4) { std::lock_guard<std::mutex> lk(mu); printf("replay differs: %lld, model %d (merge %d)\n", T, b.T, i); } continue; } if (!rule::gt_ok(X)) { ng++; continue; } res[i] = (int)T; if (T >= minT) { std::lock_guard<std::mutex> lk(mu); out.push_back({(int)T, rule::fmt(X)}); } } });
  for (auto& t : tv) t.join(); std::sort(out.rbegin(), out.rend()); FILE* f = fopen(argv[2], "w"); for (auto& o : out) fprintf(f, "%d\n%s\n", o.first, o.second.c_str()); fclose(f); vector<int> r2 = res; std::sort(r2.rbegin(), r2.rend()); printf("%zu merges: best %d", P.size(), r2.empty() ? 0 : r2[0]); for (int k = 1; k < 6 && k < (int)r2.size(); k++) printf(" %d", r2[k]); int fb = 0; for (size_t i = 0; i < res.size(); i++) if (res[i] == r2[0]) { fb = (int)i; break; } printf(" (first at merge %d) | %d without a dance, %d fail gt\n", fb, bad.load(), ng.load());
}
