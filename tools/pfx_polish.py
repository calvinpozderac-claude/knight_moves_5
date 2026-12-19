#!/usr/bin/env python3
"""Watch a famsearch run's tours/ dir and polish each new near-record tour with plns
(prefix LNS + exact template-dance oracle: its own dance, plus the record's dance).

Usage: pfx_polish.py RUN_DIR OUT_DIR [--slots 6] [--min 9250] [--time 900]
Only tours that appear after startup are queued (fam3's tours were polished by pfx1-5).
"""
import argparse, glob, os, re, shutil, subprocess, sys, time

ROOT = '/home/calvinpozderac/code/knight_moves_5'


def score(p):
    m = re.match(r'(\d+)_', os.path.basename(p))
    return int(m.group(1)) if m else 0


def record_file():
    return f'{ROOT}/data/tours/record_{record_minutes()}.txt'


def record_minutes():
    best = 0
    for f in glob.glob(f'{ROOT}/data/tours/record_*.txt'):
        m = re.search(r'record_(\d+)\.txt$', f)
        if m: best = max(best, int(m.group(1)))
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('run'); ap.add_argument('out')
    ap.add_argument('--slots', type=int, default=6)
    ap.add_argument('--min', type=int, default=9250)
    ap.add_argument('--time', type=int, default=900)
    ap.add_argument('--templates', nargs='*', default=[], help='extra dance templates (cross-dance oracle)')
    ap.add_argument('--backlog', action='store_true', help='also polish existing tours >= --min (after new ones)')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    donef = f'{a.out}/done.txt'
    done = set(open(donef).read().split()) if os.path.exists(donef) else set()
    seen = set(glob.glob(f'{a.run}/tours/*.txt'))
    backlog = sorted((f for f in seen if score(f) >= a.min and os.path.basename(f) not in done), key=score) if a.backlog else []
    queue, running = [], []
    seed = 100 + len(done) + 1000 * (len(glob.glob(f'{a.out}/*.log')) > 0)
    log = open(f'{a.out}/polish.log', 'a')

    def say(m):
        line = f'[{time.strftime("%m-%d %H:%M:%S")}] {m}'
        print(line, flush=True); log.write(line + '\n'); log.flush()

    say(f'watching {a.run}/tours ({len(seen)} existing, backlog {len(backlog)}, done {len(done)}), slots {a.slots}, min {a.min}')
    while True:
        for f in glob.glob(f'{a.run}/tours/*.txt'):
            if f in seen: continue
            seen.add(f)
            if score(f) >= a.min and os.path.basename(f) not in done:
                queue.append(f); say(f'queued {os.path.basename(f)}')
        queue.sort(key=score, reverse=True)
        # reap
        for p, tag, f in list(running):
            if p.poll() is None: continue
            running.remove((p, tag, f))
            full = f'{a.out}/{tag}.txt.full.txt'
            best = 0
            try:
                best = max(int(x) for x in re.findall(r' best (\d+)', open(f'{a.out}/{tag}.log').read()))
            except Exception:
                pass
            say(f'done {tag} ({os.path.basename(f)}): best {best}')
            open(donef, 'a').write(os.path.basename(f) + '\n')
            rec = record_minutes()
            if best > rec and os.path.exists(full):
                dst = f'{a.out}/NEW_RECORD_{best}.txt'
                shutil.copy(full, dst)
                code = ('import sys; sys.path.insert(0, "tools"); from check_tour import check; import famsearch; '
                        f't = open("{dst}").read().splitlines()[1]; check(t); print("free_waits", famsearch.free_waits(t))')
                chk = subprocess.run([f'{ROOT}/.venv/bin/python', '-c', code], capture_output=True, text=True, cwd=ROOT)
                say(f'NEW RECORD candidate {best} -> {dst}; check: {(chk.stdout + chk.stderr).strip()[-300:]}')
        # launch
        while (queue or backlog) and len(running) < a.slots:
            f = queue.pop(0) if queue else backlog.pop(); seed += 1
            tag = f'p{seed}_{os.path.basename(f)[:-4]}'
            cmd = [f'{ROOT}/build/plns', '--prefix', '--minalive', '60', '--template', f, '-1',
                   '--template', record_file(), '-1']
            for t in a.templates:
                if os.path.abspath(t) not in (os.path.abspath(f), os.path.abspath(record_file())): cmd += ['--template', t, '-1']
            cmd += ['--tours', f, '--xover', '0', '--seed', str(seed), '--t0', '40',
                   '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8',
                   '--skel', '0.5', '--reroute', '0.05', '--free', '0', '--time', str(a.time),
                   '--out', f'{a.out}/{tag}.txt']
            p = subprocess.Popen(cmd, stdout=open(f'{a.out}/{tag}.log', 'w'), stderr=subprocess.STDOUT)
            running.append((p, tag, f)); say(f'start {tag}')
        time.sleep(20)


if __name__ == '__main__':
    main()
