#!/usr/bin/env python3
"""Exact checks of the two sink-necessity rules (user, 2026-12-14).

A sink is a move (t, P) with t > 0. Replacing t by t' (every other move unchanged) gives a test tour.
  gt   (t' > t): some LONGER t' makes this or a later move illegal.
  ceil (no wait can be lengthened without limit): every long enough t' makes the tour illegal. Legality is
       constant beyond the last special length, so this is tested at two huge generic lengths.
ceil implies gt. Strict tours (every sink pinned by its own next jump) pass both.

For gt, a sink that stays legal a little longer is tested at every special length above t where the sinking
group (or the rising opposite square) lands level with another square at a later wait (first-order coincidences;
missing a deeper one can only reject a valid tour, never accept an invalid one).

usage: rule_check.py FILE... [-v] [-j N]     (every tour ending on h8 in each file is checked)
"""
import os, re, sys
from fractions import Fraction as F
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim import MAIN_ROWS, simulate

HUGE = (F(10 ** 7) + F(1, 997), F(10 ** 9) + F(3, 7))


def sqi(s): return (ord(s[0]) - 97) + 8 * (int(s[1]) - 1)
def nm(i): return chr(97 + i % 8) + str(i // 8 + 1)


def init_alt():
    alt = [F(0)] * 64
    for r, row in enumerate(MAIN_ROWS):
        for x, v in enumerate(row): alt[x + 8 * (7 - r)] = F(v)
    return alt


def need(p, q):
    dx, dy = abs(p % 8 - q % 8), abs(p // 8 - q // 8)
    a, b = sorted((dx, dy))
    return {(1, 2): 0, (0, 1): 2, (0, 2): 1}.get((a, b))  # required |dz|, None = never a jump


def do_wait(alt, pos, t):
    if t == 0: return 0
    a = alt[pos]; O = 63 - pos
    G = [k for k in range(64) if alt[k] == a and k != O]
    d = t / len(G)
    if alt[O] != a: alt[O] += d
    for k in G: alt[k] -= d
    return len(G)


def moves_of(text):
    return [(F(a), b) for a, b in re.findall(r'\(([\d/]+),\s*([a-h][1-8])\)', text)]


def tours_in(text):
    out = []
    for m in re.finditer(r'((?:\(\s*\d+(?:/\d+)?\s*,\s*[a-h][1-8]\s*\)(?:\s*,\s*)?)+)', text):
        mv = moves_of(m.group(1))
        if mv and mv[-1][1] == 'h8': out.append(mv)
    return out


class Tour:
    def __init__(self, mv):
        self.mv = [(F(t), sqi(q)) for t, q in mv]
        self.names = [q for t, q in mv]
        ok, T, msg = simulate(MAIN_ROWS, [(t, q) for t, q in mv])
        self.ok, self.T, self.msg = ok, T, msg
        self.alts, self.pos = [], []
        alt, p = init_alt(), 0
        for t, q in self.mv:
            self.alts.append(list(alt)); self.pos.append(p)
            do_wait(alt, p, t); p = q
        self.alts.append(list(alt)); self.pos.append(p)

    def legal(self, i, tp):
        """tour with move i's wait replaced by tp: are move i and every later jump legal? (visits don't change)"""
        alt, p = list(self.alts[i]), self.pos[i]
        for j in range(i, len(self.mv)):
            t, q = self.mv[j]
            do_wait(alt, p, tp if j == i else t)
            r = need(p, q)
            if r is None or abs(alt[q] - alt[p]) != r: return False
            p = q
            if alt == self.alts[j + 1]: return True  # back on the original trajectory
        return True

    def candidates(self, i):
        """first-order special lengths of move i's wait (see module doc)"""
        t = self.mv[i][0]; alt = self.alts[i]; pos = self.pos[i]
        A = alt[pos]; O = 63 - pos
        G = [k for k in range(64) if alt[k] == A and k != O]; Gs = set(G); rise = alt[O] != A; n = len(G)
        c = set()
        for j in range(i + 1, len(self.mv)):
            if self.mv[j][0] == 0: continue
            a = self.alts[j]
            for Y in G:
                for X in range(64):
                    if X in Gs: continue
                    if X != O: c.add(t + n * (a[Y] - a[X]))
                    elif rise: c.add(t + n * (a[Y] - a[O]) / 2)
            if rise:
                for X in range(64):
                    if X not in Gs and X != O: c.add(t + n * (a[X] - a[O]))
        lo = min(min(a) for a in self.alts[i:]); hi = max(max(a) for a in self.alts[i:])
        span = int(hi - lo) + 1
        c.update(t + F(n * k, 2) for k in range(1, 2 * span + 1))  # same sweep as src/rulelns.cpp
        return sorted(x for x in c if x > t)

    def sink_status(self, i):
        """(gt_ok, ceil_ok, how): how = 'pinned' (a hair longer breaks it), 'ceiling' (long waits break it),
        ('capped', b) (stretchable, a longer special length b breaks it), 'free' (no longer length breaks it)"""
        t = self.mv[i][0]
        hair = self.legal(i, t + F(1, 997))
        h1, h2 = (self.legal(i, t + h) for h in HUGE)
        ceil_ok = not h1 and not h2
        if not hair: return True, ceil_ok, 'pinned'
        if ceil_ok: return True, True, 'ceiling'
        for b in self.candidates(i):
            if not self.legal(i, b): return True, False, ('capped', b)
        return False, False, 'free'

    def check(self):
        res = {}
        for i, (t, q) in enumerate(self.mv):
            if t > 0: res[i] = self.sink_status(i)
        gt = all(r[0] for r in res.values()); ceil = all(r[1] for r in res.values())
        return gt, ceil, res


def check_text(mv):
    tr = Tour(mv)
    if not tr.ok: return dict(T=tr.T, legal=False, msg=tr.msg)
    gt, ceil, res = tr.check()
    info = {i + 1: r[2] for i, r in res.items() if r[2] not in ('pinned',)}
    return dict(T=tr.T, legal=True, gt=gt, ceil=ceil, n=len(tr.mv), sinks=len(res),
                notpinned={k: (v if isinstance(v, str) else f'capped<{v[1]}') for k, v in info.items()})


def _job(arg):
    path, k, mv = arg
    try: return path, k, check_text(mv)
    except Exception as e: return path, k, dict(error=repr(e))


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('-')]
    verbose = '-v' in sys.argv
    nj = int(sys.argv[sys.argv.index('-j') + 1]) if '-j' in sys.argv else 1
    if '-j' in sys.argv: args.remove(sys.argv[sys.argv.index('-j') + 1])
    jobs = []
    for path in args:
        for k, mv in enumerate(tours_in(open(path).read())): jobs.append((path, k, [(t, q) for t, q in mv]))
    if nj > 1:
        from multiprocessing import Pool
        with Pool(nj) as p: results = p.map(_job, jobs, chunksize=1)
    else:
        results = [_job(j) for j in jobs]
    for path, k, r in results:
        tag = f'{path}#{k}' if k else path
        if 'error' in r: print(f'{tag}: ERROR {r["error"]}'); continue
        if not r['legal']: print(f'{tag}: ILLEGAL T={r["T"]} {r["msg"]}'); continue
        T = r['T']; Ts = str(T) if T.denominator == 1 else f'{T} (~{float(T):.3f})'
        print(f'{tag}: T={Ts} moves={r["n"]} sinks={r["sinks"]} gt={"OK" if r["gt"] else "FAIL"} '
              f'ceil={"OK" if r["ceil"] else "FAIL"}' + (f' not-next-pinned={r["notpinned"]}' if verbose or not r['ceil'] else ''))
