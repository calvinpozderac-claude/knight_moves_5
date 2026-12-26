#!/usr/bin/env python3
"""Floor-first search (2026-12-21): rule-aware LNS (build/rulelns_fb) with a bonus per unit of floor descent F.

T = 421 + 64 F + R - Psi. The best tour per floor rose ~30-35 per floor unit up to F = 182 (9,499), and no saved tour
reaches F = 183. Every earlier search ranked tours by T alone, so a first deeper-floor tour that has not yet repaired its
stranded height loses to the 9,499 family and is dropped. Here each job anneals on T + B*F (B random per job):

  stage 1  rulelns --fbonus B --fdump fd.txt FMIN from a seed tour (--tl seconds)
  stage 2  if stage 1 dumped tours with F >= FMIN: polish the best of them with a small bonus (--tl2 seconds)

Every dumped tour joins the floor pool (RUN/floor_pool.txt); later jobs start from it with probability --pool-p. Every tour
above the record is checked exactly (tools/rule_check.py, gt AND ceil) and saved as data/tours/rules_<T>.txt.
A file RUN/STOP ends the run: no new jobs, the running ones finish (each has a time limit).

  python3 tools/floor_search.py --run runs/floor1 --hours 24 --slots 8 --seeds 'runs/**/pool*.txt' 'data/tours/rules_*.txt'
"""
import argparse
import glob
import os
import random
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tour_anatomy import anatomy  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAIR = re.compile(r'\((\d+),\s*([a-h][1-8])\)')
FOCI = [(20, 190, 0.0), (1, 95, 0.8), (60, 190, 0.8), (90, 190, 0.8), (90, 190, 0.8), (120, 190, 0.8), (140, 190, 0.8)]


def norm(line):
    return ', '.join(f'({w}, {q})' for w, q in PAIR.findall(line))


def tours_of(fn):
    try:
        text = open(fn).read()
    except (OSError, UnicodeDecodeError):
        return
    for line in text.splitlines():
        if len(PAIR.findall(line)) >= 100:
            yield norm(line)


def tctl():
    for d in glob.glob('/sys/class/hwmon/hwmon*'):
        try:
            if open(d + '/name').read().strip() == 'k10temp':
                return int(open(d + '/temp1_input').read()) / 1000
        except OSError:
            pass
    return 0.0


CPU_ORDER = [0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15]  # one SMT sibling per core, alternating CCDs


def lns_procs(names):
    """{pid: single pinned cpu or None} for every running process called one of names (all drivers count against --slots)"""
    out = {}
    for d in glob.glob('/proc/[0-9]*'):
        try:
            if open(d + '/comm').read().strip() not in names:
                continue
            cpus = re.search(r'Cpus_allowed_list:\s*(\S+)', open(d + '/status').read()).group(1)
            out[int(d[6:])] = int(cpus) if cpus.isdigit() else None
        except (OSError, AttributeError):
            pass
    return out


def free_cpu(names):
    used = {c for c in lns_procs(names).values() if c is not None}
    return next((c for c in CPU_ORDER if c not in used), None)


NEED_CEIL = False  # 2026-12-24: the user's rule is gt only (every sink has a longer length that breaks the tour)


def verify(tour):
    r = subprocess.run([f'{ROOT}/.venv/bin/python', f'{ROOT}/tools/rule_check.py', '-v', '/dev/stdin'], input=tour + '\n',
                       capture_output=True, text=True)
    m = re.search(r'T=(\d+) .*gt=(\w+) ceil=(\w+)', r.stdout)
    return (int(m.group(1)), m.group(2) == 'OK' and (m.group(3) == 'OK' or not NEED_CEIL)) if m else (0, False)


def record_now():
    best = 0
    for fn in glob.glob(f'{ROOT}/data/tours/rules_*.txt'):
        m = re.search(r'rules_(\d+)\.txt$', fn)
        if m:
            best = max(best, int(m.group(1)))
    return best


class Run:
    def __init__(self, a):
        self.a = a
        self.dir = a.run
        os.makedirs(f'{self.dir}/jobs', exist_ok=True)
        self.seen = set()          # every tour key collected (floor pool + checked candidates)
        self.pool = {}             # floor pool: key -> (T, F)
        self.rec = record_now()
        self.njob = len(glob.glob(f'{self.dir}/jobs/J*'))
        self.names = {os.path.basename(self.a.bin)[:15], os.path.basename(self.a.plns_bin)[:15]}
        self.load_seeds()
        if os.path.exists(f'{self.dir}/floor_pool.txt'):
            for key in tours_of(f'{self.dir}/floor_pool.txt'):
                t = anatomy(key)
                self.pool[key] = (t['T'], t['F'])
                self.seen.add(key)

    def log(self, s):
        line = f'{time.strftime("%m-%d %H:%M:%S")} {s}'
        print(line, flush=True)
        with open(f'{self.dir}/log.txt', 'a') as f:
            f.write(line + '\n')

    def load_seeds(self):
        files = sorted({f for p in self.a.seeds for f in glob.glob(p, recursive=True) if os.path.isfile(f)})
        best = {}
        for fn in files:
            for key in tours_of(fn):
                if key in best or sum(int(w) for w, _ in PAIR.findall(key)) < self.a.seed_tmin:  # T = sum of the waits
                    continue
                t = anatomy(key)
                if t['F'] >= self.a.seed_fmin and t['T'] >= self.a.seed_tmin:
                    best[key] = (t['T'], t['F'])
        self.seeds = sorted(((T, F, k) for k, (T, F) in best.items()), reverse=True)
        self.seedkeys = set(best)
        self.log(f'seeds: {len(self.seeds)} tours (F >= {self.a.seed_fmin}, T >= {self.a.seed_tmin}) from {len(files)} files, '
                 f'{len(self.groups())} endings; record {self.rec}')

    def groups(self):
        g = {}
        for T, F, k in self.seeds:   # ending groups: same last 30 moves
            g.setdefault(tuple(PAIR.findall(k)[-30:]), []).append((T, F, k))
        return list(g.values())

    def add_seed(self, key, t):
        if key not in self.seedkeys:
            self.seedkeys.add(key)
            self.seeds.append((t['T'], t['F'], key))
            self.seeds.sort(reverse=True)

    def pick_seed(self):
        if self.pool and random.random() < self.a.pool_p:
            fmax = max(F for T, F in self.pool.values())
            deep = sorted(((T, k) for k, (T, F) in self.pool.items() if F == fmax), reverse=True)
            T, k = random.choice(deep[:20])
            return T, k, f'pool F{fmax}'
        if random.random() < 0.3:
            T, F, k = random.choice(self.seeds[:20])
            return T, k, f'top F{F}'
        g = random.choice(self.groups())
        T, F, k = random.choice(g[:5])
        return T, k, f'ending F{F}'

    def cmd(self, d, start, rule, B, t0, foc, seed, tl, out):
        return [self.a.bin, '--rule', rule, '--tours', start, '--start', start, '--xover', '0', '--budget', '400000',
                '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8', '--skel', '0.5', '--reroute', '0.05',
                '--t0', str(t0), '--free', '4', '--fsp', '1', '--seed', str(seed), '--time', str(tl),
                '--focus', *map(str, foc), '--fbonus', str(B), '--fdump', f'{d}/fd.txt', str(self.a.fmin), '--out', out]

    def launch(self):
        self.njob += 1
        name = f'J{self.njob:04d}'
        d = f'{self.dir}/jobs/{name}'
        os.makedirs(d, exist_ok=True)
        T, key, src = self.pick_seed()
        with open(f'{d}/start.txt', 'w') as f:
            f.write(f'{T}\n{key}\n')
        rule = random.choice(['gt', 'ceil'])
        B = random.choice(self.a.bonus)
        t0 = random.choice([15, 30, 45, 60])
        foc = random.choice(FOCI)
        kind, extra = 'floor', []
        r = random.random()
        if r < self.a.plns_p:
            # prefix LNS against the start's own dance (template replay) and a second frontier dance; a share of jobs use a
            # sliding cut so the search re-plans the early dance too (rplns found 9,393 -> 9,464)
            T2, F2, k2 = random.choice(self.seeds[:20])
            with open(f'{d}/tpl_best.txt', 'w') as f:
                f.write(f'{T2}\n{k2}\n')
            nmv = key.count('(')
            cut = random.randrange(60, max(61, nmv - 15)) if random.random() < 0.35 else -1
            free = random.choice([0, 2, 4, 6])
            c = [self.a.plns_bin, '--rule', rule, '--prefix', '--minalive', '60', '--template', f'{d}/start.txt', str(cut),
                 '--template', f'{d}/tpl_best.txt', '-1', '--tours', f'{d}/start.txt', '--xover', '0',
                 '--seed', str(random.randrange(1 << 30)), '--t0', '40', '--budget', '400000', '--dmax', '8', '--pdmax', '4',
                 '--rmax', '8', '--wide', '8', '--skel', '0.5', '--reroute', '0.05', '--free', str(free),
                 '--time', str(self.a.tl), '--out', f'{d}/best.txt']
            kind, B, foc = f'plns cut {cut} free {free} tpl2 {T2}', 0, None
        elif r < self.a.plns_p + self.a.visit_p:
            # 23:45: every neighbour of h8 is visited 3 times and the climb spends f7 x2, f8, g8 x2 (dance sitters next to
            # h8) bringing h8 down from 17: penalise those climb visits so the dance end can use them
            ds = anatomy(key)['dance_start']
            sq = random.choice(['f7,f8,g8,', 'f7,f8,g8,', 'f7,f8,g8,a2,d5,'])
            V = random.choice([20, 40, 80])
            kind, extra = f'visit {sq} V {V} < {ds}', ['--vpen', str(V), '--vsq', sq, '--vrange', '1', str(ds - 1)]
            foc = (1, ds, 0.8)
            B = random.choice([0, 40, 70])
        if not kind.startswith('plns'):
            c = self.cmd(d, f'{d}/start.txt', rule, B, t0, foc, random.randrange(1 << 30), self.a.tl, f'{d}/best.txt') + extra
        cpu = free_cpu(self.names)
        if cpu is not None:
            c = ['taskset', '-c', str(cpu)] + c
        p = subprocess.Popen(c, stdout=open(f'{d}/s1.log', 'w'), stderr=subprocess.STDOUT, cwd=d)
        self.log(f'{name} start {T} ({src}) {kind} rule {rule} B {B} t0 {t0} focus {foc} cpu {cpu}')
        return dict(name=name, d=d, p=p, stage=1, rule=rule, B=B, t0=t0, foc=foc, cpu=cpu, kind=kind)

    def collect(self, j):
        """floor pool + record check over the job's outputs; returns the number of new floor tours"""
        d = j['d']
        new = 0
        for fn in [f'{d}/fd.txt', f'{d}/best.txt', f'{d}/best.txt.adj', f'{d}/best.txt.full.txt', f'{d}/best2.txt',
                   f'{d}/best2.txt.adj', f'{d}/best.txt.elite', f'{d}/best2.txt.elite']:
            for key in tours_of(fn):
                if key in self.seen:
                    continue
                self.seen.add(key)
                t = anatomy(key)
                if t['F'] >= self.a.fmin:
                    self.pool[key] = (t['T'], t['F'])
                    with open(f'{self.dir}/floor_pool.txt', 'a') as f:
                        f.write(f'{t["T"]} F{t["F"]}\n{key}\n')
                    new += 1
                if t['T'] > self.rec:
                    self.check_record(key, t, j['name'])
                if t['T'] >= self.rec - self.a.frontier and t['F'] >= self.a.seed_fmin and t['T'] <= self.rec:
                    self.add_seed(key, t)
        return new

    def check_record(self, key, t, name):
        T, ok = verify(key)
        if not ok or T != t['T']:
            self.log(f'{name}: candidate {t["T"]} (F {t["F"]}) FAILS the exact check (T={T} ok={ok})')
            return
        fn = f'{ROOT}/data/tours/rules_{T}.txt'
        if not os.path.exists(fn):
            with open(fn, 'w') as f:
                f.write(f'# {T:,}: valid under the user rule of 2026-12-24 (gt: every sink has a longer length that breaks the '
                        f'tour), checked by tools/rule_check.py.\n')
                f.write(f'# Found {time.strftime("%Y-%m-%d %H:%M")} by the floor-first search (tools/floor_search.py, '
                        f'{self.dir} {name}); T = 421 + 64*{t["F"]} + {t["R"]} - {t["psi"]}.\n')
                f.write(key + '\n')
        with open(f'{self.dir}/RECORDS.txt', 'a') as f:
            f.write(f'{time.strftime("%m-%d %H:%M:%S")} {T} F {t["F"]} R {t["R"]} Psi {t["psi"]} {name} -> {fn}\n')
        self.rec = max(self.rec, T)
        self.add_seed(key, t)
        self.log(f'*** NEW RECORD {T} (F {t["F"]}, R {t["R"]}, Psi {t["psi"]}) by {name} -> {fn}')

    def stage2(self, j):
        best = max(((anatomy(k)['T'], k) for k in tours_of(f'{j["d"]}/fd.txt')), default=None)
        if j['kind'] != 'floor':  # visit jobs: polish the penalised best (its climb), dance end first
            best = next(((anatomy(k)['T'], k) for k in tours_of(f'{j["d"]}/best.txt.adj')), best)
        if not best:
            return False
        d = j['d']
        with open(f'{d}/start2.txt', 'w') as f:
            f.write(f'{best[0]}\n{best[1]}\n')
        foc = random.choice(FOCI if j['kind'] == 'floor' else [(90, 190, 0.8), (120, 190, 0.8), (140, 190, 0.8), (20, 190, 0.0)])
        c = self.cmd(d, f'{d}/start2.txt', j['rule'], self.a.bonus2, 15, foc, random.randrange(1 << 30),
                     self.a.tl2 if j['kind'] == 'floor' else self.a.tl, f'{d}/best2.txt')
        if j.get('cpu') is not None:
            c = ['taskset', '-c', str(j['cpu'])] + c
        j['p'] = subprocess.Popen(c, stdout=open(f'{d}/s2.log', 'w'), stderr=subprocess.STDOUT, cwd=d)
        j['stage'] = 2
        self.log(f'{j["name"]} stage 2 from its best floor tour {best[0]}')
        return True

    def share(self):
        for fn in sorted({f for p in self.a.share for f in glob.glob(p)}):
            if os.path.abspath(fn) == f'{self.dir}/floor_pool.txt':
                continue
            for key in tours_of(fn):
                if key not in self.pool:
                    t = anatomy(key)
                    self.pool[key] = (t['T'], t['F'])
                    self.seen.add(key)

    def main(self):
        self.share()
        end = time.time() + self.a.hours * 3600
        jobs = []
        last_status = 0
        while True:
            for j in list(jobs):
                if j['p'].poll() is None:
                    continue
                new = self.collect(j)
                fl = max((F for k, (T, F) in self.pool.items()), default=0)
                self.log(f'{j["name"]} stage {j["stage"]} done: {new} new floor tours (pool {len(self.pool)}, deepest F {fl})')
                if j['stage'] == 1 and (new if j['kind'] == 'floor' else j['kind'].startswith('visit')) and self.stage2(j):
                    continue
                jobs.remove(j)
            stop = os.path.exists(f'{self.dir}/STOP') or time.time() > end
            if stop and not jobs:
                break
            hot = tctl()
            running = len(lns_procs(self.names))
            if not stop and running < self.a.slots and hot < self.a.launch_max:
                jobs.append(self.launch())
                time.sleep(3)  # stagger launches: load steps spike Tctl
                continue
            if time.time() - last_status > 600:
                last_status = time.time()
                self.share()
                top = sorted(self.pool.values(), reverse=True)[:3]
                self.log(f'status: {len(jobs)} jobs, Tctl {hot:.1f}, pool {len(self.pool)} top {top}, record {self.rec}')
            time.sleep(5)
        self.log(f'done: record {self.rec}, floor pool {len(self.pool)}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--hours', type=float, default=24)
    ap.add_argument('--slots', type=int, default=8)
    ap.add_argument('--bin', default=f'{ROOT}/build/rulelns_fb')
    ap.add_argument('--seeds', nargs='+', default=['runs/**/pool*.txt', 'data/tours/rules_*.txt'])
    ap.add_argument('--seed-fmin', type=int, default=181)
    ap.add_argument('--seed-tmin', type=int, default=9440)
    ap.add_argument('--fmin', type=int, default=183, help='dump and pool tours with F >= this')
    ap.add_argument('--bonus', type=int, nargs='+', default=[40, 70, 120, 250])
    ap.add_argument('--bonus2', type=int, default=16)
    ap.add_argument('--tl', type=int, default=1200)
    ap.add_argument('--tl2', type=int, default=600)
    ap.add_argument('--pool-p', type=float, default=0.5)
    ap.add_argument('--visit-p', type=float, default=0.5, help='share of jobs that penalise climb visits to f7 f8 g8')
    ap.add_argument('--plns-p', type=float, default=0.0, help='share of prefix-LNS jobs (build/rplns, template dances)')
    ap.add_argument('--plns-bin', default=f'{ROOT}/build/rplns')
    ap.add_argument('--frontier', type=int, default=5, help='tours within this of the record become seeds')
    ap.add_argument('--share', nargs='*', default=['runs/floor*/floor_pool.txt'],
                    help='floor pools of other runs, read into this pool every 10 minutes')
    ap.add_argument('--launch-max', type=float, default=88.0, help='no launch while Tctl is above this')
    a = ap.parse_args()
    a.run = os.path.abspath(a.run)
    os.chdir(ROOT)
    Run(a).main()


if __name__ == '__main__':
    main()
