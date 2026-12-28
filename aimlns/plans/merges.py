#!/usr/bin/env python3
"""Searches all merges that lead to a board at once, by branch and price. Start it from the aimlns folder:

    python3 plans/merges.py --out ../runs/merges_a --threads 30 --hours 10

A board says in which group every point outside the dance stands when the walk begins, and on which levels the groups are.
Thousands of plans lead to the same board. One linear program covers them all: the walk and the dance as in plan.py, and
exactly one line out of a pool, where a line is a complete way up to the board. The program says what a visit of each
square and the group of each dance square are worth, and for these prices new lines are found in four ways:

  price    the cheapest line of every plan in a library, 0.2 to 1 millisecond each       (lib.lines)
  closer   the same with branch and bound, for plans that `price` could not decide
  near     plans near those with the best lines, by random changes                       (lib.changes)
  beam     new merges, from the climb to the board                                       (lib.beam)

Then SCIP branches (`Board.tree`): first on the choice of every point - which waits on its opposite bring it into its group -
then on the exchange and the ways of the walk, and at every node new lines are looked for. When the walk is whole, one line is
made to measure for it. A branch ends when even the linear program is worse than the record. That is no proof, because library
and beam can miss a merge.

DIR/log.txt has a line for every job, DIR/tours every tour that beat the record, DIR/best.txt the longest one, and
DIR/boards.json what is known about every board. `touch DIR/STOP` ends the run; the same command goes on.
"""
import argparse
import collections
import glob
import hashlib
import heapq
import json
import os
import random
import signal
import subprocess
import sys
import tempfile
import time
from concurrent.futures import FIRST_COMPLETED, ProcessPoolExecutor, wait
from types import SimpleNamespace

import highspy
import numpy as np

import lib
from lib import LEVEL, moves_of
from plan import Family, MANY, Plan, circles, connected, solved

HOME = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
INF = highspy.kHighsInf
FIELDS = 'visits', 'lower', 'gain', 'end', 'cost', 'line'
GUESSES = (4., 3., 0.), (4., 3., 8.), (2., 1., 2.), (4., 8., 14.), (8., 5., 4.)      # for the beam: a group, a square alone, a group out of reach


def join(a, b):
    """two pools as one, without doubles"""
    c = b if a is None else {k: np.concatenate([a[k], b[k]]) for k in FIELDS}
    key = np.concatenate([c['visits'].astype(np.int64)] + [c[k].astype(np.int64)[:, None] for k in ('lower', 'end', 'gain')], 1)
    i = np.sort(np.unique(key, axis=0, return_index=True)[1])
    return {k: c[k][i] for k in FIELDS}


def varied(r, most):
    """the cheapest lines, first three of each kind (groups of the dance squares and last square)"""
    seen, first, rest = collections.Counter(), [], []
    for j in np.argsort(r['cost'], kind='stable'):
        k = int(r['lower'][j]), int(r['end'][j])
        (first if seen[k] < 3 else rest).append(j)
        seen[k] += 1
    return {k: r[k][np.array((first + rest)[:most], int)] for k in r}


def key_of(p):
    """what makes two boards different: groups of the points outside the dance, levels, visits used up on dance squares"""
    return hashlib.md5(repr((str(p.fam), p.up, p.offset, p.label, sorted(p.used.items()))).encode()).hexdigest()[:12]


def classes(p):
    """the board in short: U, L or M (between) for the starting levels 0 to 14, x if they differ"""
    c = collections.defaultdict(set)
    for q in range(64):
        if q not in p.H and q not in p.fam.spare and q not in (0, 63): c[LEVEL[q]].add('ULM-'[p.label[q]])
    return ''.join('.' if z not in c else c[z].pop() if len(c[z]) == 1 else 'x' for z in range(15))


class Board(Plan):
    """the program for all plans with the same board as `plan0`"""
    TOO_OFTEN, WRONG, ELSEWHERE = 80., 40., 30.         # minutes for a fourth visit, a dance square in the wrong group, another last square

    def __init__(self, plan0, climbs, seed=1):
        self.fam, self.H, self.lift, self.ok, self.list = plan0.fam, plan0.H, 0, True, plan0.list
        self.used, self.label, self.up, self.low, self.offset, self.outs = plan0.used, plan0.label, plan0.up, plan0.low, plan0.offset, plan0.outs
        self.lev = [plan0.lev[-1]]
        self.ends = [plan0.lev[-1].get(q, 127) for q in range(64)]
        self.climbs = [c for c in climbs if collections.Counter(q for _, q in moves_of(c) if q in self.H) == self.used]
        self.random, self.pool = random.Random(seed), None
        self.plans, self.known, self.packs, self.last = [], set(), [], []       # the library; `last`: bound for the reduced cost of its lines, lately
        self.unclear, self.prices = [], None                     # plans that `price` could not decide; the last prices of `settle`
        self.memory = np.zeros((0, 1782), np.float32)            # multipliers for lib.lines
        self.count, self.time, self.nodes = collections.Counter(), collections.Counter(), 0
        self.build()

    # ---------------------------------------------------------------- the program without lines
    def before(self, b):
        """rows for exactly one line: its visits, the groups of the dance squares after it, where it ends"""
        self.first_extra = len(b.cost)
        self.row_visit, self.row_group, self.row_end, self.over, self.wrong, self.choices = {}, {}, {}, [], [], b.choices
        self.enter = {q: dict(r) for q, r in b.enter.items() if r}
        self.of_group = {O: {y: g for g in (0, 1) for y in b.begin[O][g]} for O in b.choices}
        def row(lo, hi, r): b.rows.append((lo, hi, r)); return len(b.rows) - 1
        def slack(r, sign, price, most, where):
            r[b.column(price, most)] = sign
            where.append(len(b.cost) - 1)
        self.row_one = row(1, 1, {})
        for q in b.walk:
            r = dict(b.enter.get(q, {}))
            slack(r, -1, self.TOO_OFTEN, 3., self.over)
            self.row_visit[q] = row(MANY, 3 - (q == 0) - b.over[q], r)
        for s in sorted(self.H):
            r = {y: -1 for y in b.begin[s][0]}
            for sign in (1, -1): slack(r, sign, self.WRONG, 1., self.wrong)
            self.row_group[s] = row(0, 0, r)
        for q, i in b.entry.items():
            r = {i: -1}
            for sign in (1, -1): slack(r, sign, self.ELSEWHERE, 1., self.wrong)
            self.row_end[q] = row(0, 0, r)
        return True

    def build(self):
        cost, ub, rows = self.model()
        rows = rows + [(MANY, -MANY, dict.fromkeys(self.upper, 1))]          # the number of upper waits
        self.n, self.m = len(cost), len(rows)
        self.free = set(range(self.first_extra, len(cost)))      # columns that are no arcs and no choices: penalties
        self.cost, self.ub = np.array(cost, float), np.array(ub, float)
        self.base = self.cost.copy()
        self.rlo = np.array([a if a > -1e29 else -INF for a, b, r in rows], float)
        self.rhi = np.array([b if b < 1e29 else INF for a, b, r in rows], float)
        cols = [[] for _ in range(self.n)]
        for i, (a, b, r) in enumerate(rows):
            for c, v in r.items(): cols[c].append((i, v))
        self.start = np.cumsum([0] + [len(c) for c in cols])
        self.index = np.array([i for c in cols for i, v in c], np.int32)
        self.value = np.array([v for c in cols for i, v in c], float)
        self.line_rows = np.array([self.row_one, *self.row_visit.values(), *self.row_group.values(), *self.row_end.values()])
        # EXCHANGES=d3:rep,e6:rev,e4:rep,d5:rev in the environment: only these squares and kinds of exchanges. For the usual dances no other one is of any use (every
        # other one alone has a bound more than 200 minutes lower), and without them the linear program cannot mix halves of several exchanges.
        if os.environ.get('EXCHANGES'):
            keep = {tuple(x.split(':')) for x in os.environ['EXCHANGES'].split(',')}
            for i, a in enumerate(self.walk):
                if a[3] in ('rep', 'rev', 'sit', 'lone', 'repl', 'revl') and (lib.name(a[4][0] if a[3] in ('rep', 'repl', 'lone') else a[4][2]), a[3][:3]) not in keep: self.ub[i] = 0.

    def program(self, waits=None, fixed={}, integer=False, extra=(), local=None, some=None):
        """the program with the lines of the pool (or some of them), so many upper waits, some fixed columns or other limits for
        all, for HiGHS"""
        L = self.pool if some is None else {k: self.pool[k][some] for k in ('visits', 'lower', 'gain', 'end')}
        n = len(L['gain'])
        upper = (L['lower'][:, None] >> np.array(list(self.row_group), np.uint64)) & np.uint64(1) == 0
        D = np.concatenate([np.ones((n, 1)), L['visits'][:, list(self.row_visit)], upper, L['end'][:, None] == np.array(list(self.row_end))[None]], 1).astype(float)
        i, j = np.nonzero(D)
        order = np.argsort(self.line_rows[j] + i * 10 ** 6, kind='stable')
        lp = highspy.HighsLp()
        lp.num_col_, lp.num_row_ = self.n + n, self.m
        lo, hi, rlo, rhi = np.zeros(self.n + n), np.concatenate([self.ub, np.ones(n)]), self.rlo, self.rhi
        if local: lo[:self.n], hi[:self.n] = local
        for c, x in fixed.items(): lo[c] = hi[c] = x
        if integer: hi[self.over + self.wrong] = 0
        if waits is not None:
            rlo, rhi = rlo.copy(), rhi.copy()
            rlo[-1] = rhi[-1] = waits
        lp.col_cost_, lp.col_lower_, lp.col_upper_, lp.row_lower_, lp.row_upper_ = np.concatenate([self.cost, -L['gain'].astype(float)]), lo, hi, rlo, rhi
        a = lp.a_matrix_
        a.format_ = highspy.MatrixFormat.kColwise
        a.start_ = np.concatenate([self.start, self.start[-1] + np.cumsum(np.bincount(i, minlength=n))])
        a.index_, a.value_ = np.concatenate([self.index, self.line_rows[j][order].astype(np.int32)]), np.concatenate([self.value, D[i, j][order]])
        h = highspy.Highs()
        for k, x in (('output_flag', False), ('threads', 1)): h.setOptionValue(k, x)
        if integer: lp.integrality_ = [highspy.HighsVarType.kInteger] * self.n + [highspy.HighsVarType.kContinuous if integer == 'walk' else highspy.HighsVarType.kInteger] * n
        h.passModel(lp)
        for low, up, r in extra: h.addRow(low, up, len(r), np.array(list(r), np.int32), np.array(list(r.values()), float))
        return h

    def lp(self, waits=None, fixed={}, integer=False, seconds=60, cut=None, extra=(), local=None, some=None):
        """Solves it: (value, prices, solution). prices: visit of a square, group of a dance square, last square, and what the
        line may cost. integer: True for everything, 'walk' for all but the lines"""
        t, h = time.time(), self.program(waits, fixed, integer, extra, local, some)
        for k, x in (('time_limit', float(seconds)), *((('mip_abs_gap', .99), ('objective_bound', float(self.const - cut + .5))) if integer else
                     (('solver', 'ipm'), ('run_crossover', 'off'), ('ipm_optimality_tolerance', 1e-4)))): h.setOptionValue(k, x)
        h.run()
        kind, info = 'integers' if integer else 'lp', h.getInfo()
        self.time[kind] += time.time() - t
        self.count[kind] += 1
        good = info.primal_solution_status == 2 if integer else solved(h)
        if not good and not integer:                             # the interior point method can fail: ask the simplex method
            self.count['failed'] += 1
            for k, x in (('solver', 'simplex'), ('time_limit', float(seconds) * 3)): h.setOptionValue(k, x)
            h.clearSolver()
            h.run()
            info, good = h.getInfo(), solved(h)
            if good: self.count['saved by simplex'] += 1
            elif h.getModelStatus() != highspy.HighsModelStatus.kInfeasible: self.count['still unclear: ' + str(h.getModelStatus())] += 1
        if not good: return None, None, None
        sol, value = h.getSolution(), self.const - info.objective_function_value
        x = np.array(sol.col_value)
        if integer: return value, None, x
        d = np.array(sol.row_dual)
        visit, group, end = np.zeros(64), np.zeros((64, 2)), np.full(64, 1e9)
        for q, r in self.row_visit.items(): visit[q] = max(0, -d[r])
        for s, r in self.row_group.items(): group[s, 0] = -d[r]
        for q, r in self.row_end.items(): end[q] = -d[r]
        self.waits = float(x[self.upper].sum())
        return value, (visit, group, end, d[self.row_one]), x

    # ---------------------------------------------------------------- lines
    def add(self, r):
        n = 0 if self.pool is None else len(self.pool['gain'])
        self.pool = join(self.pool, {k: r[k] for k in FIELDS})
        return len(self.pool['gain']) - n

    def costs(self, prices):
        """reduced costs of all lines in the pool"""
        (visit, group, end, one), L, S = prices, self.pool, sorted(self.H)
        low = (L['lower'][:, None] >> np.array(S, np.uint64)) & np.uint64(1) == 1
        return L['visits'] @ visit + np.where(low, group[S, 1], group[S, 0]).sum(1) + np.minimum(end[L['end']], 1e6) - L['gain'] - one

    def drop(self, prices, keep):
        i = np.sort(np.argsort(self.costs(prices))[:keep])
        self.pool = {k: v[i] for k, v in self.pool.items()}

    def learn(self, plans):
        """more plans for the library"""
        new = []
        for w in plans:
            k = repr(w)
            if k not in self.known: self.known.add(k); new.append(w)
        for i in range(0, len(new), 250):
            part = new[i:i + 250]
            self.packs.append((len(self.plans), lib.Packed(self.fam, part)))
            self.plans += part
            self.last += [-1000.] * len(part)
        return len(new)

    def save_pool(self, file):
        """the pool with the plans that its lines need, for another process (their numbers mean nothing there)"""
        import pickle
        pickle.dump({**{k: v for k, v in self.pool.items() if k != 'line'}, 'line': [x if type(x) is str else (self.plans[x[0]], x[1]) for x in self.pool['line']]}, open(file, 'wb'))

    def load_pool(self, file):
        import pickle
        L = pickle.load(open(file, 'rb'))
        self.learn([x[0] for x in L['line'] if type(x) is not str])
        at = {repr(w): i for i, w in enumerate(self.plans)}
        line = np.empty(len(L['line']), dtype=object)
        for i, x in enumerate(L['line']): line[i] = x if type(x) is str else (at[repr(x[0])], x[1])
        self.pool = {**{k: v for k, v in L.items() if k != 'line'}, 'line': line}
        return len(line)

    def fits(self, w):
        p = Plan(w, self.fam)
        return p.ok and (p.up, p.offset, p.label, p.used) == (self.up, self.offset, self.label, self.used)

    def some(self, ids):
        """these plans of the library, packed for lib.lines"""
        starts = np.array([first for first, _ in self.packs])
        where = np.searchsorted(starts, ids, 'right') - 1
        return lib.Packed(self.fam, w=np.stack([self.packs[a][1].w[i - starts[a]] for a, i in zip(where, ids)]), K=np.array([self.packs[a][1].K[i - starts[a]] for a, i in zip(where, ids)], np.int32))

    def price(self, prices, margin=-.5, most=300, only=0, active=1000):
        """The cheapest lines of the plans, only of those after number `only`, or of the `active` best lately and a few others.
        Returns (new lines, least reduced cost). `unclear`: plans that may have one, but none was found"""
        t = time.time()
        packs = [(first + np.arange(len(p.K)), p) for first, p in self.packs if first >= only]
        if not only and len(self.plans) > 1.25 * active:
            order = np.argsort(self.last)
            ids = np.concatenate([order[:active], np.random.default_rng(self.random.randrange(1 << 30)).choice(order[active:], min(active // 5, len(order) - active), replace=False)])
            packs = [(ids, self.some(ids))]
        self.unclear = []
        r = self.ask(packs, prices, margin, most, min(5, 1 + 1000 // max(1, sum(len(ids) for ids, _ in packs))), 0)
        self.time['price'] += time.time() - t
        self.count['price'] += 1
        return r

    def ask(self, packs, prices, margin, most, each, nodes):
        best, new, self.lowest = 0., [], 1e9
        if len(self.memory) < len(self.plans): self.memory = np.concatenate([self.memory, np.zeros((len(self.plans) + 500, 1782), np.float32)])
        for ids, p in packs:
            r = lib.lines(p, *prices[:3], each, prices[3] + margin, 120, nodes, self.memory, ids)
            bound, found = r['bound'] - prices[3], set(r['line'].tolist())
            self.lowest = min(self.lowest, float(bound.min()))
            for a, (j, x) in enumerate(zip(ids, bound.tolist())):
                self.last[j] = x if self.last[j] < -999 or x > 1e6 else .5 * self.last[j] + .5 * x
                if not nodes and x < margin - .5 and a not in found: self.unclear.append((x, int(j)))
            if not len(r['gain']): continue
            best = min(best, float(r['cost'].min() - prices[3]))
            line = np.empty(len(r['gain']), dtype=object)
            for a in range(len(line)): line[a] = int(ids[r['line'][a]]), r['way'][a].tobytes()
            new.append({**{k: r[k] for k in FIELDS if k != 'line'}, 'line': line})
        return self.add(varied({k: np.concatenate([x[k] for x in new]) for k in FIELDS}, most)) if new else 0, best

    def hopeless(self, prices, gap):
        """True if no plan of the library has a line that is cheap enough to raise the value by `gap` minutes. The program has
        exactly one line, so the value cannot rise by more than the reduced cost of the best one"""
        t, last = time.time(), list(self.last)
        n, _ = self.ask([(first + np.arange(len(p.K)), p) for first, p in self.packs], prices, -gap, 300, 1, 0)
        self.last, self.unclear = last, []
        self.time['hopeless'] += time.time() - t
        self.count['hopeless'] += 1
        return self.lowest > -gap

    def closer(self, prices, margin=-.5, most=150):
        """the plans that `price` could not decide, now with branch and bound"""
        t, ids = time.time(), np.array([i for _, i in sorted(self.unclear)[:most]])
        r = self.ask([(ids, self.some(ids))], prices, margin, 300, 2, 100)
        self.unclear = []
        self.time['closer'] += time.time() - t
        self.count['closer'] += 1
        return r

    def near(self, prices, tries=20000, sources=3):
        """plans near those with the best lines, for the library"""
        t, first, ids = time.time(), len(self.plans), []
        for j in np.argsort(self.costs(prices))[:400]:
            x = self.pool['line'][j]
            if type(x) is tuple and x[0] not in ids: ids.append(x[0])
            if len(ids) >= sources: break
        new = [w for i in ids for _, w, _, _ in lib.changes(self.plans[i], self.fam, 0, 2, tries, self.random.randrange(1 << 40), 400)]
        n = self.learn([w for w in new if self.fits(w)])
        self.time['near'] += time.time() - t
        self.count['near'] += 1
        return self.price(prices, only=first) if n else (0, 0.)

    def beam(self, prices, width=8000, most=300, margin=-.5, tries=1, wide=False, noise=0.):
        """lines of new merges; what the beam finds goes into the library too"""
        t, (visit, group, end, one) = time.time(), prices
        if not self.climbs: return 0, 0.
        scale = max(1., float(np.mean([visit[q] for q in range(1, 63) if q not in self.H and visit[q] < 70])) / 1.7)
        climbs = self.climbs if len(self.climbs) <= 1500 else heapq.nsmallest(1500, self.climbs, key=lambda c: sum(visit[q] for _, q in moves_of(c)))
        best, new, good = 0., 0, 0
        lib.options(self.random.choice([3., 3., 8.]) * scale, None, 4, 6)
        for w in (width, 4 * width) if wide else (width,):
            for i in range(len(GUESSES)):
                g = GUESSES[(self.count['beam'] + i) % len(GUESSES)]
                r = lib.beam(self.fam.squares, climbs, self.ends, self.low, self.up, visit, group, end, [x * scale for x in g], w, limit=one + margin, noise=noise * scale, seed=self.random.randrange(1 << 40))
                if not len(r['gain']): continue
                best = min(best, float(r['cost'][0] - one))
                r = varied(r, most)
                new += self.add(r)
                self.learn([w for w in (lib.trim(plan_of_text(x, self.fam), self.fam) for x in r['line']) if lib.judge(w, self.fam) and self.fits(w)])
                good += 1
                if good >= tries: break
            if good: break
        self.time['beam'] += time.time() - t
        self.count['beam'] += 1
        return new, best

    def begin(self, plans=(), width=15000):
        """first lines: of the given plans, and from the beam at even prices"""
        self.learn(plans or [self.list])
        self.learn([self.list])
        for i in range(4):
            even = np.full(64, 2. + i), np.zeros((64, 2)), np.zeros(64), 1e9
            self.beam(even, width, 1500, 0., 1, False, .5 * i)
            self.price(even, 0., 1500)
        return len(self.pool['gain']) if self.pool else 0

    # ---------------------------------------------------------------- bounds
    def climb(self, waits=None, seconds=200, width=10000, show=None, target=None):
        """Column generation over all merges: about the bound for all tours with this board and so many upper waits. Without
        a number, `self.waits` tells how many the linear program has. It is enough to reach `target`"""
        t, still, v = time.time(), 0, None
        while time.time() - t < seconds and still < 3:
            old = v
            v, prices, x = self.lp(waits)
            if v is None: return None
            n, best = self.price(prices)
            if best > -4:
                n2, best2 = self.near(prices) if self.random.random() < .4 or not self.climbs else self.beam(prices, width, wide=still == 2, noise=.3 * self.random.randrange(2))
                best = min(best, best2)
            still = still + 1 if best > -1 or old is not None and v < old + .05 and best > -4 else 0
            if target and v > target: break
            if show: show(f'  {waits} upper waits: {v:.1f} ({self.waits:.2f}), {len(self.pool["gain"])} lines, {len(self.plans)} plans, best new line {best:.1f}')
            if len(self.pool['gain']) > 5000: self.drop(prices, 2500)
        return v

    # ---------------------------------------------------------------- branch and price
    sure = not os.environ.get('NOT_SURE')
    deep = int(os.environ.get('DEEP', 0))
    def rescue(self, prices):
        """lines of new merges for prices at which the library has none"""
        n, best = self.beam(prices, 8000, tries=2, noise=0.)
        if n and best < -.5: return True
        n2, best2 = self.near(prices)
        if n2 and best2 < -.5: return True
        n, best = self.beam(prices, 24000, tries=3, noise=.3)
        if n and best < -.5: return True
        # DEEP=200000 in the environment: before the branch is given up, the same question once more to a beam of that width
        if self.deep:
            for i in range(2):
                self.count['deep'] += 1
                n, best = self.beam(prices, self.deep, most=500, noise=.3 * i)
                if n and best < -.5: self.count['saved by a deep beam'] += 1; return True
        return False

    def settle(self, waits, local, before, cut):
        """New lines for a node of the tree, until its value is as good as `before` or nothing better comes: the value, or None if
        this branch has no tour of `cut` minutes. HiGHS' interior point method gives prices from the middle of all optimal
        ones; that takes a fifth of the rounds that the prices of SCIP's simplex method need"""
        nears = beams = small = 0
        count = lambda: len(self.pool['gain'])
        some = np.arange(count())                                # the lines in the program: with all of them it would get slow
        if len(some) > 2000 and self.prices: some = np.sort(np.argsort(self.costs(self.prices))[:1500])
        for _ in range(60):
            v, prices, x = self.lp(waits, local=local, some=some)
            if v is None: return None
            self.prices, n0 = prices, count()
            if v >= before - 1: break
            c = self.costs(prices)
            c[some] = 0
            more = np.argsort(c)[:300]
            if c[more[0]] < -.5: some = np.sort(np.concatenate([some, more[c[more] < -.5]])); continue
            def better():                                        # looks for new lines, and puts them into the program
                nonlocal nears, beams, small
                n, best = self.price(prices)
                if best < -4 and small < 6: small += best > -8; return True
                if v < cut - 1 and self.hopeless(prices, cut - v):
                    if not self.sure: return None
                    self.count['asked'] += 1
                    if self.rescue(prices): self.count['rescued'] += 1; return True
                    return None
                if self.unclear and self.closer(prices)[0]: return True
                if not nears and v < before - 3 and self.random.random() < .5:
                    nears = 1
                    if self.near(prices)[0]: return True
                if not beams and self.random.random() < .5:
                    beams = 1
                    if self.beam(prices)[0]: return True
                return bool(n) and small < 6
            go = better()
            if go is None: return None
            if not go: break
            some = np.concatenate([some, np.arange(n0, count())])
        return v

    def tree(self, waits, cut, bound, seconds=3600, found=None, show=None, fixed={}):
        """All tours of at least `cut` minutes with so many upper waits, by SCIP: it branches on the choices of waits first, then on
        the exchange and the ways of the walk, and at every node `Lines` looks for new lines. When the walk is whole, one line
        is made to measure for it. Returns SCIP's status: 'infeasible' if no branch is left. fixed: only the part of the tree
        where these columns have these values"""
        from pyscipopt import SCIP_PARAMSETTING as PS, SCIP_RESULT as R, Conshdlr, Model, Pricer, quicksum
        t0, b, M = time.time(), self, Model()
        self.drop(self.lp(waits, fixed)[1], 1500)                       # a small program is quicker, and the lines come back when they are needed
        self.cost[self.over + self.wrong] = max(110., 3.2 * (bound - cut))      # what is not allowed costs more than the way from the bound to the cut
        h = self.program(waits, fixed, 'walk')
        for i in self.over + self.wrong: h.changeColBounds(i, 0., float(self.ub[i])); h.changeColIntegrality(i, highspy.HighsVarType.kContinuous)
        with tempfile.TemporaryDirectory() as d:
            h.writeModel(d + '/p.mps')
            M.hideOutput()
            M.readProblem(d + '/p.mps')
        X, rows = {int(x.name.strip('cC')): x for x in M.getVars()}, {int(c.name.strip('rR')): c for c in M.getConss()}
        M.setHeuristics(PS.OFF); M.setPresolve(PS.OFF); M.setSeparating(PS.OFF)
        for k, x in (('limits/time', float(seconds)), ('misc/allowstrongdualreds', False), ('misc/allowweakdualreds', False), ('randomization/randomseedshift', self.random.randrange(1000)), ('nodeselection/dfs/stdpriority', 1000000)): M.setParam(k, x)      # depth first
        M.setObjlimit(self.const - cut + .5)
        for r in self.line_rows: M.setModifiable(rows[int(r)], True)
        for i, a in enumerate(self.walk):
            if a[3] in ('rep', 'rev', 'sit', 'lone', 'repl', 'revl', 'end'): M.chgVarBranchPriority(X[i], 2)
        for ys in self.choices.values():
            for y in ys: M.chgVarBranchPriority(X[y], 3)
        s = SimpleNamespace(cut=cut, known=len(self.pool['gain']), node=-1, round=0, said=time.time(), leaves=0, columns=None)

        class Lines(Pricer):
            def pricerinit(self): self.rows = {int(r): self.model.getTransformedCons(rows[int(r)]) for r in b.line_rows}
            def enter(self):
                """tells SCIP the new lines of the pool"""
                L = b.pool
                for i in range(s.known, len(L['gain'])):
                    v = self.model.addVar(f'c{b.n + i}', vtype='C', lb=0., ub=None, obj=-float(L['gain'][i]), pricedVar=True)
                    low = int(L['lower'][i])
                    for r in [b.row_one, b.row_end[int(L['end'][i])]] + [r for q, r in b.row_group.items() if not low >> q & 1]: self.model.addConsCoeff(self.rows[r], v, 1.)
                    for q, r in b.row_visit.items():
                        if L['visits'][i][q]: self.model.addConsCoeff(self.rows[r], v, float(L['visits'][i][q]))
                s.known = len(L['gain'])
            def look(self):
                """new lines for this node; returns a bound for SCIP if the branch ends"""
                m = self.model
                node, value = m.getCurrentNode(), b.const - m.getLPObjVal()
                if node.getNumber() != s.node:
                    s.node, s.round = node.getNumber(), 0
                    x = [m.getTransformedVar(X[i]) for i in range(b.n)] if s.columns is None else s.columns
                    s.columns = x
                    if b.settle(waits, (np.array([a.getLbLocal() for a in x]), np.array([min(a.getUbLocal(), 1e6) for a in x])), min(b.const - node.getLowerbound(), 1e6), s.cut) is None: return b.const - s.cut + 1
                    return
                s.round += 1
                if value > s.cut or s.round > 10: return
                d = {r: m.getDualsolLinear(c) for r, c in self.rows.items()}      # what is left with SCIP's own prices
                visit, group, end = np.zeros(64), np.zeros((64, 2)), np.full(64, 1e9)
                for q, r in b.row_visit.items(): visit[q] = max(0., -d[r])
                for q, r in b.row_group.items(): group[q, 0] = -d[r]
                for q, r in b.row_end.items(): end[q] = -d[r]
                prices = visit, group, end, d[b.row_one]
                if b.hopeless(prices, s.cut - value) and not (b.sure and b.rescue(prices)): return b.const - s.cut + 1
                b.price(prices, active=3000)
            def pricerredcost(self):
                end = self.look()
                self.enter()
                if show and time.time() - s.said > 20:
                    s.said, m = time.time(), self.model
                    show(f'  {time.time() - t0:.0f} s: node {m.getNNodes()}, {m.getNNodesLeft()} open, bound {b.const - m.getDualbound():.1f}, here {b.const - m.getLPObjVal():.1f} at depth {m.getDepth()}, {s.leaves} times all choices made; {b.state()}')
                return {'result': R.SUCCESS, **({'lowerbound': end} if end else {})}
            def pricerfarkas(self): return {'result': R.SUCCESS}

        def done(r):
            if r and r[0] >= s.cut:
                if found: found(*r)
                s.cut = r[0] + 1
                M.setObjlimit(b.const - s.cut + .5)
        def not_again(m, ys): m.addCons(quicksum(X[y] for y in ys) <= len(ys) - 1)

        class Chosen(Conshdlr):
            """as soon as every point has its choice, the rest is one small program; then these choices are done with"""
            def consenfolp(self, *_):
                x = {y: self.model.getSolVal(None, X[y]) for ys in b.choices.values() for y in ys}
                best = [max(ys, key=x.get) for ys in b.choices.values()]
                if min(x[y] for y in best) < .99: return {'result': R.FEASIBLE}
                s.leaves += 1
                done(b.whole(waits, dict.fromkeys(best, 1), s.cut, 40))
                not_again(self.model, best)
                return {'result': R.CONSADDED}
            def conscheck(self, *_): return {'result': R.FEASIBLE}
            def consenfops(self, *_): return {'result': R.FEASIBLE}
            def conslock(self, *_): pass

        class Whole(Conshdlr):
            """a walk in integers must hang together, and then it needs one line"""
            def consenfolp(self, *_):
                m = self.model
                x = np.array([m.getSolVal(None, X[i]) for i in range(b.n)])
                used = [i for i in range(len(b.walk)) if x[i] > .5]
                parts = circles(b.walk, used, b.walk_start)
                for c in parts:
                    enter = quicksum(X[i] for i, a in enumerate(b.walk) if a[1] in c and a[0] not in c)
                    for i in used:
                        if b.walk[i][0] in c: m.addCons(float(b.ub[i]) * enter >= X[i])
                if parts: return {'result': R.CONSADDED}
                done(b.measure(waits, x, s.cut))
                not_again(m, [y for ys in b.choices.values() for y in ys if x[y] > .5])
                return {'result': R.CONSADDED}
            def conscheck(self, *_): return {'result': R.INFEASIBLE}
            def consenfops(self, *_): return {'result': R.INFEASIBLE}
            def conslock(self, *_): pass
        M.includePricer(Lines(), 'lines', 'lines up to the board')
        M.includeConshdlr(Chosen(), 'chosen', 'all choices made', chckpriority=-20, enfopriority=20, needscons=False)
        M.includeConshdlr(Whole(), 'whole', 'one walk, one line', chckpriority=-10, enfopriority=-10, needscons=False)
        M.optimize()
        self.nodes, self.open, self.top, self.leaves = M.getNNodes(), M.getNNodesLeft(), self.const - M.getDualbound(), s.leaves
        return M.getStatus()

    def whole(self, waits, fixed, cut, seconds):
        """Integers for the rest: (minutes, tour) or None. First for the walk, with a mixture of lines, by SCIP; then new lines
        are made to measure for this walk"""
        from pyscipopt import SCIP_PARAMSETTING as PS, Model
        t, M = time.time(), Model()
        with tempfile.TemporaryDirectory() as d:
            self.program(waits, fixed, 'walk').writeModel(d + '/p.mps')
            M.hideOutput()
            M.readProblem(d + '/p.mps')
        X = {int(x.name.strip('cC')): x for x in M.getVars()}
        M.setParam('limits/time', float(seconds))
        M.setHeuristics(PS.OFF); M.setSeparating(PS.FAST); M.setPresolve(PS.FAST)
        M.setObjlimit(self.const - cut + .5)
        for i, a in enumerate(self.walk):
            if a[3] in ('rep', 'rev', 'sit', 'lone', 'repl', 'revl', 'end'): M.chgVarBranchPriority(X[i], 2)
        for ys in self.choices.values():
            for y in ys: M.chgVarBranchPriority(X[y], 3)
        connected(M, X, self.walk, self.walk_start, self.ub)
        M.optimize()
        self.time['integers'] += time.time() - t
        self.count['integers'] += 1
        self.status = M.getStatus()
        if not M.getNSols(): return None
        sol = M.getBestSol()
        return self.measure(waits, np.array([M.getSolVal(sol, X[i]) if i in X else 0. for i in range(self.n + len(self.pool['gain']))]), cut)

    def nearest(self, waits, i, least, seconds, penalty=60., noise=0.):
        """a whole walk for line i of the pool that may ask for more visits than there are, or for other groups, at `penalty` minutes each:
        (value, {column: number}, too many visits, wrong groups) or None if it would be worth less than `least`"""
        from pyscipopt import SCIP_PARAMSETTING as PS, Model
        t, M, pool, save = time.time(), Model(), self.pool, self.cost.copy()
        self.pool = {k: a[i:i + 1] for k, a in pool.items()}
        self.cost[self.over + self.wrong] = penalty
        if noise: self.cost[:len(self.walk)] += np.random.default_rng(self.random.randrange(1 << 30)).uniform(0, noise, len(self.walk)) * (self.cost[:len(self.walk)] > -1)
        try:
            h = self.program(waits, {}, 'walk')
            for c in self.over + self.wrong: h.changeColBounds(c, 0., float(self.ub[c])); h.changeColIntegrality(c, highspy.HighsVarType.kContinuous)
            with tempfile.TemporaryDirectory() as d:
                h.writeModel(d + '/p.mps')
                M.hideOutput()
                M.readProblem(d + '/p.mps')
            X = {int(x.name.strip('cC')): x for x in M.getVars()}
            M.setParam('limits/time', float(seconds))
            M.setHeuristics(PS.FAST); M.setSeparating(PS.FAST); M.setPresolve(PS.FAST)
            M.setObjlimit(self.const - least + .5)
            for c, a in enumerate(self.walk):
                if a[3] in ('rep', 'rev', 'sit', 'lone', 'repl', 'revl', 'end') and c in X: M.chgVarBranchPriority(X[c], 4)
            for ys in self.choices.values():
                for y in ys:
                    if y in X: M.chgVarBranchPriority(X[y], 3)
            connected(M, {c: X.get(c, 0) for c in range(self.n)} if len(X) < self.n else X, self.walk, self.walk_start, self.ub)
            M.optimize()
            self.status = M.getStatus()
            if not M.getNSols(): return None
            sol = M.getBestSol()
            x = np.array([M.getSolVal(sol, X[c]) if c in X else 0. for c in range(self.n)])
            value = self.const - float(save @ x) + float(pool['gain'][i]) + float(save[self.over + self.wrong] @ x[self.over + self.wrong]) - penalty * float(x[self.over + self.wrong].sum())
            return value, {c: round(x[c]) for c in range(self.n) if c not in self.free}, round(float(x[self.over].sum()), 1), round(float(x[self.wrong].sum()), 1)
        finally:
            self.pool, self.cost = pool, save
            self.time['nearest'] += time.time() - t
            self.count['nearest'] += 1

    def fitting(self, walk, width=32000):
        """lines of the beam with exactly the groups and the last square of a whole walk, and with the visits that it leaves; returns how many are new"""
        t, taken, entry, label = time.time(), np.zeros(64, int), np.full(64, 1e9), np.zeros((64, 2))
        for i, a in enumerate(self.walk):
            for q in a[5]:
                if walk[i] and q not in self.H: taken[q] += walk[i]
        ends = [q for q, r in self.row_end.items() if any(walk.get(int(c)) and a[3] == 'entry' and a[4][0] == q for c, a in enumerate(self.walk))]
        for q in ends: entry[q] = 0.
        for s in self.H:
            lower = any(walk.get(y) for y, g in self.of_group[s].items() if g)
            label[s, 0 if lower else 1] = 200.
        new, visit = 0, np.array([1.5] * 64)
        lib.options(3., taken, 4, 6)
        for k, g in enumerate(GUESSES):
            r = lib.beam(self.fam.squares, self.climbs, self.ends, self.low, self.up, visit, label, entry, g, width, limit=190., noise=.3 * (k > 2), seed=self.random.randrange(1 << 40))
            if not len(r['gain']): continue
            r['cost'] = -r['gain'].astype(np.float32)
            new += self.add(varied(r, 300))
        lib.options()
        self.time['fitting'] += time.time() - t
        self.count['fitting'] += 1
        self.count['fitting lines'] += new
        return new

    def measure(self, waits, x, cut):
        """one line for a walk in integers, new ones if need be: (minutes, tour) or None"""
        walk = {i: round(x[i]) for i in range(self.n) if i not in self.free}
        self.count['walks'] += 1
        if self.lp(waits, walk, True, 20, cut)[0] is None: self.fitting(walk)
        for r in range(8):
            v, _, x = self.lp(waits, walk, True, 20, cut)
            if v is not None:
                r = self.tour(x)
                self.count['tours'] += 1
                if abs(r[0] - v) > 1.5: self.count[f'a tour of {r[0]} minutes that should have {v:.0f}'] += 1
                return r
            v, prices, x = self.lp(waits, walk)
            if v is None: return None
            n, best = self.price(prices, active=1500)
            if not n and not (self.unclear and self.closer(prices)[0]) and not self.near(prices)[0] and not self.beam(prices)[0]: return None
        return None

    def tour(self, x):
        line = self.pool['line'][int(x[self.n:].argmax())]
        moves, last = lib.levels_of(line) if type(line) is str else lib.levels_of_way(np.frombuffer(line[1], np.int8), self.plans[line[0]])
        return self.play(self.walk_moves([round(v) for v in x[:len(self.walk)]], moves, last))

    def state(self): return ', '.join(f'{k} {self.count[k]}x {v:.0f} s' for k, v in self.time.items()) + ', ' + ', '.join(f'{k} {v}' for k, v in self.count.items() if k not in self.time) + f', {len(self.plans)} plans'


def plan_of_text(text, fam):
    """the plan of a line of the beam"""
    from plan import waits_of
    m, last = moves_of(text.rsplit(' +', 1)[0]), int(text.rsplit(' +', 1)[1])
    q = m[-1][1]
    return waits_of(m + [(0, 0)], fam.H) + [(q, last, q in fam.spare)]


# ---------------------------------------------------------------- the run
def read_climbs(files):
    return [l.strip() for f in files for l in open(f) if l[0] == '(']


def job(kind, fam, plans, climbs, waits, cut, seconds, width, seed, bound=0):
    """one job in a process of its own: (what it found out about the board, its best plans, tours)"""
    try:
        tours, res = [], {}
        b = Board(Plan(lib.from_text(plans[0]), Family.parse(fam)), climbs, seed)
        if not b.begin([lib.from_text(w) for w in plans], 15000 if kind == 'rate' else 8000): return dict(error='no lines'), [], []
        if kind == 'rate':
            res['all'] = b.climb(None, seconds, width)
            res['waits'] = b.waits
            for k in waits: res[str(k)] = b.climb(k, seconds / 2, width)
        else:
            bound = max(bound, b.climb(waits, 240, width) or 0)
            res = dict(status=b.tree(waits, cut, bound, seconds, lambda *r: tours.append(r)), nodes=b.nodes, open=b.open, top=min(b.top, 1e5), bound=bound)
        return {**res, 'state': b.state()}, [lib.to_text(b.plans[i]) for i in np.argsort(b.last)[:300] if -999 < b.last[i] < 1e6], tours
    except Exception as e:
        return dict(error=repr(e)), [], []


def look_around(plans, level, known, seed):
    """new boards, from random changes of these plans: {key: (family, plans, best bound of a plan for a dance from this level)}"""
    res, R = {}, random.Random(seed)
    try:
        for waits, fam in plans:
            fam = Family.parse(fam)
            for _, w, _, _ in lib.changes(lib.from_text(waits), fam, 0, R.choice([2, 3, 4]), 200000, R.randrange(1 << 40), 1500):
                p = Plan(w, fam)
                if not p.ok or p.outs: continue
                k = key_of(p)
                if k in known: continue
                x = res.setdefault(k, (str(fam), [], []))
                if len(x[1]) < 20: x[1].append(lib.to_text(w))
                if len(x[2]) < 3: x[2].append(p.bound(p.up - 1 - level) or 0)
        return {k: (f, w, max(b)) for k, (f, w, b) in res.items()}
    except Exception as e:
        return {'error': repr(e)}


def quiet(): signal.signal(signal.SIGINT, signal.SIG_IGN)


class Run:
    def __init__(self, a):
        self.a, self.t0, self.random = a, time.time(), random.Random(a.seed)
        os.makedirs(a.out + '/tours', exist_ok=True)
        self.file = open(a.out + '/log.txt', 'a')
        self.climbs = read_climbs(a.climbs or [HOME + '/data/climbs.txt'])
        self.boards = {}                     # key -> dict(fam, up, text, plans, known, trees)
        self.record = a.best or max([int(os.path.basename(f)[6:-4]) for f in glob.glob(HOME + '/data/tours/rules_*.txt')] + [10000])
        self.tours = collections.Counter()

    def say(self, text):
        line = f'{time.strftime("%H:%M:%S")} {text}'
        print(line, flush=True)
        print(line, file=self.file, flush=True)

    def add(self, waits, fam):
        p = Plan(waits, fam)
        if not p.ok or p.outs: return
        k = key_of(p)
        b = self.boards.setdefault(k, dict(fam=str(fam), up=p.up, text=f'{classes(p)} {p.up}/{p.low}', plans=[], known={}, trees={}, score=1e5))
        w = lib.to_text(waits)
        if w not in b['plans'] and len(b['plans']) < 3000: b['plans'].append(w)

    def load(self):
        a = self.a
        if os.path.exists(a.out + '/boards.json'):
            d = json.load(open(a.out + '/boards.json'))
            self.boards, self.record = d['boards'], max(self.record, d['record'] if not a.best else 0)
        for f in a.start or [HOME + '/data/plans.json']:
            for _, fam, waits, *_ in json.load(open(f))['plans']: self.add(lib.from_text(waits), Family.parse(fam))
        if a.tours:
            import solve
            for f in sorted(x for g in a.tours for x in glob.glob(g)):
                for l in open(f):
                    if l[0] == '(' and 'h8' in l:
                        for p in solve.plans_of(moves_of(l)): self.add(lib.trim(p.list, p.fam), p.fam); break
        for g in a.lines or []:
            import plan
            for f in glob.glob(g):
                for l in open(f):
                    if l[:1].isdigit() and int(l.split('\t')[0]) >= a.from_minutes:
                        p = plan.of_line(l)
                        if p and p.ok and not p.fam.breaks: self.add(lib.trim(p.list, p.fam), p.fam)
        self.say(f'record {self.record}; {len(self.boards)} boards with {sum(len(b["plans"]) for b in self.boards.values())} plans, {len(self.climbs)} climbs')

    def numbers(self, b): return [b['up'] - 1 - level for level in self.a.levels]

    def choose(self, jobs):
        """The next job. First the trees of boards that may have a longer tour: a number of upper waits is worth a tree if its
        bound is above the record, and boards with waits to spare come first. Then rate boards that nobody has looked at, the
        most promising first. While few are left, look for new ones"""
        busy, best, again = {(j['kind'], j['key'], j['k']) for j in jobs}, [], []
        for key, b in self.boards.items():
            for k in self.numbers(b):
                v, spare = b['known'].get(str(k)), (b['known'].get('waits') or 0) - k      # 0.4 waits to spare were enough for the best tours
                if not v or v < self.record + 1 + self.a.margin or spare < self.a.room or ('tree', key, k) in busy: continue
                times = b['trees'].get(str(k), 0)
                (again if times else best).append((min(v - self.record, 20) + 15 * min(spare, 1.5) - 20 * times + self.random.uniform(0, 4), key, k))
        if best: _, key, k = max(best); return dict(kind='tree', key=key, k=k)
        new = sorted((k for k, b in self.boards.items() if not b['known'] and b['score'] > self.record - 150 and ('rate', k, None) not in busy), key=lambda k: -self.boards[k]['score'])
        looking, few = sum(j['kind'] == 'new' for j in jobs), max(1, self.a.threads // 8)
        if new and (len(new) > 2 * self.a.threads or looking >= few): return dict(kind='rate', key=new[0], k=None)
        if again and looking >= 4 * few: _, key, k = max(again); return dict(kind='tree', key=key, k=k)       # once more, with other random numbers and all plans found since
        return dict(kind='new', key=None, k=None)

    def save(self):
        with open(self.a.out + '/boards.tmp', 'w') as f: json.dump(dict(record=self.record, boards=self.boards), f)
        os.replace(self.a.out + '/boards.tmp', self.a.out + '/boards.json')

    def start(self, pool, c):
        a, seed = self.a, self.random.randrange(1 << 30)
        if c['kind'] == 'new':
            good = sorted((k for k, b in self.boards.items() if b['plans']), key=lambda k: -max(self.boards[k]['score'], *(self.boards[k]['known'].get(str(x)) or 0 for x in self.numbers(self.boards[k]))))[:40]
            some = [self.boards[k] for k in self.random.choices(good, k=6)]
            return pool.submit(look_around, [(self.random.choice(b['plans'][:300]), b['fam']) for b in some], a.levels[0], set(self.boards), seed)
        b, k = self.boards[c['key']], c['k']
        plans = b['plans'][:1000] + self.random.sample(b['plans'][1000:], min(max(0, len(b['plans']) - 1000), 1000))
        return pool.submit(job, c['kind'], b['fam'], plans, self.climbs, k or self.numbers(b), self.record + 1, a.rate if c['kind'] == 'rate' else a.tree, a.width, seed, b['known'].get(str(k)) or 0)

    def go(self):
        a = self.a
        self.load()
        pool, jobs, saved = ProcessPoolExecutor(a.threads, initializer=quiet, max_tasks_per_child=4), {}, time.time()
        while time.time() - self.t0 < a.hours * 3600 and not os.path.exists(a.out + '/STOP'):
            while len(jobs) < a.threads:
                c = self.choose(list(jobs.values()))
                jobs[self.start(pool, c)] = {**c, 'since': time.time()}
            for f in wait(list(jobs), timeout=5, return_when=FIRST_COMPLETED)[0]:
                j = jobs.pop(f)
                seconds = time.time() - j['since']
                if j['kind'] == 'new': self.new_boards(f.result(), seconds); continue
                b, k = self.boards[j['key']], j['k']
                res, plans, tours = f.result()
                b['plans'] = list({repr(w): w for w in [b['plans'][0]] + [[tuple(x) for x in w] for w in plans] + [[tuple(x) for x in w] for w in b['plans']]}.values())[:3000]       # the best ones lately first
                if j['kind'] == 'rate':
                    b['known'] = {x: res.get(x) for x in ['all', 'waits'] + [str(x) for x in self.numbers(b)]}
                    self.say(f'rated {b["fam"]} {b["text"]}: ' + (res.get('error') or f'all merges {res.get("all") or 0:.1f} with {res.get("waits") or 0:.2f} upper waits; ' + ', '.join(f'{x} waits {res.get(str(x)) or 0:.1f}' for x in self.numbers(b))) + f'; {len(b["plans"])} plans, {seconds:.0f} s')
                else:
                    b['trees'][str(k)] = b['trees'].get(str(k), 0) + 1
                    if res.get('bound'): b['known'][str(k)] = max(b['known'][str(k)], res['bound'])
                    self.say(f'tree {b["fam"]} {b["text"]}, {k} upper waits (bound {b["known"][str(k)]:.1f}): ' + (res.get('error') or f'{"finished, no more tours" if res["status"] == "infeasible" else res["status"]} after {res["nodes"]} nodes, {res["open"]} open' + (f', bound now {res["top"]:.1f}' if res['open'] else '')) + f'; {seconds:.0f} s; {res.get("state", "")}')
                for minutes, tour in tours:
                    self.tours[minutes] += 1
                    if minutes > self.record: self.new_best(minutes, tour, b)
            if time.time() - saved > 300: saved = time.time(); self.save()
        self.save()
        if os.path.exists(a.out + '/STOP'): os.remove(a.out + '/STOP')
        for p in list((pool._processes or {}).values()): p.kill()
        os._exit(0)

    def new_boards(self, res, seconds):
        if 'error' in res: self.say('new boards: ' + res['error']); return
        for k, (fam, plans, score) in res.items():
            for w in plans: self.add(lib.from_text(w), Family.parse(fam))
            if k in self.boards: self.boards[k]['score'] = score
        waiting = sum(not b['known'] and b['score'] > self.record - 150 for b in self.boards.values())
        self.say(f'{len(res)} new boards, best bound of a plan {max([x[2] for x in res.values()] or [0]):.1f}; {waiting} of {len(self.boards)} boards wait for a rating, {seconds:.0f} s')

    def new_best(self, minutes, tour, b):
        self.record = minutes
        for file in (f'{self.a.out}/tours/{minutes}.txt', f'{self.a.out}/best.txt'):
            with open(file, 'w') as f: f.write(f'# {minutes} minutes, found by plans/merges.py, {time.strftime("%Y-%m-%d %H:%M")}\n# board: {b["fam"]} {b["text"]}\n{tour}\n')
        r = subprocess.run([sys.executable, HOME + '/tools/check.py', f'{self.a.out}/best.txt'], capture_output=True, text=True).stdout.split('\n')[0]
        self.say(f'*** {minutes} minutes: {r}')
        self.save()


if __name__ == '__main__':
    A = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    A.add_argument('--out', required=True, help='folder of the run')
    A.add_argument('--threads', type=int, default=os.cpu_count())
    A.add_argument('--hours', type=float, default=10)
    A.add_argument('--start', nargs='*', help='files with plans, instead of data/plans.json: state.json of a plan search, for example')
    A.add_argument('--tours', nargs='*', help='tours whose boards take part too')
    A.add_argument('--lines', nargs='*', help='archive.tsv files of build/boards: the boards of their lines take part too')
    A.add_argument('--from-minutes', type=int, default=10100, help='lines with fewer minutes are left out')
    A.add_argument('--climbs', nargs='*', help='files with climbs, instead of data/climbs.txt')
    A.add_argument('--best', type=int, default=0, help='minutes to beat (default: the best tour in data/tours)')
    A.add_argument('--levels', type=int, nargs='*', default=[-21, -22], help='levels on which the dance starts. The best tours start at -21; each level less is worth 65 minutes')
    A.add_argument('--margin', type=float, default=1, help='the bound of a board must be so many minutes above the record')
    A.add_argument('--room', type=float, default=.2, help='upper waits that a board must have to spare')
    A.add_argument('--width', type=int, default=8000, help='of the beam')
    A.add_argument('--rate', type=float, default=240, help='seconds to rate a board')
    A.add_argument('--tree', type=float, default=14400, help='most seconds for the tree of a board')
    A.add_argument('--seed', type=int, default=1)
    Run(A.parse_args()).go()
