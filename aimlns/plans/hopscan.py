"""Every dance with hops over the squares of one board, with so many upper waits: bounds with one common pool of merge lines, then more lines for the promising ones.
   hopscan.py BOARDS.json[,..] "SQUARES LAST" TEXT OUT THREADS WAITS[,WAITS] LASTS BREAKS CUT [SECONDS for the first pool]"""
import sys, os, time, json, pickle, ctypes, collections
from concurrent.futures import ProcessPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import lib, merges
from plan import Family, Plan
CL = None
def climbs():
    """the climbs of data/climbs.txt, or of the files named in CLIMBS (separated by commas)"""
    global CL
    if CL is None: CL = merges.read_climbs(os.environ['CLIMBS'].split(',') if os.environ.get('CLIMBS') else [merges.HOME + '/data/climbs.txt'])
    return CL
def names(squares, lasts, breaks):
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
    name, last, plan, waits, poolfile, cut, rounds = job
    t = time.time()
    try:
        fam = Family.parse(f'{name} {last}')
        p = Plan(plan, fam)
        if not p.ok: return name, last, None, None, 'plan does not fit'
        b = merges.Board(p, climbs())
        b.load_pool(poolfile)
        res = []
        for k in waits:
            v = b.lp(k)[0]
            if v is not None and rounds and v > cut - 60:
                for r in range(rounds):
                    v, prices, x = b.lp(k)
                    if v is None: break
                    n, best = b.beam(prices, 4000, noise=.3 * (r % 2))
                    if b.plans: b.price(prices)
                v = b.lp(k)[0]
            res.append(v)
        return name, last, max((v for v in res if v is not None), default=None), res, f'{time.time() - t:.0f} s'
    except Exception as e: return name, last, None, None, repr(e)
if __name__ == '__main__':
    src, base, text, out, threads, waits, lasts, breaks, cut = sys.argv[1:10]
    threads, waits, breaks, cut = int(threads), [int(x) for x in waits.split(',')], int(breaks), float(cut)
    seconds = float(sys.argv[10]) if len(sys.argv) > 10 else 600
    found = []
    for f in src.split(','):
        for k, b in json.load(open(f))['boards'].items():
            if b['fam'] == base and b['text'] == text: found.append((len(b['plans']), k, b))
    found.sort(key=lambda x: -x[0])
    print(len(found), 'boards like that; plans:', [x[0] for x in found], flush=True)
    plans = [lib.from_text(w) for w in found[0][2]['plans']]
    fam = Family.parse(base)
    good = [w for w in plans if Plan(w, fam).ok]
    t = time.time()
    b = merges.Board(Plan(good[0], fam), climbs())
    good = [w for w in good if b.fits(w)]
    poolfile = out + '.pool'
    if not os.path.exists(poolfile):
        b.begin(good)
        for k in waits + [None]:
            v = b.climb(k, seconds / (len(waits) + 1), show=lambda s: print(s, flush=True))
            print(f'{k} upper waits: {v}, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s', flush=True)
        b.save_pool(poolfile)
    fams = names(fam.squares, lasts.split(','), breaks)
    print(len(fams), 'dances', flush=True)
    rows, done = [], 0
    with ProcessPoolExecutor(threads) as pool, open(out, 'a') as o:
        for r in pool.map(one, [(n, l, good[0], waits, poolfile, cut, 0) for n, l in fams], chunksize=4):
            done += 1
            rows.append(r)
            print(r[0], r[1], r[2] and round(r[2], 1), r[3] and [x and round(x, 1) for x in r[3]], r[4], file=o, flush=True)
            if done % 200 == 0: print(f'{done}, {time.time() - t:.0f} s, best {sorted((x[2] for x in rows if x[2]), reverse=True)[:8]}', flush=True)
        rows = sorted((r for r in rows if r[2]), key=lambda r: -r[2])
        print('first look done:', [(r[0], r[1], round(r[2], 1)) for r in rows[:12]], flush=True)
        print('', file=o)
        again = [(r[0], r[1], good[0], waits, poolfile, cut, 6) for r in rows if r[2] > cut - 60][:400]
        print(len(again), 'dances get lines of their own', flush=True)
        for r in pool.map(one, again):
            print('again', r[0], r[1], r[2] and round(r[2], 1), r[3] and [x and round(x, 1) for x in r[3]], r[4], file=o, flush=True)
    print('done', flush=True)
