// The beam for the merge: from one or more start lines to positions where all points stand on two levels ("boards").
// Two small networks rank the candidates (mergescore.h): the first one sees all of them, the second one the best few
// times `width`, after the look ahead. Small widths are the most efficient: a beam of 300 keeps a good line it has not
// seen before in one of nine tries, a beam of 3,000 in one of three.
#pragma once
#include "beam.h"
#include "mergescore.h"

struct MergeBeam {
  struct Settings {
    int width = 300, keep = 3;  // positions per level; candidates for the second network, as a multiple
    float noise = .3f;          // random part of the scores
    float perStart = 1;         // largest share of the beam for one start line
    int perShape = 20;          // positions with the same heights
    float openShare = .3f;      // largest share of positions whose last wait is not pinned yet
    int openDepth = 3, openTotal = 4, openAge = 10;  // limits for waits before a jump inside the sinking group
    int deepest = 9;  // most levels of one wait
    int lastJump = 54, collectFrom = 36;
    u64 seed = 1;
    // Heights (hashes) of good lines that are known already, with the best value of such a line. From jump `newFrom` on
    // the beam leaves out positions with the heights of a line worth `newLimit` or more, so that it finds others.
    const unordered_map<u64, float>* known = nullptr;
    int newFrom = 0;
    float newLimit = 0;
  };
  // For training and tests: follows a known good line. The start lines are its beginnings, one for every jump from the
  // cut on, so the good position has a competitor-proof place in every level.
  struct Row {
    float f[MergeScore::NF], weight;  // weight: how many candidates it stands for; 0 for the good position
    uint8_t code[64];                 // MergeNet::codes
    int32_t q;
  };
  struct Follow {
    vector<Move> line;
    vector<int> depth;
    int rank1[80], rank2[80];  // of its next position among all candidates, by the first and by the second network
    int samples = 0;           // competitors to store per level
    vector<vector<Row>> groups;
    vector<int> jump;
    u64 r = 1;
  };

  static void run(const Settings& p, const MergeNet& first, const MergeNet& second, const LookAhead& look, u64 dance,
                  const vector<vector<Move>>& start, Work& w, Follow* follow = nullptr) {
    int roles[64];
    MergeNet::roles(dance, look.wanted, roles);
    vector<vector<pair<State, int>>> inj(80);
    int jmin = 999, jmax = 0;
    for (int i = 0; i < (int)start.size(); i++) {
      State u;
      if (start[i].size() >= inj.size() || !replay(start[i], u)) continue;
      u.pat = i;
      u64 b0 = u.b0, b1 = u.b1;
      useVisit(b0, b1, u.pos);
      if (!follow || inj[start[i].size()].empty()) u.up = look.fresh(u.z, b0, b1);
      inj[start[i].size()].push_back({u, i});
      jmin = min(jmin, (int)start[i].size());
      jmax = max(jmax, (int)start[i].size());
    }
    w.cur.clear();
    w.boards.clear();
    w.imagined.clear();
    w.kind.clear();
    for (auto& h : w.hs) h.clear();
    const int W = p.width, NF = MergeScore::NF;
    auto better = [](const Cand& x, const Cand& y) { return x.sc > y.sc; };
    for (int j = jmin; j <= p.lastJump && j < (int)inj.size(); j++) {
      auto &cur = w.cur, &nx = w.nx;
      auto& cs = w.cs;
      cs.clear();
      w.rows.clear();
      auto chance = [&](const Cand& x) {  // the same for both networks
        const u64 h = (((u64)x.par * 64 + x.q) * 16 + x.D + p.seed * 977 + j * 7919ULL) * 0x9E3779B97F4A7C15ULL;
        return p.noise * ((float)(h >> 40) / (1 << 24));
      };
      for (int i = 0; i < (int)cur.size(); i++)
        if (w.kind[i] != 1) expand(p, first, roles, dance, cur[i], i, j, w, chance);  // 1: the walk search takes over

      // the good line, if there is one to follow
      int good = -1;
      if (follow && j > jmin && j <= (int)follow->line.size()) {
        for (int k = 0; k < (int)cs.size() && cs[k].par == 0; k++)
          if (cs[k].q == follow->line[j - 1].q && cs[k].D == follow->depth[j - 1]) good = k;
        follow->rank1[j] = follow->rank2[j] = -1;
        if (good >= 0) {
          int r = 0;
          for (auto& x : cs) r += x.sc > cs[good].sc;
          follow->rank1[j] = r;
        }
      }
      const Cand goodOne = good >= 0 ? cs[good] : Cand();
      vector<Cand> rest;
      const size_t keep = (size_t)W * p.keep + 16;
      size_t dropped = 0;
      if (cs.size() > keep) {
        nth_element(cs.begin(), cs.begin() + keep, cs.end(), better);
        dropped = cs.size() - keep;
        if (good >= 0)
          for (int k = 0; k < follow->samples / 4; k++) rest.push_back(cs[keep + rng(follow->r) % dropped]);
        cs.resize(keep);
        if (good >= 0 && goodOne.sc < cs.back().sc) {
          bool in = false;
          for (auto& x : cs) in |= x.up == goodOne.up;
          if (!in) cs.push_back(goodOne);
        }
      }
      w.ups.clear();
      const size_t kept = cs.size();
      cs.insert(cs.end(), rest.begin(), rest.end());
      lookAhead(second, roles, look, cur, cs, w, chance);
      rest.assign(cs.begin() + kept, cs.end());
      cs.resize(kept);
      sort(cs.begin(), cs.end(), better);
      if (good >= 0) {
        int k = 0;
        while (cs[k].par != 0 || cs[k].q != goodOne.q || cs[k].D != goodOne.D) k++;
        follow->rank2[j] = k;
        if (follow->samples > 0) store(*follow, cur, cs, k, rest, dropped, W, j, w);
        if (!inj[j].empty()) inj[j][0].first.up = w.ups[cs[k].up];  // the same history as everyone else
      }

      // ---- keep the best W, with limits per shape, per start line and for open waits ----
      if (!inj[j].empty()) {
        vector<Cand> x;
        for (int k = 0; k < (int)inj[j].size(); k++) x.push_back({1e6f, -2 - k, 0, 0, 0});
        cs.insert(cs.begin(), x.begin(), x.end());
      }
      if (cs.empty()) {
        if (j < jmax) continue;
        break;
      }
      nx.clear();
      w.h1.reset(W * 2);
      w.h2.reset(W * 2);
      w.lc.assign(start.size() + 1, 0);
      int open = 0, boards = 0;  // boards must rank among the best W, but they do not take a place from the others
      auto& hsj = w.hs[j];
      for (auto& x : cs) {
        if ((int)nx.size() - boards >= W) break;
        State o;
        int minutes = 0;
        if (x.par <= -2)
          o = inj[j][-2 - x.par].first;
        else {
          if (!step(cur[x.par], x.D, x.q, o)) continue;
          minutes = o.T - cur[x.par].T;
          o.up = w.ups[x.up];
        }
        if (o.in && open >= W * p.openShare) continue;
        if (p.known && j >= p.newFrom && x.par > -2) {
          const auto it = p.known->find(hashHeights(o.z));
          if (it != p.known->end() && it->second >= p.newLimit) continue;
        }
        const bool board = j >= p.collectFrom && !o.in && isBoard(o);
        if (board && (int)nx.size() >= W) continue;
        int& mine = w.lc[o.pat];
        if (mine >= W * p.perStart + 1) continue;
        bool isNew;
        w.h1.at(hashState(o), isNew);
        if (!isNew) continue;
        int* same = w.h2.at(hashShape(o), isNew);
        if (*same >= p.perShape) continue;
        ++*same;
        ++mine;
        boards += board;
        open += o.in != 0;
        o.sc = x.sc;
        nx.push_back(o);
        hsj.push_back({x.par <= -2 ? -2 - inj[j][-2 - x.par].second : x.par, (int16_t)minutes, o.pos});
      }
      swap(cur, nx);
      w.before.swap(w.kind);
      w.kind.assign(cur.size(), 0);
      if (cur.empty()) continue;
      if (j > jmin)
        for (int k = 0; k < 2; k++) {  // two of the imagined boards, to train the board network
          State o = cur[(p.seed * 6151 + k * 15485863ULL + j * 32452843ULL) % (k ? cur.size() : cur.size() / 8 + 1)];
          if (o.in) continue;
          for (int i = 0; i < 64; i++) o.z[i] = o.up >> i & 1 ? 2 : 0;
          w.imagined.push_back(o);
        }
      if (j >= p.collectFrom) collect(j, w);
    }
  }

 private:
  // all children of one position with the score of the first network; Cand::up is the number of the feature row for now
  template <class Chance>
  static void expand(const Settings& p, const MergeNet& first, const int* roles, u64 dance, const State& pp, int index,
                     int j, Work& w, Chance chance) {
    const int NF = MergeScore::NF, P = pp.pos, A = pp.z[P], O = 63 - P;
    const u64 m = atLevel(pp.z, A) & ~(1ULL << O);
    const int n = PC(m);
    const bool own = pp.z[O] == A;
    u64 b0 = pp.b0, b1 = pp.b1;
    useVisit(b0, b1, P);
    struct Option {
      int8_t D;
      uint8_t q;
    } list[256];
    int count = 0;
    for (int q : neighbours[P]) {
      if (q == 63 || !visitsLeft(pp, q)) continue;
      const int type = jumpType[P][q];
      const bool inside = m >> q & 1;
      u64 pin = pp.in;
      if (pin && (((pin >> P) ^ (pin >> q)) & 1)) pin = 0;
      if (pin && pp.ex >= p.openAge) continue;
      if (inside) {  // any depth: a later jump has to fix it
        if (type != 3) continue;
        for (int D = 0; D <= p.openDepth; D++)
          if (D == 0 || (pin ? pp.pd : 0) + D <= p.openTotal) list[count++] = {(int8_t)D, (uint8_t)q};
      } else {
        const int k = type == 1 ? 2 : type == 2 ? 1 : 0, up = A + k - pp.z[q], down = A - k - pp.z[q];
        if (up >= 0 && up <= p.deepest) list[count++] = {(int8_t)up, (uint8_t)q};
        if (k && down >= 0 && down <= p.deepest) list[count++] = {(int8_t)down, (uint8_t)q};
      }
    }
    if (!count) return;
    sort(list, list + count, [](const Option& x, const Option& y) { return x.D < y.D; });
    ParentLevels pv;
    pv.init(pp.z, A, b0, b1);
    alignas(64) int16_t z[64];
    alignas(64) float squares[MergeNet::D1];
    uint8_t code[64];
    Groups o;
    w.rows.resize(w.rows.size() + (size_t)count * NF);
    float* f = &w.rows[w.rows.size() - (size_t)count * NF];
    for (int k = 0; k < count; k++, f += NF) {
      const int D = list[k].D, q = list[k].q;
      if (!k || D != list[k - 1].D) {
        sink(pp, m, own, D, z);
        MergeNet::codes(z, b0, b1, code);
        first.squares(roles, code, squares);
      }
      readGroupsFast(pv, pp.z, b0, b1, A, D, m, own, O, q, o);
      MergeScore::features(pp, j, D, q, m >> q & 1, pp.T + n * D, o, z, b0, b1, dance, f);
      Cand x{0, index, (int8_t)D, (uint8_t)q, (int)((f - w.rows.data()) / NF)};
      x.sc = first.eval(f, squares, MergeNet::knightRow(q, code)) + chance(x);
      w.cs.push_back(x);
    }
  }
  static bool isBoard(const State& s) {
    const int low = *min_element(s.z, s.z + 64), at = s.z[s.pos] - low;
    const int n0 = PC(atLevel(s.z, low)), n1 = PC(atLevel(s.z, low + 1)), n2 = PC(atLevel(s.z, low + 2));
    const int g = BoardLimits::group;
    if (n0 + n1 + n2 < 64 || n0 < g) return false;
    return n2 ? n2 >= g && n1 <= BoardLimits::mids && (at == 0 || at == 2) : n1 >= g;
  }
  static void sink(const State& pp, u64 m, bool own, int D, int16_t* z) {
    memcpy(z, pp.z, 64 * sizeof(int16_t));
    for (; m; m &= m - 1) z[__builtin_ctzll(m)] -= D;
    if (!own) z[63 - pp.pos] += D;
  }
  // the look ahead and the second network; afterwards Cand::up is the number of the imagined board in w.ups
  template <class Chance>
  static void lookAhead(const MergeNet& second, const int* roles, const LookAhead& look, const vector<State>& cur,
                        vector<Cand>& cs, Work& w, Chance chance) {
    vector<int> id(cs.size());
    iota(id.begin(), id.end(), 0);
    sort(id.begin(), id.end(),
         [&](int x, int y) { return cs[x].par != cs[y].par ? cs[x].par < cs[y].par : cs[x].D < cs[y].D; });
    LookAhead::Sum sum;
    alignas(64) int16_t z[64];
    alignas(64) float squares[MergeNet::D1];
    uint8_t code[64];
    int T = 0, levels = 0;
    float v = 0;
    for (size_t k = 0; k < id.size(); k++) {
      Cand& x = cs[id[k]];
      const State& pp = cur[x.par];
      if (!k || cs[id[k - 1]].par != x.par || cs[id[k - 1]].D != x.D) {
        const u64 m = atLevel(pp.z, pp.z[pp.pos]) & ~(1ULL << (63 - pp.pos));
        sink(pp, m, pp.z[63 - pp.pos] == pp.z[pp.pos], x.D, z);
        u64 b0 = pp.b0, b1 = pp.b1, up = pp.up;
        useVisit(b0, b1, pp.pos);
        T = pp.T + PC(m) * x.D;
        v = look.eval(z, b0, b1, up, levels, sum, 1);  // a second pass over the levels changes little
        MergeNet::codes(z, b0, b1, code);
        second.squares(roles, code, squares);
        w.ups.push_back(up);
      }
      float* f = &w.rows[(size_t)x.up * MergeScore::NF];
      const u64 up = w.ups.back();
      MergeScore::addLook(f, T + v, levels, look.withKnight(sum, x.q, up >> x.q & 1), up);
      x.sc = second.eval(f, squares, MergeNet::knightRow(x.q, code)) + chance(x);
      x.row = x.up;
      x.up = w.ups.size() - 1;
    }
  }
  // Boards leave the beam, because the walk search does the rest. If up to three points stand above the two levels, the
  // position stays, but what follows is collected only if fewer points are above.
  static void collect(int j, Work& w) {
    for (int i = 0; i < (int)w.cur.size(); i++) {
      const State& s = w.cur[i];
      if (s.in) continue;
      const int low = *min_element(s.z, s.z + 64), at = s.z[s.pos] - low;
      const int n0 = PC(atLevel(s.z, low)), n1 = PC(atLevel(s.z, low + 1)), n2 = PC(atLevel(s.z, low + 2));
      const int above = 64 - n0 - n1 - n2;
      const int g = BoardLimits::group;
      if (above > BoardLimits::above || n0 < g) continue;
      if (n2 >= g && n1 <= BoardLimits::mids ? at != 0 && at != 2 : n2 == 0 && n1 >= g ? at > 1 : true) continue;
      const int par = w.hs[j][i].par, before = par >= 0 ? w.before[par] : 0;
      w.kind[i] = 1 + above;
      if (before && before <= 1 + above) continue;
      w.boards.push_back({s, j, i, s.sc});
    }
  }
  static void store(Follow& t, const vector<State>& cur, const vector<Cand>& cs, int good, const vector<Cand>& rest,
                    size_t dropped, int W, int j, const Work& w) {
    vector<Row> g;
    auto put = [&](const Cand& x, float weight) {
      Row r;
      memcpy(r.f, &w.rows[(size_t)x.row * MergeScore::NF], sizeof r.f);
      r.weight = weight;
      r.q = x.q;
      const State& pp = cur[x.par];
      alignas(64) int16_t z[64];
      sink(pp, atLevel(pp.z, pp.z[pp.pos]) & ~(1ULL << (63 - pp.pos)), pp.z[63 - pp.pos] == pp.z[pp.pos], x.D, z);
      u64 b0 = pp.b0, b1 = pp.b1;
      useVisit(b0, b1, pp.pos);
      MergeNet::codes(z, b0, b1, r.code);
      g.push_back(r);
    };
    put(cs[good], 0);
    const int n = t.samples, a = min<int>(W, cs.size()), b = cs.size() - a;
    for (int k = 0; k < n / 2; k++) put(cs[rng(t.r) % a], a / (n / 2.f));
    for (int k = 0; k < n / 4 && b > 0; k++) put(cs[a + rng(t.r) % b], b / (n / 4.f));
    for (auto& x : rest) put(x, dropped / (float)rest.size());
    t.groups.push_back(g);
    t.jump.push_back(j);
  }
};
