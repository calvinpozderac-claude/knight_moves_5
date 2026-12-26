#!/usr/bin/env python3
"""Progress of a vbeam learning run: best finish per beam by start move, for the last beams of every worker."""
import glob, re, sys
from collections import defaultdict
run = sys.argv[1]; last = int(sys.argv[2]) if len(sys.argv) > 2 else 40
g = defaultdict(list); n = 0; rec = 0; new = []
for fn in glob.glob(f'{run}/logs/w*.log'):
    L = open(fn).read().splitlines()
    b = [l for l in L if ' beam ' in l]; n += len(b); b = [l for l in b if ' pt ' not in l]  # pt: edited training boards, not real tours
    new += [l for l in L if 'NEW BEST' in l]
    for l in b[-last:]:
        m = re.search(r'(?:cl |op )?k0 (\d+) starts (\d+).*best (\d+) .*record (\d+)', l)
        if m: g[int(m[1]) // 5 * 5].append(int(m[3])); rec = max(rec, int(m[4]), int(m[3]))
print(f'{run}: {n} beams, record {rec}', *new[-3:])
print('  start  n   mean    p90   max')
for k in sorted(g):
    v = sorted(g[k]); print(f'  {k:3d}-{k+4:<3d}{len(v):3d} {sum(v)/len(v):7.0f} {v[int(.9*(len(v)-1))]:6d} {v[-1]:6d}')
for l in open(f'{run}/logs/train.out').read().splitlines()[-1:]: print(' ', l)
