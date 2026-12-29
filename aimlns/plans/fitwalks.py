"""Tours with a visit too many: keep the later part of the tour, and look with a very wide beam for another way to its position that uses only the visits that are left.

   fitwalks.py TOURS OUT THREADS WIDTH LEAST MOST_TOO_MANY LATER[,LATER..] [SECONDS 1e9]
TOURS: minutes, visits too many, dance squares, last square, moves. LATER: how many waits of the walk belong to the part that is made anew (0: only the way up to the board)"""
import sys, os, json, time, collections, re
from concurrent.futures import ProcessPoolExecutor, as_completed
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import lib, merges, plan
from plan import Plan, Family
from hopscan import climbs


def split(m, K):
    """the line up to the K-th wait: moves in levels, last wait, levels then"""
    z, p, count, line = list(lib.LEVEL), 0, 0, []
    for tt, q in m:
        d = 0
        if tt:
            g = [j for j in range(64) if z[j] == z[p] and j != 63 - p]
            d, same = tt // len(g), z[63 - p] == z[p]
            for j in g: z[j] -= d
            if not same: z[63 - p] += d
            count += 1
        if count >= K: return line, d, z
        line.append((d, q)); p = q
    return line, 0, z


def jobs_of(row, laters):
    T, b, sq, last, mv = row
    f = Family.parse(f'{re.split(r"[/+*#]", sq)[0]} f8')
    m = lib.moves_of(mv)
    w = plan.waits_of(m, f.H)
    first = next((k for k in range(18, min(len(w), 54)) if (lambda p: p.ok and not p.outs)(Plan(w[:k], f))), None)
    if first is None: return []
    res = []
    for later in laters:
        k = first + later
        p = Plan(w[:k], f)
        if not p.ok or p.outs: continue
        line, d, z = split(m, k)
        if any(p.low < z[s] < p.up for s in range(64)) or any(z[s] > p.up for s in f.H): continue      # a point between the groups: the beam cannot aim at that
        rest = m[len(line):]                              # what is kept: the first of these moves leaves the square on which the new part ends
        taken = np.zeros(64, int)
        for _, q in rest: taken[q] += 1
        group = tuple(sorted((s, int(z[s] == p.low)) for s in f.H))
        res.append((tuple(taken), group, line[-1][1], tuple(p.lev[-1].get(q, 127) for q in range(64)), p.low, p.up, T, b, later, mv, len(line), tuple(sorted(p.used.items()))))
    return res


def one(job):
    taken, group, entry_square, ends, low, up, T, b, later, mv, jumps, used, width = job
    t = time.time()
    f = Family.parse('3f3f3f0f0f030300 f8')
    H = f.H
    need = np.array([taken[q] if q not in H and q != 63 else 0 for q in range(64)])
    label, entry = np.zeros((64, 2)), np.full(64, 1e9)
    for s, lower in group: label[s, 0 if lower else 1] = 200.
    entry[entry_square] = 0
    left = [3 - need[q] for q in range(64)]
    price = np.array([1.5 if left[q] > 1 else 3. for q in range(64)])
    start = [c for c in climbs() if collections.Counter(q for _, q in lib.moves_of(c) if q in H) == collections.Counter(dict(used))
             and all(n <= left[q] for q, n in collections.Counter(q for _, q in lib.moves_of(c)).items() if q not in H)]
    if not start: return job, 0, 'no climb', time.time() - t
    lib.options(3., need, int(os.environ.get("SAME", 6)), 6)
    try:
        for i, g in enumerate(((4., 3., 0.), (4., 8., 14.), (2., 1., 2.))):
            r = lib.beam(f.squares, start, ends, low, up, price, label, entry, g, width, jumps=36 + later * 2, limit=190., noise=.3 * (i > 0), seed=11 + i)
            if len(r['gain']):
                j = int(np.argmax(r['gain']))
                return job, len(start), json.dumps([r['line'][j], int(r['gain'][j]), int(np.sum(r['visits'][j]))]), time.time() - t
        return job, len(start), 'none', time.time() - t
    finally: lib.options()


def whole(line, mv, jumps):
    """the new part and the kept part as one tour in minutes; 0 minutes if a move is not legal"""
    moves, last = lib.levels_of(line)
    old = lib.moves_of(mv)
    squares = [q for _, q in moves] + [q for _, q in old[jumps:]]
    waits = [d for d, _ in moves] + [last]
    z, p, out, T = list(lib.LEVEL), 0, [], 0
    # the kept part in levels
    zo, po = list(lib.LEVEL), 0
    levels = []
    for t, q in old:
        g = [i for i in range(64) if zo[i] == zo[po] and i != 63 - po]
        d, same = t // len(g), zo[63 - po] == zo[po]
        for i in g: zo[i] -= d
        if not same: zo[63 - po] += d
        levels.append(d); po = q
    waits += levels[jumps + 1:]
    visits, legal = collections.Counter([0]), True
    for d, q in zip(waits, squares):
        g = [i for i in range(64) if z[i] == z[p] and i != 63 - p]
        same = z[63 - p] == z[p]
        for i in g: z[i] -= d
        if not same: z[63 - p] += d
        visits[q] += 1
        legal &= abs(z[q] - z[p]) == {1: 2, 2: 1, 3: 0}.get(lib.JUMP[p][q], 99) and visits[q] <= 3
        T += d * len(g); out.append(f'({d * len(g)}, {lib.name(q)})'); p = q
    return T if legal and p == 63 else 0, ', '.join(out)


if __name__ == '__main__':
    src, out, threads, width, least, many = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6])
    laters = [int(x) for x in sys.argv[7].split(',')]
    limit = float(sys.argv[8]) if len(sys.argv) > 8 else 1e9
    rows, seen, jobs = [], set(), []
    for l in open(src):
        c = l.rstrip('\n').split('\t')
        if int(c[1]) and int(c[1]) <= many and int(c[0]) >= least: rows.append((int(c[0]), int(c[1]), c[2], c[3], c[4]))
    rows.sort(key=lambda r: (r[1], -r[0]))
    for r in rows:
        try:
            for j in jobs_of(r, laters):
                if j[:6] not in seen: seen.add(j[:6]); jobs.append(j + (width,))
        except Exception as e: print('skipped', r[:2], repr(e))
    jobs.sort(key=lambda j: (j[7], laters.index(j[8]), -j[6]))
    print(len(rows), 'tours,', len(jobs), 'different later parts', flush=True)
    t0, count = time.time(), collections.Counter()
    with ProcessPoolExecutor(threads) as pool, open(out, 'a') as o:
        for w in as_completed([pool.submit(one, j) for j in jobs]):
            j, n, text, s = w.result()
            what = 'FOUND' if text[0] == '[' else text
            count[what] += 1
            print(f'{j[6]} with {j[7]} too many, {j[8]} waits later, {n} climbs: {text[:60]}, {s:.0f} s', file=o, flush=True)
            if what == 'FOUND':
                line, gain, visits = json.loads(text)
                T, tour = whole(line, j[9], j[10])
                count['legal' if T else 'not legal'] += 1
                star = '***' if T > 10382 else 'legal' if T else 'not legal'
                if T > 10382: print(f'*** {T} minutes | {tour}', flush=True)
                print(f'{star} {T} minutes | {tour}', file=o, flush=True)
            done = count['FOUND'] + count['none'] + count['no climb']
            if done % 20 == 0: print(f'{done} of {len(jobs)}, {time.time() - t0:.0f} s, {dict(count)}', flush=True)
            if time.time() - t0 > limit: break
    print('done', dict(count), flush=True)
