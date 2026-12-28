"""A pool of gathering lines for one board, for anyhop.py and anypiece.py. Start it from the aimlns folder:

    python3 plans/makepool.py BOARDS.json[,..] "SQUARES LAST" "PATTERN UP/LOW" OUT.pool WAITS[,WAITS] [SECONDS 600] [WIDTH 250000]

Column generation for every number of upper waits, first with the usual beams, then with beams of WIDTH positions until they bring nothing new"""
import sys, os, json, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lib, merges
from plan import Family, Plan
from hopscan import climbs

src, base, text, out, waits = sys.argv[1:6]
seconds, width = float(sys.argv[6]) if len(sys.argv) > 6 else 600., int(sys.argv[7]) if len(sys.argv) > 7 else 250000
fam, t = Family.parse(base), time.time()
found = sorted(((len(b['plans']), b) for f in src.split(',') for b in json.load(open(f))['boards'].values() if b['fam'].split()[0] == base.split()[0] and b['text'] == text), key=lambda x: -x[0])
good = [w for w in map(lib.from_text, found[0][1]['plans']) if Plan(w, fam).ok]
b = merges.Board(Plan(good[0], fam), climbs())
b.begin([w for w in good if b.fits(w)])
for k in [int(x) for x in waits.split(',')]:
    v = b.climb(k, seconds, 12000)
    print(f'{k} upper waits: {v:.2f}, {len(b.pool["gain"])} lines, {time.time() - t:.0f} s', flush=True)
    still = 0
    for i in range(24):
        _, prices, _ = b.lp(k)
        n, best = b.beam(prices, width, most=500, noise=.3 * (i % 2))
        still = 0 if best < -.5 else still + 1
        if best < -.5: v = b.climb(k, 60, 12000)
        print(f'  beam of {width}: {n} new lines, best {best:.2f}; {b.lp(k)[0]:.2f}, {time.time() - t:.0f} s', flush=True)
        if still >= 5: break
    if len(b.pool['gain']) > 6000: b.drop(b.lp(k)[1], 4000)
b.save_pool(out)
print(f'{len(b.pool["gain"])} lines saved', flush=True)
