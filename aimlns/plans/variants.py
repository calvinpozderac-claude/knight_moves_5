"""Starting boards for plans/merges.py whose dance has hops or ends over g8. Start it from the aimlns folder:

    python3 plans/variants.py ../runs/plans/m1/boards.json ../runs/plans/h2 16 40 f6,e7      # then plans/merges.py --out ../runs/plans/h2 --start EMPTY.json --best MINUTES

It takes the boards with the most waits to spare from earlier runs of merges.py (boards.json) and writes DIR/boards.json with each of them for other dances over the same
squares: with the FLIPS best patterns of flipped squares that build/boards2 has found (0: none, only other last squares) and the last squares given: f8, or f6 and e7,
which end the tour over g8. `--best`: only longer tours are looked for. EMPTY.json is {"plans": []}."""
import sys, os, json, glob, collections, re
sys.path.insert(0, os.path.join(os.getcwd(), 'plans'))
from types import SimpleNamespace
import merges, lib
from plan import Family
src, out, nb, nf = sys.argv[1].split(','), sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
lasts = (sys.argv[5] if len(sys.argv) > 5 else 'f6,e7').split(',')
R = os.path.join(os.getcwd(), "..") + "/"
best = {}
for f in glob.glob(R + 'runs/cb/hop[1234]/archive.tsv') + [R + 'runs/hops/known_boards.tsv']:
    for l in open(f):
        c = l.rstrip('\n').split('\t')
        if len(c) != 4 or l[0] == '#' or not re.search(r'[/+]', c[1]) or c[2] not in ('f8', 'f6', 'e7'): continue
        v = float(c[0]) + (0 if c[2] == 'f8' else 60)
        if v < 10434 and v > best.get(c[1], 0): best[c[1]] = v
flips = collections.defaultdict(list)
for name, v in sorted(best.items(), key=lambda x: -x[1]): flips[re.split(r'[/+]', name)[0]].append(name)
B = {}
for f in src:
    for k, b in json.load(open(f))['boards'].items():
        if not b['known'] or not b['known'].get('waits'): continue
        # the same points in the same groups: one entry for all dances over the same squares
        key = b['fam'].split()[0].split('+')[0].split('/')[0], b['text'], json.dumps(b['plans'][0])
        spare = b['known']['waits'] - (b['up'] - 1 + 21)
        if key not in B or spare > B[key][0]: B[key] = spare, b
rank = sorted(B.items(), key=lambda x: -x[1][0])
run = merges.Run(SimpleNamespace(out=out, seed=1, climbs=None, best=10382, start=[], tours=None, lines=None, from_minutes=0, levels=[-21, -22]))
count, seen, jobs = collections.Counter(), set(), 0
for i, ((sq, text, _), (spare, b)) in enumerate(rank):
    if (sq, text) in seen or count[sq] >= (nb if sq == '3f3f3f0f0f030300' else max(2, nb // 4)): continue
    seen.add((sq, text)); count[sq] += 1
    for j, name in enumerate((flips[sq][:nf if sq == '3f3f3f0f0f030300' else max(4, nf // 5)]) if nf else [sq]):
        for last in lasts:
            try: fam = Family.parse(f'{name} {last}')
            except ValueError: continue
            before = set(run.boards)
            for p in b['plans'][:120]: run.add(lib.from_text(p), fam)
            for new in set(run.boards) - before: run.boards[new]['score'] = 9e4 - 40 * i - 100 * j; jobs += 1
print(dict(count), jobs, 'jobs')
run.save()
