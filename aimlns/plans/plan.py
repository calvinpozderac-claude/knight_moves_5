# The longest tour of a plan, found exactly.
#
# A plan is the sequence of waits of a tour from a1 up to its board, the moment when all points stand in two groups:
# (square, levels, kept). It fixes which group sinks when and how far, and with that the levels of all points outside the
# dance. Open are the square of every wait (any square of the group), the way between the waits, the levels of the dance
# squares, and the whole walk from the board to the dance with its exchange. That is one integer program (`Plan.model`):
#
#     Plan.walk_part     the walk and the dance, for the groups of the board
#     Plan.before        the plan (merges.py puts a pool of lines here instead)
#     Plan.together      what the first square of the dance and the square of the exchange cost together
#
# Its value is in real minutes. A tour lasts
#
#     sum of all first levels - sum of all last levels + levels gained by opposite points
#
# minutes, and the dance comes from an exact table (libplan.so). So a bound can be compared with a record directly.
#
# The walk has a whole number of upper waits (waits of the upper group), and each is worth about 65 minutes. The linear
# program mixes these numbers; with the number given (`waits=`) its bound is within 10 minutes of the truth if there is a
# tour with so many waits at all. So every number is searched on its own (`Plan.best`).
#
# The last square of a family may also be f6 or e7: then the tour ends over g8 (families.h, `via`), and one visit of g8 is kept for that.
#
# Not in the model: dance squares that the knight only passes, more than one exchange, waits during the dance.
import collections
import itertools
import math
import time
from types import SimpleNamespace

import highspy
import numpy as np

import lib
from lib import JUMP, LEVEL, NEXT, name, square

APART = {1: 2, 2: 1, 3: 0}         # levels between the two squares, by jump type
MANY = -1e30
SIGNS = '/+*#'                     # in the name of a family: one, two, three or four breaks


def fits(p, q, same, apart):
    """can the knight jump from p to q in the same / the other group, with the groups so many levels apart?"""
    return JUMP[p][q] == (3 if same else 1 if apart == 2 else 2)


class Family:
    """The squares of the dance (as a 64-bit number) and its last square. A path with breaks has also the squares that
    stand in the other group than their colour says, and a way over the breaks: `way` is its number, -1 stands for any
    way, which is good enough for a bound."""
    known, added = {}, set()

    def __new__(cls, squares, last, flip=0, breaks=0, way=-1):
        key = squares, last, flip, breaks, way
        if key not in cls.known:
            f = object.__new__(cls)
            f.squares, f.last, f.flip, f.breaks, f.way = key
            if breaks and (squares, last, breaks) not in cls.added:
                lib.add_breaks(squares, last, breaks)
                cls.added.add((squares, last, breaks))
            f.id = lib.family_named(f'{squares:x}{SIGNS[breaks - 1]}{flip:x}' if breaks else f'{squares:x}', name(last))
            if f.id < 0: raise ValueError(f'no dance over {squares:x} ends on {name(last)}')
            f.H = frozenset(i for i in range(64) if squares >> i & 1)
            x = lib.family_info(f.id)
            f.up = {q: int(((q % 8 + q // 8) & 1) != x['low']) ^ (flip >> q & 1) for q in f.H}      # group at the start of the dance: 1 = upper
            f.up[63] = int(not x['lastUp'])
            f.spare = frozenset(i for i in range(1, 63) if i not in f.H and 63 - i not in f.H)
            # a point that stays in the upper group sinks so many levels more in the dance than one in the lower group
            f.delta = 1 + x['need'] if x['lastUp'] else 1 - x['need']
            f.over = lib.family_ways(f.id)[way] if way >= 0 else []       # squares that the knight passes at the breaks
            if x['via'] > 0: f.over = f.over + [(x['via'], int(x['lastUp']))]      # and before the last step: in the group of the last square
            cls.known[key] = f
        return cls.known[key]

    def __reduce__(self): return Family, (self.squares, self.last, self.flip, self.breaks, self.way)
    def __str__(self): return f'{self.squares:x}{SIGNS[self.breaks - 1] + f"{self.flip:x}" if self.breaks else ""} {name(self.last)}'
    def ways(self): return [Family(self.squares, self.last, self.flip, self.breaks, i) for i in range(len(lib.family_ways(self.id)))] if self.breaks else [self]

    @staticmethod
    def parse(text):
        a, b = text.split()[:2]
        for k, c in enumerate(SIGNS, 1):
            if c in a:
                x, y = a.split(c)
                return Family(int(x, 16), square(b), int(y, 16), k)
        return Family(int(a, 16), square(b))


class Plan:
    def __init__(self, waits, fam):
        self.fam, self.list, self.ok = fam, waits, False
        H = self.H = fam.H
        K = self.K = len(waits)
        z = {q: LEVEL[q] for q in range(64) if q not in H}
        self.lev, self.ab, self.special, self.lift, self.used = [dict(z)], [], {}, 0, collections.Counter()
        if K > 54: return
        for t, (q, d, kept) in enumerate(waits):
            if d <= 0 or q == 63: return
            if kept: self.special[t] = q
            if q in H:                       # a dance square has the level of the point that sinks with it
                if type(kept) is not tuple: return
                a = z[kept[1]]
                self.used[q] += 1
            else:
                a = z[q]
            self.ab.append((a, a - d))
            self.lift += d
            for r in list(z):
                if kept and r == 63 - q:
                    if z[r] != a: z[r] += d
                    else: self.lift -= d
                elif z[r] == a: z[r] = a - d
            self.lev.append(dict(z))
        # the two groups of the board
        n = collections.Counter(z.values())
        low = min(z.values())
        best = None
        for up in (low + 1, low + 2):
            k = n[low] + n[up] + (n[low + 1] if up == low + 2 else 0)
            if n[up] >= 4 and (best is None or k > best[0]): best = k, up
        if best is None: return
        up = best[1]
        if up == low + 2 and n[low + 1] > 4 or z[63] > up: return
        self.low, self.up, self.offset = low, up, up - low
        self.label = [0] * 64                # 0 upper group, 1 lower group, 2 between them, -1 out of play
        for q in z: self.label[q] = 0 if z[q] == up else 1 if z[q] == low else -1 if z[q] > up else 2
        self.outs = sum(x < 0 for x in self.label)
        self.ok = self.outs <= 4

    def patterns(self):
        """for every dance square: which waits may happen on its opposite, its group on the board then, and levels not gained"""
        res = {}
        for s in self.H:
            o = 63 - s
            can = [t for t in range(self.K) if t not in self.special and self.lev[t][o] == self.ab[t][0] and o not in self.fam.spare]
            must = {t for t in self.special if self.special[t] == o}
            found = []
            for r in range(3 - (o == 0) - len(must) + 1):
                for c in itertools.combinations(can, r):
                    here = must.union(c)
                    x, lost, good = LEVEL[s], 0, True
                    for t, (a, e) in enumerate(self.ab):
                        if self.special.get(t) == s:
                            if x != a: good = False; break
                            x = e
                        elif t in here:
                            if x != a: x += a - e
                            else: lost += a - e
                        elif x == a: x = e
                    if good and self.low <= x <= self.up: found.append((c, 1 if x == self.low else 0, lost))
            if not found: return None
            res[s] = found
        return res

    # ---------------------------------------------------------------- the program
    def model(self):
        """costs, upper bounds and rows (low, high, {column: factor}) of the integer program; None if nothing is possible"""
        if not hasattr(self, 'cached'):
            self.cached = None
            b = self.walk_part() if self.ok else None
            if b and self.before(b):
                self.together(b)
                self.cached = b.cost, b.ub, b.rows
        return self.cached

    def walk_part(self):
        F, H, lab = self.fam, self.H, [0 if x == 2 else x for x in self.label]
        inplay = {i for i in range(64) if lab[i] >= 0}
        if 63 not in inplay: return None
        want = {q: u for q, u in F.up.items() if q in inplay}
        walk = [i for i in range(63) if i in inplay and i not in H]
        ws = set(walk)
        # points of a pair that the dance does not use: the walk can move them from group to group ("twins")
        twin = tuple(sorted(i for i in walk if 63 - i in ws))
        confs = list(itertools.product((0, 1), repeat=len(twin)))
        c0 = tuple(lab[t] for t in twin)
        def label(q, c): return c[twin.index(q)] if q in twin else lab[q]
        N = len(inplay)

        # the dance from every first square, without and with a visit used by the exchange
        up = [-1 if i not in inplay else want.get(i, lab[i]) for i in range(64)]       # the groups swap roles before the dance
        left = [3 - self.used[i] if i in H and i in inplay else 0 for i in range(64)]
        cases = [-1] + [m for m in sorted(H) if want[m] and left[m] > 0] + [64 + m for m in sorted(H) if not want[m] and left[m] > 0]
        table = dict(zip(cases, lib.dance_table(F.id, up, left, cases, F.way)))
        top = max(table[-1])
        if top <= 0: return None
        for q, u in F.over:                  # squares passed at the breaks: in play and in the right group
            if q not in inplay or q not in twin and lab[q] != u: return None
        first = {f: float(top - table[-1][f]) for f in H if table[-1][f] > 0}          # lost by the first square
        use, extra = {}, {}                                                            # lost by the exchange; by both together
        for k in cases[1:]:
            e = {f: float(top - table[k][f]) - v for f, v in first.items() if table[k][f] > 0}
            if e: use[k] = min(e.values()); extra[k] = {f: e[f] - use[k] if f in e else 400 for f in first}
        lower = sum(1 for i in inplay if i not in twin and up[i] == 0)
        self.const = float(sum(LEVEL) - sum(self.lev[-1][i] for i in range(64) if i not in inplay) - N * (self.up - 1) + lower + self.lift + top)
        def twin_value(c): return sum(0 if x else 1 for x in c) + F.delta * (sum(c) - sum(c0))

        # ---- the walk. Nodes: (0 just arrived / 1 may leave, phase, groups of the twins, distance of the groups, square)
        arcs, node = [], {}                  # arc: (from, to, minutes, kind, details, squares entered, waits of an exchange)
        def nd(*k): return node.setdefault(k, len(node))
        def arrive(e, c, l, q): return nd(0, e, c, l, q)
        def leave(e, c, l, q): return nd(1, e, c, l, q)
        for e in range(2):
            for c in confs:
                for l in (1, 2):
                    for q in walk:
                        a, d, O, g = arrive(e, c, l, q), leave(e, c, l, q), 63 - q, label(q, c)
                        arcs.append((a, d, 0, 'pass', None, ()))
                        if (l == 2) == (g == e):       # 2 apart: the upper group waits; 1 apart: the lower one
                            v = N + (O in inplay) if l == 2 else 0
                            if O not in twin: arcs.append((a, leave(e, c, 3 - l, q), v, 'wait', (q, e), ()))
                            elif label(O, c) == 1 - e: arcs.append((a, leave(e, tuple(e if t == O else x for t, x in zip(twin, c)), 3 - l, q), v, 'wait', (q, e), ()))
                        for r in NEXT[q]:
                            if r in ws and fits(q, r, label(r, c) == g, l): arcs.append((d, arrive(e, c, l, r), 0, 'move', None, (r,)))

        def ways(p, O, c, d, most=3):
            """short ways from p in the group that has just sunk to its opposite O, which has stayed behind alone"""
            res, front = [], [(p,)]
            for depth in range(4):
                following = []
                for w in front:
                    a = w[-1]
                    g = label(a, c) if len(w) > 1 else 0
                    if JUMP[a][O] == 2 if g == 1 else d == 1 and JUMP[a][O] == 1: res.append(w[1:])
                    if depth < 3: following += [w + (q,) for q in NEXT[a] if q in ws and q not in w and q != O and fits(a, q, label(q, c) == g, d)]
                front = following
                if len(res) >= most: break
            return res[:most]

        def exits(O, not_to, c, d):
            """from O after waiting 1 or 2 levels there"""
            for q in NEXT[O]:
                if q not in ws or q == not_to: continue
                if fits(O, q, label(q, c) == 1, d): yield q, 1
                elif d == 2 and JUMP[O][q] == 2: yield q, 2

        # The exchange: the upper group sinks 1 + d levels and is the lower one from then on. A point opposite to the knight
        # stays behind. `rep`: the knight goes there and waits. `rev`: the same, but the first wait is on a dance square.
        # `sit`: it waits on a dance square and leaves the other point behind. `lone`: the opposite is out of play anyway.
        #
        # `repl`, `revl`: like `rep` and `rev`, but the knight walks on first (nodes 2 and 3: arrived / may leave, how often the
        # upper group has waited since, distance, square). It can go to the point that stayed behind while that is one or two
        # levels above the upper group. After one wait of each group, two levels there bring both points of the pair into the
        # upper group; before that one level does.
        behind = collections.defaultdict(lambda: ([], []))   # the point that stays behind -> its exchange arcs, and the later arcs to it
        groups = collections.defaultdict(lambda: ([], []))   # the same for the groups of the twins, which these nodes do not know
        def pend(j, l, q): return nd(2, j, l, q)
        def go_on(j, l, q): return nd(3, j, l, q)
        single = [q for q in walk if q not in twin]
        def put(where, arc, O=None, c=None, part=0):
            if O is not None: behind[O][part].append(len(arcs))
            if c is not None: groups[c][part].append(len(arcs))
            arcs.append(arc)
        for c in confs:
            for d in (2, 1):
                for q in walk:
                    if label(q, c) != 0: continue
                    O, tw = 63 - q, 63 - q in twin
                    if O not in inplay:
                        arcs += [(arrive(0, c, 1, q), arrive(1, c, d, r), 0, 'lone', (q, 0), (r,), (d, 0)) for r in NEXT[q] if r in ws and fits(q, r, label(r, c) == 0, d)]
                        continue
                    if O == 63 or tw and label(O, c) != 0 or not tw and O not in use: continue
                    for w in ways(q, O, c, d):
                        if tw and O in w: continue
                        for r, rest in exits(O, q, c, d):
                            c2 = tuple(1 if t in (O, q) else x for t, x in zip(twin, c)) if tw else c
                            arcs.append((arrive(0, c, 1, q), arrive(1, c2, d, r), rest if tw else rest - 1 - use[O], 'rep', (q, 0, O), w + (() if O in H else (O,)) + (r,), (d, rest)))
                    if not tw: put(None, (arrive(0, c, 1, q), nd('from', q, d), -1 - use[O], 'repl', (q, 0, O), (), (d, 0)), O, c)
                for m in H:
                    O = 63 - m
                    if O not in inplay: continue
                    before = [p for p in walk if p != O and fits(p, m, label(p, c) == 0, 1)]
                    if m in use and O in ws and lab[O] == 0:
                        for w in ways(m, O, c, d):
                            if O in w: continue
                            for r, rest in exits(O, m, c, d):
                                arcs += [(leave(0, c, 1, p), arrive(1, c, d, r), rest - 1 - use[m], 'rev', (O, 0, m), w + (O, r), (d, rest)) for p in before]
                        for p in before: put(None, (leave(0, c, 1, p), nd('from', m, d), -1 - use[m], 'revl', (O, 0, m), (), (d, 0)), O, c)
                    if m + 64 in use:
                        for r in NEXT[m]:
                            if r in ws and r != O and fits(m, r, label(r, c) == 0, d):
                                arcs += [(leave(0, c, 1, p), arrive(1, c, d, r), -(2 if lab[O] == 0 else 0) - use[m + 64], 'sit', (O, 0, m), (r,), (d, 0)) for p in before]
        for q, d in [(k[1], k[2]) for k in list(node) if k[0] == 'from']:
            arcs += [(nd('from', q, d), pend(0, d, r), 0, 'on', None, (r,)) for r in NEXT[q] if r in single and r != 63 - q and fits(q, r, lab[r] == 0, d)]
        if behind:
            for j in (0, 1):
                for l in (1, 2):
                    for q in single:
                        a, b, O, g = pend(j, l, q), go_on(j, l, q), 63 - q, lab[q]
                        arcs.append((a, b, 0, 'pass', None, ()))
                        if (l == 2) == (g == 1) and (l == 1 or j == 0): arcs.append((a, go_on(j + (l == 2), 3 - l, q), N + (O in inplay) if l == 2 else 0, 'wait', (q, 1), ()))
                        arcs += [(b, pend(j, l, r), 0, 'move', None, (r,)) for r in NEXT[q] if r in single and fits(q, r, lab[r] == g, l)]
            for j, l, levels, how in ((0, 1, 1, 0), (0, 2, 1, 0), (0, 2, 2, 1), (1, 2, 2, 0)):      # how: 1 if the point then stands between the groups
                for O in list(behind):
                    at = nd('at', O, j, l, levels)
                    for p in NEXT[O]:
                        if p in single and (JUMP[p][O] == (1 if j else 2) if lab[p] == 1 else (j, l) == (0, 1) and JUMP[p][O] == 1):
                            put(None, (go_on(j, l, p), at, levels, 'fix', (O, levels), (O,) if O not in H else ()), O, None, 1)
                    for r in NEXT[O]:
                        if r in single and (JUMP[O][r] == 2 if how else fits(O, r, lab[r] == 1, l)): arcs.append((at, nd('back', l, r), 0, 'on', None, (r,)))
            for l, r in [(k[1], k[2]) for k in list(node) if k[0] == 'back']:
                for c in confs: put(None, (nd('back', l, r), arrive(1, c, l, r), 0, 'join', None, ()), None, c, 1)
        end = nd('end')
        for c in confs:
            if any(q in twin and label(q, c) != u for q, u in F.over): continue
            for q in walk:
                arcs += [(leave(1, c, 1, q), end, twin_value(c) - first[f], 'end', (0, f), ()) for f in NEXT[q] if f in first and want[f] == 1 and fits(q, f, label(q, c) == 1, 1)]
        start, entry = nd('start'), {}
        for q in walk:
            entry[q] = len(arcs)
            arcs.append((start, leave(0, c0, self.offset, q), 0, 'entry', (q,), ()))

        cost = [-float(a[2]) for a in arcs]
        ub = [3. if a[3] in ('pass', 'move', 'on') else 1. for a in arcs]
        rows = []
        def column(c, u=1.):
            cost.append(float(c)); ub.append(u)
            return len(cost) - 1
        balance, enter, waits, changes, late = (collections.defaultdict(x) for x in (dict, dict, list, list, list))
        phase = {i: k[1] if k[0] in (0, 1) else 1 if k[0] in (2, 3, 'back') else 2 for k, i in node.items()}
        for i, a in enumerate(arcs):
            balance[a[0]][i] = balance[a[0]].get(i, 0) - 1
            balance[a[1]][i] = balance[a[1]].get(i, 0) + 1
            for q in a[5]: enter[q][i] = enter[q].get(i, 0) + 1
            if a[3] == 'wait': waits[a[4]].append(i)
            if a[3] in ('rep', 'rev', 'sit', 'repl', 'revl'): changes[a[4][0], a[3][:3]].append(i)
            if phase[a[1]] == 1:
                for q in a[5]: late[q].append(i)
        rows += [(1, 1, r) if n == end else (-(n == start), -(n == start), r) for n, r in balance.items()]
        for made, mended in itertools.chain(behind.values(), groups.values()): rows.append((0, 0, {**dict.fromkeys(made, 1), **dict.fromkeys(mended, -1)}))

        # every dance square (and h8) must stand in its group in the end: which waits on its opposite bring it there
        begin, choices = {}, {}              # columns by the group on the board; all columns of a point
        for O in sorted(want):
            s, ys = 63 - O, []
            begin[O] = {0: [], 1: []}
            for g0 in (0, 1) if O in H else (lab[O],):
                for phases in ((), (0,), (1,), (0, 1)):
                    if phases and s not in ws: continue
                    for x in (None, 'rep', 'rev', 'sit'):
                        g = g0
                        if 0 in phases:
                            if g == 0: continue
                            g = 0
                        if x:
                            if 1 in phases or g != 0 or O == 63: continue
                            if x != 'sit': g = 1
                        if 1 in phases:
                            if g == 1: continue
                            g = 1
                        if g == want[O]:
                            y = column(0)
                            ys.append((y, phases, x))
                            begin[O][g0].append(y)
            if not ys: return None
            choices[O] = [y for y, _, _ in ys]
            rows.append((1, 1, {y: 1 for y, _, _ in ys}))
            for e in range(2):
                r = {i: 1 for i in waits[s, e]}
                r.update({y: -1 for y, phases, x in ys if e in phases})
                if r: rows.append((0, 0, r))
            for k in ('rep', 'rev', 'sit'):
                r = {i: 1 for i in changes[s, k]}
                mine = [y for y, _, x in ys if x == k]
                r.update({y: -1 for y in mine})
                if r: rows.append((0, 0, r))
                if mine and late[s]:         # no other visits there after such an exchange
                    r = collections.defaultdict(float)
                    for i in late[s]: r[i] += 1
                    for y in mine: r[y] += 3
                    if k == 'rev':
                        for i in changes[s, k]:
                            if arcs[i][3] == 'rev': r[i] -= 1
                    rows.append((MANY, 3, dict(r)))
        self.walk, self.walk_start = arcs, start
        self.upper = [i for i, a in enumerate(arcs) if a[3] == 'wait' and a[2] > 0]
        return SimpleNamespace(cost=cost, ub=ub, rows=rows, column=column, walk=walk, enter=enter, entry=entry, begin=begin, choices=choices, extra=extra,
                               over=collections.Counter(q for q, _ in F.over))

    def before(self, b):
        """the plan: the knight from wait to wait. Nodes: (A arrived / D may leave, waits done, square)"""
        patterns = self.patterns()
        if patterns is None: return False
        H, K, lev, ab, special, spare = self.H, self.K, self.lev, self.ab, self.special, self.fam.spare
        cost, ub, rows, column, enter, entry = b.cost, b.ub, b.rows, b.column, b.enter, b.entry
        self.first_plan_column = len(cost)
        parcs, pnode = [], {}
        def pn(*k): return pnode.setdefault(k, len(pnode))
        def there(t, q): return q in (special.get(t), special.get(t - 1)) if q in H else q != 63
        def level(t, q): return lev[t][q] if q not in H else ab[t][0] if special.get(t) == q else ab[t - 1][1]
        for t in range(K + 1):
            for q in range(63):
                if not there(t, q): continue
                x = level(t, q)
                parcs.append((pn('A', t, q), pn('D', t, q), 'pass', None, -1))
                if t < K and x == ab[t][0] and (special[t] == q if t in special else q and q not in H and q not in spare): parcs.append((pn('A', t, q), pn('D', t + 1, q), 'sit', (t, q), -1))
                for r in NEXT[q]:
                    if r != 63 and there(t, r) and abs(x - level(t, r)) == APART[JUMP[q][r]]: parcs.append((pn('D', t, q), pn('A', t, r), 'go', (t, q, r), r))
        off = len(cost)
        cost += [0.] * len(parcs)
        ub += [1. if a[2] == 'sit' else 3. for a in parcs]
        balance, penter, sits = collections.defaultdict(dict), collections.defaultdict(dict), collections.defaultdict(list)
        for i, a in enumerate(parcs, off):
            balance[a[0]][i] = balance[a[0]].get(i, 0) - 1
            balance[a[1]][i] = balance[a[1]].get(i, 0) + 1
            if a[4] >= 0: penter[a[4]][i] = 1
            if a[2] == 'sit': sits[a[3]].append(i)
        self.plan_arcs, self.plan_start = parcs, pnode['A', 0, 0]
        ends, part = [], []                  # part: the rows of the plan alone, for `jumps` and `line`
        self.part_end, self.part_group = {}, {}
        for k, i in pnode.items():
            r, need = balance[i], -1 if i == self.plan_start else 0
            part.append((need, need + (k[0] == 'D' and k[1] == K and k[2] in entry), dict(r)))
            if k[0] == 'D' and k[1] == K and k[2] in entry:
                self.part_end[k[2]] = len(part) - 1
                r[entry[k[2]]] = r.get(entry[k[2]], 0) - 1
                ends.append(k[2])
            rows.append((need, need, r))
        others = {j: 1 for q, j in entry.items() if q not in ends}
        if others: rows.append((0, 0, others))
        rows.append((1, 1, {entry[q]: 1 for q in ends}))
        for t in range(K):
            r = {i: 1 for (u, q), l in sits.items() if u == t for i in l}
            if not r: return False
            rows.append((1, 1, r))
            part.append(rows[-1])
        for q, r in penter.items(): part.append((MANY, (3 if q not in H else self.used[q]) - (q == 0), dict(r)))
        for q in set(penter) | set(enter):   # three visits; the start on a1 is one
            r = dict(penter.get(q, {}))
            for i, v in enter.get(q, {}).items(): r[i] = r.get(i, 0) + v
            rows.append((MANY, (3 - b.over[q] if q not in H else self.used[q]) - (q == 0), r))
        for s, found in patterns.items():
            o, vs = 63 - s, [(column(lost), c, g) for c, g, lost in found]
            rows.append((1, 1, {v: 1 for v, _, _ in vs}))
            part.append(rows[-1])
            for v, c, g in vs: self.part_group[v] = s, g
            for t in range(K):
                if (t, o) in sits and t not in special:
                    rows.append((0, 0, {**{i: 1 for i in sits[t, o]}, **{v: -1 for v, c, _ in vs if t in c}}))
                    part.append(rows[-1])
            for g in (0, 1):
                r = {**{v: 1 for v, _, x in vs if x == g}, **{i: -1 for i in b.begin[s][g]}}
                if r: rows.append((0, 0, r))
        self.part = part
        return True

    def together(self, b):
        """what the first square of the dance and the square of the exchange cost together"""
        by_end, by_use, sit, upper = collections.defaultdict(list), collections.defaultdict(list), [], []
        for i, a in enumerate(self.walk):
            if a[3] == 'end': by_end[a[4][1]].append(i)
            elif a[3] in ('rev', 'sit', 'revl') or a[3] in ('rep', 'repl') and a[4][2] in self.H: by_use[a[4][2] + 64 * (a[3] == 'sit')].append(i)
            if a[3] == 'sit': sit.append(i)
            if a[3] == 'wait' and a[4][1] == 1 and a[2] > 0: upper.append(i)
        for k, used in by_use.items():
            groups = collections.defaultdict(list)
            for f, l in by_end.items():
                if b.extra[k][f] > .5: groups[min(b.extra[k][f], 400)] += l
            for x, l in groups.items():
                r = dict.fromkeys(used, 1)
                for i in l: r[i] = r.get(i, 0) + 1
                r[b.column(x)] = -1
                b.rows.append((MANY, 1, r))
        if sit:                              # a point left behind by the exchange does not sink with the waits after it
            r = {**dict.fromkeys(upper, 1), **dict.fromkeys(sit, 20)}
            r[b.column(1, 20.)] = -1
            b.rows.append((MANY, 20, r))

    def highs(self, waits, extra=()):
        """the program for HiGHS, with so many upper waits and more rows"""
        m = self.model()
        if m is None: return None
        cost, ub, rows = m
        rows = rows + list(extra) + ([(waits, waits, dict.fromkeys(self.upper, 1))] if waits is not None else [])
        return lp_of(cost, ub, rows)

    # ---------------------------------------------------------------- bounds and tours
    def bound(self, waits=None, seconds=20):
        """No tour of this plan (with so many upper waits) lasts longer. None: there is no tour at all.
        Without a given number, `self.waits` becomes the number in the linear program."""
        x = self.highs(waits)
        if x is None: return None
        h, lp = x
        for k, v in (('solver', 'ipm'), ('run_crossover', 'off'), ('ipm_optimality_tolerance', 1e-3), ('time_limit', float(seconds))): h.setOptionValue(k, v)
        h.passModel(lp)
        h.run()
        if not solved(h): return None
        if waits is None:
            v = h.getSolution().col_value
            self.waits = float(sum(v[i] for i in self.upper))
        return float(self.const - h.getInfo().objective_function_value)

    def most(self, minutes=0, seconds=20):
        """The most upper waits that the linear program allows for a tour of at least so many minutes, or None. A whole tour has
        0.5 to 2.5 fewer"""
        if self.model() is None: return None
        cost, ub, rows = self.model()
        h, lp = lp_of([0.] * len(cost), ub, rows + [(MANY, self.const - minutes, {i: c for i, c in enumerate(cost) if c})])
        c = np.zeros(len(cost))
        c[self.upper] = -1
        lp.col_cost_ = c
        for k, v in (('solver', 'ipm'), ('run_crossover', 'off'), ('ipm_optimality_tolerance', 1e-4), ('time_limit', float(seconds))): h.setOptionValue(k, v)
        h.passModel(lp)
        h.run()
        return -h.getInfo().objective_function_value if solved(h) else None

    def jumps(self, seconds=10):
        """The fewest jumps up to the board, with the limit of three visits and all dance squares on their levels; None if
        there is no way. It takes 0.15 seconds and tells more than the bound whether a plan has a long tour."""
        if self.model() is None: return None
        cols = sorted({i for _, _, r in self.part for i in r})
        at = {c: i for i, c in enumerate(cols)}
        go = {self.first_plan_column + i for i, a in enumerate(self.plan_arcs) if a[2] == 'go'}
        ub = self.model()[1]
        h, lp = lp_of([float(c in go) for c in cols], [ub[c] for c in cols], [(a, b, {at[c]: v for c, v in r.items()}) for a, b, r in self.part])
        lp.integrality_ = [highspy.HighsVarType.kInteger] * len(cols)
        h.setOptionValue('time_limit', float(seconds))
        h.setOptionValue('mip_abs_gap', .99)
        h.passModel(lp)
        h.run()
        if h.getModelStatus() != highspy.HighsModelStatus.kOptimal: return None
        return round(h.getInfo().objective_function_value)

    def line(self, prices, seconds=10):
        """The cheapest way through the plan, by an integer program: (cost, squares, + 64 where the knight waits), or None.
        prices: visit of a square, group of a dance square on the board, last square. It takes 0.2 seconds or more, and finds
        lines that `lib.lines` misses"""
        visit, group, end = prices[:3]
        if self.model() is None: return None
        cost, ub = self.model()[:2]
        cols = sorted({i for _, _, r in self.part for i in r})
        at = {c: i for i, c in enumerate(cols)}
        price, rows = [0.] * (len(cols) + len(self.part_end)), [(a, b, {at[c]: v for c, v in r.items()}) for a, b, r in self.part]
        for i, a in enumerate(self.plan_arcs, self.first_plan_column):
            if a[4] >= 0 and i in at: price[at[i]] = float(visit[a[4]])
        for i, (s, g) in self.part_group.items(): price[at[i]] = float(cost[i] + group[s][g])
        for j, (q, i) in enumerate(self.part_end.items(), len(cols)):
            a, b, r = rows[i]
            rows[i] = a, a, {**r, j: -1}
            price[j] = float(min(end[q], 1e5))
        h, lp = lp_of(price, [ub[c] for c in cols] + [1.] * len(self.part_end), rows)
        lp.integrality_ = [highspy.HighsVarType.kInteger] * len(price)
        h.setOptionValue('time_limit', float(seconds))
        h.setOptionValue('mip_abs_gap', .2)
        h.passModel(lp)
        h.run()
        if h.getInfo().primal_solution_status != 2: return None
        x, way, sits = h.getSolution().col_value, [], False
        value = [0] * (self.first_plan_column + len(self.plan_arcs))
        for c, i in at.items():
            if c < len(value): value[c] = round(x[i])
        for a in follow(self.plan_arcs, value, self.first_plan_column, self.plan_start):
            if a[2] == 'sit': sits = True
            elif a[2] == 'go': way.append(a[3][1] + 64 * sits); sits = False; last = a[3][2]
        return h.getInfo().objective_function_value, way + [last + 64 * sits]

    def refuted(self, cut, waits=None, seconds=3):
        """True if HiGHS shows quickly that no tour (with so many upper waits) has `cut` minutes"""
        m = self.model()
        if m is None: return True
        h, lp = self.highs(waits, [(MANY, self.const - cut + .5, {i: c for i, c in enumerate(m[0]) if c})])
        lp.integrality_ = [highspy.HighsVarType.kInteger] * len(m[0])
        for k, v in (('time_limit', float(seconds)), ('mip_heuristic_effort', 0.)): h.setOptionValue(k, v)
        h.passModel(lp)
        h.run()
        return h.getModelStatus() == highspy.HighsModelStatus.kInfeasible

    def numbers(self, cut):
        """the numbers of upper waits that the bound allows for `cut` minutes: [(bound, number)], best first"""
        b = self.bound()
        if b is None or b < cut - .5: return []
        k, res = math.floor(self.waits + 1e-4), []
        for step in (1, -1):
            x = k + (step == 1)
            while 0 <= x < 40:
                v = self.bound(x)
                if v is None or v < cut - .5: break
                res.append((v, x))
                x += step
        return sorted(res, reverse=True)

    def exact(self, cut, waits=None, seconds=100, show=False):
        """The longest tour with at least `cut` minutes (and so many upper waits): (status, minutes, moves up to the dance).
        Status: 'optimal' (found, none is longer), 'infeasible' (there is none), 'timelimit'."""
        from pyscipopt import SCIP_PARAMSETTING as PS, Model, quicksum
        m = self.model()
        if m is None: return 'infeasible', None, None
        cost, ub, rows = m
        M = Model()
        if not show: M.hideOutput()
        M.setParam('limits/time', seconds)
        M.setHeuristics(PS.OFF); M.setSeparating(PS.FAST); M.setPresolve(PS.FAST)        # most plans have no such tour, and this shows it fastest
        X = [M.addVar(vtype='B' if u == 1 else 'I', ub=u, obj=c) for c, u in zip(cost, ub)]
        for lo, hi, r in rows + ([(waits, waits, dict.fromkeys(self.upper, 1))] if waits is not None else []):
            e = quicksum(X[i] * v for i, v in r.items())
            M.addCons(e == lo if lo == hi else e <= hi)
        M.addObjoffset(-self.const)
        M.setObjlimit(-(cut - .5))
        # decide first which waits there are, then on which squares the plan waits, then the exchange; the ways follow
        for i in range(len(X)):
            j = i - self.first_plan_column
            if i < len(self.walk): p = 1 if self.walk[i][3] in ('rep', 'rev', 'sit', 'lone', 'repl', 'revl', 'end') else 0
            elif 0 <= j < len(self.plan_arcs): p = 2 if self.plan_arcs[j][2] == 'sit' else 0
            else: p = 3
            if p: M.chgVarBranchPriority(X[i], p)
        connected(M, X, self.walk, self.walk_start, ub)
        M.setMinimize()
        M.optimize()
        if not M.getNSols(): return M.getStatus(), None, None
        sol = M.getBestSol()
        return M.getStatus(), round(-M.getObjVal()), self.moves([round(M.getSolVal(sol, x)) for x in X])

    def best(self, cut, seconds=100, show=None):
        """The longest tour of the plan with at least `cut` minutes: (status, minutes, moves up to the dance)"""
        found, status = (None, None), 'infeasible'
        for v, k in self.numbers(cut):
            if v < cut - .5 or self.refuted(cut, k): continue
            t = time.time()
            st, minutes, moves = self.exact(cut, k, seconds)
            if show: show(f'  {k} upper waits, bound {v:.0f}: {st} {minutes or ""} {time.time() - t:.0f} s')
            if minutes: found, cut = (minutes, moves), minutes + 1
            if st not in ('infeasible', 'optimal'): status = st
        return ('optimal' if found[0] and status == 'infeasible' else status, *found)

    def play(self, moves):
        """real minutes of a solution, and the whole tour"""
        return lib.finish(self.fam.id, moves, self.fam.way)

    def moves(self, value):
        """the moves of a solution, (levels to wait, next square), up to the first square of the dance"""
        res, wait = [], 0
        for a in follow(self.plan_arcs, value, self.first_plan_column, self.plan_start):
            if a[2] == 'sit': wait = self.ab[a[3][0]][0] - self.ab[a[3][0]][1]
            elif a[2] == 'go': res.append((wait, a[3][2])); wait = 0
        return self.walk_moves(value, res, wait)

    def walk_moves(self, value, res, wait):
        """adds the moves of the walk; `wait`: levels still to wait on the last square before it"""
        def jump(q):
            nonlocal wait
            res.append((wait, q))
            wait = 0
        for a in follow(self.walk, value, 0, self.walk_start):
            kind = a[3]
            if kind == 'wait': wait += 1
            elif kind in ('move', 'on'): jump(a[5][0])
            elif kind == 'end': jump(a[4][1])
            elif kind in ('repl', 'revl'):
                if kind == 'revl': jump(a[4][2])
                wait += 1 + a[6][0]
            elif kind == 'fix':
                jump(a[4][0])
                wait = a[4][1]
            elif kind in ('rep', 'rev', 'sit', 'lone'):
                (apart, rest), way = a[6], list(a[5])
                out = way.pop()
                if kind in ('rev', 'sit'): jump(a[4][2])
                wait += 1 + apart
                if kind in ('rep', 'rev'):
                    O = a[4][2] if kind == 'rep' else way.pop()
                    if kind == 'rep' and way and way[-1] == O: way.pop()
                    for q in way: jump(q)
                    jump(O)
                    wait = rest
                jump(out)
        return res


def lp_of(cost, ub, rows):
    """a linear program for HiGHS: (solver, program)"""
    h = highspy.Highs()
    for k, v in (('output_flag', False), ('threads', 1)): h.setOptionValue(k, v)
    n, lp = len(cost), highspy.HighsLp()
    lp.num_col_, lp.num_row_ = n, len(rows)
    lp.col_cost_, lp.col_lower_, lp.col_upper_ = np.array(cost, float), np.zeros(n), np.array(ub, float)
    lp.row_lower_, lp.row_upper_ = np.array([r[0] for r in rows], float), np.array([r[1] for r in rows], float)
    start, index, value = [0], [], []
    for r in rows:
        index += r[2].keys()
        value += r[2].values()
        start.append(len(index))
    a = lp.a_matrix_
    a.format_, a.start_, a.index_, a.value_ = highspy.MatrixFormat.kRowwise, np.array(start), np.array(index), np.array(value, float)
    return h, lp


def solved(h):
    """an optimal solution, or one that is as good but not quite proven"""
    s, S = h.getModelStatus(), highspy.HighsModelStatus
    return s == S.kOptimal or s == S.kUnknown and h.getInfo().max_primal_infeasibility < 1e-3


def circles(arcs, used, start):
    """parts of the arcs in use that do not hang together with the start"""
    near = collections.defaultdict(set)
    for i in used:
        near[arcs[i][0]].add(arcs[i][1])
        near[arcs[i][1]].add(arcs[i][0])
    def part(x):
        seen, todo = {x}, [x]
        while todo:
            for y in near[todo.pop()]:
                if y not in seen: seen.add(y); todo.append(y)
        return seen
    rest, res = set(near) - part(start), []
    while rest: c = part(next(iter(rest))); res.append(c); rest -= c
    return res


def connected(M, X, arcs, start, most):
    """tells SCIP that the arcs in use must hang together with the start; X: a variable for every arc, most: its limit"""
    from pyscipopt import SCIP_RESULT, Conshdlr, quicksum

    class Connected(Conshdlr):
        def look(self, sol):
            used = [i for i in range(len(arcs)) if self.model.getSolVal(sol, X[i]) > .5]
            return circles(arcs, used, start), used
        def cut(self):
            parts, used = self.look(None)
            for c in parts:
                enter = quicksum(X[i] for i, a in enumerate(arcs) if a[1] in c and a[0] not in c)
                for i in used:
                    if arcs[i][0] in c: self.model.addCons(float(most[i]) * enter >= X[i])
            return bool(parts)
        def conscheck(self, constraints, solution, *_): return {'result': SCIP_RESULT.INFEASIBLE if self.look(solution)[0] else SCIP_RESULT.FEASIBLE}
        def consenfolp(self, *_): return {'result': SCIP_RESULT.CONSADDED if self.cut() else SCIP_RESULT.FEASIBLE}
        def consenfops(self, *_): return {'result': SCIP_RESULT.INFEASIBLE if self.look(None)[0] else SCIP_RESULT.FEASIBLE}      # when SCIP could not solve a linear program
        def conslock(self, *_): pass
    M.includeConshdlr(Connected(), 'connected', 'no circles', chckpriority=-10, enfopriority=-10, needscons=False)


def follow(arcs, value, base, start):
    """the arcs in use, in the order of the knight"""
    there = collections.defaultdict(list)
    for i, a in enumerate(arcs, base):
        if value[i]: there[a[0]] += [a] * int(value[i])
    stack, path = [(start, None)], []
    while stack:
        x, a = stack[-1]
        if there[x]: y = there[x].pop(); stack.append((y[1], y))
        else: path.append(stack.pop()[1])
    return [a for a in path[::-1] if a]


def waits_of(moves, H):
    """the plan of a line of moves [(minutes, square)]"""
    z, p, res = list(LEVEL), 0, []
    spare = {i for i in range(1, 63) if i not in H and 63 - i not in H}
    for t, q in moves:
        if t:
            group = [i for i in range(64) if z[i] == z[p] and i != 63 - p]
            d, same = t // len(group), z[63 - p] == z[p]
            kept = p in spare or p == 0      # a wait on a1 lifts h8
            if p in H:
                mates = [r for r in group if r not in H]
                kept = ('level of', mates[-1]) if mates else True
            for i in group: z[i] -= d
            if not same: z[63 - p] += d
            res.append((p, d, kept))
        p = q
    return res


def of_line(row):
    """the plan of a line of boards.tsv or archive.tsv: value, dance squares, last square, moves up to a board"""
    p = row.rstrip('\n').split('\t')
    if len(p) != 4 or not p[0].isdigit() or '@' in p[1]: return None      # comments, dances with a square put right later
    f = Family.parse(p[1] + ' ' + p[2])
    return Plan(waits_of(lib.moves_of(p[3]), f.H), f)
