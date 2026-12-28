// reserve: what the known boards are worth if one visit of a square is kept for later (for example g8 for the last step before h8). Build with -DGENERAL.
//   ./build/reserve OUT.tsv SQUARE GAIN [--boards 7000] [--least 10200] [--threads 8] [--width 300] [--breaks 2] [--sets ..] FILES...      GAIN: minutes that the kept visit brings
// OUT: value with the visit kept (gain included), value without, family, last square, moves up to the board.
#include "../src/boardvalue.h"
struct Item { vector<Move> m; State s; Board b; float known; float with = -1e9, without = -1e9; int fw = -1; };
int main(int argc, char** argv) {
  string out, sq, names = "3f3f3f0f0f030300:f8"; float gain = 18, least = 10200; vector<string> files; int most = 7000, threads = 8, width = 300, breaks = 0, pos = 0;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--boards") most = atoi(argv[++i]); else if (a == "--least") least = atof(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (a == "--width") width = atoi(argv[++i]); else if (a == "--breaks") breaks = atoi(argv[++i]); else if (a == "--sets") names = argv[++i]; else if (pos == 0) out = a, pos++; else if (pos == 1) sq = a, pos++; else if (pos == 2) gain = atof(a.c_str()), pos++; else files.push_back(a); }
  initTables(), initDance(); AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1; const int g = (sq[1] - '1') * 8 + sq[0] - 'a';
  Families F; stringstream ss0(names); for (string x; getline(ss0, x, ',');) { const u64 h = strtoull(x.c_str(), nullptr, 16); const int last = (x[x.size() - 1] - '1') * 8 + x[x.size() - 2] - 'a'; for (int k = 0; k <= breaks; k++) F.add(Families::findBreaks(h, last, k)); } printf("%zu families\n", F.list.size());
  vector<Item> items; unordered_set<u64> seen;
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); const bool line = c.size() >= 4; if (line && atof(c[0].c_str()) < least) continue;
      auto all = parseMoves(line ? c[3] : row); Item it; it.known = line ? atof(c[0].c_str()) : 0; State s = startState(), t; bool ok = false;
      for (auto& x : all) { const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); if (x.w % n || !step(s, x.w / n, x.q, t)) break; s = t; it.m.push_back(x); if (line ? it.m.size() < all.size() : it.m.size() < 40) continue; if (readBoard(s, it.b)) { ok = true; break; } if (it.m.size() > 75) break; }
      if (!ok || it.b.visits[g] < 1) continue; it.s = s; if (seen.insert(hashState(s)).second) items.push_back(it); } }
  sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.known > b.known; }); if ((int)items.size() > most) items.resize(most); printf("%zu boards with a visit left on %s\n", items.size(), sq.c_str()); fflush(stdout);
  atomic<size_t> next{0}; vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&] { auto w = make_unique<AnyWalk>(); w->net = &wn; for (size_t i; (i = next++) < items.size();) { Item& it = items[i]; Board b = it.b; b.visits[g]--, b.missing[g]++;
      vector<pair<float, int>> r; for (int k = 0; k < (int)F.list.size(); k++) { if (!h8Fits(b, F.list[k]) || roughLoss(b, F.list[k]) > mostLoss(b)) continue; r.push_back({-predict(*w, F, it.s, b, k, F.list.size() > 1 ? 40 : width), k}); } sort(r.begin(), r.end()); if (r.size() > 4) r.resize(4);
      for (auto& [v, k] : r) { const float u = predict(*w, F, it.s, b, k, width); if (u > it.with) it.with = u, it.fw = k; it.without = max(it.without, predict(*w, F, it.s, it.b, k, width)); } } });
  for (auto& x : th) x.join(); sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.with > b.with; }); ofstream f(out); int n = 0; for (auto& it : items) if (it.fw >= 0) f << (int)(it.with + gain) << '\t' << Families::name(F.list[it.fw]) << '\t' << nm(F.list[it.fw].last) << '\t' << movesText(it.m) << '\t' << (int)it.without << '\n';
  int better = 0; for (auto& it : items) better += it.with + gain > it.without + 1; printf("%d of %zu boards are better with the visit kept; best with / without:", better, items.size()); for (auto& it : items) if (n++ < 20) printf(" %.0f/%.0f", it.with + gain, it.without); printf("\n");
}
