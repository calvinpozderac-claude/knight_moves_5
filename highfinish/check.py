#!/usr/bin/env python3
"""check.py FILE...: every tour found in the files, checked with exact fractions: legal, h8 altitude, minutes, gt and original rule."""
import sys, re, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import sim
from fractions import Fraction as F
from collections import Counter
def final(t):
    alt = sim.init_alt(sim.MAIN_ROWS); p = (0, 0)
    for w, q in t: sim.apply_wait(p, w, alt, 8); p = sim.parse(q)
    return alt
def ok(t): return sim.simulate(sim.MAIN_ROWS, t)[0]
def needs(t):
    """waits without a longer t' that breaks the tour, and waits without any other t' that does (probes: a hit is a proof)"""
    g, o = [], []
    for i, (w, q) in enumerate(t):
        if not w: continue
        br = lambda x: not ok(t[:i] + [(x, q)] + t[i + 1:])
        if any(br(w + x) for x in (F(1, 997), F(1), w, F(7, 3), F(1000))): continue
        g.append(i + 1)
        if not any(br(x) for x in (F(0), w - F(1, 997), w / 2) if x >= 0): o.append(i + 1)
    return g, o
best = {}
for f in sys.argv[1:]:
    for l in open(f, errors='replace'):
        t = [(F(a), b) for a, b in re.findall(r'\((\d+(?:/\d+)?), ?([a-h][1-8])\)', l)]
        if len(t) < 5: continue
        r = sim.simulate(sim.MAIN_ROWS, t); a = final(t)[(7, 7)] if r[0] else None
        key = (a if a is not None and r[1] >= 180 else -1, -len(t))
        if not best or key > best['k']: best = {'k': key, 't': t, 'r': r, 'f': f}
        if len(sys.argv) == 2 and '-v' in os.environ.get('ARGS', ''): print(r, a)
if best:
    t = best['t']; c = Counter(q for _, q in t); c['a1'] += 1; c.pop('h8', None)
    print(best['f'], 'legal', best['r'][0], 'h8 at', best['k'][0], 'minutes', best['r'][1], '(at least 180)' if best['r'][1] >= 180 else '(TOO SHORT)', 'moves', len(t), 'max visits', max(c.values()), 'waits failing (gt, original)', needs(t))
    print(', '.join(f'({w}, {q})' for w, q in t))
