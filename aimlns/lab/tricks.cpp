// tricks: tours of another program (general/evolve) that are longer than anything the walk and dance model finds from the same board with the same dance
// squares. What they do that the model does not know is a trick worth adding. Build with -DGENERAL.
//   ./build/tricks OUT.txt [--least 10000] [--most 3000] [--per 4] [--threads 8] [--breaks 2] [--width 1000] FILES...
// OUT: gain, minutes of the tour, minutes of the model, jump of the board, best family of the model, dance squares and end of the tour, the tour; largest gain first.
#include "../src/boardvalue.h"
struct Item { vector<Move> all, m; State s; Board b; int T = 0, model = 0; string fam = "none"; u64 squares = 0; int last = 0; float guess = 0; };
int main(int argc, char** argv) {
  string out; vector<string> files; int least = 10000, most = 3000, threads = 8, breaks = 2, per = 4, width = 1000;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--least") least = atoi(argv[++i]); else if (a == "--most") most = atoi(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (a == "--breaks") breaks = atoi(argv[++i]); else if (a == "--per") per = atoi(argv[++i]); else if (a == "--width") width = atoi(argv[++i]); else if (out.empty()) out = a; else files.push_back(a); }
  initTables(), initDance(); AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return 1;
  map<u64, Item> byBoard;
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] != '(') continue; Item it; it.all = parseMoves(row); State s = startState(), t, e; if (!replay(it.all, e) || e.pos != 63 || e.T < least) continue; it.T = e.T; bool ok = false; int waits[64] = {}, once[64] = {};
      for (auto& x : it.all) { const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); const int p = s.pos; if (x.w % n || !step(s, x.w / n, x.q, t)) break; s = t; if (ok) { if (x.w / n >= 4) waits[p]++; else if (x.w / n == 3) once[p]++; continue; } it.m.push_back(x); if (it.m.size() >= 40 && readBoard(s, it.b)) ok = true, it.s = s; }
      if (!ok || it.m.size() > 90) continue; for (int q = 1; q < 63; q++) if (waits[q]) it.squares |= 1ULL << q; for (int q = 1; q < 63; q++) if (!waits[q] && once[q] && !(it.squares >> (63 - q) & 1) && !once[63 - q]) it.squares |= 1ULL << q;
      it.last = it.all[it.all.size() - 2].q; auto& y = byBoard[hashState(it.s) ^ it.squares * 0x9E3779B97F4A7C15ULL]; if (y.T < it.T) y = it; } }
  vector<Item> items; { vector<Item> all; for (auto& [k, x] : byBoard) all.push_back(x); sort(all.begin(), all.end(), [](const Item& a, const Item& b) { return a.T > b.T; }); map<pair<u64, int>, int> n; for (auto& it : all) if (n[{it.squares, it.last}]++ < per) items.push_back(it); }
  if ((int)items.size() > most) items.resize(most); if (items.empty()) return printf("no boards\n"), 1; printf("%zu boards of tours from %d to %d\n", items.size(), items[0].T, items.back().T); fflush(stdout);
  atomic<size_t> next{0}; vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&] { auto w = make_unique<AnyWalk>(); w->net = &wn; for (size_t i; (i = next++) < items.size();) { Item& it = items[i]; Families F; F.viaEnds = false;
      for (int last : {61, 62, 55, 47, 52, 45, 0, 38, 18, 20}) for (int k = 0; k <= breaks; k++) F.add(Families::findBreaks(it.squares, last, k));
      vector<pair<float, int>> r; for (int k = 0; k < (int)F.list.size(); k++) if (h8Fits(it.b, F.list[k])) r.push_back({-predict(*w, F, it.s, it.b, k, 40), k}); sort(r.begin(), r.end()); if (r.size() > 12) r.resize(12); for (auto& [v, k] : r) v = min(v, -predict(*w, F, it.s, it.b, k, 300)); sort(r.begin(), r.end()); if (r.size() > 3) r.resize(3);
      for (auto& [v, k] : r) { const float u = predict(*w, F, it.s, it.b, k, width); vector<Move> m = it.m; const int T = playExact(*w, F, it.s, k, m, 400); if (T > it.model) it.model = T, it.fam = Families::name(F.list[k]) + " " + nm(F.list[k].last) + (F.list[k].via > 0 ? ">" + nm(F.list[k].via) : ""), it.guess = u; } } });
  for (auto& x : th) x.join(); sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.T - a.model > b.T - b.model; }); ofstream f(out); map<int, int> h; for (auto& it : items) { char x[40]; snprintf(x, sizeof x, "%llx", (unsigned long long)it.squares); f << it.T - it.model << '\t' << it.T << '\t' << it.model << '\t' << it.m.size() << '\t' << it.fam << '\t' << x << ' ' << PC(it.squares) << ' ' << nm(it.last) << '\t' << movesText(it.all) << '\n'; h[max(-200, min(200, (int)floor((it.T - it.model) / 5.) * 5))]++; }
  printf("minutes that the tour is longer than the model:"); for (auto& [k, n] : h) printf(" %+d:%d", k, n); printf("\n");
}
