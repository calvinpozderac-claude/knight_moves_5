// The aimed beam search: from one or more partial tours, look for a position from which a given dance plan (or one of a
// few alternatives) can be started with as many minutes as possible on the clock.
#pragma once
#include "dance.h"
#include "lookahead.h"

struct Cand {
  float sc;
  int par;
  int8_t D;
  uint8_t q;
  int up = 0, row = 0;
};

// Weights are in minutes. The loop in main.cpp multiplies most of them by a random factor for every try.
struct Params {
  // distance to the target plan
  float wrongLow = 20;     // plan square in the wrong group, standing in the lower one: one spare visit repairs it
  float wrongHigh = 24;    // same, standing in the upper one: needs the groups to swap places first
  float wrongStuck = 125;  // wrong group and no spare visit left on its opposite
  float offLevel = 68;     // plan square in neither group
  float usedVisit = 57;    // visit of a plan square already used, beyond the first freeUses
  int freeUses = 8;
  float outOfPlay = 25;                  // square too high to come back into play (from jump 30 on)
  float below = 2.0;                     // x 80: knight standing more than 2 below the upper group
  float lateGain = .14, lateSpare = 40;  // plan distance weighs more once fewer than lateSpare spare visits are left
  // spare visits
  float spareBalance = 2, sparePairs = 2.1, spareOut = -2.2;  // usable in both groups / next to each other / in neither
  float parityLow = 0, parityHigh = 0;  // spare visits that still fit the plan (helps late cuts, hurts early ones)
  float earlySit = 0;                   // credit for a dance sit done before the dance proper
  // shape of the beam
  float noise = 5;                                 // random part of every score
  float perStart = 1;                              // largest share of the beam for one start line
  float openShare = .2;                            // largest share of positions whose last wait is not pinned yet
  int perShape = 20;                               // positions with the same heights
  int openDepth = 3, openTotal = 4, openAge = 10;  // limits for waits before a jump inside the sinking group
  int width = 3000, lastJump = 125;
  // judging positions as dance starts
  int firstEval = 56, evalQuarter = 50;  // from this jump on, 4 x evalQuarter positions per level
  int maxWrong = 4;                      // skip positions with more misplaced plan squares
  int polishTop = 20, polish1 = 1000, polish2 = 4000;
  float giveUpBelow = -1e9;
  u64 seed = 1;
  const LookAhead* look = nullptr;  // re-ranks the best lookKeep x width by the hand-made score
  float lookShare = .7f, levelCost = 40, lookNoise = 10;
  int lookKeep = 3;
  int collectFrom = 999;  // from this jump on, keep all positions where every point stands on two levels (Work::boards)
};

struct Hist {
  int par;
  int16_t w;
  int8_t q;
};
struct PoolItem {
  float h;
  int j, i, o;
  State s;
};
struct Work {  // buffers of one thread, reused between searches
  vector<State> cur, nx;
  vector<Cand> cs;
  vector<vector<Hist>> hs;
  HashCount h1, h2;
  vector<PoolItem> pool;
  vector<int> lc;
  struct TwoLevel {
    State s;
    int j, i;  // jump number and index in the beam, for movesTo
    float sc;
  };
  vector<TwoLevel> boards;  // see Params::collectFrom
  vector<float> rows;  // features of the candidates, see mergebeam.h
  vector<u64> ups;          // look ahead: best choice of groups for each kind of candidate
  vector<State> imagined;   // sample of the boards that the look ahead thought of, on levels 2 and 0
  vector<int8_t> kind,
      before;  // positions of this level and the last one: 0 no board, 1 + n a board with n points above it
  Work() : hs(200) {}
};
struct Result {
  bool skip = false;  // nothing came near giveUpBelow; best is only an estimate
  float best = -1e9;  // minutes of the whole tour if the dance starts at s with order o
  vector<Move> mv;    // moves up to s
  Order o;
  State s;
  int j = 0;
};

// moves of position k of level l, from the start of the tour
static vector<Move> movesTo(const Work& w, const vector<vector<Move>>& stm, int l, int k) {
  vector<Move> x, b;
  while (l >= 0) {
    auto& h = w.hs[l][k];
    if (h.par <= -2) {
      b = stm[-2 - h.par];
      break;
    }
    x.push_back({h.w, h.q});
    k = h.par;
    l--;
  }
  reverse(x.begin(), x.end());
  b.insert(b.end(), x.begin(), x.end());
  return b;
}

static inline u64 sp1(u64 m) { return (m << 8) | (m >> 8) | ((m & ~FH) << 1) | ((m & ~FA) >> 1); }  // neighbours

// pt: target plan. bank: dance orders to judge positions with. stm: start lines (any lengths).
static void aimedBeam(const Params& p, const Plan& pt, const vector<Order>& bank, const vector<vector<Move>>& stm,
                      Work& w, Result& res) {
  res.best = -1e9;
  res.skip = false;
  vector<vector<pair<State, int>>> inj(200);
  int jmin = 999;
  for (int i = 0; i < (int)stm.size(); i++) {
    State u = startState();
    int dn = 0;
    bool ok = true;
    for (auto& e : stm[i]) {
      int A = u.z[u.pos];
      u64 g = atLevel(u.z, A) & ~(1ULL << (63 - u.pos));
      int n = PC(g);
      State v;
      if (e.w % n || !step(u, e.w / n, e.q, v)) {
        ok = false;
        break;
      }
      if (e.w / n >= 4 && n >= (u.jj >= 69 ? 14 : 26) && (pt.H >> u.pos & 1)) dn++;
      u = v;
    }
    if (!ok) continue;
    u.dn = dn;
    u.pat = i;
    inj[stm[i].size()].push_back({u, i});
    jmin = min(jmin, (int)stm[i].size());
  }
  if (jmin >= 999) return;
  if (p.look)
    for (auto& x : inj)
      for (auto& u : x) {
        u64 b0 = u.first.b0, b1 = u.first.b1;
        useVisit(b0, b1, u.first.pos);
        u.first.up = p.look->fresh(u.first.z, b0, b1);
      }
  auto cmp = [](const Cand& x, const Cand& y) { return x.sc > y.sc; };
  int pv0 = 3 * PC(pt.H) - p.freeUses;
  const float iCFJ = 1 / p.lateSpare;
  const int W = p.width;
  w.cur.clear();
  w.pool.clear();
  w.boards.clear();
  w.imagined.clear();
  w.kind.clear();
  for (auto& h : w.hs) h.clear();
  float best = -1e9;
  auto nzv = [&](u64 h) {
    return p.noise > 0 ? p.noise * ((float)((h * 0x9E3779B97F4A7C15ULL) >> 40) / (1 << 24)) : 0.f;
  };
  // level j holds positions after j jumps
  for (int j = jmin; j <= p.lastJump; j++) {
    auto& cs = w.cs;
    cs.clear();
    auto& cur = w.cur;
    auto& nx = w.nx;
    const float outOfPlay = j >= 30 ? p.outOfPlay : 0;
    const bool parity = (p.parityLow != 0 || p.parityHigh != 0) && j >= 36;
    for (size_t ci = 0; ci < cur.size(); ci++) {
      if (w.kind[ci] == 1) continue;  // the walk search takes over from here
      const State& pp = cur[ci];
      int P = pp.pos, A = pp.z[P];
      u64 m = atLevel(pp.z, A) & ~(1ULL << (63 - P));
      int n = PC(m);
      u64 b0 = pp.b0, b1 = pp.b1;
      useVisit(b0, b1, P);
      int O = 63 - P;
      bool og = pp.z[O] == A;
      ParentLevels pv;
      pv.init(pp.z, A, b0, b1);
      bool useH = pt.H >> P & 1;
      for (int q : neighbours[P]) {
        if (q == 63 || !visitsLeft(pp, q)) continue;
        int tp = jumpType[P][q];
        bool ing = m >> q & 1;
        int ds[8], nd = 0;  // depths worth trying: exact ones for a jump out, 0..openDepth for a jump inside the group
        if (ing) {
          if (tp != 3) continue;
          for (int y = 0; y <= p.openDepth; y++) ds[nd++] = y;
        } else {
          int k = tp == 1 ? 2 : tp == 2 ? 1 : 0;
          int d1 = A + k - pp.z[q], d2 = A - k - pp.z[q];
          if (d1 >= 0) ds[nd++] = d1;
          if (k && d2 >= 0) ds[nd++] = d2;
        }
        u64 pin = pp.in;
        if (pin && (((pin >> P) ^ (pin >> q)) & 1)) pin = 0;
        if (pin && pp.ex >= p.openAge) continue;
        for (int y = 0; y < nd; y++) {
          int D = ds[y];
          if (D > 9) continue;
          if (ing && D > 0 && (pin ? pp.pd : 0) + D > p.openTotal) continue;
          Groups o;
          readGroupsFast(pv, pp.z, b0, b1, A, D, m, og, O, q, o);
          // ---- score: minutes so far + ideal dance - what separates this position from the target plan ----
          int dn = pp.dn + (D >= 4 && n >= (j >= 70 ? 14 : 26) && useH);
          int T = pp.T + n * D;
          u64 v = o.e0 | o.e1;
          u64 M = o.X | o.Y, HM = pt.H & M & v;
          u64 B = ((o.X ^ C) ^ pt.Sg) & HM;
          int pb = PC(B), ph = PC(HM);
          u64 B2 = HM & ~B;
          bool sw = 2 * pb > ph;
          B = sw ? B2 : B;
          pb = sw ? ph - pb : pb;
          bool lx = o.l1 < o.l2;
          u64 lo = lx ? o.X : o.Y, hi = lx ? o.Y : o.X;
          // B: plan squares that stand in the wrong group (under the better of the two orientations).
          // One spare visit on the opposite square moves such a square from the lower to the upper group.
          u64 fx_ = B & o.rv;
          int pf = PC(fx_), pl = PC(fx_ & lo);
          u64 off = pt.H & ~M & v;
          float f = -(p.wrongLow * pl + p.wrongHigh * (pf - pl)) - p.wrongStuck * (pb - pf) - p.offLevel * PC(off);
          float g = p.lateGain * max(0.f, (p.lateSpare - o.J) * iCFJ);
          // spare visits that can still be used without spoiling the plan: an odd number on the opposite of a wrong
          // square, an even number on the opposite of a right one
          float pot = 0;
          if (parity) {
            u64 ok2 = HM & ~B & o.r1, b1 = B & (o.r0 ^ o.r1), b3 = B & o.r0 & o.r1;
            pot = p.parityLow * (2 * PC(ok2 & lo) + PC(b1 & lo) + 3 * PC(b3 & lo)) +
                  p.parityHigh * (2 * PC(ok2 & ~lo) + PC(b1 & ~lo) + 3 * PC(b3 & ~lo));
          }
          int av = PC(o.e0 & pt.H) + 2 * PC(o.e1 & pt.H);
          float sc = T + o.V + f * (1 + g) + pot - K.DEF * (o.U - av) - p.usedVisit * max(0, pv0 - av - dn) +
                     p.earlySit * dn - outOfPlay * max(0, 63 - o.N);
          u64 jm = v & ~pt.H & ~ENDS;
          u64 jl = jm & lo, ju = jm & hi;
          int vl = PC(jl & o.e0) + 2 * PC(jl & o.e1), vu = PC(ju & o.e0) + 2 * PC(ju & o.e1);
          sc += p.spareBalance * min(vl, vu) + p.spareOut * (o.J - vl - vu) +
                p.sparePairs * (PC(ju & sp1(jl)) + PC(jl & sp1(ju)));
          if (o.zq < max(o.l1, o.l2) - 2) sc -= 80 * p.below;
          sc += nzv(((u64)ci * 64 + q) * 16 + D + p.seed * 977 + j * 7919ULL);
          cs.push_back({sc, (int)ci, (int8_t)D, (uint8_t)q});
        }
      }
    }
    // ---- keep the best W, with limits per shape, per start line and for open waits ----
    size_t keep = (size_t)W * (p.look ? p.lookKeep : 3) + 16;
    if (cs.size() > keep) {
      nth_element(cs.begin(), cs.begin() + keep, cs.end(), cmp);
      cs.resize(keep);
    }
    sort(cs.begin(), cs.end(), cmp);
    if (p.look && !cs.empty()) {
      vector<int> id(cs.size());
      iota(id.begin(), id.end(), 0);
      sort(id.begin(), id.end(),
           [&](int x, int y) { return cs[x].par != cs[y].par ? cs[x].par < cs[y].par : cs[x].D < cs[y].D; });
      w.ups.clear();
      LookAhead::Sum sum;
      alignas(64) int16_t z[64];
      int T = 0, levels = 0;
      float v = 0;
      for (size_t k = 0; k < id.size(); k++) {
        Cand& x = cs[id[k]];
        const State& pp = cur[x.par];
        if (!k || cs[id[k - 1]].par != x.par || cs[id[k - 1]].D != x.D) {
          u64 m = atLevel(pp.z, pp.z[pp.pos]) & ~(1ULL << (63 - pp.pos));
          memcpy(z, pp.z, sizeof z);
          const bool own = pp.z[63 - pp.pos] == pp.z[pp.pos];
          for (u64 t = m; t; t &= t - 1) z[__builtin_ctzll(t)] -= x.D;
          if (!own) z[63 - pp.pos] += x.D;
          u64 b0 = pp.b0, b1 = pp.b1, up = pp.up;
          useVisit(b0, b1, pp.pos);
          T = pp.T + PC(m) * x.D;
          v = p.look->eval(z, b0, b1, up, levels, sum, 1);  // a second pass over the levels changes little
          w.ups.push_back(up);
        }
        const float y = 8620 + T + v + p.look->withKnight(sum, x.q, w.ups.back() >> x.q & 1);
        x.sc = (x.sc + p.lookShare * y) / (1 + p.lookShare) - p.levelCost * levels +
               p.lookNoise * nzv(((u64)x.par * 64 + x.q) * 16 + x.D + p.seed * 977 + j * 7919ULL) / max(1.f, p.noise);
        x.up = w.ups.size() - 1;
      }
      sort(cs.begin(), cs.end(), cmp);
    }
    if (!inj[j].empty()) {
      vector<Cand> ic;
      for (int k = 0; k < (int)inj[j].size(); k++) ic.push_back({1e6f, -2 - k, 0, 0});
      cs.insert(cs.begin(), ic.begin(), ic.end());
    }
    if (cs.empty()) {
      bool more = false;
      for (int k = j + 1; k < 200; k++)
        if (!inj[k].empty()) more = true;
      if (more) continue;
      break;
    }
    nx.clear();
    w.h1.reset(W * 2);
    w.h2.reset(W * 2);
    w.lc.assign(stm.size() + 1, 0);
    int nin = 0;
    auto& hsj = w.hs[j];
    hsj.clear();
    for (auto& x : cs) {
      if ((int)nx.size() >= W) break;
      State o;
      int ww = 0;
      if (x.par <= -2)
        o = inj[j][-2 - x.par].first;
      else {
        if (!step(cur[x.par], x.D, x.q, o)) continue;
        ww = o.T - cur[x.par].T;
        if (x.D >= 4 && ww / x.D >= (j >= 70 ? 14 : 26) && (pt.H >> cur[x.par].pos & 1)) o.dn++;
      }
      if (o.in && nin >= W * p.openShare) continue;
      int& l2 = w.lc[o.pat];
      if (l2 >= W * p.perStart + 1) continue;
      bool nw;
      w.h1.at(hashState(o), nw);
      if (!nw) continue;
      int* z = w.h2.at(hashShape(o), nw);
      if (*z >= p.perShape) continue;
      (*z)++;
      l2++;
      if (o.in) nin++;
      o.sc = x.sc;
      if (p.look && x.par > -2) o.up = w.ups[x.up];
      nx.push_back(o);
      hsj.push_back({x.par <= -2 ? -2 - inj[j][-2 - x.par].second : x.par, (int16_t)ww, o.pos});
    }
    swap(cur, nx);
    if (cur.empty()) continue;
    if (p.look && j > jmin)
      for (int k = 0; k < 2; k++) {
        State o = cur[(p.seed * 6151 + k * 15485863ULL + j * 32452843ULL) % (k ? cur.size() : cur.size() / 8 + 1)];
        if (o.in) continue;
        for (int i = 0; i < 64; i++) o.z[i] = o.up >> i & 1 ? 2 : 0;
        w.imagined.push_back(o);
      }
    // ---- collect boards; what follows a board is the business of the walk search ----
    w.before.swap(w.kind);
    w.kind.assign(cur.size(), 0);
    if (j >= p.collectFrom)
      for (int i = 0; i < (int)cur.size(); i++) {
        if (cur[i].in) continue;
        const State& s = cur[i];
        // two largest levels, everything else above them (at most 3 squares) or between them
        int lo = 999;
        for (int k = 0; k < 64; k++) lo = min(lo, (int)s.z[k]);
        u64 L = atLevel(s.z, lo), U1 = atLevel(s.z, lo + 1), U2 = atLevel(s.z, lo + 2);
        int nl = PC(L), n1 = PC(U1), n2 = PC(U2), hi = 64 - nl - n1 - n2;
        if (hi > 3 || nl < 8) continue;
        int zk = s.z[s.pos];
        if (n2 >= 8 && n1 <= 6) {
          if (zk != lo && zk != lo + 2) continue;
        }  // offset 2, a few points in between
        else if (n2 == 0 && n1 >= 8) {
          if (zk != lo && zk != lo + 1) continue;
        }  // offset 1
        else
          continue;
        const int before = hsj[i].par >= 0 ? w.before[hsj[i].par] : 0;
        w.kind[i] = 1 + hi;
        if (before && before <= 1 + hi) continue;  // the position before was just as good a board
        w.boards.push_back({s, j, i, s.sc});
      }
    // ---- how long would the tour be if the dance started right now? ----
    if (j >= p.firstEval) {
      int n = min<int>(cur.size(), p.evalQuarter * 4);
      for (int i = 0; i < n; i++) {
        const State& s = cur[i];
        if (s.in) continue;
        Groups q;
        readGroups(s.z, s.b0, s.b1, s.pos, q);
        {
          u64 M = q.X | q.Y, HM = pt.H & M & (q.e0 | q.e1);
          int B = PC(((q.X ^ C) ^ pt.Sg) & HM);
          B = min(B, (int)PC(HM) - B);
          if (B + (int)PC(pt.H & ~M & (q.e0 | q.e1)) > p.maxWrong) continue;
        }
        float hv = -1e9;
        int ho = 0;
        for (int k = 0; k < (int)bank.size(); k++) {
          float y = danceValue(s, q, bank[k]);
          if (y > hv) {
            hv = y;
            ho = k;
          }
        }
        if (hv > best - 120) w.pool.push_back({hv, j, i, ho, s});
        best = max(best, hv);
      }
      if (w.pool.size() > 3000) {
        nth_element(w.pool.begin(), w.pool.begin() + 600, w.pool.end(),
                    [](const PoolItem& a, const PoolItem& b) { return a.h > b.h; });
        w.pool.resize(600);
      }
    }
  }
  if (w.pool.empty()) return;
  sort(w.pool.begin(), w.pool.end(), [](const PoolItem& a, const PoolItem& b) { return a.h > b.h; });
  if (w.pool[0].h < p.giveUpBelow) {  // hopeless: do not spend time on polishing
    res.best = w.pool[0].h;
    res.skip = true;
    return;
  }
  // ---- polish the most promising dance starts with exact scoring ----
  vector<int> id;
  unordered_map<u64, int> zc;
  for (int i = 0; i < (int)w.pool.size() && (int)id.size() < p.polishTop; i++) {
    int& z = zc[hashShape(w.pool[i].s)];
    if (z >= 3) continue;
    z++;
    id.push_back(i);
  }
  struct R_ {
    float v;
    int i;
    Order o;
  };
  vector<R_> r;
  u64 rs = p.seed * 7919 + 11;
  for (int e = 0; e < 5; e++) rng(rs);
  auto Qof = [&](const State& s) {
    Groups q;
    readGroups(s.z, s.b0, s.b1, s.pos, q);
    return q;
  };
  for (int i : id) {
    auto& c = w.pool[i];
    Groups q = Qof(c.s);
    Order o = bank[c.o];
    float v = improveOrder(c.s, q, o, c.h, p.polish1, rs);
    r.push_back({v, i, o});
  }
  auto rc = [](const R_& a, const R_& b) { return a.v > b.v; };
  sort(r.begin(), r.end(), rc);
  if (r.size() > 4) r.resize(4);
  for (auto& x : r) {
    auto& c = w.pool[x.i];
    Groups q = Qof(c.s);
    if (x.v > r[0].v - 60) {
      Groups q2 = q;
      keepTwoGroups(c.s, q2);
      PlanCtx cx;
      cx.build(c.s, q2, 0, true, 0, true);
      Order o;
      planOrder(cx, 80, &o, rng(rs) | 1);
      float y = danceValue(c.s, q, o);
      y = improveOrder(c.s, q, o, y, p.polish1, rs);
      if (y > x.v) {
        x.v = y;
        x.o = o;
      }
    }
    x.v = improveOrder(c.s, q, x.o, x.v, p.polish2, rs);
  }
  sort(r.begin(), r.end(), rc);
  // ---- best line, rebuilt from the history ----
  auto& c = w.pool[r[0].i];
  res.best = r[0].v;
  res.o = r[0].o;
  res.s = c.s;
  res.j = c.j;
  {
    vector<Move> x, b;
    int l = c.j, k = c.i;
    while (l >= 0) {
      auto& h = w.hs[l][k];
      if (h.par <= -2) {
        b = stm[-2 - h.par];
        break;
      }
      x.push_back({h.w, h.q});
      k = h.par;
      l--;
    }
    reverse(x.begin(), x.end());
    b.insert(b.end(), x.begin(), x.end());
    res.mv = b;
  }
}
