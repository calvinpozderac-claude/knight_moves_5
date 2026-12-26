// The dance: finding a good order for the last ~90 jumps, its exact length, and playing it move by move.
//
// The knight alternates between the two main groups. Each sit sinks its group 4 levels (from 2 above the other group to
// 2 below it), then the knight steps up to the other group. An `Order` lists the pairs of opposite squares in the order
// the dance first uses them; `tracePlan` turns an order into concrete squares (a `Plan`).
//
//   planOrder     proposes an order with a small beam (heuristic costs, many legacy constants)
//   danceValue    minutes the whole tour takes with a given order, using the true group sizes
//   improveOrder  random local changes to an order, scored by danceValue
//   playDance     plays it with the real rules; its result is the truth, danceValue only predicts it
//
// The constants in DanceCosts steer the proposals only. The search accepts nothing that playDance has not played.
#pragma once
#include "groups.h"

struct DanceCosts {
  float DEF = 68;     // minutes one useful visit is worth late in the dance
  float ETA = 10;
  float JP = 6;       // one zero-wait stepping stone between two dance squares
  float B2 = 50, BD = 25, BFAR = 400, BFF = 120;  // breaks: two-square jump, short gap, no route, same-group gap
  float PNZ = 14, ISO = 45, DEG1 = 15;            // planner noise and penalties for isolated squares
  float MMP = 70, MMC = 5, MMJ = 450, MMD = 15;   // squares standing in the wrong group
  float XBR = 85, ELM = 6, ET2 = 0, EUM = 5, EMM = 300, JRF = 20, CLP = 80, RPN = 70, PMM = 60, RJ = .25;
  int PW = 32, PW2 = 300;
  float EDW[65];
  DanceCosts() {
    for (int n = 0; n <= 64; n++) EDW[n] = max(0.05, pow((double).8f, 64 - n));
  }
};
static DanceCosts K;

static inline int orb(int q) { return q < 32 ? q : 63 - q; }  // number of the pair that q belongs to
static u32 QN[32];                                            // pairs that touch each pair
static void initDance() {
  for (int k = 1; k < 32; k++) {
    u64 m = (STEP1[k] | STEP1[63 - k]) & ~ENDS;
    QN[k] = ((u32)m | (u32)rev64(m)) & ~1u & ~(1u << k);
  }
}

struct PlanNode {
  u32 vs;
  float cost, h;
  int16_t par;
  int8_t last, sg, e, lf, mm;
};

// pairs in dancing order; bit 7 marks a side square visited from the previous one
struct Order {
  int8_t m;
  uint8_t k[31];
};  // orbit order from the knight to h8; bit 7 = side square of the previous one

static inline u64 usedSq(u32 vs) { return (u64)vs | rev64((u64)vs); }

static inline u64 uni(const u64* T, u64 m) {
  u64 r = 0;
  for (; m; m &= m - 1) r |= T[__builtin_ctzll(m)];
  return r;
}

// everything the planner needs to know about one position
struct PlanCtx {
  int vc[64];
  float val[64][2], best[32];
  int gr[64];
  u64 has, G0, G1, jk;
  float tot;
  u32 vs0;
  int P;
  bool pos;
  float eta;
  int sh;
  float hb;
  bool a1;
  bool hbk = false;
  int U, J;
  float xb;
  float stc[64];
  float endc(int x, int sg) const {
    int t = jumpType[x][63];
    if (!t) return (pos || hbk) ? K.EMM : 130;
    int want = t == 1 ? sg : sg ^ 1;
    float c = t == 1 ? 0 : t == 2 ? 17 : 60;
    if (want != sh) c += (!pos && a1) ? 30 : K.EMM;
    return c + hb;
  }
  void reach(int p, int gp, u32 vs, u64* R, bool bw = false) const {
    u64 J = bw ? jk & usedSq(vs) : jk & ~usedSq(vs);
    J |= jk & 1;
    u64 Gp = gp ? G1 : G0, Go = gp ? G0 : G1;
    u64 A1 = KNIGHT[p] & Gp & J, B1 = STEP1[p] & Go & J;
    R[0] = STEP1[p] & Go;
    R[1] = (uni(STEP1, A1) & Go) | (uni(KNIGHT, B1) & Go);
    u64 A2 = uni(KNIGHT, A1) & Gp & J, B2_ = (uni(STEP1, A1) & Go & J) | (uni(KNIGHT, B1) & Go & J);
    R[2] = (uni(STEP1, A2) & Go) | (uni(KNIGHT, B2_) & Go);
  }
  void build(const State& s, const Groups& o, float eta_, bool pos_, int alt = 0, bool nofl = false) {
    eta = eta_;
    pos = pos_;
    P = s.pos;
    U = o.U;
    J = o.J;
    xb = K.XBR * min(1.f, max(0.f, (30.f - o.J) / 20.f));
    G0 = o.X | (alt == 1 ? o.Z3 : 0);
    G1 = o.Y | (alt == 2 ? o.Z3 : 0);
    for (int d = 0; d < 64; d++) {
      vc[d] = (o.e0 >> d & 1) + 2 * (o.e1 >> d & 1);
      gr[d] = (G0 >> d & 1) ? 0 : (G1 >> d & 1) ? 1 : -1;
    }
    int hi = o.l1 > o.l2 ? 0 : 1;
    float fc = pos ? K.MMP : K.MMC + K.MMJ / max(4, o.J);
    float jr = min(1.f, o.J / K.JRF) * K.EDW[o.N];
    float el = K.ELM * jr, e2 = K.ET2 * jr, eu = K.EUM * jr;
    const float INF = 1e6;
    has = o.e0 | o.e1;
    val[0][0] = val[0][1] = val[63][0] = val[63][1] = -INF;
    for (int d = 1; d < 63; d++) {
      int v = vc[d], vj = vc[63 - d];
      for (int sg = 0; sg < 2; sg++) {
        float x;
        if (!v)
          x = -INF;
        else if (gr[d] < 0)
          x = (o.act >> d & 1) ? (!pos ? K.DEF * v - 35 : (nofl || o.N < 62) ? -INF : K.DEF * v - 100) : -INF;
        else {
          int sp = gr[d] ^ (int)(C >> d & 1);
          if (sp == sg)
            x = K.DEF * v + (pos ? 0 : (vj >= 2 ? e2 : 0));
          else
            x = (vj == 0 || nofl || (pos && o.N < 62)) ? -INF : K.DEF * v - fc + (pos ? 0 : gr[d] == hi ? eu - K.MMD : el);
        }
        val[d][sg] = x;
      }
    }
    tot = 0;
    vs0 = 1;
    for (int k = 1; k < 32; k++) {
      best[k] = max(0.f, max(max(val[k][0], val[k][1]), max(val[63 - k][0], val[63 - k][1])));
      tot += best[k];
      if (!vc[k] && !vc[63 - k]) vs0 |= 1u << k;
    }
    jk = 0;
    for (u64 t = has & (G0 | G1) & ~ENDS; t; t &= t - 1) {
      int d = __builtin_ctzll(t);
      if (vc[63 - d] >= vc[d]) jk |= 1ULL << d;
    }
    if (has & 1 & (G0 | G1)) jk |= 1;
    int gh = gr[63];
    sh = gh < 0 ? 0 : gh ^ (int)(C >> 63 & 1);
    hb = gh < 0 ? 200 : 0;
    a1 = vc[0] > 0;
    if (!pos) {
      for (int q = 0; q < 64; q++) stc[q] = 0;
    } else {
      for (int q = 0; q < 64; q++) stc[q] = K.BFAR;
      float w = (P != 0 && P != 63 && vc[P] > vc[63 - P]) ? K.DEF : 0;
      int gap = abs(o.l1 - o.l2);
      const u64* XN = gap == 1 ? STEP2 : STEP1;
      u64 XM = gap <= 2 ? ~0ULL : 0;
      u64 J = jk, seen = 0, L, cu;
      if (gr[P] >= 0) {
        u64 Gs = gr[P] ? G1 : G0, Gt = gr[P] ? G0 : G1;
        cu = (KNIGHT[P] & Gs) | (XN[P] & Gt & XM);
      } else
        cu = (STEP1[P] | STEP2[P]) & (G0 | G1);
      float c = K.JP;
      for (int r = 0; r < 3; r++) {
        u64 nw = cu & has & ~seen & ~ENDS;
        for (u64 t = nw; t; t &= t - 1) stc[__builtin_ctzll(t)] = c;
        seen |= cu;
        L = cu & J;
        cu = 0;
        for (u64 t = L; t; t &= t - 1) {
          int q = __builtin_ctzll(t);
          u64 Gs = gr[q] ? G1 : G0, Gt = gr[q] ? G0 : G1;
          cu |= (KNIGHT[q] & Gs) | (XN[q] & Gt & XM);
        }
        c += K.JP;
      }
      for (int q = 0; q < 64; q++) stc[q] += w;
      if (P != 0 && P != 63 && vc[P] && gr[P] >= 0) stc[P] = 0;
    }
  }
  // cost of a break from useful square p (phase sg) to q (phase sq)
  inline float brk(int p, int sgp, int q, int sgq, u32 vs, u64* R, bool& hr, bool bw = false) const {
    int t = jumpType[p][q];
    int gp = sgp ^ (int)(C >> p & 1), gq = sgq ^ (int)(C >> q & 1);
    int dx = abs(p % 8 - q % 8), dy = abs(p / 8 - q / 8);
    if (!pos && !hbk) {
      if (gp == gq) return t == 3 ? K.DEF : K.BFF + 20;
      if (!hr) {
        reach(p, gp, vs, R, bw);
        hr = true;
      }
      float b = dx + dy <= 4 ? K.BD + xb : K.BD * 1.8f + xb;
      if (R[1] >> q & 1)
        b = min(b, K.JP + 4);
      else if (R[2] >> q & 1)
        b = min(b, 2 * K.JP + 6);
      if (t == 2) b = min(b, K.B2);
      return min(b, K.BFF);
    }
    if (gp == gq) return t == 3 ? K.DEF : K.BFAR;
    if (!hr) {
      reach(p, gp, vs, R);
      hr = true;
    }
    if (R[1] >> q & 1) return K.JP;
    if (R[2] >> q & 1) return 2 * K.JP;
    return t == 2 ? K.B2 : K.BFAR;
  }
};

// best use of a fixed order (dynamic programme over side, group and crossings)
static thread_local int gMM;
static inline float mpen(const PlanCtx& x, int m) {
  float ov = m - K.RJ * x.J;
  return ov > 0 ? K.PMM * ov : 0;
}
static float scoreOrder(const PlanCtx& x, const Order& od) {
  struct F {
    float f[2][2][3];
    uint8_t c[2][2][3];
    int k;
    float lost;
    u32 vs;
  };
  F h[3];
  const float INF = 1e8;
  float bestc = x.tot;
  float inord = 0;
  for (int i = 0; i < od.m; i++) inord += x.best[od.k[i] & 31];
  float unc = x.tot - inord;
  float pre = 0;
  u32 vs = x.vs0;
  F *p1 = nullptr, *p2 = nullptr;
  int rot = 0;
  float sk1 = 0;  // p1: previous main vertex, p2: the one before
  for (int i = 0; i < od.m;) {
    int k = od.k[i] & 31;
    int lf = (i + 1 < od.m && (od.k[i + 1] & 128)) ? (od.k[i + 1] & 31) : 0;
    int adv = lf ? 2 : 1;
    float bk = x.best[k] + (lf ? x.best[lf] : 0);
    if (!x.vc[k] && !x.vc[63 - k]) {  // main empty: a side square can stand alone
      i++;
      if (lf) {  // treat side as main
        k = lf;
        lf = 0;
        bk = x.best[k];
        adv = 1;
      } else
        continue;
    }
    F& c = h[rot];
    rot = (rot + 1) % 3;
    c.k = k;
    for (int s = 0; s < 2; s++)
      for (int g = 0; g < 2; g++)
        for (int e = 0; e < 3; e++) c.f[s][g][e] = INF;
    bool any = false;
    u64 R1[2][2][3];
    bool hr1[2][2] = {{0, 0}, {0, 0}};
    u64 R2[2][2][3];
    bool hr2[2][2] = {{0, 0}, {0, 0}};
    for (int s = 0; s < 2; s++) {
      int q = s ? 63 - k : k;
      int cq = x.vc[q];
      if (!cq) continue;
      for (int g = 0; g < 2; g++) {
        float vq = x.val[q][g];
        if (vq < -1000) continue;
        float in[3] = {x.stc[q] + pre, INF, INF};
        uint8_t ic[3] = {0, 0, 0};
        bool mis = x.gr[q] >= 0 && (x.gr[q] ^ (int)(C >> q & 1)) != g;
        for (int pp = 0; pp < 2; pp++) {
          F* p = pp ? p2 : p1;
          if (!p) continue;
          float sk = pp ? sk1 : 0;
          for (int s0 = 0; s0 < 2; s0++) {
            int p0 = s0 ? 63 - p->k : p->k;
            for (int g0 = 0; g0 < 2; g0++) {
              float* f = p->f[s0][g0];
              if (f[0] >= INF && f[1] >= INF && f[2] >= INF) continue;
              const uint8_t* fc = p->c[s0][g0];
              if (jumpType[p0][q] == 1 && g0 == g) {
                for (int e = 0; e < 3; e++)
                  if (f[e] + sk < in[e]) {
                    in[e] = f[e] + sk;
                    ic[e] = fc[e];
                  }
              } else if (f[0] + sk < in[0]) {
                float b = x.brk(p0, g0, q, g, p->vs, pp ? R2[s0][g0] : R1[s0][g0], pp ? hr2[s0][g0] : hr1[s0][g0]);
                if (f[0] + sk + b < in[0]) {
                  in[0] = f[0] + sk + b;
                  ic[0] = fc[0];
                }
              }
            }
          }
        }
        float base = x.best[k] - vq;
        for (int ei = 0; ei < 3; ei++) {
          if (in[ei] >= INF) continue;
          for (int eo = 0; eo < 3; eo++) {
            int u = ei + eo + 1;
            if (u > cq) break;
            float cst = in[ei] + base + K.DEF * (cq - u);
            if (lf) {
              float bl = x.best[lf];
              if (u < cq) {
                for (int n : {lf, 63 - lf})
                  if (jumpType[q][n] == 1 && x.vc[n] && x.val[n][g] > -1000) {
                    int j = min(x.vc[n], cq - u);
                    bl = min(bl, x.best[lf] - x.val[n][g] + K.DEF * (x.vc[n] - j) - K.DEF * j);
                  }
              }
              cst += bl;
            }
            if (cst < c.f[s][g][eo]) {
              c.f[s][g][eo] = cst;
              c.c[s][g][eo] = ic[ei] + mis;
            }
            any = true;
          }
        }
      }
    }
    vs |= 1u << k;
    if (lf) vs |= 1u << lf;
    c.vs = vs;
    c.lost = bk;
    float aft = inord - pre - bk;  // everything after this vertex
    if (any) {
      for (int s = 0; s < 2; s++)
        for (int g = 0; g < 2; g++)
          if (c.f[s][g][0] < INF) {
            int q = s ? 63 - k : k;
            float t = c.f[s][g][0] + aft + unc + x.endc(q, g) + mpen(x, c.c[s][g][0]);
            if (t < bestc) {
              bestc = t;
              gMM = c.c[s][g][0];
            }
          }
      p2 = p1;
      sk1 = 0;
      p1 = &c;
      if (p2) { sk1 = bk; }
    } else {  // unusable vertex: all paths through it lose it
      if (p1)
        for (int s = 0; s < 2; s++)
          for (int g = 0; g < 2; g++)
            for (int e = 0; e < 3; e++) p1->f[s][g][e] += bk;
      if (p2) {
        for (int s = 0; s < 2; s++)
          for (int g = 0; g < 2; g++)
            for (int e = 0; e < 3; e++) p2->f[s][g][e] += bk;
      }
      rot = (rot + 2) % 3;
    }
    pre += bk;
    i += adv;
  }
  return x.tot - bestc - K.DEF * x.U;
}

// proposes an order with a beam of width W; ns != 0 adds noise for variety
static float planOrder(const PlanCtx& x, int W, Order* out, u64 ns = 0) {
  u64 nr = ns | 1;
  static thread_local vector<PlanNode> cur, nx;
  static thread_local vector<PlanNode> keep[32];
  static thread_local vector<pair<float, int>> ord;
  static thread_local vector<u64> ht;
  if (ht.empty()) ht.assign(1 << 13, 0);
  const int* vc = x.vc;
  const float (*val)[2] = x.val;
  const float* best = x.best;
  const int* gr = x.gr;
  u64 has = x.has, G0 = x.G0, G1 = x.G1;
  bool pos = x.pos;
  float tot = x.tot;
  u32 ad[32];
  if (!pos)
    memcpy(ad, QN, sizeof ad);
  else
    for (int k = 1; k < 32; k++) {
      u32 a = 0;
      for (int p : {k, 63 - k})
        if (vc[p] && gr[p] >= 0) {
          u64 m = STEP1[p] & (gr[p] ? G0 : G1) & has & ~ENDS;
          a |= (u32)m | (u32)rev64(m);
        }
      ad[k] = a & ~1u;
    }
  auto push = [&](int par, u32 vs, int q, int sg, int ein, float cost) {
    float h0 = par >= 0 ? cur[par].h : 0;
    int m0 = (par >= 0 ? cur[par].mm : 0) + ((gr[q] >= 0 && (gr[q] ^ (int)(C >> q & 1)) != sg) ? 1 : 0);
    int k = orb(q);
    if (vs >> k & 1) return;
    int cq = vc[q];
    if (!cq || val[q][sg] < -1000) return;
    float c = cost + best[k] - val[q][sg];
    u32 nv = vs | (1u << k);
    float iso = 0;
    u32 fr = ~nv;
    for (u32 t = ad[k] & fr; t; t &= t - 1) {
      int n = __builtin_ctz(t);
      int d = __builtin_popcount(ad[n] & fr);
      if (d == 0)
        iso += K.ISO;
      else if (d == 1)
        iso += K.DEG1;
    }
    for (int eo = 1; eo <= 5; eo += 2) {
      int u = (ein + eo) / 2;
      if (u > cq) break;
      nx.push_back({nv, c + K.DEF * (cq - u), h0 + iso, (int16_t)par, (int8_t)q, (int8_t)sg, (int8_t)eo, -1, (int8_t)m0});
      if (u < cq)
        for (u64 t = STEP1[q] & has & ~ENDS; t; t &= t - 1) {
          int n = __builtin_ctzll(t), kn = orb(n);
          if (nv >> kn & 1 || val[n][sg] < -1000) continue;
          int j = min(vc[n], cq - u);
          nx.push_back({nv | (1u << kn), c + K.DEF * (cq - u - j) + best[kn] - val[n][sg] + K.DEF * (vc[n] - j), h0 + iso,
                        (int16_t)par, (int8_t)q, (int8_t)sg, (int8_t)eo, (int8_t)n,
                        (int8_t)(m0 + ((gr[n] >= 0 && (gr[n] ^ (int)(C >> n & 1)) != sg) ? 1 : 0))});
        }
    }
  };
  nx.clear();
  for (int q = 1; q < 63; q++) {
    if (!vc[q]) continue;
    for (int sg = 0; sg < 2; sg++) {
      if (val[q][sg] < -1000) continue;
      if (!pos) {
        int t = jumpType[q][63];
        if (t) push(-1, x.vs0, q, sg, 1, x.endc(q, sg));
      } else if (gr[q] >= 0 && (gr[q] ^ (int)(C >> q & 1)) == sg)
        push(-1, x.vs0, q, sg, 1, x.stc[q]);
    }
  }
  float bc = tot;
  int bl = -1, bi = -1;
  int l = 0;
  for (; l < 31; l++) {
    if (nx.empty()) break;
    ord.clear();
    for (int i = 0; i < (int)nx.size(); i++)
      ord.push_back(
          {nx[i].cost + nx[i].h + mpen(x, nx[i].mm) + (ns ? (float)(rng(nr) >> 40) * (K.PNZ / (1 << 24)) : 0.f), i});
    int k3 = min<int>(W * 3, ord.size());
    if (k3 < (int)ord.size()) nth_element(ord.begin(), ord.begin() + k3, ord.end());
    ord.resize(k3);
    sort(ord.begin(), ord.end());
    cur.clear();
    static thread_local vector<int> used;
    used.clear();
    for (auto& y : ord) {
      if ((int)cur.size() >= W) break;
      PlanNode& p = nx[y.second];
      u64 h = (((u64)p.vs << 12) | ((u64)p.last << 4) | (p.sg << 3) | p.e) + 1;
      u32 i = (h * 0x9E3779B97F4A7C15ULL) >> 51;
      bool dup = false;
      while (ht[i]) {
        if (ht[i] == h) {
          dup = true;
          break;
        }
        i = (i + 1) & 8191;
      }
      if (dup) continue;
      ht[i] = h;
      used.push_back(i);
      cur.push_back(p);
    }
    for (int i : used) ht[i] = 0;
    keep[l] = cur;
    nx.clear();
    for (int i = 0; i < (int)cur.size(); i++) {
      const PlanNode y = cur[i];
      int p = y.last;
      float rem = 0;
      for (u32 r = ~y.vs; r; r &= r - 1) rem += best[__builtin_ctz(r)];
      if (y.e == 1) {
        float c = y.cost + rem + (pos ? x.endc(p, y.sg) : 0) + mpen(x, y.mm);
        if (c < bc) {
          bc = c;
          bl = l;
          bi = i;
        }
      }
      if (y.vs == ~0u) continue;
      if (y.cost >= bc) continue;
      size_t b = nx.size();
      for (u64 t = STEP1[p] & has & ~ENDS; t; t &= t - 1) push(i, y.vs, __builtin_ctzll(t), y.sg, y.e, y.cost);
      if (y.e == 1) {
        int cp = C >> p & 1;
        if (!pos) {
          u64 R[3];
          bool hr = false;
          for (int q = 1; q < 63; q++) {
            if (!vc[q] || (y.vs >> orb(q) & 1)) continue;
            int t = jumpType[p][q];
            if (t == 1) continue;
            int cq = C >> q & 1;
            int so = y.sg ^ 1 ^ (cp ^ cq);
            if (val[q][so] > -1000) push(i, y.vs, q, so, 1, y.cost + x.brk(p, y.sg, q, so, y.vs, R, hr, true));
            if (t == 3 && val[q][y.sg ^ 1] > -1000) push(i, y.vs, q, y.sg ^ 1, 1, y.cost + K.DEF);
          }
        } else {
          int gp = y.sg ^ cp;
          u64 R[3];
          x.reach(p, gp, y.vs, R);
          u64 us = usedSq(y.vs), sn = R[0];
          for (int r = 1; r < 3; r++) {
            for (u64 t = R[r] & has & ~us & ~sn & ~ENDS; t; t &= t - 1) {
              int q = __builtin_ctzll(t);
              push(i, y.vs, q, gr[q] ^ (int)(C >> q & 1), 1, y.cost + K.JP * r);
            }
            sn |= R[r];
          }
          for (u64 t = STEP2[p] & (gp ? G0 : G1) & has & ~us & ~sn & ~ENDS; t; t &= t - 1) {
            int q = __builtin_ctzll(t);
            push(i, y.vs, q, gr[q] ^ (int)(C >> q & 1), 1, y.cost + K.B2);
          }
          for (u64 t = KNIGHT[p] & (gp ? G1 : G0) & has & ~us & ~ENDS; t; t &= t - 1) {
            int q = __builtin_ctzll(t);
            push(i, y.vs, q, gr[q] ^ (int)(C >> q & 1), 1, y.cost + K.DEF);
          }
          if (nx.size() == b)
            for (int q = 1; q < 63; q++)
              if (vc[q] && gr[q] >= 0 && !(y.vs >> orb(q) & 1))
                push(i, y.vs, q, gr[q] ^ (int)(C >> q & 1), 1, y.cost + K.BFAR);
        }
      }
    }
  }
  if (out) {
    PlanNode sq[32];
    int n = 0;
    int l_ = bl, i = bi;
    while (l_ >= 0 && i >= 0) {
      sq[n++] = keep[l_][i];
      i = keep[l_][i].par;
      l_--;
    }
    if (pos) reverse(sq, sq + n);
    out->m = 0;
    for (int k = 0; k < n; k++) {
      if (out->m < 31) out->k[out->m++] = orb(sq[k].last);
      if (sq[k].lf >= 0 && out->m < 31) out->k[out->m++] = orb(sq[k].lf) | 128;
    }
  }
  return tot - bc - K.DEF * x.U;
}

// cost of standing too far below both groups with no way back up
static inline float trapPenalty(const State& s, const Groups& o) {
  int hi = o.l1;
  if (o.n2 >= 4) hi = max(hi, o.l2);
  if (o.n3 >= 6) hi = max(hi, o.l3);
  int cur = o.zq;
  float pen = 0;
  int g = 0;
  while (cur < hi - 2) {
    if (++g > 6) return 3000;
    u64 v = s.b0 | s.b1;
    int L = 0, c = 0;
    for (int d = 2; d >= 1; d--) {
      u64 m = atLevel(s.z, cur + d) & v & ~(1ULL << 63);
      if (m) {
        L = cur + d;
        c = PC(m);
        break;
      }
    }
    if (!c) return 3000;
    pen += c >= 4 ? 10 : K.CLP / c;
    cur = L;
  }
  return pen;
}

// squares and groups used by the best reading of an order
struct Plan {
  u64 H, Sg;
  int m;
  int8_t q[32], eo[32], lf[32], lj[32];
};
static float tracePlan(const PlanCtx& x, const Order& od, Plan& pt) {
  struct F {
    float f[2][2][3];
    int16_t pv[2][2][3];
    int8_t ps[2][2][3], pg[2][2][3], pe[2][2][3], lq[2][2][3];
    int k;
    u32 vs;
  };
  static thread_local F h[32];
  int nv = 0;
  const float INF = 1e8;
  float bestc = x.tot;
  int be = -1, bs = 0, bg = 0;
  float inord = 0;
  for (int i = 0; i < od.m; i++) inord += x.best[od.k[i] & 31];
  float unc = x.tot - inord, pre = 0;
  u32 vs = x.vs0;
  int p1 = -1, p2 = -1;
  float sk1 = 0;
  for (int i = 0; i < od.m;) {
    int k = od.k[i] & 31;
    int lf = (i + 1 < od.m && (od.k[i + 1] & 128)) ? (od.k[i + 1] & 31) : 0;
    int adv = lf ? 2 : 1;
    float bk = x.best[k] + (lf ? x.best[lf] : 0);
    if (!x.vc[k] && !x.vc[63 - k]) {
      i++;
      if (lf) {
        k = lf;
        lf = 0;
        bk = x.best[k];
        adv = 1;
      } else
        continue;
    }
    F& c = h[nv];
    c.k = k;
    for (int s = 0; s < 2; s++)
      for (int g = 0; g < 2; g++)
        for (int e = 0; e < 3; e++) c.f[s][g][e] = INF;
    bool any = false;
    u64 R[2][2][2][3];
    bool hr[2][2][2] = {};
    for (int s = 0; s < 2; s++) {
      int q = s ? 63 - k : k;
      int cq = x.vc[q];
      if (!cq) continue;
      for (int g = 0; g < 2; g++) {
        float vq = x.val[q][g];
        if (vq < -1000) continue;
        float in[3] = {x.stc[q] + pre, INF, INF};
        int16_t sv[3] = {-1, -1, -1};
        int8_t ss[3] = {}, sg[3] = {};
        for (int pp = 0; pp < 2; pp++) {
          int pi = pp ? p2 : p1;
          if (pi < 0) continue;
          F* p = &h[pi];
          float sk = pp ? sk1 : 0;
          for (int s0 = 0; s0 < 2; s0++) {
            int p0 = s0 ? 63 - p->k : p->k;
            for (int g0 = 0; g0 < 2; g0++) {
              float* f = p->f[s0][g0];
              if (jumpType[p0][q] == 1 && g0 == g) {
                for (int e = 0; e < 3; e++)
                  if (f[e] + sk < in[e]) {
                    in[e] = f[e] + sk;
                    sv[e] = pi;
                    ss[e] = s0;
                    sg[e] = g0;
                  }
              } else if (f[0] + sk < in[0]) {
                float b = x.brk(p0, g0, q, g, p->vs, R[pp][s0][g0], hr[pp][s0][g0]);
                if (f[0] + sk + b < in[0]) {
                  in[0] = f[0] + sk + b;
                  sv[0] = pi;
                  ss[0] = s0;
                  sg[0] = g0;
                }
              }
            }
          }
        }
        float base = x.best[k] - vq;
        for (int ei = 0; ei < 3; ei++) {
          if (in[ei] >= INF) continue;
          for (int eo = 0; eo < 3; eo++) {
            int u = ei + eo + 1;
            if (u > cq) break;
            float cst = in[ei] + base + K.DEF * (cq - u);
            int ln = -1;
            if (lf) {
              float bl = x.best[lf];
              if (u < cq) {
                for (int n : {lf, 63 - lf})
                  if (jumpType[q][n] == 1 && x.vc[n] && x.val[n][g] > -1000) {
                    int j = min(x.vc[n], cq - u);
                    float y = x.best[lf] - x.val[n][g] + K.DEF * (x.vc[n] - j) - K.DEF * j;
                    if (y < bl) {
                      bl = y;
                      ln = n;
                    }
                  }
              }
              cst += bl;
            }
            if (cst < c.f[s][g][eo]) {
              c.f[s][g][eo] = cst;
              c.pv[s][g][eo] = sv[ei];
              c.ps[s][g][eo] = ss[ei];
              c.pg[s][g][eo] = sg[ei];
              c.pe[s][g][eo] = ei;
              c.lq[s][g][eo] = ln;
            }
            any = true;
          }
        }
      }
    }
    vs |= 1u << k;
    if (lf) vs |= 1u << lf;
    c.vs = vs;
    float aft = inord - pre - bk;
    if (any) {
      for (int s = 0; s < 2; s++)
        for (int g = 0; g < 2; g++)
          if (c.f[s][g][0] < INF) {
            int q = s ? 63 - k : k;
            float t = c.f[s][g][0] + aft + unc + x.endc(q, g);
            if (t < bestc) {
              bestc = t;
              be = nv;
              bs = s;
              bg = g;
            }
          }
      p2 = p1;
      sk1 = p2 >= 0 ? bk : 0;
      p1 = nv;
      nv++;
    } else {
      if (p1 >= 0)
        for (int s = 0; s < 2; s++)
          for (int g = 0; g < 2; g++)
            for (int e = 0; e < 3; e++) h[p1].f[s][g][e] += bk;
      if (p2 >= 0)
        for (int s = 0; s < 2; s++)
          for (int g = 0; g < 2; g++)
            for (int e = 0; e < 3; e++) h[p2].f[s][g][e] += bk;
    }
    pre += bk;
    i += adv;
  }
  pt.H = pt.Sg = 0;
  pt.m = 0;
  int e = 0;
  int8_t tq[64], te[64], tl[64], tj[64];
  int n = 0;
  while (be >= 0) {
    F& c = h[be];
    int q = bs ? 63 - c.k : c.k;
    int l = c.lq[bs][bg][e];
    {
      int u = c.pe[bs][bg][e] + e + 1;
      te[n] = 2 * e + 1;
      tl[n] = l;
      tj[n] = l >= 0 ? min(x.vc[l], x.vc[q] - u) : 0;
    }
    if (l >= 0) {
      pt.H |= 1ULL << l;
      if (bg) pt.Sg |= 1ULL << l;
    }
    pt.H |= 1ULL << q;
    if (bg) pt.Sg |= 1ULL << q;
    tq[n++] = q;
    int nb_ = c.pv[bs][bg][e], ns = c.ps[bs][bg][e], ng = c.pg[bs][bg][e], ne = c.pe[bs][bg][e];
    be = nb_;
    bs = ns;
    bg = ng;
    e = ne;
  }
  for (int i = n - 1; i >= 0; i--)
    if (pt.m < 32) {
      pt.eo[pt.m] = te[i];
      pt.lf[pt.m] = tl[i];
      pt.lj[pt.m] = tj[i];
      pt.q[pt.m++] = tq[i];
    }
  return x.tot - bestc - K.DEF * x.U;
}

// stepping stones can only be used as often as they have visits left
static float hopPenalty(const PlanCtx& x, const Plan& p) {
  if (p.m < 2) return 0;
  int cnt[64];
  for (int q = 0; q < 64; q++) cnt[q] = (x.jk >> q & 1) ? x.vc[q] : 0;
  u64 dead = 0;
  float pen = 0;
  auto grp = [&](int q) { return (int)(p.Sg >> q & 1) ^ (int)(C >> q & 1); };
  for (int i = 0; i + 1 < p.m; i++) {
    int a = p.q[i], b = p.q[i + 1];
    dead |= (1ULL << a) | (1ULL << (63 - a));
    int ga = grp(a), gb = grp(b);
    if (jumpType[a][b] == 1 && ga != gb) continue;
    if (ga == gb) continue;
    if (jumpType[a][b] == 2) continue;  // breadth-first over junk squares in their present groups
    int8_t par[64];
    memset(par, -1, sizeof par);
    int8_t qu[64];
    int8_t dep[64];
    int h = 0, t = 0;
    auto addn = [&](int u, int gu, int du) {
      u64 Gs = gu ? x.G1 : x.G0, Gt = gu ? x.G0 : x.G1;
      u64 n = ((KNIGHT[u] & Gs) | (STEP1[u] & Gt));
      return n;
    };
    bool ok = false;
    int last = -1;
    u64 n0 = addn(a, ga, 0);
    for (u64 m = n0 & x.jk & ~dead; m; m &= m - 1) {
      int q = __builtin_ctzll(m);
      if (cnt[q] > 0 && q != b) {
        par[q] = q;
        dep[q] = 1;
        qu[t++] = q;
      }
    }
    while (h < t && !ok) {
      int u = qu[h++];
      u64 n = addn(u, x.gr[u], 0);
      if ((n >> b & 1)) {
        ok = true;
        last = u;
        break;
      }
      if (dep[u] >= 3) continue;
      for (u64 m = n & x.jk & ~dead; m; m &= m - 1) {
        int q = __builtin_ctzll(m);
        if (cnt[q] > 0 && par[q] < 0 && q != b) {
          par[q] = u;
          dep[q] = dep[u] + 1;
          qu[t++] = q;
        }
      }
    }
    if (ok) {
      int u = last;
      while (true) {
        cnt[u]--;
        if (par[u] == u) break;
        u = par[u];
      }
    } else
      pen += K.RPN;
  }
  return pen;
}

// minutes of the traced plan: every sit is 4 x the current size of its group, shorter at the start and at the end
static float danceMinutes(const State& s, const Groups& o, const PlanCtx& x, const Plan& p) {
  if (!p.m) return 0;
  int sz[2] = {(int)PC(x.G0), (int)PC(x.G1)};
  bool sat[64] = {};
  float T = 0;
  int lz[2] = {o.l1, o.l2};
  bool first = true;
  auto grp = [&](int q) { return (int)(p.Sg >> q & 1) ^ (int)(C >> q & 1); };
  u64 gone = 0;
  auto sit = [&](int q, int D) {
    int g = grp(q), O = 63 - q;
    int og = (gone >> O & 1) ? -1 : (x.G0 >> O & 1) ? 0 : (x.G1 >> O & 1) ? 1 : -1;
    int n = sz[g];
    if (D > 0 && !sat[q]) {
      sat[q] = true;
      if (og >= 0) {
        if (og == g) { n = sz[g] - 1; }
        sz[og]--;
        gone |= 1ULL << O;
        if (og != g) n = sz[g];
      }
    }
    T += D * n;
  };
  int g0 = grp(p.q[0]);
  int D0 = lz[g0] - lz[1 - g0] + 2;
  if (D0 < 0) D0 = 0;
  if (D0 > 4) D0 = 4;
  auto D = [&]() {
    int d = first ? D0 : 4;
    first = false;
    return d;
  };
  for (int i = 0; i < p.m; i++) {
    int q = p.q[i];
    for (int j = 0; j < p.lj[i]; j++) {
      sit(q, D());
      sit(p.lf[i], D());
    }
    if (i + 1 < p.m) {
      int r = p.q[i + 1];
      int bn = (p.eo[i] - 1) / 2;
      for (int b = 0; b < bn; b++) {
        sit(q, D());
        sit(r, D());
      }
      int t = jumpType[q][r];
      if (t == 1 && grp(q) != grp(r))
        sit(q, D());
      else if (grp(q) == grp(r)) {
      } else if (t == 2) {
        int d = D();
        sit(q, max(0, d - 1));
        first = true;
        D0 = 3;
      } else
        sit(q, D());
    } else {
      int t = jumpType[q][63];
      int d = D();
      if (t == 1)
        sit(q, d);
      else if (t == 2)
        sit(q, max(0, d - 1));
    }
  }
  return T;
}

// Below this many minutes danceValue returns a quick estimate instead of the exact walk.
static thread_local float XTH = 9300;
// length of the whole tour if the dance starts now and follows this order
static inline float danceValue(const State& s, const Groups& o_, const Order& d) {
  Groups o = o_;
  keepTwoGroups(s, o);
  PlanCtx x;
  x.build(s, o, 0, true, 0, true);
  float v = s.T + o.V - trapPenalty(s, o) + scoreOrder(x, d);
  if (v < XTH) return v - 40;
  Plan p;
  tracePlan(x, d, p);
  float bad = 0;
  {  // price only what the walk itself cannot show: gaps with no stepping stones, a bad start and a bad finish
    if (p.m) {
      bad += x.stc[p.q[0]] > K.JP * 4 ? 300 : 0;
      int sg = p.Sg >> p.q[p.m - 1] & 1;
      float ec = x.endc(p.q[p.m - 1], sg);
      if (ec > 100) bad += ec;
      u32 vs = x.vs0;
      for (int i = 0; i + 1 < p.m; i++) {
        int a = p.q[i], b = p.q[i + 1];
        vs |= 1u << orb(a);
        if (p.lf[i] >= 0) vs |= 1u << orb(p.lf[i]);
        int sa = p.Sg >> a & 1, sb = p.Sg >> b & 1;
        if (jumpType[a][b] == 1 && sa == sb) continue;
        u64 R[3];
        bool hr = false;
        float c = x.brk(a, sa, b, sb, vs, R, hr);
        if (c >= K.BFAR) bad += K.BFAR;
      }
    }
    bad += hopPenalty(x, p);
  }
  return s.T + danceMinutes(s, o, x, p) - trapPenalty(s, o) - bad;
}

// random local changes, kept when the value does not drop
static float improveOrder(const State& s, const Groups& q, Order& o, float v, int it, u64& r) {
  u32 vs0 = 1;
  for (int k = 1; k < 32; k++) {
    int a = k, b = 63 - k;
    if (!visitsLeft(s, a) && !visitsLeft(s, b)) vs0 |= 1u << k;
  }
  int stale = 0;
  for (int t = 0; t < it; t++) {
    Order n = o;
    int m = n.m;
    int k = rng(r) % 9;
    if (m < 3) k = 5;
    if (k < 3) {
      int i = rng(r) % m, j = rng(r) % m;
      if (i > j) swap(i, j);
      if (i == j) continue;
      if (k == 2 && j - i > 6) j = i + 1 + rng(r) % 6;
      if (j >= m) continue;
      reverse(n.k + i, n.k + j + 1);
      for (int q2 = i; q2 <= j; q2++) n.k[q2] &= 31;
      if (j + 1 < m) n.k[j + 1] &= 31;
    } else if (k < 5 || k == 8) {
      int l = 1 + rng(r) % (k == 8 ? 6 : 3);
      if (m <= l + 1) continue;
      int i = rng(r) % (m - l + 1);
      uint8_t b[8];
      for (int q2 = 0; q2 < l; q2++) b[q2] = n.k[i + q2] & 31;
      for (int q2 = i; q2 + l < m; q2++) n.k[q2] = n.k[q2 + l];
      m -= l;
      if (i < m) n.k[i] &= 31;
      int p = rng(r) % (m + 1);
      if (rng(r) & 1) reverse(b, b + l);
      for (int q2 = m - 1; q2 >= p; q2--) n.k[q2 + l] = n.k[q2];
      if (p < m) n.k[p + l] &= 31;
      for (int q2 = 0; q2 < l; q2++) n.k[p + q2] = b[q2];
      if (l == 1 && p > 0 && (rng(r) & 1)) n.k[p] |= 128;
    } else if (k == 5) {
      u32 in = vs0;
      for (int q2 = 0; q2 < m; q2++) in |= 1u << (n.k[q2] & 31);
      u32 miss = ~in;
      if (!miss || m >= 31) {
        if (m < 2) continue;
        int q2 = 1 + rng(r) % (m - 1);
        n.k[q2] ^= 128;
      } else {
        int c = rng(r) % __builtin_popcount(miss);
        while (c--) miss &= miss - 1;
        int b = __builtin_ctz(miss);
        int p = rng(r) % (m + 1);
        for (int q2 = m - 1; q2 >= p; q2--) n.k[q2 + 1] = n.k[q2];
        if (p + 1 <= m) n.k[p + 1] &= 31;
        n.k[p] = b;
        if (p > 0 && (rng(r) & 1)) n.k[p] |= 128;
        n.m++;
      }
    } else {
      int q2 = 1 + rng(r) % (m - 1);
      if (k == 6)
        n.k[q2] ^= 128;
      else {
        swap(n.k[q2 - 1], n.k[q2]);
        n.k[q2 - 1] &= 31;
        n.k[q2] = (n.k[q2] & 31) | ((rng(r) & 1) ? 128 : 0);
        if (q2 + 1 < m) n.k[q2 + 1] &= 31;
      }
    }
    n.k[0] &= 31;
    for (int q2 = 1; q2 < n.m; q2++)
      if ((n.k[q2] & 128) && (n.k[q2 - 1] & 128)) n.k[q2] &= 31;
    float y = danceValue(s, q, n);
    if (y >= v) {
      if (y > v + .5) stale = 0;
      v = y;
      o = n;
    }
    if (++stale > it / 2 + 2000) break;
  }
  return v;
}

// Plays an order with the real rules, finding zero-wait routes across gaps. Returns the final minute or -1.
static int playDance(const State& s0, const Order& od, vector<Move>& out) {
  Groups o;
  readGroups(s0.z, s0.b0, s0.b1, s0.pos, o);
  keepTwoGroups(s0, o);
  PlanCtx x;
  x.build(s0, o, 0, true, 0, true);
  Plan p;
  tracePlan(x, od, p);
  if (!p.m) return -1;
  vector<int> seq;  // squares where useful sits happen, in walking order
  for (int i = 0; i < p.m; i++) {
    int q = p.q[i];
    for (int j = 0; j < p.lj[i]; j++) {
      seq.push_back(q);
      seq.push_back(p.lf[i]);
    }
    if (i + 1 < p.m) {
      int bn = (p.eo[i] - 1) / 2;
      for (int b = 0; b < bn; b++) {
        seq.push_back(q);
        seq.push_back(p.q[i + 1]);
      }
    }
    seq.push_back(q);
  }
  State s = s0;
  u64 useful = p.H;
  auto lvl = [&](int q) { return (int)s.z[q]; };
  vector<Move> mv;
  auto go = [&](int D, int q) -> bool {
    State n;
    if (!step(s, D, q, n)) return false;
    mv.push_back({n.T - s.T, q});
    s = n;
    return true;
  };
  // reach y from the current square; first wait is as long as the jump allows, the rest are zero waits over spare
  // squares
  auto reach = [&](int y, bool sitFirst) -> bool {
    struct N {
      State s;
      int par;
      int D, q;
    };
    vector<N> b;
    b.push_back({s, -1, 0, 0});
    for (size_t h = 0; h < b.size() && b.size() < 4000; h++) {
      N cur = b[h];
      int dp = 0;
      for (int i = h; b[i].par >= 0; i = b[i].par) dp++;
      if (dp > 4) continue;
      int P = cur.s.pos;
      int A = cur.s.z[P];
      vector<pair<int, int>> op;
      for (int q : neighbours[P]) {
        if (!visitsLeft(cur.s, q)) continue;
        if (q != y && ((useful >> q & 1) || q == 63)) continue;
        int t = jumpType[P][q];
        bool same = cur.s.z[q] == A && q != 63 - P;
        if (same) {
          if (t == 3) {
            op.push_back({0, q});
            if (dp == 0 && sitFirst)
              for (int d : {4, 3, 2, 1}) op.push_back({d, q});
          }
        } else {
          int k = t == 1 ? 2 : t == 2 ? 1 : 0;
          for (int d : {A + k - cur.s.z[q], A - k - cur.s.z[q]})
            if (d >= 0 && (dp == 0 && sitFirst ? d <= 6 : d == 0)) op.push_back({d, q});
        }
      }
      sort(op.rbegin(), op.rend());
      for (auto& e : op) {
        State n;
        if (!step(cur.s, e.first, e.second, n)) continue;
        b.push_back({n, (int)h, e.first, e.second});
      }
    }
    int bi = -1;
    float bv = -1e9;
    for (size_t i = 1; i < b.size(); i++)
      if (b[i].q == y && b[i].s.pos == y && !b[i].s.in) {
        int dp = 0;
        for (int j = i; b[j].par >= 0; j = b[j].par) dp++;
        float v = b[i].s.T - 6 * dp;
        if (v > bv) {
          bv = v;
          bi = i;
        }
      }
    if (bi < 0) return false;
    vector<pair<int, int>> r;
    for (int i = bi; b[i].par >= 0; i = b[i].par) r.push_back({b[i].D, b[i].q});
    reverse(r.begin(), r.end());
    for (auto& e : r)
      if (!go(e.first, e.second)) return false;
    return true;
  };
  if (s.pos != seq[0]) {
    if (!reach(seq[0], false)) return -1;
  }
  for (size_t i = 0; i + 1 < seq.size(); i++) {
    int y = seq[i + 1];
    int t = jumpType[s.pos][y];
    int D = t == 1 ? lvl(s.pos) - lvl(y) + 2 : -1;
    bool ok = false;
    if (t == 1 && D >= 0 && lvl(s.pos) != lvl(y)) ok = go(D, y);
    if (!ok && !reach(y, true)) return -1;
  }
  {
    int P = s.pos, t = jumpType[P][63];
    int D = t == 1 ? lvl(P) - lvl(63) + 2 : t == 2 ? lvl(P) - lvl(63) + 1 : 0;
    if (!t) return -1;
    if (D < 0) D = 0;
    if (!go(D, 63)) {
      if (t == 2 && D >= 2 && go(D - 2, 63))
        ;
      else
        return -1;
    }
  }
  out = mv;
  return s.T;
}
