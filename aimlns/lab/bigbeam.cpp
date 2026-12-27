// bigbeam: one very wide beam for the merge instead of many small ones, with the same two networks and the look ahead.
//
//   ./build/bigbeam OUT.tsv --run DIR --families LIST [--start FILE|root] [--cut N] [--width 1000000] [--keep 3] [--shape 30]
//        [--last 60] [--noise 0] [--walks 60000] [--threads 24] [--least 9900] [--seed 1] [--through 1] [--relaxed 10400] [--per-start 3000]
//
// DIR has net.bin, merge1.bin and merge2.bin of a boards run. LIST: families like 3f3f0f0f0f0f0300:f8,... or @N for the N best ones
// in DIR/archive.tsv. FILE: lines (openings, or tsv rows) of which the first N moves are used. Every board that the beam meets gets a
// guess of the board network, the best `walks` per jump a narrow walk search, the best of those wider ones and other families.
#include <bits/stdc++.h>
#include <immintrin.h>
#define private public
#include "../src/mergebeam.h"
#undef private
#include "../src/boardvalue.h"

struct Small { float sc; int par; int8_t D; uint8_t q; u64 up; };
struct Step { int par; int16_t w; int8_t q; };
struct Line { float value; int family; vector<Move> moves; };

template <class F> static void par(int threads, size_t n, size_t grain, F&& f) {
  atomic<size_t> next{0};
  vector<thread> th;
  for (int t = 0; t < threads; t++)
    th.emplace_back([&, t] { for (size_t a; (a = next.fetch_add(grain)) < n;) f(t, a, min(n, a + grain)); });
  for (auto& x : th) x.join();
}

int main(int argc, char** argv) {
  string out, run, list, startFile = "root";
  size_t width = 1000000;
  float merit = 1e9;  // boards with so many minutes (less 19.5 for every jump after the 47th) are compared with all families
  int deepest = 9, openDepth = 3, openTotal = 4;
  int levels = 0;   // 1: a line per jump
  int perStart = 1 << 30;  // most positions per jump that come from one start line
  float relaxed = 0;  // boards that would be worth so much with one more visit on every square off the dance go to OUT.relaxed.tsv,
                      // one line for all with the same heights; lab/reroute.cpp then looks for ways that leave the right visits
  int byLook = 0;   // 1: rank by minutes + look ahead only, for positions the second network was not trained for
  int census = 0;   // so many boards of every rank band (by the guess of the board network) are played with width 300, to see what the ranking hides
  string lessonFile;  // the boards of the census with their values (width 300) as lessons for the board network, see lab/valuetrain.cpp
  int full = 0;     // 1: every one of the `walks` boards of a jump gets a walk search of width 300 at once, the best 3 % one of 2,500
  int through = 0;  // 1: boards are not the end, the beam goes on from them with all real moves
  int cut = 999, keep = 3, shape = 30, last = 60, walks = 60000, threads = 24, breaks = 0, collectFrom = 38;
  float noise = 0, least = 9900;
  u64 seed = 1;
  for (int i = 1; i < argc; i++) {
    string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a.compare(0, 2, "--")) { out = a; continue; }
    i++;
    if (a == "--run") run = v;
    else if (a == "--families") list = v;
    else if (a == "--start") startFile = v;
    else if (a == "--cut") cut = stoi(v);
    else if (a == "--width") width = stoll(v);
    else if (a == "--keep") keep = stoi(v);
    else if (a == "--shape") shape = stoi(v);
    else if (a == "--last") last = stoi(v);
    else if (a == "--noise") noise = stof(v);
    else if (a == "--walks") walks = stoi(v);
    else if (a == "--threads") threads = stoi(v);
    else if (a == "--least") least = stof(v);
    else if (a == "--breaks") breaks = stoi(v);
    else if (a == "--relaxed") relaxed = stof(v);
    else if (a == "--per-start") perStart = stoi(v);
    else if (a == "--levels") levels = stoi(v);
    else if (a == "--by-look") byLook = stoi(v);
    else if (a == "--through") through = stoi(v);
    else if (a == "--census") census = stoi(v);
    else if (a == "--full") full = stoi(v);
    else if (a == "--lessons") lessonFile = v;
    else if (a == "--merit") merit = stof(v);
    else if (a == "--deepest") deepest = stoi(v);
    else if (a == "--open") openDepth = stoi(v), openTotal = 2 * openDepth;
    else if (a == "--seed") seed = stoull(v);
    else return fprintf(stderr, "unknown option %s\n", a.c_str()), 1;
  }
  initTables(), initDance();
  Families F;
  F.build();
  if (breaks) {
    vector<tuple<float, u64, int>> order;
    for (auto& x : Families::dancesOf({run + "/archive.tsv"})) order.push_back({-x.second.first, x.first.first, x.first.second});
    sort(order.begin(), order.end());
    vector<tuple<u64, int, int>> sets;
    for (int i = 0; i < min<int>(breaks, order.size()); i++)
      for (int k = 1; k <= 2; k++) sets.push_back({get<1>(order[i]), get<2>(order[i]), k});
    printf("%d families with breaks\n", F.addBreaks(sets, threads));
  }
  AnyNet wn;
  ValueNet vn;
  MergeNet first, second;
  if (!wn.load(string("data") + WALKNET) || !vn.load(run + "/net.bin") || !first.load(run + "/merge1.bin") || !second.load(run + "/merge2.bin"))
    return fprintf(stderr, "a network is missing\n"), 1;
  vector<int> families;
  if (list[0] == '@') {
    map<int, float> best;
    ifstream f(run + "/archive.tsv");
    for (string row; getline(f, row);) {
      vector<string> c;
      stringstream ss(row);
      for (string x; getline(ss, x, '\t');) c.push_back(x);
      if (c.size() != 4 || row[0] == '#') continue;
      const int k = F.find(c[1], c[2]);
      if (k >= 0) best[k] = max(best[k], stof(c[0]));
    }
    vector<pair<float, int>> o;
    for (auto& x : best) o.push_back({-x.second, x.first});
    sort(o.begin(), o.end());
    int from = 0, n = 0;
    if (sscanf(list.c_str(), "@%d-%d", &from, &n) != 2) from = 0, n = stoi(list.substr(1));
    for (int k = from; k < min<int>(n, o.size()); k++) families.push_back(o[k].second);
  } else {
    stringstream ss(list);
    for (string x; getline(ss, x, ',');) {
      const int k = F.find(x.substr(0, x.size() - 3), x.substr(x.size() - 2));
      if (k < 0) return fprintf(stderr, "unknown family %s\n", x.c_str()), 1;
      families.push_back(k);
    }
  }
  vector<vector<Move>> start;
  if (startFile == "root") start.push_back({});
  else {
    ifstream f(startFile);
    set<string> seen;
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      auto m = parseMoves(row);
      if ((int)m.size() > cut) m.resize(cut);
      State s;
      if (!m.empty() && replay(m, s) && !s.in && seen.insert(movesText(m)).second) start.push_back(m);
    }
  }
  printf("%zu families, %zu start lines, width %zu\n", families.size(), start.size(), width);
  vector<Line> lines, loose;  // the best of all beams; those of `relaxed`
  unordered_set<u64> judged;
  float top = 0;
  const double t00 = seconds();
  for (int family : families) {
    const auto& fam = F.list[family];
    const u64 dance = fam.squares;
    const double t0 = seconds();
    LookAhead look;
    look.set(vn, fam);
    int roles[64];
    MergeNet::roles(dance, look.wanted, roles);
    MergeBeam::Settings p;
    p.deepest = deepest, p.openDepth = openDepth, p.openTotal = openTotal;
    p.width = width, p.keep = keep, p.noise = noise, p.perShape = shape, p.seed = seed;
    vector<vector<pair<State, int>>> inj(110);
    int jmin = 999, jmax = 0;
    for (int i = 0; i < (int)start.size(); i++) {
      State u;
      replay(start[i], u);
      u.pat = i;
      u64 b0 = u.b0, b1 = u.b1;
      useVisit(b0, b1, u.pos);
      u.up = look.fresh(u.z, b0, b1);
      inj[start[i].size()].push_back({u, i});
      jmin = min(jmin, (int)start[i].size()), jmax = max(jmax, (int)start[i].size());
    }
    vector<State> cur;
    vector<int8_t> kind, before;
    vector<vector<Step>> hist(110);
    auto movesOf = [&](int l, int k) {
      vector<Move> x, b;
      while (true) {
        const Step& h = hist[l][k];
        if (h.par <= -2) { b = start[-2 - h.par]; break; }
        x.push_back({h.w, h.q});
        k = h.par, l--;
      }
      reverse(x.begin(), x.end());
      b.insert(b.end(), x.begin(), x.end());
      return b;
    };
    float best = 0;
    long boardsMet = 0, walksDone = 0, allCompared = 0, shapes = 0;
    unordered_set<u64> metShapes;
    int bestJump = 0, atLeast = 0;
    for (int j = jmin; j <= last && j < 109; j++) {
      if (ifstream(out + ".STOP").good()) break;  // also in the middle of a family
      auto chance = [&](const Cand& x) {
        if (noise <= 0) return 0.f;
        const u64 h = (((u64)x.par * 64 + x.q) * 16 + x.D + seed * 977 + j * 7919ULL) * 0x9E3779B97F4A7C15ULL;
        return noise * ((float)(h >> 40) / (1 << 24));
      };
      // the cut of the first network, from a sample of the parents
      float thr = -1e9;
      if (cur.size() > width / 4 && !byLook) {
        vector<vector<float>> sc(threads);
        const size_t groups = 400, per = 32;
        par(threads, groups, 1, [&](int t, size_t a, size_t b) {
          static thread_local Work w;
          for (size_t g = a; g < b; g++) {
            w.cs.clear(), w.rows.clear();
            const size_t at = (g * 0x9E3779B97F4A7C15ULL >> 8) % (cur.size() - per);
            for (size_t i = at; i < at + per; i++)
              if (through || kind[i] != 1) MergeBeam::expand(p, first, roles, dance, cur[i], i, j, w, chance);
            for (auto& x : w.cs) sc[t].push_back(x.sc);
          }
        });
        vector<float> all;
        for (auto& x : sc) all.insert(all.end(), x.begin(), x.end());
        const double share = (perStart < (1 << 29) ? 2.0 : 1.0) * width * keep / (all.size() * (double)cur.size() / (groups * per));
        if (share < 1) {
          const size_t k = all.size() * share;
          nth_element(all.begin(), all.begin() + k, all.end(), greater<float>());
          thr = all[k];
        }
      }
      vector<vector<Small>> part(threads);
      par(threads, cur.size(), 64, [&](int t, size_t a, size_t b) {
        static thread_local Work w;
        w.cs.clear(), w.rows.clear(), w.ups.clear();
        for (size_t i = a; i < b; i++)
          if (through || kind[i] != 1) MergeBeam::expand(p, first, roles, dance, cur[i], i, j, w, chance);
        size_t n = 0;
        for (auto& x : w.cs) if (x.sc >= thr) w.cs[n++] = x;
        w.cs.resize(n);
        if (!n) return;
        MergeBeam::lookAhead(second, roles, look, cur, w.cs, w, chance);
        for (auto& x : w.cs) {
          const float* f = &w.rows[(size_t)x.row * MergeScore::NF];
          part[t].push_back({byLook ? 100 * (f[MergeScore::LOOK] + f[MergeScore::LOOK + 2]) : x.sc, x.par, x.D, x.q, w.ups[x.up]});
        }
      });
      vector<Small> cs;
      size_t total = 0;
      for (auto& x : part) total += x.size();
      cs.reserve(total);
      for (auto& x : part) cs.insert(cs.end(), x.begin(), x.end()), vector<Small>().swap(x);
      auto better = [](const Small& x, const Small& y) { return x.sc > y.sc; };
      size_t look2 = min(cs.size(), perStart < (1 << 29) ? width * 4 : width * 2);
      if (cs.size() > look2) nth_element(cs.begin(), cs.begin() + look2, cs.end(), better), cs.resize(look2);
      sort(cs.begin(), cs.end(), better);
      vector<State> child(cs.size());
      vector<pair<u64, u64>> hash(cs.size());
      vector<int8_t> flag(cs.size());
      par(threads, cs.size(), 1024, [&](int, size_t a, size_t b) {
        for (size_t i = a; i < b; i++) {
          State& o = child[i];
          if (!step(cur[cs[i].par], cs[i].D, cs[i].q, o)) { flag[i] = -1; continue; }
          o.up = cs[i].up, o.sc = cs[i].sc;
          hash[i] = {hashState(o), hashShape(o)};
          flag[i] = j >= p.collectFrom && !o.in && MergeBeam::isBoard(o);
        }
      });
      vector<State> nx;
      nx.reserve(min(width, cs.size()) + inj[j].size() + 1000);
      HashCount h1, h2;
      h1.reset(min(width, cs.size()) * 2 + 1000), h2.reset(min(width, cs.size()) * 2 + 1000);
      auto& hs = hist[j];
      hs.clear();
      bool isNew;
      for (auto& x : inj[j]) {
        h1.at(hashState(x.first), isNew);
        if (!isNew) continue;
        nx.push_back(x.first), hs.push_back({-2 - x.second, 0, x.first.pos});
      }
      size_t open = 0, boards = 0;
      vector<int> of(start.size(), 0);
      for (size_t i = 0; i < cs.size() && nx.size() - boards < width; i++) {
        if (flag[i] < 0 || (child[i].in && open >= width * p.openShare)) continue;
        if (boards > width && flag[i]) continue;
        if (of[child[i].pat] >= perStart) continue;
        h1.at(hash[i].first, isNew);
        if (!isNew) continue;
        int* same = h2.at(hash[i].second, isNew);
        if (*same >= shape) continue;
        ++*same;
        of[child[i].pat]++;
        boards += flag[i], open += child[i].in != 0;
        hs.push_back({cs[i].par, (int16_t)(child[i].T - cur[cs[i].par].T), child[i].pos});
        nx.push_back(child[i]);
      }
      vector<State>().swap(child);
      cur.swap(nx);
      vector<State>().swap(nx);
      before.swap(kind);
      kind.assign(cur.size(), 0);
      if (cur.empty()) { if (j < jmax) continue; break; }
      if (j < collectFrom) continue;
      // boards of this level, as in MergeBeam::collect
      struct Pick { float first; int second, family; bool operator<(const Pick& o) const { return first < o.first; } };
      vector<vector<Pick>> found(threads);
      atomic<long> compared{0};
      par(threads, cur.size(), 512, [&](int t, size_t a, size_t b) {
        for (size_t i = a; i < b; i++) {
          const State& s = cur[i];
          if (s.in) continue;
          const int low = *min_element(s.z, s.z + 64), at = s.z[s.pos] - low;
          const int n0 = PC(atLevel(s.z, low)), n1 = PC(atLevel(s.z, low + 1)), n2 = PC(atLevel(s.z, low + 2)), above = 64 - n0 - n1 - n2;
          if (above > 3 || n0 < 8) continue;
          if (n2 >= 8 && n1 <= 6 ? at != 0 && at != 2 : n2 == 0 && n1 >= 8 ? at > 1 : true) continue;
          const int pr = hs[i].par, bf = pr >= 0 ? before[pr] : 0;
          kind[i] = 1 + above;
          if (!through && bf && bf <= 1 + above) continue;
          Board x;
          if (!readBoard(s, x)) continue;
          if (h8Fits(x, fam) && roughLoss(x, fam) <= mostLoss(x)) {
            float sum[ValueNet::D1];
            vn.firstLayer(x.code, fam.squares, fam.flip, fam.last, x.pos, x.up - x.low, sum);
            found[t].push_back({-(DANCE + x.minute + vn.rest(sum)), (int)i, family});
          }
          if (s.T - 19.5f * (j - 47) < merit) continue;
          compared++;
          static thread_local ValueNet::Table tables[2];
          for (int side = 0; side < 2; side++) vn.prepare(x.code, side, x.pos, x.up - x.low, tables[side]);
          Pick best[3] = {{1e9f, 0, -1}, {1e9f, 0, -1}, {1e9f, 0, -1}};
          for (int k = 0; k < (int)F.list.size(); k++) {
            const auto& g = F.list[k];
            if (k == family || !h8Fits(x, g) || roughLoss(x, g) > mostLoss(x)) continue;
            const float v = -(DANCE + x.minute + vn.eval(tables[ValueNet::sideOf(g.last)], g.choice, g.last));
            if (v >= best[2].first) continue;
            int q = 2;
            for (; q > 0 && best[q - 1].first > v; q--) best[q] = best[q - 1];
            best[q] = {v, (int)i, k};
          }
          for (auto& y : best) if (y.family >= 0) found[t].push_back(y);
        }
      });
      vector<Pick> bs;
      for (auto& x : found) bs.insert(bs.end(), x.begin(), x.end());
      boardsMet += bs.size(), allCompared += compared;
      sort(bs.begin(), bs.end());
      if (relaxed > 0) {
        vector<int> id;
        for (auto& x : bs)
          if (x.family == family && metShapes.insert(hashHeights(cur[x.second].z) ^ ZP[cur[x.second].pos]).second) id.push_back(x.second);
        shapes += id.size();
        vector<unique_ptr<AnyWalk>> wk(threads);
        for (auto& w : wk) w = make_unique<AnyWalk>(), w->net = &wn;
        vector<vector<Line>> more(threads);
        par(threads, id.size(), 8, [&](int t, size_t a, size_t b) {
          for (size_t i = a; i < b; i++) {
            const State& s = cur[id[i]];
            Board x;
            readBoard(s, x);
            for (int q = 1; q < 63; q++)
              if (!(dance >> q & 1) && !(x.out >> q & 1)) x.visits[q] = min(3, x.visits[q] + 1), x.missing[q] = max(0, x.missing[q] - 1);
            const float v = predict(*wk[t], F, s, x, family, 25);
            if (v >= relaxed) more[t].push_back({v, family, movesOf(j, id[i])});
          }
        });
        for (auto& x : more) loose.insert(loose.end(), x.begin(), x.end());
      }
      if (census) {
        const size_t edge[] = {0, 1000, 5000, 20000, 60000, 150000, 400000, 1000000, 4000000};
        vector<unique_ptr<AnyWalk>> wc(threads);
        for (auto& w : wc) w = make_unique<AnyWalk>(), w->net = &wn;
        for (int e = 0; e + 1 < 9 && edge[e] < bs.size(); e++) {
          const size_t lo = edge[e], hi = min(bs.size(), edge[e + 1]), n = min<size_t>(census, hi - lo);
          vector<float> v(n), narrow(n);
          par(threads, n, 4, [&](int t, size_t a, size_t b) {
            for (size_t i = a; i < b; i++) {
              const Pick& y = bs[lo + (hi - lo) * i / n];
              Board x;
              readBoard(cur[y.second], x);
              narrow[i] = predict(*wc[t], F, cur[y.second], x, y.family, 25), v[i] = predict(*wc[t], F, cur[y.second], x, y.family, 300);
              if (v[i] >= 10380) {  // a board that good: play it and show it
                vector<Move> tour = movesOf(j, y.second);
                const string line = movesText(tour);
                const int T = playExact(*wc[t], F, cur[y.second], y.family, tour, 64);
                static mutex mu;
                lock_guard<mutex> g(mu);
                printf("  FOUND jump %d predicted %.0f (width 25: %.0f) played %d %s %s | %s\n", j, v[i], narrow[i], T, Families::name(F.list[y.family]).c_str(), nm(F.list[y.family].last).c_str(), line.c_str());
                if (T > 0) writeTour(out + ".found" + to_string(T) + ".txt", tour, to_string(T) + " minutes");
                fflush(stdout);
              }
            }
          });
          if (!lessonFile.empty()) {
            ofstream f(lessonFile, ios::binary | ios::app);
            for (size_t i = 0; i < n; i++) {
              const Pick& y = bs[lo + (hi - lo) * i / n];
              Board x;
              readBoard(cur[y.second], x);
              const auto& g = F.list[y.family];
              Sample z;
              memset(&z, 0, sizeof z);
              memcpy(z.code, x.code, 64);
              z.squares = g.squares, z.flip = g.flip, z.last = g.last, z.pos = x.pos, z.offset = x.up - x.low, z.breaks = g.breaks;
              z.y = max(-1500.f, v[i] - x.minute - DANCE) / 300;
              f.write((const char*)&z, sizeof z);
            }
          }
          double lost = 0; int lostN = 0; for (size_t i = 0; i < n; i++) if (v[i] > 9900) lost += v[i] - max(9000.f, narrow[i]), lostN++;
          vector<float> z = v; sort(z.rbegin(), z.rend());
          int a1 = 0, a2 = 0, a3 = 0; for (float x : z) a1 += x >= 10000, a2 += x >= 10200, a3 += x >= 10300;
          printf("  census jump %d rank %zu-%zu (%zu played): best %.0f, 1%% %.0f, 10%% %.0f; 10000: %.2f%%, 10200: %.2f%%, 10300: %.2f%%; width 25 is %.0f behind\n", j, lo, hi, n, z[0], z[n / 100], z[n / 10], 100. * a1 / n, 100. * a2 / n, 100. * a3 / n, lost / max(1, lostN));
          fflush(stdout);
        }
      }
      if ((int)bs.size() > walks) bs.resize(walks);
      walksDone += bs.size();
      vector<unique_ptr<AnyWalk>> wk(threads);
      for (auto& w : wk) w = make_unique<AnyWalk>(), w->net = &wn;
      const int widths[4] = {25, 100, 500, 2500};
      size_t limits[4] = {(size_t)walks, (size_t)walks / 10, (size_t)walks / 60, 60};
      if (full) limits[0] = limits[1] = 0, limits[2] = walks, limits[3] = max<size_t>(60, walks / 33);
      for (int r = full ? 2 : 0; r < 4; r++) {
        if (bs.size() > limits[r]) bs.resize(limits[r]);
        par(threads, bs.size(), 4, [&](int t, size_t a, size_t b) {
          for (size_t i = a; i < b; i++) {
            Board x;
            readBoard(cur[bs[i].second], x);
            const float v = -predict(*wk[t], F, cur[bs[i].second], x, bs[i].family, full && r == 2 ? 300 : widths[r]);
            bs[i].first = r > (full ? 2 : 0) ? min(bs[i].first, v) : v;
          }
        });
        sort(bs.begin(), bs.end());
      }
      if (full) {
        printf("  jump %d: best predicted", j);
        for (int i = 0; i < min<int>(5, bs.size()); i++) printf(" %.0f", -bs[i].first);
        printf(", after %.0f min\n", (seconds() - t00) / 60);
        fflush(stdout);
        ofstream high(out + ".high.tsv", ios::app);  // boards predicted above the record, with what can really be played
        for (auto& y : bs) {
          if (-y.first < 10385) break;
          Board x;
          readBoard(cur[y.second], x);
          const float v = predict(*wk[0], F, cur[y.second], x, y.family, 2500);
          vector<Move> tour = movesOf(j, y.second);
          const string line = movesText(tour);
          const int T = playExact(*wk[0], F, cur[y.second], y.family, tour, 64);
          high << (int)-y.first << '\t' << Families::name(F.list[y.family]) << '\t' << nm(F.list[y.family].last) << '\t' << line << '\t' << (int)v << '\t' << T << '\n';
        }
        if (bs.size() > 80) bs.resize(80);
      }
      // the best ones: also other families, then play
      vector<Line> mine(bs.size());
      par(threads, bs.size(), 1, [&](int t, size_t a, size_t b) {
        for (size_t i = a; i < b; i++) {
          const State& s = cur[bs[i].second];
          Board x;
          readBoard(s, x);
          ValueNet::Table tables[2];
          for (int side = 0; side < 2; side++) vn.prepare(x.code, side, x.pos, x.up - x.low, tables[side]);
          vector<pair<float, int>> f;
          for (int k = 0; k < (int)F.list.size(); k++)
            if (k != bs[i].family && h8Fits(x, F.list[k]) && roughLoss(x, F.list[k]) <= mostLoss(x))
              f.push_back({-vn.eval(tables[ValueNet::sideOf(F.list[k].last)], F.list[k].choice, F.list[k].last), k});
          const size_t n = min<size_t>(12, f.size());
          partial_sort(f.begin(), f.begin() + n, f.end());
          f.resize(n);
          for (auto& y : f) y.first = -predict(*wk[t], F, s, x, y.second, 100);
          f.push_back({bs[i].first, bs[i].family});
          sort(f.begin(), f.end());
          const auto m = movesOf(j, bs[i].second);
          mine[i].value = -1;
          for (size_t k = 0; k < min<size_t>(3, f.size()); k++) {
            const float v = predict(*wk[t], F, s, x, f[k].second, 1500);
            if (v < least - 50) continue;
            vector<Move> tour = m;
            const int T = playExact(*wk[t], F, s, f[k].second, tour, 32);
            if (T > mine[i].value) mine[i] = {(float)T, f[k].second, m};
            if (T > top) {
              static mutex mu;
              lock_guard<mutex> g(mu);
              if (T > top) {
                top = T;
                writeTour(out + ".best.txt", tour, to_string(T) + " minutes");
                printf("*** %d minutes, board at jump %d, minute %d, %s %s\n", T, j, s.T, Families::name(F.list[f[k].second]).c_str(), nm(F.list[f[k].second].last).c_str());
                fflush(stdout);
              }
            }
          }
        }
      });
      if (levels) {
        float now = 0;
        for (auto& x : mine) now = max(now, x.value);
        printf("  jump %d: %zu positions (%zu boards kept), %zu candidates, best of this jump %.0f\n", j, cur.size(), boards, cs.size(), now);
        fflush(stdout);
      }
      for (auto& x : mine)
        if (x.value >= least) {
          lines.push_back(x), atLeast++;
          if (x.value > best) best = x.value, bestJump = j;
        }
    }
    if (relaxed > 0) {
      sort(loose.begin(), loose.end(), [](const Line& x, const Line& y) { return x.value > y.value; });
      ofstream f(out + ".relaxed.tsv");
      for (auto& x : loose) f << (int)x.value << '\t' << Families::name(F.list[x.family]) << '\t' << nm(F.list[x.family].last) << '\t' << movesText(x.moves) << '\n';
      printf("  %ld different heights, %zu lines worth %.0f with one more visit everywhere, best %.0f\n", shapes, loose.size(), relaxed, loose.empty() ? 0 : loose[0].value);
    }
    printf("%5.1f min  %s %s: best %.0f (board at jump %d), %d lines, %ld boards met, %ld with all families, %ld walks, %.0f s\n", (seconds() - t00) / 60, Families::name(fam).c_str(), nm(fam.last).c_str(), best, bestJump, atLeast, boardsMet, allCompared, walksDone, seconds() - t0);
    fflush(stdout);
    sort(lines.begin(), lines.end(), [](const Line& x, const Line& y) { return x.value > y.value; });
    ofstream f(out);
    set<string> seen;
    for (auto& x : lines) {
      const string m = movesText(x.moves);
      if (seen.insert(m).second) f << (int)x.value << '\t' << Families::name(F.list[x.family]) << '\t' << nm(F.list[x.family].last) << '\t' << m << '\n';
    }
    if (ifstream(out + ".STOP").good()) break;
  }
}
