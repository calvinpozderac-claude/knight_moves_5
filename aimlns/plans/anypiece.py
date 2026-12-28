"""The combined program (anyhop.py) in which the knight may also play one pair of neighbouring dance squares early: during the walk, after the exchange, it goes back and
forth between the two (three waits of 3 or 4 levels on each), loses their opposites and walks on from the other one. The rest of the dance is a path over the other 28 squares.
That costs the two opposites a few levels, but no visits of ordinary squares.

   anypiece.py BOARDS.json[,..] "SQUARES LAST[,LAST]" TEXT POOL WAITS CUT EXCHANGE SEED SECONDS OUT [BREAKS 1] [WORST 70] [MODE both|only|none]
MODE only: every tour must have such a pair; none: no pairs (= anyhop.py)"""
import sys, os, json, time, pickle, collections, itertools, inspect, textwrap
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import lib, merges, plan, anyhop
from lib import NEXT, JUMP
from plan import Family, Plan, MANY, fits, follow
from anyhop import AnyHop, families
from hopscan import climbs

EXTRA = '''
# ---- a pair of the dance played early. Nodes 4 and 5 are like 0 and 1 in the phase after the exchange, but two points less are in play
N2, lost_after = N - 2, collections.defaultdict(list)
def arrive2(c, l, q): return nd(4, c, l, q)
def leave2(c, l, q): return nd(5, c, l, q)
if self.pairs:
    for c in confs:
        for l in (1, 2):
            for q in walk:
                a, d, O, g = arrive2(c, l, q), leave2(c, l, q), 63 - q, label(q, c)
                arcs.append((a, d, 0, 'pass', None, ()))
                if (l == 2) == (g == 1):
                    v = N2 + (O in inplay) if l == 2 else 0
                    if O not in twin: arcs.append((a, leave2(c, 3 - l, q), v, 'wait', (q, 1), ()))
                    elif label(O, c) == 0: arcs.append((a, leave2(tuple(1 if t == O else x for t, x in zip(twin, c)), 3 - l, q), v, 'wait', (q, 1), ()))
                for r in NEXT[q]:
                    if r in ws and fits(q, r, label(r, c) == g, l):
                        lost_after[r].append(len(arcs))
                        arcs.append((d, arrive2(c, l, r), 0, 'move', None, (r,)))
    for A, B in self.pairs:
        OA, OB = 63 - A, 63 - B
        for c in confs:
            into = nd('in', A, B, c)
            arcs += [(leave(1, c, 1, q), into, 0, 'pin', (A, B), ()) for q in NEXT[A] if q in ws and fits(q, A, label(q, c) == 1, 1)]
            for last in (4, 3):
                out = nd('out', A, B, c, last)
                arcs.append((into, out, 11 * N2 + (3 if label(OB, c) == 1 else 1) + (0 if label(OA, c) == 1 else 1), 'piece', (A, B, last), ()))
                for r in NEXT[B]:
                    if r in ws and r not in (OA, OB) and fits(B, r, label(r, c) == 0, last - 2):
                        lost_after[r].append(len(arcs))
                        arcs.append((out, arrive2(c, last - 2, r), 0, 'pout', (A, B), (r,)))
'''


def _walk_part():
    s = textwrap.dedent(inspect.getsource(plan.Plan.walk_part))
    def swap(a, b, n=1):
        nonlocal s
        assert s.count(a) == n, (a, s.count(a))
        s = s.replace(a, b)
    i, j = s.index("    # the dance from every first square, without and with a visit used by the exchange"), s.index("    lower = sum(1 for i in inplay if i not in twin and up[i] == 0)")
    s = s[:i] + '''    dances = self.dances(inplay, twin, lab)
    if not dances: return None
    first, use, extra = {k[2]: 0. for k in dances}, {k[3]: 0. for k in dances}, {}
    best = max(v[0] + (0 if k[4] is None else 11 * N) for k, v in dances.items())
''' + s[j:]
    i, j = s.index("    lower = sum(1 for i in inplay if i not in twin and up[i] == 0)"), s.index("    def twin_value(c)")
    s = s[:i] + "    self.const = float(sum(LEVEL) - sum(self.lev[-1][i] for i in range(64) if i not in inplay) - N * (self.up - 1) + self.lift + best)\n" + s[j:]
    swap("    end = nd('end')\n", textwrap.indent(EXTRA, '    ') + "    end = nd('end')\n")
    a = "            arcs += [(leave(1, c, 1, q), end, twin_value(c) - first[f], 'end', (0, f), ()) for f in NEXT[q] if f in first and want[f] == 1 and fits(q, f, label(q, c) == 1, 1)]\n"
    swap(a, '''            here = [f for f in NEXT[q] if f in first and fits(q, f, label(q, c) == 1, 1)]
            arcs += [(leave(1, c, 1, q), end, twin_value(c), 'end', (0, f), ()) for f in here]
            if self.pairs: arcs += [(leave2(c, 1, q), end, twin_value(c), 'end', (1, f), ()) for f in here]
''')
    swap("else 1 if k[0] in (2, 3, 'back') else 2 for k, i", "else 1 if k[0] in (2, 3, 4, 5, 'in', 'out', 'back') else 2 for k, i")
    swap("    begin, choices = {}, {} ", "    begin, choices, final = {}, {}, collections.defaultdict(list) ")
    swap("                    if g == want[O]:\n", "                    if O in H or g == want[O]:\n                        if g: final[O].append(len(cost))\n")
    swap("    self.walk, self.walk_start = arcs, start\n", '''    zs = [(k, v, column(best - v[0])) for k, v in dances.items()]
    self.zs = {c: (k, v) for k, v, c in zs}
    rows.append((1, 1, {c: 1 for c in self.zs}))
    for O in sorted(want):
        if O in H: rows.append((0, 0, {**dict.fromkeys(final[O], 1), **{c: -1 for k, v, c in zs if k[0] >> O & 1}}))
    for early in (0, 1):
        for f in first:
            r = {**{i: 1 for i, a in enumerate(arcs) if a[3] == 'end' and a[4] == (early, f)}, **{c: -1 for k, v, c in zs if k[2] == f and (k[4] is not None) == bool(early)}}
            if r: rows.append((0, 0, r))
    for m in use: rows.append((0, 0, {**{i: 1 for i, a in enumerate(arcs) if a[3] in ('rep', 'repl', 'rev', 'revl') and a[4][2] == m}, **{c: -1 for k, v, c in zs if k[3] == m}}))
    for pr in self.pairs: rows.append((0, 0, {**{i: 1 for i, a in enumerate(arcs) if a[3] == 'pin' and a[4] == pr}, **{c: -1 for k, v, c in zs if k[4] == pr}}))
    for q, l in lost_after.items():      # the opposites of the pair are gone afterwards
        r = {c: 3 for k, v, c in zs if k[4] is not None and q in (63 - k[4][0], 63 - k[4][1])}
        if r: rows.append((MANY, 3, {**dict.fromkeys(l, 1), **r}))
    for k, v, c in zs:
        for q in k[1]: enter[q][c] = enter[q].get(c, 0) + 1
    self.walk, self.walk_start = arcs, start
''')
    scope = dict(vars(plan))
    exec(s.replace('def walk_part(', 'def walk_part_any('), scope)
    return scope['walk_part_any']


class AnyPiece(AnyHop):
    walk_part = _walk_part()
    def __init__(self, plan0, starts, fams, worst=70., allowed=(), seed=1, mode='both'):
        self.mode = mode
        super().__init__(plan0, starts, fams, worst, allowed, seed)

    def dances(self, inplay, twin, lab):
        res = {} if self.mode == 'only' else {(*k, None): v for k, v in super().dances(inplay, twin, lab).items()}
        self.pairs, self.others = [], []
        if self.mode == 'none': return res
        left = [3 - self.used[i] if i in self.H and i in inplay else 0 for i in range(64)]
        lasts = sorted({G.last for G in self.fams})
        found = {}
        for A in sorted(self.H):
            for B in NEXT[A]:
                if B not in self.H or JUMP[A][B] != 1 or left[A] < 3 or left[B] < 3 or 63 - A not in inplay or 63 - B not in inplay: continue
                rest = self.fam.squares & ~(1 << A | 1 << B)
                for last in lasts:
                    if last in (A, B): continue
                    if (rest, last) not in FAMILIES:
                        lib.add_breaks(rest, last, 0)
                        try: FAMILIES[rest, last] = Family(rest, last)
                        except ValueError: FAMILIES[rest, last] = None
                    G = FAMILIES[rest, last]
                    if G is None: continue
                    up = [-1 if i not in inplay or i in (63 - A, 63 - B) else G.up.get(i, lab[i]) for i in range(64)]
                    up[A], up[B] = 1, 0
                    l2 = list(left); l2[A] = l2[B] = 0
                    ms = [m for m in self.allowed if m in G.H and l2[m] > 0 and up[m] == 1]
                    if not ms: continue
                    lower = sum(1 for i in range(64) if up[i] == 0 and i not in twin)
                    bits = sum(1 << O for O in self.H if up[O] == 1)
                    t = lib.dance_table(G.id, up, l2, ms, -1)
                    for m, r in zip(ms, t):
                        for f in np.nonzero(r > 0)[0]:
                            k, v = (bits, (), int(f), m, (A, B)), float(r[f] + lower)
                            if v > found.get(k, (0,))[0]: found[k] = v, len(self.others), -1
                    self.others.append(G)
        if found:
            top = max(v[0] for v in found.values())
            found = {k: v for k, v in found.items() if v[0] > top - self.worst}
            self.pairs = sorted({k[4] for k in found})
        return {**res, **found}

    def play(self, moves):
        k, v = self.zs[self.z]
        return lib.finish((self.fams if k[4] is None else self.others)[v[1]].id, moves, v[2])

    def tour(self, x):
        self.z = max(self.zs, key=lambda c: x[c])
        return merges.Board.tour(self, x)

    def walk_moves(self, value, res, wait):
        def jump(q):
            nonlocal wait
            res.append((wait, q))
            wait = 0
        arcs = list(follow(self.walk, value, 0, self.walk_start))
        for n, a in enumerate(arcs):
            kind = a[3]
            if kind == 'pin': jump(a[4][0])
            elif kind == 'piece':
                A, B, last = a[4]
                for i in range(3):
                    wait = 3 if i == 0 else 4
                    jump(B)
                    wait = last if i == 2 else 4
                    if i < 2: jump(A)
            elif kind == 'pout': jump(a[5][0])
            else:                                    # as in plan.py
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


FAMILIES = {}
if __name__ == '__main__':
    src, base, text, poolfile, k, cut, ex, seed, sec, out = sys.argv[1:11]
    k, cut, seed, sec = int(k), int(cut), int(seed), float(sec)
    breaks, worst = int(sys.argv[11]) if len(sys.argv) > 11 else 1, float(sys.argv[12]) if len(sys.argv) > 12 else 70.
    mode = sys.argv[13] if len(sys.argv) > 13 else 'both'
    squares, lasts = base.split()
    fam0 = Family.parse(f'{squares} {lasts.split(",")[0]}')
    os.environ['EXCHANGES'] = ex
    say = lambda s: print(f'{time.strftime("%H:%M:%S")} {base} {text} {k} {ex} {mode} seed {seed}: {s}', file=open(out, 'a'), flush=True)
    t = time.time()
    fams = families(int(squares, 16), lasts.split(','), breaks)
    allowed = {lib.square({'d3': 'e6', 'e6': 'e6', 'e4': 'd5', 'd5': 'd5'}[x.split(':')[0]]) for x in ex.split(',')}
    found = []
    for f in src.split(','):
        for b in json.load(open(f))['boards'].values():
            if b['fam'].split()[0] == squares and b['text'] == text: found.append((len(b['plans']), b))
    found.sort(key=lambda x: -x[0])
    good = [w for w in map(lib.from_text, found[0][1]['plans']) if Plan(w, fam0).ok]
    b = AnyPiece(Plan(good[0], fam0), climbs(), fams, worst, allowed, seed, mode)
    b.learn([w for w in good if b.fits(w)])
    b.load_pool(poolfile)
    say(f'{len(fams)} dances, {len(b.zs)} combinations, {len(b.pairs)} pairs, {b.n} columns, {b.m} rows, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s')
    v = b.climb(k, 400, 12000)
    say(f'bound {v and round(v, 1)}, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s')
    if v and v >= cut and sec:
        t, told = time.time(), [0]
        def show(s):
            if time.time() - told[0] > 600: told[0] = time.time(); say(s)
        s = b.tree(k, cut, v, sec, lambda m, tour, *_: say(f'*** {m} minutes | {tour}'), show)
        say(f'{s} after {b.nodes} nodes, {b.open} open, {time.time() - t:.0f} s; {b.state()}')
