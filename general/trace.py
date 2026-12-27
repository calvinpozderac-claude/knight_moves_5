#!/usr/bin/env python3
"""Shows a tour jump by jump: trace.py FILE [first] [last]"""
import collections, re, sys
RAW = '9 8 10 12 11 8 10 17 7 9 11 9 10 12 14 12 4 7 5 8 8 6 13 10 4 10 7 9 6 8 7 9 2 6 4 2 5 9 8 11 0 3 1 4 2 7 10 7 1 2 0 1 2 5 7 6 0 2 4 3 5 6 2 4'.split()
z = [int(RAW[(7 - i // 8) * 8 + i % 8]) for i in range(64)]
name = lambda q: 'abcdefgh'[q % 8] + str(q // 8 + 1)
text = next(l for l in open(sys.argv[1]) if l.startswith('('))
a, b = (int(x) for x in (sys.argv[2:] + ['1', '999'][len(sys.argv) - 2:]))
p = T = 0
for k, (t, s) in enumerate(re.findall(r'\((\d+), ([a-h][1-8])\)', text), 1):
    t, q, h, o = int(t), ord(s[0]) - 97 + 8 * int(s[1]) - 8, z[p], 63 - p
    g = [i for i in range(64) if z[i] == h and i != o]; d, before = t // len(g), z[o]
    if d:
        if z[o] != h: z[o] += d
        for i in g: z[i] -= d
    T += t
    if a <= k <= b:
        c = collections.Counter(z)
        print(f'{k:3} {name(p)}@{h:<4}' + (f'waits {d:2} x {len(g):2} = {t:3}, {name(o)} {before}->{z[o]}' if d else '').ljust(38) + f'-> {name(q)}@{z[q]:<4} T {T:5} | ' + ' '.join(f'{l}:{n}' for l, n in sorted(c.items())[:9]))
    p = q
