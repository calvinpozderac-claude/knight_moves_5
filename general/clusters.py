#!/usr/bin/env python3
"""Sorts tours into kinds and writes one file per kind, to start a run of the general search from each.

    clusters.py OUT_DIR FILE..  [--from 9000] [--most 60]

A kind is the set of squares that sink a group by 8 levels or more in the last two thirds of the tour. Kinds that differ in at most two
squares are put together; the file names are the longest tour of the kind and a number.
"""
import argparse, os, re
RAW = '9 8 10 12 11 8 10 17 7 9 11 9 10 12 14 12 4 7 5 8 8 6 13 10 4 10 7 9 6 8 7 9 2 6 4 2 5 9 8 11 0 3 1 4 2 7 10 7 1 2 0 1 2 5 7 6 0 2 4 3 5 6 2 4'.split()
START = [int(RAW[(7 - i // 8) * 8 + i % 8]) for i in range(64)]


def levels(moves):
    """levels waited on every square in the last two thirds of the tour, and the climb"""
    z, p, res, climb = START[:], 0, [0] * 64, 0
    for k, (t, q) in enumerate(moves):
        if t:
            g = [i for i in range(64) if z[i] == z[p] and i != 63 - p]
            d = t // len(g)
            if z[63 - p] != z[p]: z[63 - p] += d
            for i in g: z[i] -= d
            if k >= len(moves) / 3: res[p] += d
        p = q
        if not climb and z[p] == z[63]: climb = k + 1
    return res, climb


def main():
    P = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    P.add_argument('out'); P.add_argument('files', nargs='+'); P.add_argument('--from', dest='least', type=int, default=9000); P.add_argument('--most', type=int, default=60)
    P.add_argument('--near', type=int, default=2)
    a = P.parse_args()
    tours = {}
    for f in a.files:
        for l in open(f, errors='replace'):
            m = [(int(t), ord(s[0]) - 97 + 8 * int(s[1]) - 8) for t, s in re.findall(r'\((\d+), ([a-h][1-8])\)', l)] if l.startswith('(') else []
            if m and m[-1][1] == 63 and (T := sum(t for t, _ in m)) >= a.least: tours[tuple(m)] = T
    kinds = []                      # (squares, tours)
    for m, T in sorted(tours.items(), key=lambda x: -x[1]):
        s = frozenset(q for q, d in enumerate(levels(m)[0]) if d >= 8)
        k = next((k for k in kinds if len(k[0] ^ s) <= a.near), None)
        if k: k[1].append((T, m))
        else: kinds.append((s, [(T, m)]))
    os.makedirs(a.out, exist_ok=True)
    name = lambda q: 'abcdefgh'[q % 8] + str(q // 8 + 1)
    for i, (s, t) in enumerate(kinds):
        if i < 40: print(f'{i:3} best {t[0][0]}, {len(t):4} tours, {len(s)} squares, climb of {levels(t[0][1])[1]} jumps | without:', ' '.join(name(min(q, 63 - q)) + '/' + name(max(q, 63 - q)) for q in range(32) if q not in s and 63 - q not in s), '| both:', ' '.join(name(q) for q in range(32) if q in s and 63 - q in s))
        with open(f'{a.out}/{i:03}_{t[0][0]}.txt', 'w') as f:
            for T, m in t[:a.most]: f.write(', '.join(f'({x}, {name(q)})' for x, q in m) + '\n')
    print(len(tours), 'tours,', len(kinds), 'kinds')


if __name__ == '__main__': main()
