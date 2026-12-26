#!/usr/bin/env python3
"""Polish the best distinct tours of a vbeam run with LNS (build/rulelns_fb, rule gt) and append the results to the run's pool.
usage: lns_feed.py RUN N SEC [T0]   (N processes of SEC seconds, started in the governed slice)"""
import glob, os, random, re, subprocess, sys
run, n, sec = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]); t0 = sys.argv[4] if len(sys.argv) > 4 else '60'
P = re.compile(r'\((\d+), ([a-h][1-8])\)'); best = {}
for fn in glob.glob(f'{run}/pool_*.txt'):
    for l in open(fn):
        if l.count('(') > 100: m = P.findall(l); best[', '.join(f'({a}, {b})' for a, b in m)] = sum(int(a) for a, b in m)
v = sorted(((T, k) for k, T in best.items()), reverse=True); seen = set(); pick = []
for T, k in v:
    key = ' '.join(b for a, b in P.findall(k)[:70])
    if key in seen: continue
    seen.add(key); pick.append((T, k))
    if len(pick) >= n: break
d = f'{run}/lns'; os.makedirs(d, exist_ok=True); r = random.randrange(10 ** 6); cmds = []
for i, (T, k) in enumerate(pick):
    b = f'{d}/{r}_{i}'; open(b + '.txt', 'w').write(f'{T}\n{k}\n')
    cmds.append(f'build/rulelns_fb --rule gt --tours {b}.txt --start {b}.txt --xover 0 --budget 400000 --dmax 8 --pdmax 4 --rmax 8 --wide 8 --skel 0.5 --reroute 0.05 --t0 {t0} --free 4 --fsp 1 --seed {random.randrange(1 << 30)} --time {sec} --focus 20 190 0 --out {b}.best > {b}.log 2>&1 &')
subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', '-c', ' '.join(cmds) + ' wait'])
out = []
for i, (T, k) in enumerate(pick):
    try: L = [l.strip() for l in open(f'{d}/{r}_{i}.best') if '(' in l]
    except OSError: L = []
    T2 = sum(int(a) for a, b in P.findall(L[0])) if L else T; out.append(f'{T}->{T2}')
    if L and T2 > T:
        with open(f'{run}/pool_lns.txt', 'a') as f: f.write(f'{T2}\n{L[0]}\n')
print('LNS', *out)
