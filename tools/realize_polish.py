#!/usr/bin/env python3
"""Turn merged prefixes (from build/goexp or build/pbeam) into polished full tours.

For each prefix: build/plns REALIZE (beam over the dance ranked by T + pot3) -> full tour; then build/dlns2 plain LNS
from it for --lns-time seconds. Strict tours only are reported (no free waits). Results: <out>/results.tsv and the
tours in <out>/.

  .venv/bin/python tools/realize_polish.py --prefixes runs/ge1/s*.txt --top 40 --workers 20 --out runs/ge1/pol
"""
import argparse, glob, os, re, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from famsearch import free_waits  # noqa: E402


def read_prefixes(files):
    out = []
    for f in files:
        lines = [l.strip() for l in open(f) if l.strip()]
        i = 0
        while i + 1 < len(lines):
            head, tour = lines[i], lines[i + 1]
            if '(' in tour and '(' not in head:
                v = float(head.split()[0])
                out.append((v, tour, f))
                i += 2
            else:
                i += 1
    return out


def run(job):
    k, v, tour, a = job
    d = a.out
    pre = os.path.join(d, f'p{k:04d}.txt')
    open(pre, 'w').write(f'{int(v)}\n{tour}\n')
    full = os.path.join(d, f'r{k:04d}.txt')
    env = dict(os.environ, REALIZE=str(a.width), RNOISE=str(a.noise))
    if a.zw:
        env['RZW'] = '1'
    r = subprocess.run(['nice', '-n', '5', os.path.join(ROOT, 'build', 'plns'), '--prefix', '--minalive', str(a.minalive),
                        '--tours', pre, '--xover', '0', '--time', '1', '--out', full], env=env, capture_output=True, text=True)
    m = re.findall(r'finish (-?\d+) check (-?\d+)', r.stdout)
    real = max((int(c) for _, c in m), default=-1)
    if real <= 0 or not os.path.exists(full):
        return (k, v, real, -1, '')
    lns = os.path.join(d, f'l{k:04d}.txt')
    subprocess.run(['nice', '-n', '5', os.path.join(ROOT, 'build', 'dlns2'), '--tours', full, '--xover', '0', '--seed', str(k + 1),
                    '--t0', '40', '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8', '--skel', '0.5',
                    '--reroute', '0.05', '--free', '0', '--time', str(a.lns_time), '--out', lns], capture_output=True, text=True)
    best, bline = real, open(full).read().splitlines()[1]
    for f in [lns, lns + '.elite']:
        if not os.path.exists(f):
            continue
        L = [l.strip() for l in open(f) if l.strip()]
        for i in range(0, len(L) - 1, 2):
            if '(' in L[i + 1] and not free_waits(L[i + 1]):
                T = int(L[i])
                if T > best:
                    best, bline = T, L[i + 1]
    open(os.path.join(d, f'best{k:04d}.txt'), 'w').write(f'{best}\n{bline}\n')
    return (k, v, real, best, bline)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--prefixes', nargs='+', required=True)
    p.add_argument('--top', type=int, default=40)
    p.add_argument('--workers', type=int, default=20)
    p.add_argument('--out', required=True)
    p.add_argument('--width', type=int, default=3000)
    p.add_argument('--noise', type=float, default=100)
    p.add_argument('--zw', action='store_true')
    p.add_argument('--minalive', type=int, default=56)
    p.add_argument('--lns-time', type=float, default=300)
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    files = sorted({f for g in a.prefixes for f in glob.glob(g)})
    pre = read_prefixes(files)
    pre.sort(key=lambda x: -x[0])
    seen, jobs = set(), []
    for v, tour, f in pre:
        key = tour
        if key in seen:
            continue
        seen.add(key)
        jobs.append((len(jobs), v, tour, a))
        if len(jobs) >= a.top:
            break
    print(f'{len(pre)} prefixes from {len(files)} files; running {len(jobs)}', flush=True)
    t0 = time.time()
    res = []
    with ThreadPoolExecutor(a.workers) as ex:
        for k, v, real, best, line in ex.map(run, jobs):
            res.append((k, v, real, best))
            print(f'[{time.time() - t0:.0f}s] #{k} pot {v:.0f} realized {real} polished {best}', flush=True)
    with open(os.path.join(a.out, 'results.tsv'), 'w') as f:
        for r in sorted(res, key=lambda r: -r[3]):
            f.write('\t'.join(map(str, r)) + '\n')
    print('best polished:', max((r[3] for r in res), default=-1))


if __name__ == '__main__':
    main()
