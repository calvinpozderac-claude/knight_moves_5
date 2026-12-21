#!/usr/bin/env python3
"""Restart portfolio for rule-valid Knight Moves 5 tours (2026-12-20).

Every search here made its progress right after a fresh start (a new tree, a new prior, a new idea) and then
plateaued. So instead of one long run, this runs short fresh EPISODES in parallel lanes, each with a configuration drawn
from a list of distinct ideas, each seeded with the current FRONTIER (every distinct rule tour within a few minutes of
the record from all runs, plus the rule1 family bests for diversity). A record found by any episode is verified,
saved and enters the frontier of every later episode. With --maxsink, an episode's best tours get the free-sink
maximizer (tools/maxsink.py) when it ends.

Episodes are build/snrpa (--rules) runs; the "awr" ones also start a fresh tools/nrpa_awr.py ensemble on the GPU.
All lanes run as scopes in one systemd slice whose CPUQuota scripts/thermal_gov.py holds at a Tctl target.

  bash scripts/portfolio_run.sh runs/portfolio1 14 84     (or: tools/portfolio.py --run DIR --lanes 2 --threads 16)
"""
import argparse
import glob
import json
import os
import random
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rule_check import tours_in  # noqa: E402

PAIR = re.compile(r'\((\d+), ([a-h][1-8])\)')
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# the ideas: each episode draws one (weights favour what found records: hybrid priors with the oracle window)
IDEAS = [
    # name, weight, snrpa args, use a fresh AWR ensemble[, seeds: frontier (default) | families | diverse]
    # 19:45: six frontier episodes all converged onto the 9,499 plateau -> ideas that leave it:
    #   families: only the rule1 family bests (their own dances) as seeds, no frontier, no rules tours
    #   diverse: only frontier tours whose last 60 moves differ from the record's (other dances near the record)
    # 01:15 Dec 21: 22 snrpa episodes, none above 9,499; different endings top out at 9,436. The record's dance came from the
    # rule-aware AZ tree (azr1, cycle 2, 37 min in) -> a FRESH azr tree episode (src/mz3 + nnastar/azrule, azr3's last net,
    # imports = this episode's seeds + rules tours, 25-min tree phases + 10-min deep-search pushes, 100 min)
    ('azr-tree',       3, '', 'azr', 'frontier', 100),
    ('fam-awr',        3, '--policy hybrid --anchor-min 10 --anchor-max 120 --dvis 1 --gbest-p 0.3', True, 'families'),
    ('fam-table',      1, '--policy table --anchor-min 10 --anchor-max 120 --tau 1.5 --stab 2 --gbest-p 0.3', False, 'families'),
    ('diverse-dance',  3, '--policy hybrid --anchor-min 20 --anchor-max 140 --dvis 0.5 --gbest-p 0.3', True, 'diverse'),
    ('awr-climb',      2, '--policy hybrid --anchor-min 5 --anchor-max 50 --dvis 1 --gbest-p 0.4', True),
    ('awr-wide',       1, '--policy hybrid --anchor-min 15 --anchor-max 110 --dvis 0.5 --gbest-p 0.5', True),
    ('awr-dance',      2, '--policy hybrid --anchor-min 85 --anchor-max 160 --gbest-p 0.3', True),
    ('awr-deep-dvis2', 1, '--policy hybrid --anchor-min 5 --anchor-max 40 --dvis 2 --dvis-until 95 --gbest-p 0.6', True),
    ('awr-diverse',    2, '--policy hybrid --anchor-min 10 --anchor-max 90 --dvis 1 --gbest-p 0.1', True),
    ('table-hot',      1, '--policy table --anchor-min 5 --anchor-max 80 --tau 1.5 --stab 2 --dvis 1 --gbest-p 0.4', False),
    ('table-deep',     1, '--policy table --anchor-min 20 --anchor-max 120 --level 4 --iters 50 --gbest-p 0.4', False),
    ('nn-carry',       1, '--policy nn --carry --nn-hidden 32 --anchor-min 10 --anchor-max 90 --dvis 0.5 --gbest-p 0.4', False),
    ('awr-free6',      1, '--policy hybrid --anchor-min 10 --anchor-max 100 --free-k 6 --dvis 1 --gbest-p 0.4', True),
    ('awr-win50',      1, '--policy hybrid --anchor-min 10 --anchor-max 100 --tm-window 50 --max-tries 16 --dvis 1 --gbest-p 0.4', True),
]


def log(run, msg):
    line = f'{time.strftime("%m-%d %H:%M:%S")} {msg}'
    print(line, flush=True)
    with open(f'{run}/portfolio.log', 'a') as f:
        f.write(line + '\n')


def canon(line):
    ps = PAIR.findall(line)
    if len(ps) < 2 or ps[-1][1] != 'h8':
        return None, 0
    return ', '.join(f'({w}, {s})' for w, s in ps), sum(int(w) for w, _ in ps)


def scan(files, floor):
    out = {}
    for fn in files:
        try:
            for line in open(fn):
                k, T = canon(line)
                if k and T >= floor:
                    out[k] = T
        except OSError:
            pass
    return out


def record_now():
    best = 0
    for fn in glob.glob(f'{ROOT}/data/tours/rules_*.txt'):
        m = re.search(r'rules_(\d+)\.txt$', fn)
        if m:
            best = max(best, int(m.group(1)))
    return best


def free_sinks(text):
    from rule_check import init_alt, do_wait, sqi
    mv = tours_in(text)[0]
    alt = init_alt(); pos = 0; out = []
    for n, (w, s) in enumerate(mv, 1):
        q = sqi(s)
        if w > 0:
            lvl = alt[q] == alt[pos] and q != 63 - pos
            k = do_wait(alt, pos, w)
            if lvl:
                out.append((n, int(w / k)))
        pos = q
    return out


def verify(text):
    """(T, ok) by tools/rule_check.py's exact check (gt and ceil)"""
    r = subprocess.run([f'{ROOT}/.venv/bin/python', f'{ROOT}/tools/rule_check.py', '-v', '/dev/stdin'], input=text,
                       capture_output=True, text=True)
    m = re.search(r'T=(\d+) .*gt=(\w+) ceil=(\w+)', r.stdout)
    return (int(m.group(1)), m.group(2) == 'OK' and m.group(3) == 'OK') if m else (0, False)


def save_record(run, key, T, how):
    fs = free_sinks(key)
    fn = f'{ROOT}/data/tours/rules_{T}.txt'
    if os.path.exists(fn):
        return fn
    with open(fn, 'w') as f:
        f.write(f'# {T:,}: valid under BOTH user rules of 2026-12-14 (gt and ceil). Free sinks at moves '
                f'{", ".join(str(n) for n, _ in fs)} ({", ".join(str(u) for _, u in fs)} units), each pinned by a later move.\n')
        f.write(f'# Found {time.strftime("%Y-%m-%d %H:%M")} by the restart portfolio (tools/portfolio.py, {run}): {how}.\n')
        f.write(key + '\n')
    with open(f'{run}/RECORDS.txt', 'a') as f:
        f.write(f'{time.strftime("%m-%d %H:%M:%S")} {T} {how} -> {fn}\n')
    return fn


def kick(run, to):
    """drop the slice's CPU quota to the governor's minimum (it ramps up again): every episode start and end spiked Tctl
    to 90-95 C at full quota (2026-12-21 01:40: 95.4)"""
    fn = f'{run}/gov.json'
    try:
        c = json.load(open(fn))
    except (OSError, ValueError):
        c = {}
    c['kick'] = time.time()
    # 05:15: kick to half the machine, not the minimum: at 400% the machine went nearly idle and the orchestrator's own
    # single-threaded work (frontier scan, maxsink) ran at full single-core boost -> Tctl 88.6-90.0 at every change. At
    # 1600% the remaining lane's 16 threads (one per core) keep every core busy at the all-core clock.
    c['kick_to'] = to
    with open(fn + '.tmp', 'w') as f:
        json.dump(c, f)
    os.replace(fn + '.tmp', fn)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--run', required=True)
    ap.add_argument('--lanes', type=int, default=2)
    ap.add_argument('--threads', type=int, default=12)
    ap.add_argument('--minutes', type=float, default=40)
    ap.add_argument('--hours', type=float, default=12)
    ap.add_argument('--slice', default='km.slice')
    ap.add_argument('--frontier-gap', type=int, default=3, help='frontier: tours within this many minutes of the record')
    ap.add_argument('--frontier-max', type=int, default=600)
    ap.add_argument('--kick-to', type=int, default=0, help='> 0: drop the slice quota to this around every episode change')
    ap.add_argument('--maxsink', action='store_true', help="free-sink maximizer on every episode's best tours at its end")
    ap.add_argument('--pools', nargs='*', default=['runs/nnrpa_*/pool_*.txt', 'runs/milk_1220/*pool*.txt'])
    a = ap.parse_args()
    os.chdir(ROOT)
    run = a.run
    os.makedirs(run, exist_ok=True)
    grep = subprocess.run(['grep', '-h', '^[0-9]', 'runs/rule1/families_ceil.txt'], capture_output=True, text=True).stdout
    open(f'{run}/families.txt', 'w').write(grep)
    donors = []
    for f in sorted(glob.glob('data/tours/rules_9*.txt') + glob.glob('data/tours/record_9[23]*.txt')):
        donors += ['--donor', f'{f}:40:1']
    donors += ['--donor', f'{run}/families.txt:40:1', '--donor-all']
    lanes = [None] * a.lanes
    # 2 lanes: lane i = SMT sibling i of every core (CPUs 0-15 / 16-31; cpu N and N+16 share a core), so every lane spans all
    # 16 cores and both CCDs. The old interleave (even/odd CPUs = 8 whole cores each) left 8 cores idle whenever one lane
    # stopped; the other 8 then boosted hard and Tctl jumped 70 -> 95 C within seconds at every episode end (12-21 02:45).
    cpus = ([list(range(16 * i, 16 * i + 16)) for i in range(2)] if a.lanes == 2 else
            [list(range(32))[i::a.lanes] for i in range(a.lanes)])
    t_end = time.time() + a.hours * 3600
    eps = sorted(glob.glob(f'{run}/ep[0-9][0-9][0-9]_*'))
    n_ep = max([int(os.path.basename(e)[2:5]) for e in eps], default=0)
    for e in eps:   # a restarted orchestrator adopts the episodes still running
        b = os.path.basename(e); unit = f'km-{os.path.basename(run)}-{b[:5]}.scope'
        if subprocess.run(['systemctl', '--user', 'is-active', '--quiet', unit]).returncode == 0 and None in lanes:
            m = re.search(r'taskset -c ([0-9,]+)', open(f'{e}/run.sh').read())   # back into the lane whose CPUs it runs on
            j = next((i for i in range(a.lanes) if m and m.group(1) == ','.join(map(str, cpus[i])) and lanes[i] is None),
                     lanes.index(None))
            t0 = os.path.getmtime(f'{e}/run.sh')   # its real start, so the kick before its end comes on time
            mins = next((x[5] for x in IDEAS if x[0] == b[6:] and len(x) > 5), a.minutes)
            lanes[j] = dict(name=b[:5], idea=b[6:], dir=e, unit=unit, end=t0 + int(mins * 60) + 120, t0=t0)
            print(f'adopted {b} into lane {j}', flush=True)
    rec = record_now()
    pre = {}

    def frontier_scan():
        pools = [g for p in a.pools for g in glob.glob(p)] + glob.glob(f'{run}/ep*/pool*.txt') + glob.glob(f'{run}/ep*/maxsink/*.txt')
        return scan(pools + glob.glob('data/tours/rules_9*.txt'), rec - a.frontier_gap)
    log(run, f'start: record {rec}, {a.lanes} lanes x {a.threads} threads, {a.minutes} min episodes')
    while time.time() < t_end:
        # records from any episode (best files and pools), verified exactly
        # snrpa rewrites best.txt whenever it beats its best seed (the frontier holds the record), so a record is there
        files = glob.glob(f'{run}/ep*/best*.txt') + glob.glob(f'{run}/ep*/maxsink/[0-9]*.txt') + glob.glob(f'{run}/ep*/NEW_RECORD_*.txt')
        for k, T in sorted(scan(files, rec + 1).items(), key=lambda x: -x[1]):
            T2, ok = verify(k)
            if ok and T2 > rec:
                src = [f for f in files if k in open(f).read()]
                fn = save_record(run, k, T2, f'episode {src[0].split("/")[-2] if src else "?"}')
                log(run, f'NEW RECORD {T2} (verified gt+ceil) -> {fn}')
                rec = T2
        # 07:15: quota kicks (400/1600/1000%) never removed the 88-95 C spikes at episode changes (07:03:52 93.9 at 1000%):
        # under a CFS quota the threads run in bursts and boost hard in them. Now: no kick by default, no maxsink at the
        # change (it never lifted anything above the record), and the frontier scan done 60 s before an episode ends, so
        # nothing extra runs at the change itself.
        for ep in lanes:
            if ep and not ep.get('kicked') and time.time() > ep['end'] - 120 - 60:
                ep['kicked'] = True
                if a.kick_to > 0:
                    kick(run, a.kick_to)
                pre['fr'] = frontier_scan()
                pre['t'] = time.time()
        for i in range(a.lanes):
            ep = lanes[i]
            if ep and time.time() < ep['end'] and subprocess.run(['systemctl', '--user', 'is-active', '--quiet', ep['unit']]).returncode == 0:
                continue
            if ep:   # episode over: stop it, milk its best tours with the free-sink maximizer, report
                subprocess.run(['systemctl', '--user', 'stop', ep['unit']], capture_output=True)
                d = ep['dir']
                best = scan(glob.glob(f'{d}/pool*.txt') + glob.glob(f'{d}/push*/pool.txt') + glob.glob(f'{d}/best*.txt'), rec - 2)
                if best and a.maxsink:
                    os.makedirs(f'{d}/maxsink', exist_ok=True)
                    with open(f'{d}/maxsink/in.txt', 'w') as f:
                        f.write('\n'.join(sorted(best, key=lambda k: -best[k])[:60]) + '\n')
                    # in the governed slice: 06:23 a 1-s trace showed this maxsink thread + the orchestrator's own frontier scan
                    # (both outside the slice) beside the remaining lane push Tctl 85 -> 95 C for 15 s
                    mu = f'km-{os.path.basename(run)}-{ep["name"]}-ms'
                    subprocess.run(['systemctl', '--user', 'reset-failed', f'{mu}.scope'], capture_output=True)
                    subprocess.Popen(['systemd-run', '--user', '--scope', f'--slice={a.slice}', f'--unit={mu}', '-p', 'MemorySwapMax=0',
                                      'nice', '-n', '5', '.venv/bin/python', 'tools/maxsink.py', f'{d}/maxsink/in.txt', '--smax', '40',
                                      '--outdir', f'{d}/maxsink'], stdout=open(f'{d}/maxsink/log.txt', 'w'), stderr=subprocess.STDOUT,
                                     start_new_session=True)
                allT = scan(glob.glob(f'{d}/pool*.txt') + glob.glob(f'{d}/push*/pool.txt') + glob.glob(f'{d}/bests.txt'), 0)
                top = max(allT.values()) if allT else 0
                short = time.time() - ep['t0'] < 180
                log(run, f'end {ep["name"]} ({ep["idea"]}){" EARLY: see " + d + "/search.log" if short else ""}: {len(allT)} distinct tours, best {top}; '
                         f'{sum(1 for T in allT.values() if T >= rec - 2)} within 2 of the record')
                lanes[i] = None
            if time.time() > t_end - 600:
                continue
            # a new episode: fresh frontier, fresh prior, a drawn idea
            n_ep += 1
            wts = {x[0]: x[1] for x in IDEAS}
            try:   # live weights: RUN/weights.json {"idea": weight, ...}
                wts.update(json.load(open(f'{run}/weights.json')))
            except (OSError, ValueError):
                pass
            idea = random.choices(IDEAS, weights=[max(0.0, float(wts.get(x[0], x[1]))) for x in IDEAS])[0]
            name, w, sargs, awr = idea[:4]
            mode = idea[4] if len(idea) > 4 else 'frontier'
            d = f'{run}/ep{n_ep:03d}_{name}'
            os.makedirs(d, exist_ok=True)
            fr = pre['fr'] if pre.get('fr') is not None and time.time() - pre['t'] < 300 else frontier_scan()
            pre['fr'] = None
            frs = sorted(fr.items(), key=lambda x: -x[1])
            ref = PAIR.findall(open(f'data/tours/rules_{rec}.txt').read().strip().split('\n')[-1])[-60:]
            if mode == 'diverse':   # other dances: drop every tour that ends like the record
                frs = [(k, T) for k, T in frs if PAIR.findall(k)[-60:] != ref]
            if mode == 'families':
                frs = []
            frs = frs[:a.frontier_max]
            with open(f'{d}/seeds.txt', 'w') as f:
                for k, T in frs:
                    f.write(f'{T}\n{k}\n')
                # 22:45: diverse/families episodes get no rules tours (ep015 started from the 9,499 and half its pool went back
                # to the record's dance), no record-dance templates and their own best seed as the --dance-tour (snrpa default)
                for fn in ([] if mode != 'frontier' else sorted(glob.glob('data/tours/rules_9*.txt'))) + [f'{run}/families.txt']:
                    for line in open(fn):   # (families that took the record's dance are left out too)
                        if mode == 'frontier' or line.startswith('#') or PAIR.findall(line)[-60:] != ref:
                            f.write(line.rstrip('\n') + '\n')
            rng = random.randrange(1, 1 << 30)
            secs = int((idea[5] if len(idea) > 5 else a.minutes) * 60)
            dance = '--dance-tour data/tours/rules_9498.txt:96' if mode == 'frontier' else ''
            edonors = donors if mode == 'frontier' else ['--donor', f'{d}/seeds.txt:40:1', '--donor-all']
            base = (f'build/snrpa --rules --level 3 --iters 100 --stab 4 --time {secs} --no-init --seed-adapt 0 --tm-window 30 '
                    f'--max-tries 12 --tm-dedupe --nn-hidden 128 --seed-tours {d}/seeds.txt '
                    f'{dance} --pool-min 0 --threads {a.threads} {" ".join(edonors)} ')
            extra = sargs
            if awr:
                extra += f' --prior-file {d}/prior.bin --prior-k 8'
            # later options override earlier ones (--level/--iters/--stab/--tm-window/--max-tries in some ideas)
            cmd = f'{base} {extra} --rng {rng} --pool {d}/pool.txt --out {d}/best.txt > {d}/search.log 2>&1'
            cpu = ','.join(str(c) for c in cpus[i])
            sh = f'#!/usr/bin/env bash\ncd {ROOT}\n'
            if awr:
                sh += (f'OMP_NUM_THREADS=4 taskset -c {cpu} .venv/bin/python tools/nrpa_awr.py --seed-tours {d}/seeds.txt {dance} '
                       f'--rules --extra {d}/seeds.txt --pool {d}/pool.txt --out {d}/prior.bin --k 8 --hidden 128 '
                       f'--vhidden 512 --batch 4096 --max-epochs 50 --min-new 40 --max-wait 300 > {d}/trainer.log 2>&1 &\nTR=$!\n')
            if awr == 'azr':   # the tree episode: no snrpa, no AWR trainer (the tree trains its own net)
                sh = (f'#!/usr/bin/env bash\ncd {ROOT}\ntaskset -c {cpu} .venv/bin/python -m nnastar.azrule --run {d} '
                      f'--init-model runs/azr3/model.pt --seed {rng % 100000} --hours {secs / 3600 - 0.05:.2f} '
                      f'--import-tours {d}/seeds.txt data/tours/rules_*.txt --best-tours data/tours/rules_*.txt --best-frac 0.1 '
                      f'--push-methods rmix --push-pool-margin 100000 --push-threads 5 --push-cpus {cpu} --push-top 2 '
                      f'--push-div 40 --push-div-end 60 --donor-mode diverse --push-cpu-temp 86 --fresh-tree --guard 0 '
                      f'--games 2048 --sims 384 --threads 10 --max-nodes 60e6 --replay 3e6 --harvest 1e6 --gpu-util 75 '
                      f'--gpu-temp 76 --cpu-temp 86 --q-cap 300 --cpuct 7 --dir-eps 0.45 --cpuct-sigma 0.7 --tau 3.2 '
                      f'--explore-cpuct 7 --explore-dir-eps 0.45 --explore-sigma 0.7 --plns-t0 60 --ramp-step 0.1 '
                      f'--first-train-min 25 --train-every-min 25 --round-push-min 10 --push-first-min 0 --push-frac-rounds 2 '
                      f'> {d}/search.log 2>&1\n')
            else:
                sh += f'taskset -c {cpu} {cmd}\n'
                if awr:
                    sh += 'kill $TR 2>/dev/null\n'
            open(f'{d}/run.sh', 'w').write(sh)
            if a.kick_to > 0:
                kick(run, a.kick_to)
                time.sleep(12)   # the governor reads its control file every 10 s
            unit = f'km-{os.path.basename(run)}-ep{n_ep:03d}'
            subprocess.run(['systemctl', '--user', 'reset-failed', f'{unit}.scope'], capture_output=True)
            subprocess.Popen(['systemd-run', '--user', '--scope', f'--slice={a.slice}', f'--unit={unit}', '-p', 'MemorySwapMax=0',
                              'nice', '-n', '5', 'bash', f'{d}/run.sh'], stdout=open(f'{d}/stdout.txt', 'w'),
                             stderr=subprocess.STDOUT, start_new_session=True)
            lanes[i] = dict(name=f'ep{n_ep:03d}', idea=name, dir=d, unit=f'{unit}.scope', end=time.time() + secs + 120, t0=time.time())
            log(run, f'launch ep{n_ep:03d} lane {i} idea {name} (seeds {mode}): {len(frs)} frontier tours (>= {rec - a.frontier_gap}), rng {rng}')
        time.sleep(30)
    log(run, 'done')


if __name__ == '__main__':
    main()
