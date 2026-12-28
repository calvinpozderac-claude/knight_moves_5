// freedance: what boards would be worth if the dance could go over its squares in any order, with free hops in between. Build with -DGENERAL.
//   ./build/freedance OUT.tsv [--hop 12] [--boards 1000] [--least 10240] [--seconds 4] [--threads 8] [--width 40] [--steps 600] [--start SQUARES] FILES...
// Annealing over the choice of the dance square of every pair and over the group in which it starts the dance (as many above as below). An upper bound for what
// hops can bring to a board, as far as the walk search finds the walks: the visits that the hops need are not paid. FILES: archive.tsv rows or tours.
// --hop H: every piece of the dance beyond the first costs H minutes, a square that no neighbour of the other group can share a wait with 130. A piece is a set
// of dance squares that hang together by single steps between the groups, so this is about what a dance with hops can really do.
// OUT: bound (without these costs), value of the board's own dance, squares and flipped squares of the bound, moves up to the board; best first.
#include "../src/boardvalue.h"
struct Item { vector<Move> m; State s; Board b; float known, own = -1e9, bound = -1e9, net = -1e9; u64 squares = 0, flip = 0; int pieces = 0; };
int main(int argc, char** argv) {
  string out, start = "3f3f3f0f0f030300"; vector<string> files; int most = 1000, threads = 8, width = 40, steps = 600; float least = 10240, hop = 0; double limit = 4;
  for (int i = 1; i < argc; i++) { string a = argv[i]; if (a == "--boards") most = atoi(argv[++i]); else if (a == "--least") least = atof(argv[++i]); else if (a == "--seconds") limit = atof(argv[++i]); else if (a == "--threads") threads = atoi(argv[++i]); else if (a == "--width") width = atoi(argv[++i]); else if (a == "--steps") steps = atoi(argv[++i]); else if (a == "--start") start = argv[++i]; else if (a == "--hop") hop = atof(argv[++i]); else if (out.empty()) out = a; else files.push_back(a); }
  initTables(), initDance(); AnyNet wn; if (!wn.load(string(getenv("DATA") ? getenv("DATA") : "data") + WALKNET)) return printf("no network\n"), 1; const u64 usual = strtoull(start.c_str(), nullptr, 16);
  vector<Item> items; unordered_set<u64> seen;
  for (auto& file : files) { ifstream f(file); for (string row; getline(f, row);) { if (row.empty() || row[0] == '#') continue; vector<string> c; stringstream ss(row); for (string x; getline(ss, x, '\t');) c.push_back(x); const bool line = c.size() >= 4; if (line && atof(c[0].c_str()) < least) continue;
      auto all = parseMoves(line ? c[3] : row); Item it; it.known = line ? atof(c[0].c_str()) : 0; it.squares = line ? strtoull(c[1].c_str(), nullptr, 16) : usual; State s = startState(), t; bool ok = false;
      for (auto& x : all) { const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))); if (x.w % n || !step(s, x.w / n, x.q, t)) break; s = t; it.m.push_back(x); if (line ? it.m.size() < all.size() : it.m.size() < 40) continue; if (readBoard(s, it.b)) { ok = true; break; } if (it.m.size() > 75) break; }
      if (!ok) continue; if (!line) { State e; if (replay(all, e)) it.known = e.T; } it.s = s; if (seen.insert(hashState(s)).second) items.push_back(it); } }
  sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.known > b.known; }); if ((int)items.size() > most) items.resize(most); printf("%zu boards\n", items.size()); fflush(stdout);
  struct Dance { int8_t sq[32]; bool up[32]; };   // for every pair 1..31 the square that dances (0: none), and its group
  static constexpr int LAST = 61;
  atomic<size_t> next{0}; vector<thread> th; atomic<long> evals{0}; mutex mu; const double t0 = seconds(); double said = t0;
  for (int t = 0; t < threads; t++) th.emplace_back([&, t] { mt19937_64 r(t * 977 + 5); auto w = make_unique<AnyWalk>(); w->net = &wn; Families F; F.list.resize(1); auto uni = [&] { return (r() >> 11) * 0x1.0p-53; };
    for (size_t i; (i = next++) < items.size();) { Item& it = items[i];
      auto family = [&](const Dance& d) { Families::Family fam; fam.free = true, fam.from = fam.n = fam.few = 0, fam.squares = 0, fam.last = LAST, fam.end = 2, fam.bonus = 0; int m = 0, u = 0; for (int k = 1; k < 32; k++) if (d.sq[k]) m++, u += d.up[k], fam.squares |= 1ULL << d.sq[k]; fam.m = m, fam.lastUp = m % 2; if (u != (m + 1) / 2 || !(fam.squares >> LAST & 1)) return false;
        const int low = Families::lowerColour(fam); for (int k = 1; k < 32; k++) if (const int q = d.sq[k]) if ((((q % 8 + q / 8) & 1) != low) != d.up[k]) fam.flip |= 1ULL << q; if (fam.flip >> LAST & 1) return false; for (int k = 0; k < 32; k++) { const int q = fam.squares >> k & 1 ? k : fam.squares >> (63 - k) & 1 ? 63 - k : -1; fam.choice[k] = q < 0 ? 2 : (q != k) + 3 * (int)(fam.flip >> q & 1); } F.list[0] = fam; return true; };
      int pieces = 0;
      auto cost = [&](const Dance& d) { if (hop <= 0) return 0.f; u64 U = 0, L = 0; for (int k = 1; k < 32; k++) if (d.sq[k]) (d.up[k] ? U : L) |= 1ULL << d.sq[k]; pieces = 0; int alone = 0, ends = 0; for (u64 rest = U | L; rest;) { u64 seen = rest & -rest; for (u64 last = 0; last != seen;) { last = seen; for (u64 t = seen; t; t &= t - 1) { const int q = __builtin_ctzll(t); seen |= STEP1[q] & (U >> q & 1 ? L : U); } } rest &= ~seen; pieces++; if (PC(seen) == 1) alone++; int e = 0; for (u64 t = seen; t; t &= t - 1) { const int q = __builtin_ctzll(t); e += PC(STEP1[q] & (U >> q & 1 ? L : U)) == 1; } ends += max(0, e - 2); }
        return hop * (pieces - 1) + 130 * alone + hop * ends; };
      auto value = [&](const Dance& d, int wd) { if (!family(d) || !h8Fits(it.b, F.list[0])) return -1e9f; w->part[0].forget(), w->part[1].forget(); evals++; const float v = predict(*w, F, it.s, it.b, 0, wd) - cost(d); return v; };
      Dance base; memset(&base, 0, sizeof base); for (int k = 1; k < 32; k++) { const int q = it.squares >> k & 1 ? k : it.squares >> (63 - k) & 1 ? 63 - k : 0; if (q) base.sq[k] = q, base.up[k] = ((q % 8 + q / 8) & 1) != ((LAST % 8 + LAST / 8) & 1); }
      const float own = value(base, 300); Dance best = base; float top = own; const double begin = seconds();
      while (seconds() - begin < limit) { Dance d = base; float v = value(d, width), high = v; Dance h = d; const float heat = 8 + 30 * uni();
        for (int k = 0; k < steps && seconds() - begin < limit; k++) { const float T = heat * pow(0.05f, k / (float)steps); Dance x = d; const int what = r() % 10; vector<int> U, L, none; for (int j = 1; j < 32; j++) (!x.sq[j] ? none : x.up[j] ? U : L).push_back(j); if (U.empty() || L.empty()) break;
          for (int n = 1 + (r() % 3 == 0); n; n--) { const int a = U[r() % U.size()], b = L[r() % L.size()];
            if (what < 6) { if (x.sq[a] != LAST && x.sq[b] != LAST) swap(x.up[a], x.up[b]); }                                  // two squares change groups
            else if (what < 8) { const int j = r() % 2 ? a : b; if (x.sq[j] != LAST && it.b.visits[63 - x.sq[j]] >= 2) x.sq[j] = 63 - x.sq[j]; }   // the opposite square dances
            else if (!none.empty()) { const int j = r() % 2 ? a : b, e = none[r() % none.size()]; if (x.sq[j] && x.sq[j] != LAST) { x.sq[e] = it.b.visits[e] >= it.b.visits[63 - e] ? e : 63 - e, x.up[e] = x.up[j], x.sq[j] = 0; none.clear(); } } }
          const float y = value(x, width); if (y >= v || uni() < exp((y - v) / T)) d = x, v = y; if (v > high) high = v, h = d; }
        if (high > top - 25) { const float y = value(h, 300); if (y > top) top = y, best = h; } }
      it.own = own, it.net = top, it.bound = top + cost(best), it.pieces = pieces; family(best); it.squares = F.list[0].squares, it.flip = F.list[0].flip;
      lock_guard<mutex> g(mu); if (seconds() - said > 60) { said = seconds(); float m = 0; int n = 0; for (auto& y : items) m = max(m, y.net), n += y.net > 10388; printf("%.1f min: %zu boards, %ld evaluations, best bound %.0f, %d above 10388\n", (said - t0) / 60, (size_t)next, (long)evals, m, n); fflush(stdout); } } });
  for (auto& x : th) x.join(); sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.net > b.net; }); ofstream f(out); for (auto& it : items) if (it.bound > 0) { char x[80]; snprintf(x, sizeof x, "%llx/%llx", (unsigned long long)it.squares, (unsigned long long)it.flip); f << (int)it.bound << '\t' << (int)it.own << '\t' << x << '\t' << movesText(it.m) << '\t' << (int)it.known << '\t' << it.pieces << '\t' << (int)it.net << '\n'; }
  printf("done in %.1f min, %ld evaluations; bounds (own value):", (seconds() - t0) / 60, (long)evals); for (size_t i = 0; i < min<size_t>(30, items.size()); i++) printf(" %.0f(%.0f)%d", items[i].bound, items[i].own, items[i].pieces); printf("\n");
}
