#!/usr/bin/env python3
"""One plan of waits (a line up to a board) with every dance over its squares: all patterns of flipped squares with up to so many hops, and several last squares.

    python3 plans/scan.py LINES.tsv OUT.txt --best 10382 --lasts f6,e7,f8 --breaks 2 --threads 8        (from the aimlns folder)

LINES.tsv: value, dance squares, last square, moves up to the board. Or --boards FILE N K: the first K plans of the N boards of a boards.json (merges.py) with the most
waits to spare. OUT gets every tour longer than --best, and a line for every dance with its bound."""
import argparse, ctypes, os, sys, time
from concurrent.futures import ProcessPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def names(squares, lasts, breaks):
    import lib
    lib._L.family_name.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
    out = []
    for last in lasts:
        out.append((f'{squares:x}', last))
        for k in range(1, breaks + 1):
            first = lib._L.family_count()
            lib.add_breaks(squares, lib.square(last), k)
            for i in range(first, lib._L.family_count()):
                b = ctypes.create_string_buffer(80)
                lib._L.family_name(i, b, 80)
                out.append((b.value.decode(), last))
    return out


def one(job):
    import lib, plan
    row, fam, last, cut, seconds = job
    try:
        f = plan.Family.parse(f'{fam} {last}')
        p = plan.Plan(plan.waits_of(lib.moves_of(row), f.H) if type(row) is str else lib.from_text(row), f)
        if not p.ok or p.model() is None: return fam, last, None, None, 'no'
        b = p.bound()
        if b is None or b < cut or not seconds: return fam, last, b, None, 'bound'
        status, best, found = p.best(cut, seconds)
        if found:
            real, tour = p.play(found)
            return fam, last, b, real, tour
        return fam, last, b, None, status
    except Exception as e: return fam, last, None, None, repr(e)


if __name__ == '__main__':
    A = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    A.add_argument('lines'); A.add_argument('out')
    A.add_argument('--best', type=int, required=True); A.add_argument('--lasts', default='f6,e7'); A.add_argument('--breaks', type=int, default=2)
    A.add_argument('--threads', type=int, default=8); A.add_argument('--seconds', type=float, default=60); A.add_argument('--rows', type=int, default=1)
    A.add_argument('--boards', nargs=3); A.add_argument('--bound-only', action='store_true', help='only bounds, no tours')
    a = A.parse_args()
    if a.boards:
        import json
        B, seen, rows = json.load(open(a.boards[0]))['boards'], set(), []
        for b in sorted((b for b in B.values() if b['known'] and b['known'].get('waits')), key=lambda b: b['up'] - b['known']['waits']):
            k = b['fam'].split()[0].split('+')[0].split('/')[0], b['text']
            if k in seen or len(seen) >= int(a.boards[1]): continue
            seen.add(k)
            rows += [(0, k[0], '', w) for w in b['plans'][1:1 + int(a.boards[2])]]      # the first one is where the board came from, then the best ones
        print(len(rows), 'plans of', sorted(seen), flush=True)
    else: rows = [l.rstrip('\n').split('\t') for l in open(a.lines) if l[:1].isdigit()][:a.rows]
    t0, best, done, count = time.time(), a.best, 0, {}
    with ProcessPoolExecutor(a.threads) as pool, open(a.out, 'a') as o:
        fams = {}
        jobs = []
        for r in rows:
            if r[1] not in fams: fams[r[1]] = pool.submit(names, int(r[1].split('/')[0].split('+')[0], 16), a.lasts.split(','), a.breaks).result()
            jobs += [(r[3], f, l, a.best + 1, 0 if a.bound_only else a.seconds) for f, l in fams[r[1]]]
        print(len(jobs), 'dances', flush=True)
        for fam, last, b, real, text in pool.map(one, jobs):
            done += 1
            what = text if real is None else 'tour'
            count[what] = count.get(what, 0) + 1
            print(fam, last, f'{b:.1f}' if b else b, real or what, file=o, flush=True)
            if real and real > best:
                best = real
                print(f'*** {real} minutes with {fam} {last}, {(time.time() - t0) / 60:.1f} min', flush=True)
                with open(a.out + '.best.txt', 'w') as g: g.write(f'# {real} minutes, found by plans/scan.py, dance {fam} {last}\n{text}\n')
            if done % 200 == 0: print(f'{done} of {len(jobs)}, {(time.time() - t0) / 60:.1f} min, {count}', flush=True)
    print('done', count, 'best', best)
