#!/usr/bin/env python3
"""Cross-dance prefix search: for each start tour, run plns --prefix with MANY dance templates at once
(the start's own dance plus the best dances of the top families), so the climb/merge of one family is scored against
every family's dance. Generalises the 9,390 find (a 9,283 tour's rebuilt prefix joined to the 9,330 dance).

Usage: xdance.py OUT_DIR --starts F... --templates F... [--slots 12] [--time 1200] [--reps 1]
Each start runs --reps times with different seeds; jobs run best start first.
"""
import argparse, glob, os, re, shutil, subprocess, time

ROOT = '/home/calvinpozderac/code/knight_moves_5'


def record_minutes():
    return max(int(re.search(r'record_(\d+)\.txt$', f).group(1)) for f in glob.glob(f'{ROOT}/data/tours/record_*.txt'))


def score_of(f):
    try:
        return int(open(f).readline().strip())
    except Exception:
        return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--starts', nargs='+', required=True)
    ap.add_argument('--templates', nargs='+', required=True)
    ap.add_argument('--slots', type=int, default=12)
    ap.add_argument('--time', type=int, default=1200)
    ap.add_argument('--reps', type=int, default=1)
    ap.add_argument('--seed0', type=int, default=5000)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    logf = open(f'{a.out}/xdance.log', 'a')

    def say(m):
        line = f'[{time.strftime("%m-%d %H:%M:%S")}] {m}'
        print(line, flush=True); logf.write(line + '\n'); logf.flush()

    starts = sorted(set(os.path.abspath(s) for s in a.starts), key=score_of, reverse=True)
    tpls = list(dict.fromkeys(os.path.abspath(t) for t in a.templates))
    jobs = [(s, r) for r in range(a.reps) for s in starts]
    say(f'{len(starts)} starts x {a.reps} reps, {len(tpls)} templates, slots {a.slots}')
    running, seed = [], a.seed0
    while jobs or running:
        for p, tag, s in list(running):
            if p.poll() is None: continue
            running.remove((p, tag, s))
            txt = open(f'{a.out}/{tag}.log').read()
            best = max([int(x) for x in re.findall(r' best (\d+)', txt)] or [0])
            say(f'done {tag}: best {best}')
            full = f'{a.out}/{tag}.txt.full.txt'
            if best > record_minutes() and os.path.exists(full):
                dst = f'{a.out}/NEW_RECORD_{best}.txt'
                shutil.copy(full, dst)
                code = ('import sys; sys.path.insert(0, "tools"); from check_tour import check; import famsearch; '
                        f't = open("{dst}").read().splitlines()[1]; check(t); print("free_waits", famsearch.free_waits(t))')
                chk = subprocess.run([f'{ROOT}/.venv/bin/python', '-c', code], capture_output=True, text=True, cwd=ROOT)
                say(f'NEW RECORD candidate {best} -> {dst}; check: {(chk.stdout + chk.stderr).strip()[-300:]}')
        while jobs and len(running) < a.slots:
            s, r = jobs.pop(0); seed += 1
            tag = f'x{seed}_{os.path.basename(s)[:-4]}'
            cmd = [f'{ROOT}/build/plns', '--prefix', '--minalive', '60', '--template', s, '-1']
            for t in tpls:
                if t != s: cmd += ['--template', t, '-1']
            cmd += ['--tours', s, '--xover', '0', '--seed', str(seed), '--t0', '40', '--budget', '400000',
                    '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8', '--skel', '0.5', '--reroute', '0.05',
                    '--free', '0', '--time', str(a.time), '--out', f'{a.out}/{tag}.txt']
            p = subprocess.Popen(cmd, stdout=open(f'{a.out}/{tag}.log', 'w'), stderr=subprocess.STDOUT)
            running.append((p, tag, s)); say(f'start {tag}')
        time.sleep(15)
    say('all done')


if __name__ == '__main__':
    main()
