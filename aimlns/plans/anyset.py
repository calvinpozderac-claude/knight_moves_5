"""The combined program (anyhop.py) for boards of any set of dance squares, with hops and with exchanges on any dance square: bounds for every number of upper waits, then trees.

   anyset.py LINES.tsv OUT THREADS CUT MOST_BOARDS BREAKS KIND [SECONDS_PER_TREE 0] [ONLY_SQUARES]
LINES.tsv: value, dance squares, last square, moves up to the board; best lines first count. Lines with the same dance squares and the same groups of points on the board make
one job. KIND: f8 (ends on f8) or via (f6 and e7, over g8) or both"""
import sys, os, json, time, collections, re
from concurrent.futures import ProcessPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import lib, merges
from plan import Family, Plan, waits_of
from anyhop import AnyHop, families
from hopscan import climbs


def one(job):
    squares, lasts, text, rows, cut, breaks, seconds, seed = job
    t = time.time()
    try:
        fam = next(f for f in (parse(f'{squares} {l}') for l in lasts) if f)
        plans = []
        for m in rows:
            w = waits_of(lib.moves_of(m), fam.H)
            p = Plan(w, fam)
            if p.ok: plans.append((w, p))
        if not plans: return job[:3], None, 'no plan', []
        key = merges.key_of(plans[0][1])
        plans = [(w, p) for w, p in plans if merges.key_of(p) == key]
        fams = families(int(squares, 16), [l for l in lasts if parse(f'{squares} {l}')], breaks)
        ms = [m for m in fam.H]
        os.environ.pop('EXCHANGES', None)
        b = AnyHop(plans[0][1], climbs(), fams, 80., ms, seed)
        if not b.begin([w for w, _ in plans], 9000): return job[:3], None, 'no lines', []
        res, tours, up = {}, [], plans[0][1].up
        for k in (up + 20, up + 21, up + 22): res[k] = b.climb(k, 90, 8000)
        said = f'{len(b.zs)} combinations over {len({x[0][0] for x in b.zs.values()})} patterns, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s'
        if seconds:
            for v, k in sorted(((v, k) for k, v in res.items() if v and v >= cut), reverse=True):
                s = b.tree(k, cut, v, seconds, lambda *r: tours.append(r))
                said += f' | tree {k}: {s}, {b.nodes} nodes, {time.time() - t:.0f} s'
        return job[:3], res, said, tours
    except Exception as e: return job[:3], None, repr(e), []


def parse(s):
    try: return Family.parse(s)
    except ValueError: return None


if __name__ == '__main__':
    src, out, threads, cut, most, breaks, kind = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6]), sys.argv[7]
    seconds = float(sys.argv[8]) if len(sys.argv) > 8 else 0.
    only = sys.argv[9].split(',') if len(sys.argv) > 9 else None
    groups = {}
    for l in sorted(open(src), key=lambda l: -float(l.split('\t')[0])):
        c = l.rstrip('\n').split('\t')
        if len(c) != 4: continue
        sq = re.split(r'[/+*#]', c[1])[0]
        if only and sq not in only: continue
        fam = parse(f'{sq} {c[2]}') or parse(f'{sq} f8')
        if not fam: continue
        try: p = Plan(waits_of(lib.moves_of(c[3]), fam.H), fam)
        except Exception: continue
        if not p.ok: continue
        k = sq, merges.classes(p), p.up, p.low, tuple(p.label[q] for q in range(64) if q not in p.H), tuple(sorted(p.used.items()))
        g = groups.setdefault(k, [float(c[0]), []])
        if len(g[1]) < 40: g[1].append(c[3])
    order = sorted(groups.items(), key=lambda x: -x[1][0])[:most]
    print(len(groups), 'boards,', len(order), 'taken', flush=True)
    jobs = []
    for k, (v, rows) in order:
        for lasts in ((['f8'], ['f6', 'e7']) if kind == 'both' else (['f8'],) if kind == 'f8' else (['f6', 'e7'],)):
            if any(parse(f'{k[0]} {l}') for l in lasts): jobs.append((k[0], lasts, f'{k[1]} {k[2]}/{k[3]} (line of {v:.0f})', rows, cut, breaks, seconds, 1))
    with ProcessPoolExecutor(threads) as pool, open(out, 'a') as o:
        for (sq, lasts, text), res, said, tours in pool.map(one, jobs):
            print(time.strftime('%H:%M:%S'), sq, ','.join(lasts), text, res and {k: v and round(v, 1) for k, v in res.items()}, '|', said, file=o, flush=True)
            for r in tours: print('***', r[0], 'minutes |', r[1], file=o, flush=True)
    print('done', flush=True)
