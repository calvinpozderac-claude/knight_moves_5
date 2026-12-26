#!/usr/bin/env python3
"""Family scheduler for the learned beam (2026-12-24): dedicated runs of build/vbeam + tools/vtrain2.py, one climb family (square from
which h8 is first lowered, number of moves up to there) at a time; the networks carry over from run to run. First every family once,
then the families with the best (tour + recent gain). Records are verified and saved by tools/vb_record.py after every run.
usage: vb_sched.py OUT_DIR NET_RUN MINUTES HOURS FAMILY...      e.g. vb_sched.py runs/fam runs/vb36 9 8 f8-26 f8-24 d8-22
Stop: touch OUT_DIR/STOP (the current run ends within a minute)."""
import glob, os, re, shutil, subprocess, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
out, net, minutes, hours, fams = sys.argv[1], sys.argv[2], float(sys.argv[3]), float(sys.argv[4]), sys.argv[5:]
P = re.compile(r'\((\d+), ([a-h][1-8])\)'); os.makedirs(out, exist_ok=True); t_end = time.time() + hours * 3600
CTL = 'k0a 24\nk0b 110\np0 0\npo 0\npc 0.15\ncl0 1\ncl1 60\ncskew 1.2\nons 48\npm 0.06\npmv 4\npmg 1\npmk 0.3\npma 3\nmulti 0.1\nownpow 2\nbeta 0\nbetaw 1.2\njit 1\nhz 0\n'
best = {f: 0 for f in fams}; gain = {f: 0 for f in fams}; runs = {f: 0 for f in fams}


def log(s):
    s = f'{time.strftime("%m-%d %H:%M:%S")} {s}'; print(s, flush=True); open(f'{out}/log.txt', 'a').write(s + '\n')


def climbs(top, n, seeds, fn):
    c = {}
    for f in ('runs/climbs_all.txt',):
        L = open(f).read().split('\n')
        for i in range(0, len(L) - 1, 2):
            m = P.findall(L[i + 1])
            if len(m) == n and m[-1][1] == top: c[L[i + 1]] = float(L[i].split()[0]) - 5000
    for l in open(seeds):
        if '(' in l: m = P.findall(l)[:n]; c[', '.join(f'({a}, {b})' for a, b in m)] = 0
    with open(fn, 'w') as f:
        for k, a in sorted(c.items(), key=lambda x: -x[1])[:600]: f.write(f'{a:.0f} {n}\n{k}\n')
    return len(c)


k = 0
while time.time() < t_end and not os.path.exists(f'{out}/STOP'):
    f = min(fams, key=lambda x: (runs[x] > 0, -(best[x] + 3 * gain[x] - 15 * runs[x]) if runs[x] else fams.index(x)))
    top, n = f.split('-'); n = int(n); k += 1; R = f'{out}/r{k:03d}_{f}'; os.makedirs(f'{R}/samples', exist_ok=True)
    pools = [x for p in ('runs/vb3[1-9]/pool_*.txt', f'{out}/r*/pool_*.txt', 'runs/scan*/pool_*.txt', 'runs/vb2[48]/pool_*.txt') for x in glob.glob(p)]
    r = subprocess.run(['runs/op2/selfam', top, str(n), '7000', f'{R}/all.txt'] + pools + ['data/tours/rules_9902.txt'], capture_output=True, text=True).stdout
    b0 = int(r.split()[-1]) if r else 0
    L = open(f'{R}/all.txt').read().split('\n'); keep = [(int(L[i]), L[i + 1]) for i in range(0, len(L) - 1, 2)][:3000]
    if not keep: log(f'{f}: no tours yet, skipped'); runs[f] += 1; continue
    with open(f'{R}/seed.txt', 'w') as g: g.writelines(f'{T}\n{l}\n' for T, l in keep if T >= b0 - 350)
    nc = climbs(top, n, f'{R}/seed.txt', f'{R}/climbs.txt'); open(f'{R}/ctl.txt', 'w').write(CTL.replace('cl0 1', f'cl0 {n}').replace('cl1 60', f'cl1 {n}').replace('k0a 24', f'k0a {n + 1}'))
    for x in ('net.pt', 'net.bin', 'teacher.pt'): shutil.copy(f'{net}/{x}', f'{R}/{x}')
    opt = f'--pool {R}/seed.txt --minT {max(7000, b0 - 350)} --perfam 25 --topn 600 --ownpow 2 --cpool {R}/climbs.txt --pc 0.15 --pm 0.06 --cl {n} {n} --W 150 --Wtot 9000 --dmax 12 --k0 {n + 1} 110 --nsmp 300 --noise 20 --multi 0.1 --distc 30 --dancew 0.4'
    subprocess.run(['bash', 'scripts/vb_run.sh', R, '15', opt, f'--warm 0 --wfloor 0.25 --wscale 600 --slr 0.0007 --top {max(9500, b0 + 60)}'], env={**os.environ, 'TRAINER': 'tools/vtrain2.py'}, stdout=subprocess.DEVNULL)
    t0 = time.time()
    while time.time() - t0 < minutes * 60 and not os.path.exists(f'{out}/STOP'): time.sleep(5)
    open(f'{R}/STOP', 'w').close(); time.sleep(28)
    r = subprocess.run(['runs/op2/selfam', top, str(n), '7000', f'{R}/end.txt'] + glob.glob(f'{R}/pool_*.txt') + [f'{R}/all.txt'], capture_output=True, text=True).stdout
    b1 = int(r.split()[-1]) if r else 0; best[f] = max(b0, b1); gain[f] = b1 - b0 if runs[f] == 0 else 0.5 * gain[f] + 0.5 * (b1 - b0); runs[f] += 1
    if os.path.exists(f'{R}/net.pt') and os.path.exists(f'{R}/teacher.pt'): net = R
    rec = subprocess.run(['.venv/bin/python', 'tools/vb_record.py', R], capture_output=True, text=True).stdout.strip().split('\n')[-1]
    log(f'{f} run {runs[f]}: {b0} -> {b1} ({nc} climbs) | {rec}')
log('done')
