// middle: a line from move FROM on, with the same levels and depths of its waits, on every possible square and over every possible way.
// Nothing is sampled as long as a stage has fewer than KEEP positions. Then every grouping that comes out is judged with one more visit
// everywhere, and all variants of the best ones as they are.
//   ./build/middle OUT.tsv LINE.tsv FROM NET.bin [extra 0: moves more in total] [keep 1500000] [groupings 3000] [walks 400000] [threads 14] [row 1] [stage 0] [squares] [N]
// squares, N: from the N-th wait on these squares must stand with h8, for example b6,c7 25
// stage N: only write the lines up to the N-th wait (all positions there) to OUT, as starts for lab/bigbeam.cpp
#include "../src/boardvalue.h"
#include "../src/valuenet.h"
struct Back { int par; int8_t n, path[7]; };
template <class F> static void par(int threads, size_t n, size_t grain, F&& f) {
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++) th.emplace_back([&, t] { for (size_t a; (a = next.fetch_add(grain)) < n;) f(t, a, min(n, a + grain)); });
  for (auto& x : th) x.join();
}
int main(int argc, char** argv) {
  initTables(), initDance();
  Families F;
  F.build();
  AnyNet wn;
  if (!wn.load(string("data") + WALKNET)) return 1;
  auto arg = [&](int i, long d) { return argc > i ? atol(argv[i]) : d; };
  const string out = argv[1];
  const int from = atoi(argv[3]), extra = arg(5, 0), threads = arg(9, 14), rowNo = arg(10, 1), stage = arg(11, 0), with = arg(13, 0);
  vector<int> low;
  if (argc > 12) { stringstream ss(argv[12]); for (string x; getline(ss, x, ',');) low.push_back((x[1] - '1') * 8 + x[0] - 'a'); }
  const size_t keep = arg(6, 1500000), groupings = arg(7, 3000), walks = arg(8, 400000);
  ifstream in(argv[2]);
  string row;
  vector<string> c;
  for (int k = 0; getline(in, row);) {
    if (row.empty() || row[0] == '#' || ++k < rowNo) continue;
    stringstream ss(row);
    for (string x; getline(ss, x, '\t');) c.push_back(x);
    break;
  }
  const int family = F.find(c[1], c[2]);
  const auto& f = F.list[family];
  const auto line = parseMoves(c[3]);
  vector<Move> head(line.begin(), line.begin() + from);
  State s0;
  replay(head, s0);
  struct Sit { int z, D, len, at; };  // at: moves made before it
  vector<Sit> sits;
  {
    State s = s0, o;
    for (size_t k = from; k < line.size(); k++) {
      const int n = PC(atLevel(s.z, s.z[s.pos]) & ~(1ULL << (63 - s.pos))), D = line[k].w / n;
      if (D || sits.empty()) sits.push_back({s.z[s.pos], D, 0, (int)k});
      sits.back().len++;
      step(s, D, line[k].q, o);
      s = o;
    }
  }
  printf("%zu waits from move %d (%s at level %d) to move %zu\n", sits.size(), from, nm(s0.pos).c_str(), s0.z[s0.pos], line.size());
  vector<State> cur{s0};
  vector<vector<Back>> hist;
  u64 r = 99991;
  for (size_t k = 0; k < sits.size(); k++) {
    const bool end = k + 1 == sits.size();
    const int longest = min(7, sits[k].len + (end ? 0 : extra)), least = end ? sits[k].len : 1;
    const int SH = 256;
    vector<mutex> lock(SH);
    vector<unordered_set<u64>> met(SH);
    auto fits = [&](const State& o, size_t k) {
      if ((int)k + 2 < with) return true;
      for (int q : low) if (o.z[q] != o.z[63]) return false;
      return true;
    };
    vector<vector<pair<State, Back>>> part(threads);
    par(threads, cur.size(), 64, [&](int t, size_t a, size_t b) {
      for (size_t n = a; n < b; n++) {
        Back way{(int)n, 0, {}};
        auto go = [&](auto& self, const State& s, int at, int D) -> void {
          for (int q : neighbours[s.pos]) {
            State o;
            if (q == 63 || !step(s, D, q, o)) continue;
            way.path[at] = q;
            if (at + 1 >= least && (end || (o.z[q] == sits[k + 1].z && o.jj <= sits[k + 1].at + extra)) && fits(o, k)) {
              const u64 h = hashState(o);
              bool isNew;
              { lock_guard<mutex> g(lock[h % SH]); isNew = met[h % SH].insert(h).second; }
              if (isNew) way.n = at + 1, part[t].push_back({o, way});
            }
            if (at + 1 < longest && (end || o.jj < sits[k + 1].at + extra)) self(self, o, at + 1, 0);
          }
        };
        go(go, cur[n], 0, sits[k].D);
      }
    });
    size_t all = 0;
    for (auto& x : part) all += x.size();
    vector<State> nx;
    vector<Back> h;
    const double share = all > keep ? keep / (double)all : 1;
    nx.reserve(min(all, keep) + 1000), h.reserve(min(all, keep) + 1000);
    for (auto& x : part) {
      for (auto& y : x) if (share >= 1 || (rng(r) >> 11) * 0x1.0p-53 < share) nx.push_back(y.first), h.push_back(y.second);
      vector<pair<State, Back>>().swap(x);
    }
    cur.swap(nx);
    hist.push_back(h);
    printf("  wait %zu at level %d, %d deep: %zu positions%s\n", k + 1, sits[k].z, sits[k].D, all, share < 1 ? " (a random part is kept)" : "");
    fflush(stdout);
    if (cur.empty()) return 1;
    if (stage && (int)k + 2 == stage) {
      ofstream g(out);
      for (size_t e = 0; e < cur.size(); e++) {
        if (cur[e].in) continue;
        vector<const Back*> p;
        for (int q = (int)hist.size() - 1, n = e; q >= 0; q--) p.push_back(&hist[q][n]), n = hist[q][n].par;
        vector<Move> m = head;
        State s = s0, o;
        for (size_t q = 0; q < p.size(); q++) {
          const Back& y = *p[p.size() - 1 - q];
          for (int a = 0; a < y.n; a++) step(s, a ? 0 : sits[q].D, y.path[a], o), m.push_back({o.T - s.T, y.path[a]}), s = o;
        }
        g << movesText(m) << '\n';
      }
      printf("%zu positions before wait %d written\n", cur.size(), stage);
      return 0;
    }
  }
  unordered_map<u64, vector<int>> byHeights;
  size_t boards = 0;
  Board b;
  for (int n = 0; n < (int)cur.size(); n++)
    if (!cur[n].in && readBoard(cur[n], b) && h8Fits(b, f) && roughLoss(b, f) <= mostLoss(b)) byHeights[hashHeights(cur[n].z)].push_back(n), boards++;
  vector<pair<float, const vector<int>*>> group;
  for (auto& [h, list] : byHeights) group.push_back({0, &list});
  vector<unique_ptr<AnyWalk>> wk(threads);
  for (auto& w : wk) w = make_unique<AnyWalk>(), w->net = &wn;
  par(threads, group.size(), 4, [&](int t, size_t a, size_t e) {
    for (size_t i = a; i < e; i++) {
      const auto& list = *group[i].second;
      float v = -1e9;
      for (int k = 0; k < 2; k++) {
        const State& u = cur[list[(k * 7919) % list.size()]];
        Board x;
        readBoard(u, x);
        for (int q = 1; q < 63; q++) if (!(f.squares >> q & 1) && !(x.out >> q & 1)) x.visits[q] = min(3, x.visits[q] + 1), x.missing[q] = max(0, x.missing[q] - 1);
        v = max(v, predict(*wk[t], F, u, x, family, 60));
      }
      group[i].first = -v;
    }
  });
  sort(group.begin(), group.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  printf("%zu boards in %zu groupings; worth with one more visit everywhere:", boards, group.size());
  for (size_t k = 0; k < min<size_t>(12, group.size()); k++) printf(" %.0f", -group[k].first);
  printf("\n");
  fflush(stdout);
  {  // the best groupings with their variants: worth with more visits, line, worth as it is, number of the grouping
    ofstream q(out + ".groupings.tsv");
    for (size_t k = 0; k < min<size_t>(40, group.size()); k++) {
      const auto& list = *group[k].second;
      vector<pair<float, int>> v(min<size_t>(list.size(), 20000));
      par(threads, v.size(), 8, [&](int t, size_t a, size_t e) {
        for (size_t i = a; i < e; i++) {
          Board x;
          readBoard(cur[list[i]], x);
          v[i] = {-predict(*wk[t], F, cur[list[i]], x, family, 25), list[i]};
        }
      });
      sort(v.begin(), v.end());
      for (size_t i = 0; i < min<size_t>(k < 6 ? 60 : 10, v.size()); i++) {
        vector<const Back*> p;
        for (int a = (int)hist.size() - 1, n = v[i].second; a >= 0; a--) p.push_back(&hist[a][n]), n = hist[a][n].par;
        vector<Move> m = head;
        State s = s0, o;
        for (size_t a = 0; a < p.size(); a++) {
          const Back& y = *p[p.size() - 1 - a];
          for (int z = 0; z < y.n; z++) step(s, z ? 0 : sits[a].D, y.path[z], o), m.push_back({o.T - s.T, y.path[z]}), s = o;
        }
        q << (int)-group[k].first << '\t' << c[1] << '\t' << c[2] << '\t' << movesText(m) << '\t' << (int)-v[i].first << '\t' << k << '\t' << list.size() << '\n';
      }
    }
  }
  if (group.size() > groupings) group.resize(groupings);
  vector<pair<float, int>> cand;
  for (auto& [v, list] : group) {
    const size_t some = max<size_t>(30, walks / group.size() * 2);
    for (size_t k = 0; k < min(some, list->size()); k++) cand.push_back({0, (*list)[some < list->size() ? rng(r) % list->size() : k]});
  }
  if (cand.size() > walks) cand.resize(walks);
  const int widths[4] = {25, 100, 700, 4000};
  const size_t limits[4] = {cand.size(), max<size_t>(400, cand.size() / 15), max<size_t>(100, cand.size() / 200), 40};
  for (int q = 0; q < 4; q++) {
    sort(cand.begin(), cand.end());
    if (cand.size() > limits[q]) cand.resize(limits[q]);
    par(threads, cand.size(), 4, [&](int t, size_t a, size_t e) {
      for (size_t i = a; i < e; i++) {
        Board x;
        readBoard(cur[cand[i].second], x);
        const float v = -predict(*wk[t], F, cur[cand[i].second], x, family, widths[q]);
        cand[i].first = q ? min(cand[i].first, v) : v;
      }
    });
  }
  sort(cand.begin(), cand.end());
  printf("best boards as they are:");
  for (size_t k = 0; k < min<size_t>(12, cand.size()); k++) printf(" %.0f", -cand[k].first);
  printf("\n");
  ofstream g(out);
  int top = 0;
  for (auto& x : cand) {
    vector<const Back*> p;
    for (int k = (int)hist.size() - 1, n = x.second; k >= 0; k--) p.push_back(&hist[k][n]), n = hist[k][n].par;
    vector<Move> m = head;
    State s = s0, o;
    for (size_t k = 0; k < p.size(); k++) {
      const Back& y = *p[p.size() - 1 - k];
      for (int q = 0; q < y.n; q++) step(s, q ? 0 : sits[k].D, y.path[q], o), m.push_back({o.T - s.T, y.path[q]}), s = o;
    }
    Board z;
    readBoard(cur[x.second], z);
    predict(*wk[0], F, cur[x.second], z, family, 4000);
    vector<Move> tour = m;
    const int T = playExact(*wk[0], F, cur[x.second], family, tour, 64);
    if (T <= 0) continue;
    g << T << '\t' << c[1] << '\t' << c[2] << '\t' << movesText(m) << '\n';
    if (T > top) top = T, writeTour(out + ".best.txt", tour, to_string(T) + " minutes");
  }
  printf("best tour played: %d\n", top);
}
