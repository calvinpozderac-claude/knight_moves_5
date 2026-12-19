#!/usr/bin/env python3
"""Where a tour's minutes come from.

Exact identity (integer engine, any tour): T = 421 + 64 F + R - Psi_end
  421      sum of the starting altitudes
  F        floor descent: how far the lowest altitude on the board sinks over the tour (at most 2 per sit)
  R        total rise of opposite points (a sit raises the point opposite the knight unless it is in the knight's group)
  Psi_end  stranded height: sum over the 64 points of (final altitude - final floor)

Also reports the dance (the trailing run of sits on groups of >= 12 points), its sits, and the prefix visits spent on
the dance's sitter squares (each such visit is a dance sit lost).

  python3 tools/tour_anatomy.py data/tours/record_9330.txt [more tours ...]
"""
import re
import sys
from collections import Counter
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim import MAIN_ROWS, init_alt, parse, name, apply_wait  # noqa: E402


def anatomy(text):
    mv = [(int(a), b) for a, b in re.findall(r'\((\d+),\s*([a-h][1-8])\)', text)]
    alt = init_alt(MAIN_ROWS)
    pos = parse('a1')
    m0 = min(alt.values())
    T = R = 0
    rec = []
    for i, (t, q) in enumerate(mv):
        A = alt[pos]
        O = (7 - pos[0], 7 - pos[1])
        rise = t > 0 and alt[O] != A
        n = apply_wait(pos, t, alt, 8)
        d = t // n if t else 0
        if rise:
            R += d
        T += t
        rec.append((i, name(pos), t, n, d))
        pos = parse(q)
    m = min(alt.values())
    F = m0 - m
    psi = sum(alt.values()) - 64 * m
    # dance: trailing sits with n >= 12 (zero waits allowed in between)
    ds = len(mv)
    for i, s, t, n, d in reversed(rec):
        if t == 0:
            continue
        if n >= 12 and d in (2, 3, 4):
            ds = i
        else:
            break
    sitters = Counter(s for i, s, t, n, d in rec if i >= ds and t > 0)
    vis = Counter(q for _, q in mv[:ds])
    lost = {s: vis[s] for s in sitters if vis[s]}
    return dict(T=int(T), F=int(F), R=int(R), psi=int(psi), check=int(421 + 64 * F + R - psi), moves=len(mv),
                sits=sum(1 for r in rec if r[2] > 0), dance_start=ds + 1, dance_sits=sum(sitters.values()),
                sitters=len(sitters), prefix_visits_on_sitters=lost)


if __name__ == '__main__':
    for f in sys.argv[1:]:
        a = anatomy(open(f).read())
        print(f'{f}: T {a["T"]} = 421 + 64*{a["F"]} + {a["R"]} - {a["psi"]} (check {a["check"]}); {a["moves"]} moves, '
              f'{a["sits"]} sits; dance from move {a["dance_start"]}: {a["dance_sits"]} sits on {a["sitters"]} squares; '
              f'prefix visits on dance sitters {a["prefix_visits_on_sitters"]}')
