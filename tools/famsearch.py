#!/usr/bin/env python3
"""Family search: an automated search over tour *families* (which squares sit in the dance and in what order),
with large-neighbourhood search (LNS) only as the inner step that realises and measures each family.

Why: every record since 8,609 came from a new family, not from tweaking a tail. The 8,812/8,830 family (F5) was
found by hand: ban the record's e-file sits, let penalised LNS rebuild the dance on the d-file, then run plain LNS on
the new tour alone (subagents/families/NOTES.md). This script runs that loop automatically and at scale.

  - A family is keyed by the sitter side of each of the 32 opposite pairs ('<' the smaller-named square sits >= 2
    times in the dance, '>' the other, 'B' both, '-' neither) plus the order of the sitting blocks.
  - Explore trial (one CPU thread, ~12 min): pick a parent family (high score, few trials so far), make a structural
    penalty, run penalised LNS (bin dlns, --pen) from the parent's best tour, then plain LNS from the best tour that
    has no penalised sit, with that tour as the only donor (so it cannot fall back to the parent). Penalties:
      flip   - ban sits (>= 40 min) on 1-6 king-connected sitter squares from the dance start: those pairs must sit on
               the other side or not at all (F1 -> F5 was a 4-pair flip of the d/e file);
      order  - ban a sitting block before or after its current place (F5 -> F6 moved the d-file block to the front);
      climb  - ban the climb's waits on 1-2 squares before the dance (a different climb spends different visits);
      cross  - plain LNS from the parent with the best tours of two other families as crossover donors.
  - Exploit: a family within --promote of the best gets plain-LNS seeds from its best tour (donors: its own tours)
    until --quota seeds in a row find nothing.
  - Every result enters the archive under its own key. Any tour above the record that tools/check_tour.py accepts
    (legal, <= 3 visits, every wait necessary) is written to NEW_RECORD_<minutes>.txt at once.

v2 (runs/fam2): the merge (the early sits that coalesce the points into two big same-altitude groups) is part of the
family key and of the proposals, because fam1's biggest jump (9,080 -> 9,268) was a new merge (groups 36-37 vs 31):
  - anatomy adds G (largest group), mend (first sit at/after ds-8 whose group reaches 0.85 G), msq (squares of the
    sits in [ds-8, mend]) and the climb (wait squares before ds-8); family distance adds 2 x merge distance
    (|msq symmetric difference| + |G difference|); merge classes (leader clustering, merge distance <= 3) are niches:
    the best family of each of the top --niches classes gets exploit seeds, and --class-pick of the parents are drawn
    class-first.
  - new proposals: merge (ban 1-2 merge squares in the merge window), transplant (ban the parent's sitters on the
    pairs where another top family sits on the other side, from the merge end on: new merge + other sitters), graft
    (bin dlns2 --graft: a donor's prefix resynced into a tour, the SA starts from the child: climb grafts from tours with
    another climb, merge grafts from another merge class, dance grafts of the parent's merge into another family's
    dance); climb bans run longer with focus on the climb, and climb/merge trials also run plain LNS from the
    penalised best (fam1's merge came from a seed on a failed climb trial's penalised tour).

  g++ -O3 -march=native -std=c++17 -o build/dlns subagents/families/bin/dlns.cpp
  g++ -O3 -march=native -std=c++17 -o build/dlns2 src/dlns2.cpp
  .venv/bin/python tools/famsearch.py --run runs/fam2 --hours 10 --workers 22 --init-from runs/fam1
"""
import argparse
import glob
import hashlib
import json
import math
import os
import random
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from sim import MAIN_ROWS, init_alt, parse, name, apply_wait  # noqa: E402

SQ = [chr(97 + x) + str(y + 1) for y in range(8) for x in range(8)]
PAIRS = sorted({tuple(sorted((s, name((7 - parse(s)[0], 7 - parse(s)[1]))))) for s in SQ if s not in ('a1', 'h8')})
STOP = False


def tour_line(path):
    for l in open(path):
        if '(' in l:
            return l.strip()
    return None


def rule_valid(line):
    """legal, <= 3 visits and both user rules (gt and ceil) exactly (tools/rule_check.py)"""
    from rule_check import check_text, moves_of as rc_moves
    try:
        r = check_text([(t, q) for t, q in rc_moves(line)])
    except Exception:
        return False
    return bool(r.get('legal') and r.get('ceil') and r.get('gt'))


def free_waits(line):
    """Waits whose next jump stays legal if the wait is a little longer (the target sinks with the knight's group).
    The user's rule since fam3: no free waits (with them the score has no upper bound)."""
    from fractions import Fraction
    from sim import legal_jump
    mv = moves_of(line)
    alt = init_alt(MAIN_ROWS)
    pos = parse('a1')
    out = []
    for i, (w, q) in enumerate(mv):
        Q = parse(q)
        if w > 0:
            a2 = dict(alt)
            apply_wait(pos, Fraction(w) + Fraction(1, 997), a2, 8)
            if legal_jump(pos, Q, a2):
                out.append(i + 1)
        apply_wait(pos, w, alt, 8)
        pos = Q
    return out


def dance_start(mv):
    """Index of the first wait of the leapfrog dance: from there on every wait sinks its group by 3-4 units with
    >= 12 points (zero waits allowed in between)."""
    alt = init_alt(MAIN_ROWS)
    pos = parse('a1')
    rec = []
    for i, (w, q) in enumerate(mv):
        n = apply_wait(pos, w, alt, 8)
        rec.append((i, w, n))
        pos = parse(q)
    ok_from = len(mv)
    for i, w, n in reversed(rec):
        if w == 0:
            continue
        if n >= 12 and w in (3 * n, 4 * n):
            ok_from = i
        else:
            break
    return ok_from


def moves_of(line):
    return [(int(a), b) for a, b in re.findall(r'\((\d+),\s*([a-h][1-8])\)', line)]


def anatomy(line):
    """sits (move index, square, minutes, group size), dance start, pair-side key, block signature, minutes."""
    mv = moves_of(line)
    alt = init_alt(MAIN_ROWS)
    pos = parse('a1')
    T = 0
    sits, waits = [], []
    for i, (w, q) in enumerate(mv):
        n = apply_wait(pos, w, alt, 8)
        if w > 0:
            waits.append((i, name(pos), w))
        if w >= 40:
            sits.append((i, name(pos), w, n))
        T += w
        pos = parse(q)
    ds = next((i for i, s, w, n in sits if w >= 60 and i > 40), len(mv))
    cnt = {}
    for i, s, w, n in sits:
        if i >= ds:
            cnt[s] = cnt.get(s, 0) + 1
    side = []
    for a, b in PAIRS:
        ca, cb = cnt.get(a, 0) >= 2, cnt.get(b, 0) >= 2
        side.append('B' if ca and cb else '<' if ca else '>' if cb else '-')
    blocks = []
    for i, s, w, n in sits:
        if w < 60:
            continue
        if blocks and (s in blocks[-1] or len(blocks[-1]) < 2):
            blocks[-1].add(s)
        else:
            blocks.append({s})
    sig = ' '.join('/'.join(sorted(b)) for b in blocks)
    sitters = sorted(s for s, c in cnt.items() if c >= 2)
    G = max((n for i, s, w, n in sits), default=0)
    mend = next((i for i, s, w, n in sits if i >= ds - 8 and n >= 0.85 * G), ds)
    msq = sorted({s for i, s, w, n in sits if ds - 8 <= i <= mend})
    climb = ' '.join(s for i, s, w in waits if i < ds - 8)
    return dict(T=T, n=len(mv), ds=ds, side=''.join(side), sig=sig, sitters=sitters, sits=sits, waits=waits,
                G=G, mend=mend, msq=msq, climb=climb)


def flips(a, b):
    return sum(x != y for x, y in zip(a, b))


def lcs(a, b):
    m = [0] * (len(b) + 1)
    for x in a:
        prev = 0
        for j, y in enumerate(b):
            cur = m[j + 1]
            m[j + 1] = prev + 1 if x == y else max(m[j + 1], m[j])
            prev = cur
    return m[-1]


def fam_dist(s1, g1, s2, g2):
    """4 x pair-side flips + block-order distance (blocks not in the longest common subsequence). Calibrated on the
    known tours: variants inside F1 or F5 are 0-9 apart, F5 vs F6 20, F1 vs F5 60, F1 vs X1 23."""
    a, b = g1.split(), g2.split()
    return 4 * flips(s1, s2) + len(a) + len(b) - 2 * lcs(a, b)


def mdist(m1, g1, m2, g2):
    """merge distance: squares in one merge but not the other + difference of the largest group"""
    return len(set(m1) ^ set(m2)) + abs(g1 - g2)


def desc(an):
    return [an['side'], an['sig'], an['msq'], an['G']]


def fam_dist2(x, y):
    """family distance v2 on desc() lists: v1 distance + 2 x merge distance"""
    return fam_dist(x[0], x[1], y[0], y[1]) + 2 * mdist(x[2], x[3], y[2], y[3])


def climb_dist(c1, c2):
    a, b = c1.split(), c2.split()
    return len(a) + len(b) - 2 * lcs(a, b)


def king_adj(s, t):
    p, q = parse(s), parse(t)
    return max(abs(p[0] - q[0]), abs(p[1] - q[1])) == 1


class Search:
    def __init__(self, a):
        self.a = a
        self.run = a.run = os.path.abspath(a.run)
        os.makedirs(os.path.join(self.run, 'jobs'), exist_ok=True)
        os.makedirs(os.path.join(self.run, 'tours'), exist_ok=True)
        self.statef = os.path.join(self.run, 'state.json')
        self.rng = random.Random(a.seed)
        self.fam = {}      # key -> family record
        self.tried = set()  # (parent key, penalty) already proposed
        self.jobs = []     # running
        self.nid = 0
        self.ntrials = 0
        self.record = self.record_minutes()
        self.ref_side = None
        self.mcls = {}     # merge class -> [msq, G] of its leader
        self.tstats = {}   # proposal type -> trials, new families, best result
        if os.path.exists(self.statef):
            st = json.load(open(self.statef))
            self.fam, self.nid, self.ntrials = st['fam'], st['nid'], st['ntrials']
            self.tried = set(tuple(x) for x in st['tried'])
            self.mcls, self.tstats = st.get('mcls', {}), st.get('tstats', {})
            self.log(f'resumed: {len(self.fam)} families, {self.ntrials} trials')

    # ---------------------------------------------------------------- bookkeeping
    def log(self, m):
        line = f'[{time.strftime("%m-%d %H:%M:%S")}] {m}'
        print(line, flush=True)
        with open(os.path.join(self.run, 'events.log'), 'a') as f:
            f.write(line + '\n')

    def save_state(self):
        tmp = self.statef + '.tmp'
        json.dump(dict(fam=self.fam, nid=self.nid, ntrials=self.ntrials, tried=sorted(self.tried), mcls=self.mcls,
                       tstats=self.tstats), open(tmp, 'w'))
        os.replace(tmp, self.statef)

    def record_minutes(self):
        d = os.path.join(ROOT, 'data', 'tours')
        best = max(int(open(os.path.join(d, f)).readline()) for f in os.listdir(d) if f.startswith('record_'))
        if self.a.rules:
            best = max([best] + [int(f[6:-4]) for f in os.listdir(d) if f.startswith('rules_') and f[6:-4].isdigit()])
        return best

    def key(self, an):
        """the family of the nearest member tour if within --same, else a new family key"""
        best, bk = 1e9, None
        x = desc(an)
        for k, f in self.fam.items():
            for m in f['members']:
                d = fam_dist2(x, m)
                if d < best:
                    best, bk = d, k
        if best < self.a.same:
            return bk
        self.nfam = getattr(self, 'nfam', len(self.fam)) + 1
        return f'F{len(self.fam) + 1:03d}'

    def mclass(self, an):
        best, bc = 99, None
        for c, (m, g) in self.mcls.items():
            d = mdist(an['msq'], an['G'], m, g)
            if d < best:
                best, bc = d, c
        if best <= self.a.mclass_d:
            return bc
        c = f'M{len(self.mcls) + 1:02d}'
        self.mcls[c] = [an['msq'], an['G']]
        return c

    def classes(self):
        """merge class -> (best minutes, family key) for the top --niches classes within --niche-window of the best"""
        cl = {}
        for k, f in self.fam.items():
            if f['path'] and f['best'] > cl.get(f['mc'], (0, ''))[0]:
                cl[f['mc']] = (f['best'], k)
        g = self.gbest()
        top = sorted(((v, c) for c, v in cl.items() if v[0] >= g - self.a.niche_window), reverse=True)[:self.a.niches]
        return {c: v for v, c in top}

    def add_tour(self, path, origin, parent=None, post=True):
        """Store a tour (file with the tour line) in the archive; returns (key, minutes, improved family best)."""
        if path and not os.path.exists(path) and path.endswith('best.txt') and os.path.exists(path + '.elite'):
            path = path + '.elite'  # dlns writes --out only when it improves on the start; its elite dump always
        line = tour_line(path) if path and os.path.exists(path) else None
        if not line:
            return None, 0, False
        if (not rule_valid(line)) if self.a.rules else free_waits(line):
            self.nfree = getattr(self, 'nfree', 0) + 1
            return None, 0, False
        an = anatomy(line)
        k = self.key(an)
        h = hashlib.md5(line.encode()).hexdigest()[:8]
        dst = os.path.join(self.run, 'tours', f'{an["T"]}_{h}.txt')
        if not os.path.exists(dst):
            open(dst, 'w').write(f'{an["T"]}\n{line}\n')
        f = self.fam.get(k)
        if f is None:
            f = self.fam[k] = dict(best=0, path='', side=an['side'], sig=an['sig'], sitters=an['sitters'], ds=an['ds'],
                                   tours=[], members=[], origin=origin, parent=parent, trials=0, seeds_since=0, seeds=0,
                                   first=an['T'], born=time.time(), msq=an['msq'], G=an['G'], mend=an['mend'],
                                   climb=an['climb'], mc=self.mclass(an))
        if dst not in f['tours']:
            f['tours'].append(dst)
            f['tours'] = sorted(f['tours'], key=lambda p: -int(os.path.basename(p).split('_')[0]))[:8]
            if len(f['members']) < 12:
                f['members'].append(desc(an))
        improved = an['T'] > f['best']
        if improved:
            f.update(best=an['T'], path=dst, ds=an['ds'], sitters=an['sitters'], side=an['side'], sig=an['sig'],
                     msq=an['msq'], G=an['G'], mend=an['mend'], climb=an['climb'], mc=self.mclass(an))
            f['seeds_since'] = 0
            # no drift: keep only members near the new best
            x = desc(an)
            f['members'] = [m for m in f['members'] if fam_dist2(m, x) <= 2 * self.a.same]
            if x not in f['members']:
                f['members'].append(x)
        if an['T'] > self.record:
            self.check_record(line, an['T'], origin)
        if improved and post and self.a.rules and self.a.maxsink and not str(origin).startswith('init:'):
            self.maxsink_pass(dst, an['T'], origin, parent)
        return k, an['T'], improved

    def maxsink_pass(self, path, T, origin, parent):
        """user 2026-12-16: every new family best gets the max-sink pass (tools/maxsink.py: each free sink and
        in-group hop tried at 0..40 units in 1/6 steps, later waits re-pinned, rule-checked); a longer tour joins the archive"""
        import maxsink
        try:
            r = maxsink.improve(maxsink.tours_in(open(path).read())[0])
        except Exception as e:
            self.log(f'maxsink on {T} failed: {e!r}')
            return
        if not r['steps']:
            return
        line = maxsink.line_of(r['moves'])
        if any(t.denominator != 1 for t, _ in r['moves']):
            # fractional waits: the archive and the engines take whole minutes only; keep the tour beside the run
            T2 = float(r['T'])
            out = os.path.join(self.run, f'maxsink_fractional_{T2:.4f}.txt')
            open(out, 'w').write(f'{T2}\n{line}\n# from {path}: {"; ".join(r["steps"])}\n')
            self.log(f'maxsink: {T} -> {T2:.4f} with fractional waits ({"; ".join(r["steps"])}) -> {out}')
            if T2 > self.record and rule_valid(line):
                rec = os.path.join(self.run, f'NEW_RECORD_{T2:.4f}.txt')
                open(rec, 'w').write(f'{T2}\n{line}\n')
                self.log(f'NEW RECORD {T2:.4f} under the rules (best known {self.record}) from maxsink on {origin}')
            return
        out = path.replace('.txt', '_maxsink.txt')
        open(out, 'w').write(f'{int(r["T"])}\n{line}\n')
        k2, T3, imp2 = self.add_tour(out, f'{origin} +maxsink', parent, post=False)
        self.log(f'maxsink: {T} -> {T3} in {k2} ({"; ".join(r["steps"])})')

    def check_record(self, line, T, origin):
        out = os.path.join(self.run, f'NEW_RECORD_{T}.txt')
        if os.path.exists(out) or ((not rule_valid(line)) if self.a.rules else free_waits(line)):
            return
        if self.a.rules:  # rule_valid already checked legality, visits and both rules exactly
            open(out, 'w').write(f'{T}\n{line}\n')
            self.log(f'NEW RECORD {T} under the rules (best known {self.record}) from {origin}')
            return
        from check_tour import check
        try:
            ok, TT, mv, bad = check(line, show=False)
        except Exception as e:
            self.log(f'check of {T} failed: {e}')
            return
        if ok and int(TT) == T and mv <= 3 and not bad:
            open(out, 'w').write(f'{T}\n{line}\n')
            self.log(f'NEW RECORD {T} (record was {self.record}) from {origin}')
        else:
            self.log(f'candidate {T} from {origin} REJECTED by check_tour: ok={ok} T={TT} maxvisits={mv} unnecessary={bad}')

    def stat(self, ptype, T, new, k):
        s = self.tstats.setdefault(ptype, dict(trials=0, new=0, best=0, bestk='', n_above=0))
        s['trials'] += 1
        s['new'] += bool(new)
        s['n_above'] += T >= self.gbest() - 100
        if T > s['best']:
            s['best'], s['bestk'] = T, k

    def gbest(self):
        return max((f['best'] for f in self.fam.values()), default=0)

    # ---------------------------------------------------------------- jobs
    def launch(self, kind, start, donors, iters, rules=(), sitmin=40, xover=0, meta=None, focus=(1, 150, 0.85), graft=None, pen=None):
        if STOP:  # shutting down: a finishing pen job must not start its LNS stage (it would be orphaned)
            return None
        self.nid += 1
        jid = f'{self.nid:05d}_{kind}'
        d = os.path.join(self.run, 'jobs', jid)
        os.makedirs(d, exist_ok=True)
        out = os.path.join(d, 'best.txt')
        seed = self.rng.randrange(1, 1 << 30)
        cmd = ['nice', '-n', '5', self.a.dlns2, '--tours', *donors, '--start', start, '--xover', str(xover), '--seed', str(seed),
               '--t0', '40', '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8', '--skel', '0.5',
               '--reroute', '0.05', '--free', str(self.rng.choice(self.free_choices)) if self.a.rules else '0',
               '--iters', str(iters), '--time', str(self.a.job_time), '--focus', *map(str, focus), '--out', out]
        if self.a.rules:
            cmd += ['--rule', 'ceil']  # rplns: free sinks only if they pass the ceil rule (probes)
        if self.a.engine_extra:
            cmd += self.a.engine_extra.split()  # e.g. build/rqlns --frac 3 --fracu 6 (fractional heights)
        if graft:
            cmd += ['--graft', str(graft[0]), str(graft[1])]
        if rules:
            cmd += ['--pen', str(pen or self.a.pen), '--sitmin', str(sitmin)]
            for r in rules:
                cmd += ['--rule', r]
        logf = open(os.path.join(d, 'log.txt'), 'w')
        p = subprocess.Popen(cmd, stdout=logf, stderr=subprocess.STDOUT, cwd=d)
        job = dict(id=jid, kind=kind, dir=d, out=out, proc=p, logf=logf, t0=time.time(), meta=meta or {}, rules=list(rules))
        self.jobs.append(job)
        return job

    def finish(self, job):
        job['logf'].close()
        m = job['meta']
        kind = job['kind']
        dt = (time.time() - job['t0']) / 60
        if kind == 'pen':  # stage 1 done: plain LNS from the best tour without a penalised sit
            feas = job['out'] + '.feas_best.txt'
            self.add_tour(job['out'], job['id'], m['parent'])  # may contain penalised sits; still a tour
            k, T, _ = self.add_tour(feas, job['id'], m['parent'])
            pen_T = 0
            rx = dict(focus=(1, 200, 0.6)) if m['ptype'] == 'visit' else {}
            rit = self.a.visit_relax_iters if m['ptype'] == 'visit' else self.a.lns_iters
            if m['ptype'] in ('climb', 'merge', 'transplant', 'visit') and os.path.exists(job['out']):
                # also plain LNS from the penalised best (a legal tour; fam1's merge came from one)
                pen_T = int(open(job['out']).readline())
                if not (k is not None and pen_T == T):
                    src2 = os.path.join(job['dir'], 'penbest.txt')
                    open(src2, 'w').write(open(job['out']).read())
                    self.launch('lns', src2, [src2], rit, meta=dict(parent=m['parent'], raw=pen_T, ptype=m['ptype'],
                                desc=m['desc'] + ' (penalised best)', pbest=m['pbest']), **rx)
            if k is None:
                self.log(f'{job["id"]} {m["ptype"]} {m["desc"]} on {m["pbest"]}: no tour without penalised sits'
                         f'{" (LNS from the penalised best " + str(pen_T) + ")" if pen_T else ""} ({dt:.0f} min)')
                return
            fk = self.fam[k]
            self.log(f'{job["id"]} {m["ptype"]} {m["desc"]} on {m["pbest"]}: raw {T} in {k}'
                     f'{" (NEW)" if fk["origin"] == job["id"] else ""} ({dt:.0f} min)')
            src = os.path.join(job['dir'], 'raw.txt')
            open(src, 'w').write(open(feas).read())
            self.launch('lns', src, [src], rit, meta=dict(parent=m['parent'], raw=T, ptype=m['ptype'], desc=m['desc'],
                                                         pbest=m['pbest']), **rx)
        elif kind in ('lns', 'cross', 'graft'):
            k, T, imp = self.add_tour(job['out'], job['id'], m['parent'])
            self.ntrials += 1
            if kind == 'graft':
                try:
                    m['raw'] = max(int(x) for x in re.findall(r'graft donor \d+ .*: best (-?\d+)', open(os.path.join(job['dir'], 'log.txt')).read()))
                except ValueError:
                    m['raw'] = '-'
            if k is None:
                self.log(f'{job["id"]} trial {m["ptype"]} {m["desc"]} on {m["parent"]} {m["pbest"]}: no tour ({dt:.0f} min)')
                return
            f = self.fam[k]
            self.stat(m['ptype'], T, f['origin'] == job['id'], k)
            ps = self.fam[m['parent']]['side']
            self.log(f'{job["id"]} trial {m["ptype"]} {m["desc"]} on {m["parent"]} {m["pbest"]}: raw {m.get("raw", "-")} -> {T} in {k} '
                     f'({"NEW" if f["origin"] == job["id"] else "best " + str(f["best"])}; {flips(f["side"], ps)} pair flips vs parent, '
                     f'{flips(f["side"], self.ref_side)} vs 8,830; merge {f["mc"]} G {f["G"]}) | {f["sig"][:90]} ({dt:.0f} min)')
        elif kind == 'seed':
            k, T, imp = self.add_tour(job['out'], job['id'], m['fam'])
            f0 = self.fam[m['fam']]
            f0['seeds'] += 1
            if not (imp and k == m['fam']):
                f0['seeds_since'] += 1
            self.log(f'{job["id"]} seed on {m["fam"]} {m["start_T"]}: -> {T} in {k}{" (improved)" if imp else ""} ({dt:.0f} min)')

    def poll(self):
        for job in list(self.jobs):
            # watch the running jobs' best files for records
            for p in (job['out'], job['out'] + '.feas_best.txt'):
                try:
                    T = int(open(p).readline())
                except Exception:
                    continue
                if T > self.record and not os.path.exists(os.path.join(self.run, f'NEW_RECORD_{T}.txt')):
                    self.check_record(tour_line(p), T, job['id'] + ' (running)')
            if job['proc'].poll() is not None:
                self.jobs.remove(job)
                try:
                    self.finish(job)
                except Exception as e:
                    self.log(f'{job["id"]} finish error: {e!r}')
                self.save_state()

    # ---------------------------------------------------------------- proposals
    def pick_parent(self):
        g = self.gbest()
        if self.rng.random() < self.a.class_pick:
            cl = self.classes()
            if cl:
                mc = self.rng.choice(sorted(cl))
                g = cl[mc][0]
                cand = [(k, f) for k, f in self.fam.items() if f['mc'] == mc and f['best'] >= g - self.a.parent_window / 2 and f['path']]
                w = [math.exp((f['best'] - g) / self.a.parent_temp) / math.sqrt(1 + f['trials']) for k, f in cand]
                return self.rng.choices(cand, weights=w)[0]
        cand = [(k, f) for k, f in self.fam.items() if f['best'] >= g - self.a.parent_window and f['path']]
        w = [math.exp((f['best'] - g) / self.a.parent_temp) / math.sqrt(1 + f['trials']) for k, f in cand]
        return self.rng.choices(cand, weights=w)[0]

    def proposal(self):
        for _ in range(50):
            k, f = self.pick_parent()
            an = anatomy(tour_line(f['path']))
            ds = an['ds']
            mend = an['mend']
            t = self.rng.choices(list(self.weights), weights=list(self.weights.values()))[0]
            sitters = [s for s in an['sitters']]
            focus, iters = (1, 150, 0.85), self.a.pen_iters
            if t == 'flip' and sitters:  # flip: a king-connected set of sitters may not sit from the dance start
                n = self.rng.choices([1, 2, 3, 4, 5, 6], weights=[15, 25, 25, 15, 10, 10])[0]
                S = [self.rng.choice(sitters)]
                while len(S) < n:
                    nb = [s for s in sitters if s not in S and any(king_adj(s, t) for t in S)]
                    if not nb:
                        break
                    S.append(self.rng.choice(nb))
                S.sort()
                rules = [f'{",".join(S)}:{ds}:1000']
                ptype, desc, sitmin = 'flip', ','.join(S), 40
            elif t == 'order':  # order: a sitting block may not sit before (or after) its current place
                big = [(i, s) for i, s, w, n in an['sits'] if w >= 60 and i >= ds]
                if not big:
                    continue
                blocks = []
                for i, s in big:
                    if blocks and (s in blocks[-1][1] or len(blocks[-1][1]) < 2):
                        blocks[-1][1].add(s)
                    else:
                        blocks.append((i, {s}))
                i0, B = self.rng.choice(blocks)
                S = sorted(B)
                if self.rng.random() < 0.5:
                    rules = [f'{",".join(S)}:{ds}:{i0 + 12}']
                    desc = f'{"/".join(S)} later than {i0 + 12}'
                else:
                    rules = [f'{",".join(S)}:{max(ds, i0 - 12)}:1000']
                    desc = f'{"/".join(S)} before {max(ds, i0 - 12)}'
                ptype, sitmin = 'order', 40
            elif t == 'climb':  # climb: no waits on 1-2 of the climb's waiting squares; long, focused on the climb
                cw = sorted({s for i, s, w in an['waits'] if i < ds - 4})
                if not cw:
                    continue
                S = sorted(self.rng.sample(cw, min(len(cw), self.rng.choice([1, 1, 2]))))
                rules = [f'{",".join(S)}:0:{ds - 4}']
                ptype, desc, sitmin = 'climb', ','.join(S), 1
                focus, iters = (1, ds + 10, 0.9), self.a.climb_iters
            elif t == 'visit':  # visit: hard penalty on prefix ARRIVALS at dance-sitter squares (or a dance-free pair)
                # Each new dance sitter expels its opposite, so the dance gets at most 3 sits per opposite pair (93 for the
                # 31 usable pairs); a prefix visit to a sitter square costs a dance sit, a pair with no sitter costs 3.
                mv = moves_of(tour_line(f['path']))
                d0 = dance_start(mv)
                if not 40 <= d0 <= len(mv) - 40:
                    continue
                arr, dsit = {}, {}
                for i in range(min(d0 - 1, len(mv))):
                    arr[mv[i][1]] = arr.get(mv[i][1], 0) + 1
                for i, s_, w, n_ in an['sits']:
                    if i >= d0:
                        dsit[s_] = dsit.get(s_, 0) + 1
                cand = {x: arr[x] for x in dsit if arr.get(x)}
                for p, q in PAIRS:
                    if not dsit.get(p) and not dsit.get(q) and 'h8' not in (p, q) and 'a1' not in (p, q):
                        for x in (p, q):
                            if arr.get(x):
                                cand[x] = cand.get(x, 0) + 1.5
                ds = d0
                if not cand:
                    continue
                if self.rng.random() < 0.12:  # every dance sitter with a prefix visit (at most 8)
                    S = sorted(sorted((x for x in cand if dsit.get(x)), key=lambda x: -cand[x])[:8])
                    if not S:
                        continue
                else:
                    n = self.rng.choices([1, 2, 3], weights=[50, 35, 15])[0]
                    S = []
                    pool = dict(cand)
                    while pool and len(S) < n:
                        x = self.rng.choices(list(pool), weights=list(pool.values()))[0]
                        S.append(x)
                        del pool[x]
                    S.sort()
                rules = [f'{",".join(S)}:0:{ds}']
                ptype, desc, sitmin = 'visit', f'{",".join(S)} before {ds}', 0
                focus, iters = (1, ds + 20, 0.85), self.a.climb_iters
            elif t == 'merge':  # merge: no sits on 1-2 of the merge's squares in the merge window (or for the rest)
                if not an['msq']:
                    continue
                S = sorted(self.rng.sample(an['msq'], min(len(an['msq']), self.rng.choice([1, 1, 2]))))
                lo, hi = max(0, ds - 8), (mend + 4 if self.rng.random() < 0.7 else 1000)
                rules = [f'{",".join(S)}:{lo}:{hi}']
                ptype, desc, sitmin = 'merge', f'{",".join(S)} in [{lo},{hi})', 40
                focus = (1, mend + 30, 0.85)
            elif t == 'transplant':  # the parent's merge with another top family's sitters
                g = self.gbest()
                cand = [(kk, ff) for kk, ff in self.fam.items() if kk != k and ff['path'] and ff['best'] >= g - self.a.parent_window
                        and flips(ff['side'], an['side']) >= 2]
                if not cand:
                    continue
                kb, fb = self.rng.choices(cand, weights=[math.exp((ff['best'] - g) / 150) for kk, ff in cand])[0]
                ban = []
                for (p, q), sa, sb in zip(PAIRS, an['side'], fb['side']):
                    if sa == sb or sa == '-':
                        continue
                    if sa == '<':
                        ban.append(p)
                    elif sa == '>':
                        ban.append(q)
                    else:  # parent sits on both: ban the one the other family does not use
                        ban.append(p if sb == '>' else q if sb == '<' else self.rng.choice((p, q)))
                ban = [b for b in ban if b in sitters]
                if not ban:
                    continue
                S = sorted(self.rng.sample(ban, min(len(ban), self.rng.choice([len(ban), 6, 4, 3]))))
                rules = [f'{",".join(S)}:{mend + 1}:1000']
                ptype, desc, sitmin = 'transplant', f'{",".join(S)} toward {kb} {fb["best"]}', 40
            elif t == 'graft':
                g = self.gbest()
                mode = self.rng.choice(['climb', 'merge', 'dance', 'dance'])
                if mode == 'climb':  # another climb grafted onto the parent (prefix up to that tour's merge)
                    cand = [(kk, ff) for kk, ff in self.fam.items() if kk != k and ff['path'] and ff['best'] >= 7800
                            and climb_dist(ff['climb'], an['climb']) >= 6]
                elif mode == 'merge':  # another merge class's prefix (climb + merge) onto the parent's dance
                    cand = [(kk, ff) for kk, ff in self.fam.items() if kk != k and ff['path'] and ff['best'] >= g - 500
                            and ff['mc'] != f['mc']]
                else:  # the parent's prefix (climb + merge) onto another family's dance
                    cand = [(kk, ff) for kk, ff in self.fam.items() if kk != k and ff['path'] and ff['best'] >= g - 500
                            and flips(ff['side'], an['side']) >= 2]
                if not cand:
                    continue
                kb, fb = self.rng.choices(cand, weights=[math.exp((ff['best'] - g) / 200) / math.sqrt(1 + ff['trials']) for kk, ff in cand])[0]
                if mode == 'dance':
                    start, donor, pre = fb['path'], f['path'], an
                else:
                    start, donor = f['path'], fb['path']
                    pre = anatomy(tour_line(fb['path']))
                if mode == 'climb':  # the donor's whole climb, up to just before its dance start
                    gk = (max(5, pre['ds'] - 14), pre['ds'] - 2)
                else:  # the whole merge of the prefix tour (through its merge end)
                    gk = (pre['mend'], pre['mend'] + 8)
                desc = f'{mode} {kb} {fb["best"]}'
                if (k, 'graft ' + desc) in self.tried:
                    continue
                self.tried.add((k, 'graft ' + desc))
                f['trials'] += 1
                return dict(ptype='graft', parent=k, f=f, desc=desc, start=start, donors=[donor], graft=gk)
            elif t == 'cross':  # cross: plain LNS from the parent with two other families' bests as crossover donors
                others = [(kk, ff) for kk, ff in self.fam.items() if kk != k and ff['path'] and ff['best'] >= self.gbest() - 600]
                if len(others) < 1:
                    continue
                pick = self.rng.sample(others, min(2, len(others)))
                desc = '+'.join(str(ff['best']) for kk, ff in pick)
                if (k, 'cross ' + desc) in self.tried:
                    continue
                self.tried.add((k, 'cross ' + desc))
                f['trials'] += 1
                return dict(ptype='cross', parent=k, f=f, desc=desc, donors=[f['path']] + [ff['path'] for kk, ff in pick])
            else:
                continue
            sig = (k, ptype + ' ' + ' '.join(rules))
            if sig in self.tried:
                continue
            self.tried.add(sig)
            f['trials'] += 1
            return dict(ptype=ptype, parent=k, f=f, desc=desc, rules=rules, sitmin=sitmin, focus=focus, iters=iters,
                        pen=self.a.visit_pen if ptype == 'visit' else None)
        return None

    def start_explore(self):
        pr = self.proposal()
        if pr is None:
            return False
        f = pr['f']
        meta = dict(parent=pr['parent'], ptype=pr['ptype'], desc=pr['desc'], pbest=f['best'])
        if pr['ptype'] == 'cross':
            self.launch('cross', f['path'], pr['donors'], self.a.lns_iters, xover=1, meta=meta)
        elif pr['ptype'] == 'graft':
            self.launch('graft', pr['start'], pr['donors'], self.a.lns_iters, meta=meta, graft=pr['graft'])
        else:
            self.launch('pen', f['path'], [f['path']], pr['iters'], rules=pr['rules'], sitmin=pr['sitmin'], meta=meta,
                        focus=pr['focus'], pen=pr.get('pen'))
        return True

    def start_exploit(self):
        g = self.gbest()
        running = {}
        for j in self.jobs:
            if j['kind'] == 'seed':
                running[j['meta']['fam']] = running.get(j['meta']['fam'], 0) + 1
        niche = {v[1] for v in self.classes().values()}
        cand = [(f['best'], k) for k, f in self.fam.items() if f['path'] and (
                ((f['best'] >= g - self.a.promote or k in niche) and f['seeds_since'] + running.get(k, 0) < self.a.quota) or
                (f['best'] >= g - self.a.grow and f['seeds'] + running.get(k, 0) < 2))]
        if not cand:
            return False
        T, k = max(cand)
        f = self.fam[k]
        self.launch('seed', f['path'], f['tours'][:6], self.a.seed_iters, meta=dict(fam=k, start_T=T))
        return True

    # ---------------------------------------------------------------- main loop
    def run_loop(self):
        t_end = time.time() + self.a.hours * 3600
        t_rep = 0
        while not STOP and time.time() < t_end:
            self.poll()
            n_seed = sum(j['kind'] == 'seed' for j in self.jobs)
            while len(self.jobs) < self.a.workers and time.time() < t_end - 60:
                if n_seed < self.a.exploit_max and self.start_exploit():
                    n_seed += 1
                    continue
                if not self.start_explore():
                    break
            if time.time() - t_rep > self.a.report_minutes * 60:
                t_rep = time.time()
                self.report()
                self.save_state()
            time.sleep(5)
        self.log('stopping: waiting for running jobs')
        for j in self.jobs:
            j['proc'].terminate()
        for j in list(self.jobs):
            j['proc'].wait()
        self.poll()
        self.report()
        self.save_state()
        self.log(f'done: best {self.gbest()}')

    def report(self):
        fams = sorted(self.fam.values(), key=lambda f: -f['best'])
        kinds = {}
        for j in self.jobs:
            kinds[j['kind']] = kinds.get(j['kind'], 0) + 1
        self.log(f'status: {len(self.jobs)} jobs {kinds}, {self.ntrials} trials, {len(self.fam)} families '
                 f'({sum(f["best"] >= self.gbest() - 100 for f in fams)} within 100 of the best), best {self.gbest()}, '
                 f'{getattr(self, "nfree", 0)} tours with free waits dropped')
        for f in fams[:8]:
            k = next(kk for kk, ff in self.fam.items() if ff is f)
            self.log(f'   {k} {f["best"]} (first {f["first"]}) flips vs 8,830 {flips(f["side"], self.ref_side):2d} merge {f["mc"]} G {f["G"]} '
                     f'trials {f["trials"]:3d} seeds {f["seeds"]:2d} origin {f["origin"]} | {f["sig"][:90]}')
        cl = self.classes()
        self.log('   merge classes: ' + ', '.join(f'{c} {v[0]} ({v[1]}; {" ".join(self.mcls[c][0])} G {self.mcls[c][1]})' for c, v in
                                               sorted(cl.items(), key=lambda kv: -kv[1][0])))
        self.log('   types: ' + ', '.join(f'{t} {s["trials"]} trials {s["new"]} new best {s["best"]} ({s["bestk"]}) near-top {s["n_above"]}'
                                       for t, s in sorted(self.tstats.items())))
        self.record = max(self.record, self.record_minutes())


def main():
    global STOP
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/fam1')
    p.add_argument('--dlns', default=os.path.join(ROOT, 'build', 'dlns'))
    p.add_argument('--dlns2', default=os.path.join(ROOT, 'build', 'dlns2'), help='dlns with --graft (all jobs use it)')
    p.add_argument('--weights', default='flip=.26,order=.13,merge=.16,climb=.08,transplant=.17,graft=.14,cross=.06')
    p.add_argument('--climb-iters', type=int, default=120000)
    p.add_argument('--visit-pen', type=float, default=1000, help='minutes per penalised prefix visit (visit proposals)')
    p.add_argument('--visit-relax-iters', type=int, default=150000, help='plain LNS iterations after a visit trial')
    p.add_argument('--niches', type=int, default=6, help='best family of each of the top N merge classes gets exploit seeds')
    p.add_argument('--niche-window', type=float, default=450)
    p.add_argument('--class-pick', type=float, default=0.4, help='share of parents drawn merge-class first')
    p.add_argument('--mclass-d', type=float, default=3, help='merge distance within a merge class')
    p.add_argument('--init-from', default=None, help='a previous run dir: its families\' tours (>= --init-min) seed the archive')
    p.add_argument('--init-min', type=int, default=8700)
    p.add_argument('--hours', type=float, default=8)
    p.add_argument('--workers', type=int, default=22)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--pen', type=float, default=150, help='minutes charged per penalised sit')
    p.add_argument('--pen-iters', type=int, default=60000, help='penalised LNS iterations (stage 1 of a trial)')
    p.add_argument('--lns-iters', type=int, default=80000, help='plain LNS iterations from the raw tour (stage 2)')
    p.add_argument('--seed-iters', type=int, default=150000, help='exploit: plain LNS iterations per seed')
    p.add_argument('--job-time', type=float, default=3000, help='seconds cap per LNS job')
    p.add_argument('--promote', type=float, default=60, help='families within this of the best get exploit seeds')
    p.add_argument('--quota', type=int, default=4, help='exploit seeds per family without improvement')
    p.add_argument('--grow', type=float, default=250, help='families within this of the best get 2 seeds in any case')
    p.add_argument('--same', type=float, default=14, help='family distance below which a tour joins a family')
    p.add_argument('--exploit-max', type=int, default=8, help='at most this many exploit jobs at once')
    p.add_argument('--parent-window', type=float, default=400)
    p.add_argument('--parent-temp', type=float, default=60)
    p.add_argument('--init', nargs='*', default=None, help='seed tours (default: the known families)')
    p.add_argument('--report-minutes', type=float, default=10)
    p.add_argument('--rules', action='store_true', help='user rules of 2026-12-14 (ceil form): free sinks allowed when a later '
                   'move pins them; engine build/rplns --rule ceil, tours kept iff tools/rule_check.py passes them')
    p.add_argument('--free-choices', default='0,2,4', help='--rules: free-sink units per LNS job, drawn from this list')
    p.add_argument('--no-maxsink', dest='maxsink', action='store_false', help='--rules: skip the max-sink pass on new family bests')
    p.add_argument('--engine-extra', default='', help='extra engine arguments for every LNS job (e.g. "--frac 3 --fracu 6" with --dlns2 build/rqlns)')
    a = p.parse_args()
    os.makedirs(a.run, exist_ok=True)
    json.dump(vars(a), open(os.path.join(a.run, 'args.json'), 'w'), indent=1)
    import signal

    def stop(sig, frm):
        global STOP
        STOP = True
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    if a.rules and a.dlns2 == os.path.join(ROOT, 'build', 'dlns2'):
        a.dlns2 = os.path.join(ROOT, 'build', 'rplns')
    S = Search(a)
    S.free_choices = [int(x) for x in a.free_choices.split(',')]
    S.weights = {kv.split('=')[0]: float(kv.split('=')[1]) for kv in a.weights.split(',')}
    S.ref_side = anatomy(tour_line(os.path.join(ROOT, 'data', 'tours', 'record_8830.txt')))['side']
    if not S.fam:
        init = a.init or ([os.path.join(ROOT, 'data', 'tours', f) for f in os.listdir(os.path.join(ROOT, 'data', 'tours'))
                           if f.startswith(('record_', 'strict_')) and int(re.findall(r'\d+', f)[0]) >= 8100]
                          + glob.glob(os.path.join(ROOT, 'subagents', 'families', 'keep', '*.txt'))
                          + [os.path.join(ROOT, 'subagents', 'families', x) for x in
                             ('lns/LF7b_s72_best.txt', 'pol/PX1_best.txt', 'pol/PX3f_best.txt', 'lns/LY6b_s82_best.txt',
                              'pol/PF3_8166_best.txt', 'pol/PF2_8348_best.txt')])
        if a.init_from:
            st0 = json.load(open(os.path.join(a.init_from, 'state.json')))
            init = sorted({p for f in st0['fam'].values() for p in f['tours']
                           if int(os.path.basename(p).split('_')[0]) >= a.init_min} |
                          {os.path.join(ROOT, 'data', 'tours', f) for f in os.listdir(os.path.join(ROOT, 'data', 'tours'))
                           if f.startswith(('record_', 'strict_')) and int(re.findall(r'\d+', f)[0]) >= 8100},
                          key=lambda p: -int(open(p).readline().split()[0]) if open(p).readline().strip().isdigit() else 0)
        for pth in init:
            if os.path.exists(pth):
                S.add_tour(pth, 'init:' + os.path.relpath(pth, ROOT))
        S.log(f'record {S.record}; archive initialised with {len(S.fam)} families from {len(init)} tours; best {S.gbest()}')
        S.save_state()
    S.report()
    S.run_loop()


if __name__ == '__main__':
    main()
