#!/usr/bin/env python3
"""Exact, independent checker for Knight Moves 5 tours (fractions only, written from the puzzle's rules).

  python3 tools/check.py FILE...        checks every tour in the files: legality, visits, length and the gt rule
  python3 tools/check.py -q FILE...     one line per tour, exit code 1 if any tour fails

For every wait t > 0 it looks for
  - a shorter wait that breaks the tour (the puzzle's own clause), and
  - a longer wait that breaks the tour (the gt rule).
"fixed by its own jump" counts waits whose next jump leaves the sinking group: any other length breaks that jump. The
others are free sinks: only a later jump fixes them. A tour without free sinks is strict.
"""
import re
import sys
from fractions import Fraction as F

ROWS = """9 8 10 12 11 8 10 17
7 9 11 9 10 12 14 12
4 7 5 8 8 6 13 10
4 10 7 9 6 8 7 9
2 6 4 2 5 9 8 11
0 3 1 4 2 7 10 7
1 2 0 1 2 5 7 6
0 2 4 3 5 6 2 4"""
START = {}
for i, line in enumerate(ROWS.split('\n')):
    for f, v in enumerate(line.split()):
        START['abcdefgh'[f] + str(8 - i)] = F(int(v))


def opposite(s):
    return 'abcdefgh'[7 - 'abcdefgh'.index(s[0])] + str(9 - int(s[1]))


def tours(text):
    """every line that holds a move list; lines starting with # are comments"""
    for line in text.split('\n'):
        m = re.findall(r'\(\s*([\d/]+)\s*,\s*([a-h][1-8])\s*\)', line)
        if m and not line.lstrip().startswith('#'):
            yield [(F(t), q) for t, q in m]


def play(moves):
    """(total minutes, [(depth, group size, own jump fixes it)]) or a string that says why the tour is illegal"""
    z, p, total, seen, rows = dict(START), 'a1', F(0), {'a1': 1}, []
    for i, (t, q) in enumerate(moves, 1):
        a, o = z[p], opposite(p)
        group = [s for s in z if z[s] == a and s != o]
        depth, rises = t / len(group), z[o] != a
        rows.append((depth, len(group), q not in group))
        for s in group:
            z[s] -= depth
        if rises:
            z[o] += depth
        total += t
        d = sorted((abs(ord(p[0]) - ord(q[0])), abs(int(p[1]) - int(q[1])), abs(z[p] - z[q])))
        if d != [0, 1, 2]:
            return f'move {i} ({p} to {q}) is not a knight jump'
        seen[q] = seen.get(q, 0) + 1
        if q == 'h8' and i < len(moves):
            return f'move {i} reaches h8 too early'
        if q != 'h8' and seen[q] > 3:
            return f'move {i} is visit {seen[q]} to {q}'
        p = q
    return (total, rows) if p == 'h8' else 'the tour does not end on h8'


def special_lengths(moves, i):
    """lengths of wait i (0-based) at which the sinking group or the rising opposite point meets another point"""
    z, p = dict(START), 'a1'
    for t, q in moves[:i]:
        a, o = z[p], opposite(p)
        group = [s for s in z if z[s] == a and s != o]
        rises = z[o] != a
        for s in group:
            z[s] -= t / len(group)
        if rises:
            z[o] += t / len(group)
        p = q
    a, o = z[p], opposite(p)
    n = sum(1 for s in z if z[s] == a and s != o)
    out = {n * (a - z[s]) for s in z} | {n * (z[s] - z[o]) for s in z} | {n * (a - z[o]) / 2}
    return sorted(x for x in out if x > 0)


def broken(moves, i, t):
    m = list(moves)
    m[i] = (t, moves[i][1])
    return isinstance(play(m), str)


def check(moves):
    r = play(moves)
    if isinstance(r, str):
        return {'legal': False, 'why': r}
    total, rows = r
    out = {'legal': True, 'minutes': total, 'jumps': len(moves), 'waits': 0, 'free': [], 'no shorter': [], 'no longer': []}
    tiny = F(1, 997)
    for i, (t, q) in enumerate(moves):
        if t == 0:
            continue
        depth, n, own = rows[i]
        out['waits'] += 1
        if not own:
            out['free'].append((i + 1, str(depth)))
        # A hair shorter or longer usually breaks the tour at once. If not, try zero, the special lengths and whole
        # levels, and for longer waits also two very long ones.
        sp = None
        if not (broken(moves, i, t - tiny) or broken(moves, i, F(0))):
            sp = special_lengths(moves, i)
            if not any(broken(moves, i, x) for x in sp + [F(k * n) for k in range(1, 61)] if x < t):
                out['no shorter'].append(i + 1)
        if not broken(moves, i, t + tiny):
            sp = sp or special_lengths(moves, i)
            tries = [x for x in sp if x > t] + [t + 99991 + tiny, t + 999983 + tiny] + \
                    [t + F(k * n, 2) for k in range(1, 121)]
            if not any(broken(moves, i, x) for x in tries):
                out['no longer'].append(i + 1)
    return out


def main():
    quiet = '-q' in sys.argv
    bad = n = 0
    for fn in [a for a in sys.argv[1:] if a != '-q']:
        for k, m in enumerate(tours(open(fn).read())):
            n += 1
            r = check(m)
            ok = r['legal'] and not r['no shorter'] and not r['no longer']
            bad += not ok
            name = fn + (f' #{k + 1}' if k else '')
            if not r['legal']:
                print(f'{name}: ILLEGAL, {r["why"]}')
                continue
            print(f'{name}: {r["minutes"]} minutes, {r["jumps"]} jumps, {r["waits"]} waits | gt '
                  f'{"OK" if not r["no longer"] else "FAILS at moves " + str(r["no longer"])} | puzzle clause '
                  f'{"OK" if not r["no shorter"] else "FAILS at moves " + str(r["no shorter"])} | '
                  f'{"strict" if not r["free"] else str(len(r["free"])) + " free sinks"}')
            if not quiet and r['free']:
                print('   free sinks (move, levels):', ', '.join(f'{a} ({b})' for a, b in r['free']))
    if n == 0:
        print('no tours found')
    sys.exit(1 if bad or n == 0 else 0)


if __name__ == '__main__':
    main()
