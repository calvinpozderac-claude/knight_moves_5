#!/usr/bin/env python3
"""Looks for better plans near the best ones and solves them exactly. Start it from the aimlns folder:

    python3 plans/search.py --out ../runs/plans_a --threads 32 --hours 10

A plan says which group of points sinks when, and how far, up to the moment when all points stand in two groups (plan.py).
Four kinds of jobs run side by side:

  change   makes some 100,000 to 300,000 random changes of a good plan; about one in a thousand works        3 s
  bound    linear program: no tour of this plan is longer than ...                                         0.2 s
  look     the same for each number of upper waits, then a quick attempt to show that there is no such tour  2 s
  solve    what is left is solved exactly: the longest tour, or proof that none beats the record           10-100 s

Plans that get as far as `solve` are changed next. DIR/log.txt has a line every minute, DIR/best.txt the longest tour,
DIR/results.txt every solved plan. `touch DIR/STOP` ends the run; the same command goes on with DIR/state.json.
"""
import argparse
import collections
import glob
import heapq
import json
import math
import os
import random
import signal
import subprocess
import sys
import time
import zlib
from concurrent.futures import FIRST_COMPLETED, ProcessPoolExecutor, wait

import numpy as np

import lib
import plan
from plan import Family, Plan

HOME = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')


# ---- jobs
def change(waits, fam, seed, steps, tries):
    n = 1 + seed % steps
    return lib.changes(waits, fam, 0, n, tries * n, seed)


def bound(plans, level, worth):
    """(bound, upper waits, minutes for each of them). With a level: the bound for tours whose dance starts there, and also
    upper waits to spare, jumps too many, board"""
    res = []
    for waits, fam in plans:
        try:
            p = Plan(waits, fam)
            k = p.up - 1 - level if level and p.ok else None
            b = p.bound(k)
            if b and k is not None:          # how many upper waits does the linear program have to spare?
                room, more = 0, 9
                if b > worth:
                    room = (p.most(worth) or k) - k
                    # Plans with a long tour need 49 jumps up to the board for 14 upper waits, and 46 for 16.
                    j = p.jumps()
                    if j: more = max(0, j + 1.5 * (k - 14) - 49)
                res.append((b, k, 65 - p.outs, room, more, zlib.crc32(repr((p.up, p.offset, p.label)).encode())))
            else: res.append(b and (b, p.waits, 65 - p.outs))
        except Exception:
            res.append(None)
    return res


def look(waits, fam, cut, margin, room, seconds):
    """[(bound, number of upper waits)] that may still give a tour of `cut` minutes"""
    try:
        p = Plan(waits, fam)
        return [(v, k) for v, k in p.numbers(cut + margin) if p.waits - k > room and not p.refuted(cut, k, seconds)]
    except Exception:
        return []


def solve(waits, fam, cut, k, seconds):
    try:
        p = Plan(waits, fam)
        status, minutes, moves = p.exact(cut, k, seconds)
        return (status, *p.play(moves)) if moves else (status, 0, '')
    except Exception as e:
        return f'error: {e!r}', 0, ''


def read_lines(rows):
    """plans of lines from boards.tsv or archive.tsv"""
    res = []
    for r in rows:
        try:
            p = plan.of_line(r)
            if p and p.ok: res.append((p.list, p.fam))
        except Exception:
            pass
    return res


def timed(job, *args):
    t = time.process_time()
    return job(*args), time.process_time() - t


def quiet(): signal.signal(signal.SIGINT, signal.SIG_IGN)


class Search:
    SHARE = {'change': .15, 'bound': .3, 'look': .25, 'solve': .3}          # of the computing time
    USUAL = {'change': 5, 'bound': 1, 'look': 3, 'solve': 30, 'lines': 5}   # seconds for one job

    def __init__(self, a):
        self.a, self.t0 = a, time.time()
        if a.below: self.SHARE = {'change': .08, 'bound': .2, 'look': .02, 'solve': .7}     # these take longer and matter more
        os.makedirs(a.out + '/tours', exist_ok=True)
        self.random = random.Random(a.seed)
        self.pool = ProcessPoolExecutor(a.threads, initializer=quiet)
        self.jobs, self.seen, self.plans = {}, set(), {}     # plans: hash -> dict(waits, fam, bound, number, score, used)
        self.to_bound, self.to_look, self.to_solve, self.lines = [], [], [], []
        self.n, self.spent, self.tours, self.solved = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter()
        self.record = a.best or max([int(os.path.basename(f)[6:-4]) for f in glob.glob(HOME + '/data/tours/rules_*.txt')] + [10000])
        self.files = {x: open(f'{a.out}/{x}.txt', 'a') for x in ('log', 'results')}

    def say(self, text):
        line = f'{time.strftime("%H:%M:%S")} {text}'
        print(line, flush=True)
        print(line, file=self.files['log'], flush=True)

    def cut(self):
        """tours of so many minutes are looked for"""
        return self.record + 1 - self.a.below

    # ---- plans
    def add(self, waits, fam, source, h=None, value=0.):
        """a new plan, if it works and has not been seen"""
        if h is None:
            waits = lib.trim(waits, fam)
            j = lib.judge(waits, fam)
            if j is None: return
            h = j[0]
        if h in self.seen: return
        self.seen.add(h)
        heapq.heappush(self.to_bound, (-value, self.random.random(), h, waits, fam, source))

    def judged(self, h, waits, fam, source, res, done=False, tour=0):
        self.n['plans'] += 1
        if not res: return
        self.n['possible'] += 1
        b, k, n, *spare = res
        # A tour has a whole number of upper waits. How many more than needed for a new record does the bound have?
        room = k - math.ceil((self.record + 1 + self.a.margin - (b - n * k)) / n - 1e-6) if not spare else spare[0]
        more = spare[1] if len(spare) > 1 else 0
        score = tour + 100 if tour else b + self.a.weight * min(room, 3) - 5 * more if spare else b
        self.plans[h] = dict(waits=waits, fam=fam, bound=b, number=k, each=n, room=room, more=more, score=score, used=0, near=source is True, tour=tour, kind=(fam.squares, tuple(waits[:9])), done=done, board=spare[2] if len(spare) > 2 else 0)
        if self.a.level:
            if b >= self.cut() + self.a.margin and room >= self.a.spare and more <= 6 and not done: heapq.heappush(self.to_solve, (-score - 40 * (source is True), h, k, self.a.solve))
        elif room > self.a.room and not done: heapq.heappush(self.to_look, (-room, h))

    def forget(self):
        if len(self.plans) < 24000: return
        keep = heapq.nlargest(12000, self.plans, key=lambda h: self.plans[h]['score'])
        self.plans = {h: self.plans[h] for h in keep}
        for q in (self.to_look, self.to_solve):
            q[:] = [x for x in q if x[1] in self.plans]
            heapq.heapify(q)

    # ---- which job next
    def start(self):
        busy = collections.Counter(j[0] for j in self.jobs.values())
        have = dict(lines=self.lines, change=self.plans, bound=self.to_bound, look=self.to_look, solve=self.to_solve)
        if self.lines and busy['lines'] < max(1, self.a.threads // 4): kind = 'lines'
        else:
            order = sorted((k for k in self.SHARE if have[k]), key=lambda k: (self.spent[k] + busy[k] * self.USUAL[k]) / self.SHARE[k])
            if not order: return False
            kind = order[0]
        a, go = self.a, lambda *x: self.pool.submit(timed, *x)
        if kind == 'lines': f, info = go(read_lines, self.lines.pop()), None
        elif kind == 'change':
            h, p = self.choose()
            p['used'] += 1
            f, info = go(change, p['waits'], p['fam'], self.random.randrange(1 << 40), a.steps, a.tries), h
        elif kind == 'bound':
            info = [heapq.heappop(self.to_bound)[2:] for _ in range(min(5, len(self.to_bound)))]
            f = go(bound, [x[1:3] for x in info], a.level, self.record - 5)
        elif kind == 'look':
            info = heapq.heappop(self.to_look)[1]
            f = go(look, self.plans[info]['waits'], self.plans[info]['fam'], self.record + 1, a.margin, a.room, a.look)
        else:
            v, h, k, seconds = self.next_to_solve()
            info = h, k, -v, seconds
            f = go(solve, self.plans[h]['waits'], self.plans[h]['fam'], self.cut(), k, seconds)
        self.jobs[f] = kind, time.time(), info
        return True

    def next_to_solve(self):
        """With a level the boards take turns: always the best plan of the board with the fewest solved ones, and boards with a
        tour get five turns"""
        best, tours = {}, {p['board'] for p in self.plans.values() if p['tour']}
        for x in self.to_solve if self.a.level else ():
            p = self.plans.get(x[1])
            if p and (p['board'] not in best or x < best[p['board']]): best[p['board']] = x
        if not best: return heapq.heappop(self.to_solve)
        b = min(best, key=lambda b: (self.solved[b] / (5 if b in tours else 1), best[b]))
        self.solved[b] += 1
        self.to_solve.remove(best[b])
        heapq.heapify(self.to_solve)
        return best[b]

    def choose(self):
        """a plan to change: one of the best for a random set of dance squares, half of the time only among one kind of climb"""
        best = {}
        for p in self.plans.values():
            for k in (p['kind'][0], p['kind']): best[k] = max(best.get(k, 0), p['score'])
        good = lambda k, slack: best[k] > self.record + slack
        families = [k for k in best if type(k) is int and good(k, 0 if self.a.level else 20)] or [max((k for k in best if type(k) is int), key=best.get)]
        family = self.random.choice(families)
        kinds = [k for k in best if type(k) is tuple and k[0] == family and best[k] > best[family] - 60]
        kind = self.random.choice(kinds) if self.random.random() < .5 else None
        pool = [x for x in self.plans.items() if (x[1]['kind'] == kind if kind else x[1]['kind'][0] == family)]
        pool = heapq.nlargest(20 + 2 * self.a.threads, pool, key=lambda x: x[1]['score'] - 2 * x[1]['used'])
        return pool[min(int(self.random.expovariate(1 / (6 + self.a.threads / 4))), len(pool) - 1)]

    def finish(self, f):
        kind, t, info = self.jobs.pop(f)
        res, seconds = f.result()
        self.n[kind] += 1
        self.spent[kind] += seconds
        if kind == 'lines':
            for waits, fam in res: self.add(waits, fam, 'line')
        elif kind == 'change':
            p = self.plans.get(info)
            if p:
                j = lib.judge(p['waits'], p['fam'])
                for h, waits, value, jumps in res: self.add(waits, p['fam'], bool(p['tour']), h, p['bound'] + value - j[1] - 15 * (jumps - j[2]) + 60 * bool(p['tour']))
            if len(self.to_bound) > 20000: self.to_bound = heapq.nsmallest(10000, self.to_bound)
        elif kind == 'bound':
            for (h, waits, fam, source), r in zip(info, res): self.judged(h, waits, fam, source, r)
        elif kind == 'look':
            p = self.plans.get(info)
            if not p: return
            self.n['left'] += bool(res)
            p['done'] = not res
            for v, k in res: heapq.heappush(self.to_solve, (-(v + 100 * (p['number'] - k)), info, k, self.a.solve))      # those with the most room first
        else:
            h, k, v, limit = info
            if h in self.plans: v = self.plans[h]['bound'] if self.a.level else v - 100 * (self.plans[h]['number'] - k)
            status, minutes, tour = res
            p = self.plans.get(h)
            self.n[status.split(':')[0]] += 1
            if not p: return
            print(f'{"near" if p["near"] else "-"} | bound {p["bound"]:.1f}, {k} upper waits: {v:.1f} | {status} {minutes} {seconds:.0f} s | {p["fam"]} | {json.dumps(lib.to_text(p["waits"]))} | {tour}', file=self.files['results'], flush=True)
            if status == 'timelimit' and limit < 20 * self.a.solve: heapq.heappush(self.to_solve, (-(v if self.a.level else v + 100 * (p['number'] - k) - 50), h, k, limit * 4))      # later again, with more time
            p['done'] = status != 'timelimit'
            if minutes > 0:
                self.n['tours'] += 1
                self.tours[minutes] += 1
                p['tour'], p['score'] = minutes, minutes + 100
            if minutes > self.record: self.new_best(minutes, tour, p)

    def new_best(self, minutes, tour, p):
        self.record = minutes
        for name in (f'{self.a.out}/tours/{minutes}.txt', f'{self.a.out}/best.txt'):
            with open(name, 'w') as f: f.write(f'# {minutes} minutes, found by plans/search.py, {time.strftime("%Y-%m-%d %H:%M")}\n# plan: {p["fam"]} {json.dumps(lib.to_text(p["waits"]))}\n{tour}\n')
        r = subprocess.run([sys.executable, HOME + '/tools/check.py', f'{self.a.out}/best.txt'], capture_output=True, text=True).stdout.split('\n')[0]
        self.say(f'*** {minutes} minutes: {r}')
        self.to_solve = [x for x in self.to_solve if x[1] in self.plans and self.plans[x[1]]['bound'] >= minutes + 1 + self.a.margin / 2]
        heapq.heapify(self.to_solve)
        p['score'] = minutes + 100
        self.save()

    # ---- files
    def save(self):
        top = heapq.nlargest(3000, self.plans.values(), key=lambda p: p['score'])
        with open(self.a.out + '/state.tmp', 'w') as f:
            json.dump(dict(record=self.record, plans=[(round(p['score'], 1), str(p['fam']), lib.to_text(p['waits']), [round(p['bound'], 2), round(p['number'], 3), p['each'], p['done'], round(p['room'], 3), p['tour'], p['near'], p['more'], p['board']]) for p in top]), f)
        np.array(sorted(self.seen - {x[2] for x in self.to_bound}), np.uint64).tofile(self.a.out + '/seen.bin')
        os.replace(self.a.out + '/state.tmp', self.a.out + '/state.json')

    def load(self):
        a = self.a
        if os.path.exists(a.out + '/seen.bin'): self.seen.update(int(x) for x in np.fromfile(a.out + '/seen.bin', np.uint64))
        for f in glob.glob(a.out + '/state.json') + (a.start or [HOME + '/data/plans.json']):
            d = json.load(open(f))
            self.record = max(self.record, d.get('record', 0) if not a.best else 0)
            for score, fam, waits, *known in d['plans']:
                waits, fam = lib.from_text(waits), Family.parse(fam)
                if known and known[0] and len(lib.trim(waits, fam)) == len(waits):
                    j = lib.judge(waits, fam)
                    b, k, n, done, room, tour, near, more, board = known[0] + [0, 0, False, 0, 0][len(known[0]) - 4:]
                    if j and j[0] not in self.plans: self.seen.add(j[0]); self.judged(j[0], waits, fam, near, (b, k, n) + ((room, more, board) if a.level else ()), done, tour)
                else: self.add(waits, fam, score > self.record + 150, value=score)
        rows = [r for x in a.lines or [] for f in glob.glob(x) for r in open(f) if r[:1].isdigit() and int(r.split('\t')[0]) >= a.from_minutes]
        self.random.shuffle(rows)
        self.lines = [rows[i:i + 400] for i in range(0, len(rows), 400)]
        self.say(f'record {self.record}; {len(self.to_bound)} plans to start with, {len(rows)} lines')

    def report(self):
        n, total = self.n, sum(self.spent.values()) + 1e-9
        top = heapq.nlargest(4, self.plans.values(), key=lambda p: p['score'])
        self.say(f'{(time.time() - self.t0) / 60:.0f} min, record {self.record}: {n["plans"]} plans, {n["possible"]} possible, {n["look"]} looked at, {n["left"]} left, {n["solve"]} solved '
                 f'({n["infeasible"]} without a tour, {n["timelimit"]} open), tours {sorted(self.tours.items(), reverse=True)[:4]}; waiting {len(self.to_bound)}/{len(self.to_look)}/{len(self.to_solve)}; next {[(round(self.plans[x[1]]["bound"]), round(self.plans[x[1]]["room"], 1)) for x in heapq.nsmallest(3, self.to_solve) if x[1] in self.plans]}; '
                 f'time {" ".join(f"{k} {self.spent[k] / total:.0%}" for k in self.SHARE)}; top {[(round(p["bound"]), round(p["number"], 1), round(p["room"], 2), len(p["waits"])) for p in top]}; most room {[(round(p["room"], 2), round(p["bound"])) for p in heapq.nlargest(3, self.plans.values(), key=lambda p: p["room"])]}; {len({p["kind"] for p in self.plans.values()})} kinds')

    def run(self):
        self.load()
        said = saved = time.time()
        while time.time() - self.t0 < self.a.hours * 3600 and not os.path.exists(self.a.out + '/STOP'):
            while len(self.jobs) < self.a.threads + 2 and self.start(): pass
            if not self.jobs: self.say('nothing left to do'); break
            for f in wait(list(self.jobs), timeout=5, return_when=FIRST_COMPLETED)[0]: self.finish(f)
            self.forget()
            if time.time() - said > 60: said = time.time(); self.report()
            if time.time() - saved > 300: saved = time.time(); self.save()
        self.report()
        self.save()
        if os.path.exists(self.a.out + '/STOP'): os.remove(self.a.out + '/STOP')
        for p in list(self.pool._processes.values()): p.kill()       # whatever they are doing is lost, but never much
        os._exit(0)


if __name__ == '__main__':
    A = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    A.add_argument('--out', required=True, help='folder of the run')
    A.add_argument('--threads', type=int, default=os.cpu_count())
    A.add_argument('--hours', type=float, default=10)
    A.add_argument('--start', nargs='*', help='files with plans, instead of data/plans.json or DIR/state.json')
    A.add_argument('--lines', nargs='*', help='archive.tsv files of build/boards: their plans take part too')
    A.add_argument('--from-minutes', type=int, default=9900, help='lines with fewer minutes are left out')
    A.add_argument('--best', type=int, default=0, help='minutes to beat (default: the best tour in data/tours)')
    A.add_argument('--margin', type=float, default=6.5, help='the bound for the right number of waits is so many minutes above the best tour of a plan (6 to 9 so far)')
    A.add_argument('--level', type=int, default=0, help='look only at tours whose dance starts at this level. The best tours all start it at -20, so --level -20 is a search for a few more minutes; without a level it goes for the plans with the most room for one more upper wait')
    A.add_argument('--below', type=int, default=0, help='also find tours that are so many minutes shorter than the record; plans with such a tour are changed first')
    A.add_argument('--spare', type=float, default=-9, help='with --level: plans with fewer upper waits to spare are not solved; the plans with known tours had 0.5 to 2.5')
    A.add_argument('--weight', type=float, default=12, help='with --level: what an upper wait to spare counts, in minutes')
    A.add_argument('--room', type=float, default=.6, help='upper waits that the bound must have to spare; known tours had 0.7 to 1.7')
    A.add_argument('--steps', type=int, default=3, help='most changes at once')
    A.add_argument('--tries', type=int, default=100000, help='random changes per job, times the number of steps')
    A.add_argument('--look', type=float, default=3, help='seconds for the quick look at each number of waits')
    A.add_argument('--solve', type=float, default=120, help='seconds for the exact solution; four times as much in a second attempt')
    A.add_argument('--seed', type=int, default=1)
    Search(A.parse_args()).run()
