// hopsets: the best boards that are known, against the dances with hops of very many sets of dance squares. Build with -DGENERAL.
//   ./build/hopsets OUT.tsv [--boards 200] [--change 2] [--breaks 2] [--narrow 25] [--wide 300] [--threads 8] [--base SQUARES,SQUARES..] [--least 0] FILES...
// FILES: tours or lines (archive.tsv). Every set that differs from a base set in up to `change` pairs (the opposite square dances instead) is tried with 0 to
// `breaks` hops. OUT gets the lines whose tour could be played, like archive.tsv, best first: value, family, last square, moves up to the board.
#include "../src/boardvalue.h"
struct Item { vector<Move> m; State s; Board b; float known; vector<tuple<float, u64, int, u64, int>> best; };
struct Res { int T; string fam, last; vector<Move> board, tour; float known; };
int main(int argc, char** argv) {
  string out, base = "3f3f3f0f0f030300"; vector<string> files; int most = 200, change = 2, breaks = 2, narrow = 25, wide = 300, threads = 8; float least = 0; double hours = 100;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--boards") most = atoi(argv[++i]); else if (a == "--change") change = atoi(argv[++i]); else if (a == "--breaks") breaks = atoi(argv[++i]); else if (a == "--narrow") narrow = atoi(argv[++i]); else if (a == "--wide") wide = atoi(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (a == "--base") base = argv[++i]; else if (a == "--least") least = atof(argv[++i]); else if (a == "--hours") hours = atof(argv[++i]); else if (out.empty()) out = a; else files.push_back(a); }
  initTables(), initDance(); AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return printf("no network\n"), 1;
  vector<Item> items; unordered_set<u64> seen;
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); const bool line = c.size() >= 4; if (line && atof(c[0].c_str()) < least) continue;
      auto all = parseMoves(line ? c[3] : row); Item it; it.known = line ? atof(c[0].c_str()) : 0; State s = startState(), t; bool ok = false;
      for (auto& x : all) { const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); if (x.w % n || !step(s, x.w / n, x.q, t)) break; s = t; it.m.push_back(x); if (line ? it.m.size() < all.size() : it.m.size() < 40) continue; if (readBoard(s, it.b)) { ok = true; break; } if (it.m.size() > 75) break; }
      if (!ok) continue; if (!line) { State e; if (replay(all, e)) it.known = e.T; } it.s = s; if (seen.insert(hashState(s)).second) items.push_back(it); } }
  sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.known > b.known; }); if ((int)items.size() > most) items.resize(most); printf("%zu boards from %.0f to %.0f\n", items.size(), items[0].known, items.back().known); fflush(stdout);
  set<pair<u64, int>> sets; stringstream names(base);
  for (string x; getline(names, x, ',');) { const u64 h = strtoull(x.c_str(), nullptr, 16); vector<int> used; for (int k = 1; k < 32; k++) if ((h >> k | h >> (63 - k)) & 1) used.push_back(k);
    auto go = [&](auto& self, size_t from, int left, u64 g) -> void { for (int last : {62, 55, 61, 47}) if (g >> last & 1) sets.insert({g, last}); if (left) for (size_t i = from; i < used.size(); i++) self(self, i + 1, left - 1, g ^ (1ULL << used[i] | 1ULL << (63 - used[i]))); }; go(go, 0, change, h); }
  vector<pair<u64, int>> list(sets.begin(), sets.end()); { mt19937_64 r(7); shuffle(list.begin(), list.end(), r); } printf("%zu sets of dance squares\n", list.size()); fflush(stdout);
  atomic<size_t> next{0}; atomic<long> fams{0}, walks{0}; mutex mu; vector<Res> results; int top = 0; const double t0 = seconds(); double said = t0; vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&] { auto w = make_unique<AnyWalk>(); w->net = &wn;
    for (size_t i; (i = next++) < list.size() && seconds() - t0 < hours * 3600;) { const auto [sq, last] = list[i]; Families F; for (int k = 0; k <= breaks; k++) F.add(Families::findBreaks(sq, last, k)); fams += F.list.size();
      if (!F.list.empty()) for (size_t n = 0; n < items.size(); n++) { Item& it = items[n]; if (roughLoss(it.b, F.list[0]) > mostLoss(it.b)) continue; vector<pair<float, int>> r;
        for (int k = 0; k < (int)F.list.size(); k++) { if (!h8Fits(it.b, F.list[k])) continue; const float v = predict(*w, F, it.s, it.b, k, narrow); walks++; if (v > 0) r.push_back({-v, k}); }
        sort(r.begin(), r.end()); if (r.size() > 6) r.resize(6); const float limit = max(10100.f, it.known - 120);
        for (auto& [v, k] : r) { if (-v < limit) break; const float u = predict(*w, F, it.s, it.b, k, wide); walks++; if (u < limit) continue; vector<Move> m = it.m; const int T = playExact(*w, F, it.s, k, m, 128); if (T < limit) continue; State e; if (!replay(m, e) || e.pos != 63 || e.T != T) continue;
          lock_guard<mutex> g(mu); results.push_back({T, Families::name(F.list[k]), nm(last), it.m, m, it.known}); if (T > top) { top = T; printf("*** %d (board known for %.0f) with %s %s, after %.1f min\n", T, it.known, Families::name(F.list[k]).c_str(), nm(last).c_str(), (seconds() - t0) / 60); writeTour(out + ".best.txt", m, to_string(T) + " minutes"); fflush(stdout); } } }
      lock_guard<mutex> g(mu); if (seconds() - said > 60) { said = seconds(); int better = 0; for (auto& r : results) better += r.T > r.known; printf("%.1f min: %zu of %zu sets, %ld families, %ld walks, %zu results, %d better than their board was known for, top %d\n", (said - t0) / 60, (size_t)next, list.size(), (long)fams, (long)walks, results.size(), better, top); fflush(stdout); } } });
  for (auto& x : th) x.join(); sort(results.begin(), results.end(), [](const Res& a, const Res& b) { return a.T > b.T; }); ofstream f(out); for (auto& r : results) f << r.T << '\t' << r.fam << '\t' << r.last << '\t' << movesText(r.board) << '\n'; ofstream g(out + ".tours"); for (size_t i = 0; i < min<size_t>(3000, results.size()); i++) g << movesText(results[i].tour) << '\n';
  printf("done in %.1f min, %zu results, top:", (seconds() - t0) / 60, results.size()); for (size_t i = 0; i < min<size_t>(20, results.size()); i++) printf(" %d(%.0f)%s", results[i].T, results[i].known, results[i].fam.find_first_of(Families::SIGNS) == string::npos ? "" : "h"); printf("\n");
}
