"""What kind of tour is this? kind.py TOUR.txt..   minutes, jumps, way up, square on which the knight first stands level with h8, squares of the long waits in their order"""
import re, sys
RAW = '9 8 10 12 11 8 10 17 7 9 11 9 10 12 14 12 4 7 5 8 8 6 13 10 4 10 7 9 6 8 7 9 2 6 4 2 5 9 8 11 0 3 1 4 2 7 10 7 1 2 0 1 2 5 7 6 0 2 4 3 5 6 2 4'.split()
START = [int(RAW[(7 - i // 8) * 8 + i % 8]) for i in range(64)]
def square(s): return (int(s[1]) - 1) * 8 + ord(s[0]) - 97
def name(q): return 'abcdefgh'[q % 8] + str(q // 8 + 1)
for f in sys.argv[1:]:
    line = next((l for l in open(f) if l.startswith('(')), '')
    z, p, T, way, top, dance, n = START[:], 0, 0, ['a1'], None, [], 0
    for t, q in re.findall(r'\((\d+), ([a-h][1-8])\)', line):
        t, n = int(t), n + 1
        if top is None and z[p] == z[63]: top = name(p), n - 1, T
        g = [i for i in range(64) if z[i] == z[p] and i != 63 - p]
        d = t // len(g)
        if t:
            same = z[63 - p] == z[p]
            for i in g: z[i] -= d
            if not same: z[63 - p] += d
            T += t
            if top and d >= 3 and len(g) >= 12 and name(p) not in dance and n > 45: dance.append(name(p))
        p = square(q)
        if top is None: way.append(q)
    print(f'{T} minutes, {n} jumps, up to {top[0] if top else "-"} in {top[1] if top else 0} jumps and {top[2] if top else 0} minutes | {" ".join(way)} | dance: {" ".join(dance)}')
