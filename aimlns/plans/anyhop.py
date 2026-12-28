"""One program for all dances with hops over the squares of a board: the pattern of flipped squares, the squares that the knight passes at the hops, the first square of
the dance and the dance square that the exchange uses are decisions of the program, each combination with its exact value.

   anyhop.py BOARDS.json[,..] "SQUARES LAST[,LAST]" TEXT POOL WAITS CUT EXCHANGE SEED SECONDS OUT [BREAKS 2] [WORST 70]
EXCHANGE: d3:rep e6:rev e4:rep d5:rev. The last squares must be of one kind (f8, or f6,e7 with the ending over g8). WORST: dances that are so many minutes behind the best are left out"""
import sys, os, json, time, pickle, collections, itertools, inspect, textwrap
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import lib, merges, plan
from plan import Family, Plan, MANY
from hopscan import names, climbs


def families(squares, lasts, breaks):
    return [Family.parse(f'{n} {l}') for n, l in names(squares, lasts, breaks)]


def _walk_part():
    """plan.Plan.walk_part, but every dance square may end in both groups"""
    s = textwrap.dedent(inspect.getsource(plan.Plan.walk_part))
    def swap(a, b, n=1):
        nonlocal s
        assert s.count(a) == n, (a, s.count(a))
        s = s.replace(a, b)
    i, j = s.index("    # the dance from every first square, without and with a visit used by the exchange"), s.index("    lower = sum(1 for i in inplay if i not in twin and up[i] == 0)")
    s = s[:i] + '''    dances = self.dances(inplay, twin, lab)
    if not dances: return None
    first, use, extra = {k[2]: 0. for k in dances}, {k[3]: 0. for k in dances}, {}
    best = max(v for v, _, _ in dances.values())
''' + s[j:]
    i, j = s.index("    lower = sum(1 for i in inplay if i not in twin and up[i] == 0)"), s.index("    def twin_value(c)")
    s = s[:i] + "    self.const = float(sum(LEVEL) - sum(self.lev[-1][i] for i in range(64) if i not in inplay) - N * (self.up - 1) + self.lift + best)\n" + s[j:]
    swap("if f in first and want[f] == 1 and fits(q, f, label(q, c) == 1, 1)]", "if f in first and fits(q, f, label(q, c) == 1, 1)]")
    swap("    begin, choices = {}, {} ", "    begin, choices, final = {}, {}, collections.defaultdict(list) ")
    swap("                    if g == want[O]:\n", "                    if O in H or g == want[O]:\n                        if g: final[O].append(len(cost))\n")
    swap("    self.walk, self.walk_start = arcs, start\n", '''    zs = [(k, v, column(best - v[0])) for k, v in dances.items()]
    self.zs = {c: (k, v) for k, v, c in zs}
    rows.append((1, 1, {c: 1 for c in self.zs}))
    for O in sorted(want):
        if O in H: rows.append((0, 0, {**dict.fromkeys(final[O], 1), **{c: -1 for k, v, c in zs if k[0] >> O & 1}}))
    for f in first: rows.append((0, 0, {**{i: 1 for i, a in enumerate(arcs) if a[3] == 'end' and a[4][1] == f}, **{c: -1 for k, v, c in zs if k[2] == f}}))
    for m in use: rows.append((0, 0, {**{i: 1 for i, a in enumerate(arcs) if a[3] in ('rep', 'repl', 'rev', 'revl') and a[4][2] == m}, **{c: -1 for k, v, c in zs if k[3] == m}}))
    for k, v, c in zs:
        for q in k[1]: enter[q][c] = enter[q].get(c, 0) + 1
    self.walk, self.walk_start = arcs, start
''')
    scope = dict(vars(plan))
    exec(s.replace('def walk_part(', 'def walk_part_any('), scope)
    return scope['walk_part_any']


class AnyHop(merges.Board):
    walk_part = _walk_part()
    def __init__(self, plan0, starts, fams, worst=70., allowed=(), seed=1):
        self.fams, self.worst, self.allowed, self.chosen = fams, worst, allowed, None
        super().__init__(plan0, starts, seed)

    def dances(self, inplay, twin, lab):
        """{(final groups of the dance squares, squares passed, first square, dance square of the exchange): (minutes, family, way)}"""
        via = {q for q, _ in self.fam.over}
        left = [3 - self.used[i] if i in self.H and i in inplay else 0 for i in range(64)]
        best = {}
        for n, G in enumerate(self.fams):
            up = [-1 if i not in inplay else G.up.get(i, lab[i]) for i in range(64)]
            ms = [m for m in self.allowed if m in self.H and left[m] > 0 and up[m] == 1]
            if not ms: continue
            lower = sum(1 for i in inplay if i not in twin and up[i] == 0)
            bits = sum(1 << O for O in self.H if up[O] == 1)
            for w, over in enumerate(lib.family_ways(G.id)) if G.breaks else [(-1, [])]:
                over = [(q, u) for q, u in over if q not in via]
                if any(q not in inplay or q in twin or lab[q] != u for q, u in over): continue
                t = lib.dance_table(G.id, up, left, ms, w)
                key = tuple(sorted(q for q, _ in over))
                for m, r in zip(ms, t):
                    for f in np.nonzero(r > 0)[0]:
                        k, v = (bits, key, int(f), m), float(r[f] + lower)
                        if v > best.get(k, (0,))[0]: best[k] = v, n, w
        if not best: return best
        top = max(v[0] for v in best.values())
        return {k: v for k, v in best.items() if v[0] > top - self.worst}

    def together(self, b): pass
    def play(self, moves): return lib.finish(self.fams[self.chosen[1]].id, moves, self.chosen[2])
    def tour(self, x):
        z = max(self.zs, key=lambda c: x[c])
        self.chosen = self.zs[z][1]
        return super().tour(x)


if __name__ == '__main__':
    src, base, text, poolfile, k, cut, ex, seed, sec, out = sys.argv[1:11]
    k, cut, seed, sec = int(k), int(cut), int(seed), float(sec)
    breaks, worst = int(sys.argv[11]) if len(sys.argv) > 11 else 2, float(sys.argv[12]) if len(sys.argv) > 12 else 70.
    squares, lasts = base.split()
    fam0 = Family.parse(f'{squares} {lasts.split(",")[0]}')
    os.environ['EXCHANGES'] = ex
    say = lambda s: print(f'{time.strftime("%H:%M:%S")} {base} {text} {k} {ex} seed {seed}: {s}', file=open(out, 'a'), flush=True)
    t = time.time()
    fams = families(int(squares, 16), lasts.split(','), breaks)
    allowed = {lib.square({'d3': 'e6', 'e6': 'e6', 'e4': 'd5', 'd5': 'd5'}[x.split(':')[0]]) for x in ex.split(',')}
    found = []
    for f in src.split(','):
        for b in json.load(open(f))['boards'].values():
            if b['fam'].split()[0] == squares and b['text'] == text: found.append((len(b['plans']), b))
    found.sort(key=lambda x: -x[0])
    good = [w for w in map(lib.from_text, found[0][1]['plans']) if Plan(w, fam0).ok]
    b = AnyHop(Plan(good[0], fam0), climbs(), fams, worst, allowed, seed)
    b.learn([w for w in good if b.fits(w)])
    b.load_pool(poolfile)
    say(f'{len(fams)} dances, {len(b.zs)} combinations over {len({x[0][0] for x in b.zs.values()})} patterns of groups, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s')
    v = b.climb(k, 400, 12000)
    say(f'bound {v and round(v, 1)}, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s')
    if v and v >= cut and sec:
        # dances that cost more than the way from the bound to the cut, with the prices of the linear program, cannot be part of a longer tour
        t, told = time.time(), [0]
        def show(s):
            if time.time() - told[0] > 600: told[0] = time.time(); say(s)
        s = b.tree(k, cut, v, sec, lambda m, tour, *_: say(f'*** {m} minutes | {tour}'), show)
        say(f'{s} after {b.nodes} nodes, {b.open} open, {time.time() - t:.0f} s; {b.state()}')
