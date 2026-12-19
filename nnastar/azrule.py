#!/usr/bin/env python3
"""AlphaZero-style search for the longest tour under the user's rules of 2026-12-14 (every sink necessary: some longer
wait breaks the tour, and no wait can be lengthened without limit), on the tree of src/mz3.cpp (build/libmz3.so):
mz2's strict moves + free sinks of 1-4 units before a knight hop to a level square; every finish holding a free sink is
checked exactly (ceil form) and is a dead end if it fails. Cycle (user 2026-12-15): a fresh tree guided by the network
(--train-every-min) -> diverse promising tours from it (mz2_sites) -> deep rule-aware searches from the best of them
(--round-push-min, the tree paused: build/rplns prefix search scored by the best tour's dance, build/rulelns whole-tour
LNS with the best rule tours as donors, both --rule ceil) -> training on all positions (tree rows, the deep searches'
tours, the best rule tours) -> a fresh tree again with every verified tour imported. Below: azloop.py's description.

AlphaZero-style search on one shared tree that keeps learning (src/mz2.cpp), for the longest STRICT tour.

  1. Pretraining corpus (no record tours): strict tours of 0-6,400 minutes (runs/azl1/corpus: early sessions'
     curriculum tours and NRPA completions of them, 350 per 250-minute band), every position labelled with the best
     tour through it, plus random branch-offs from those tours: positions that get stuck are labelled 0 where
     dead_lookahead PROVES them dead. The network (AZNet2:
     policy + "can it finish" + "minutes to come") is pretrained on it, stratified by value band.
  2. Search: --games cursors walk ONE tree from a1 (PUCT with max backups, root noise, every legal move tried once at a
     cursor, a per-game exploration constant, forks of close alternatives). Every h8 reached is a real tour; the best
     is verified (check_tour + no free waits) and saved, NEW_RECORD_<minutes>.txt if it beats the strict record.
  3. Every --train-every-min minutes: sample rows from the live tree (mz2_harvest: value labels only from verified
     facts, i.e. the best tour found below a node or a proven dead end; policy targets from visit counts), forward-test
     the current network on them, train on the replay buffer (plus a little of the corpus), and publish the new network.
     The tree is kept: nodes evaluated by an older network are re-evaluated when the search next passes them.
     Pruning (when the node array fills) drops the least recently visited branches first, keeps branches holding good
     verified finishes longer, and a pruned move can always be searched again.
  4. A governor holds GPU utilisation near --gpu-util and backs off on GPU/CPU temperature (sleep between steps);
     CPU and RAM are capped by the systemd scope the launch script uses.

  .venv/bin/python -m nnastar.azloop --run runs/azl1
"""
import argparse
import copy
import ctypes as C
import json
import math
import os
import shlex
import signal
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import torch
import torch.nn.functional as F

from .lib import ROOT
from .model import AZNet2, featurize, fut_loss, n_params, search_value2, unpack, FUT_SCALE

sys.path.insert(0, os.path.join(ROOT, 'tools'))
DEV = 'cuda'
NA = 56  # src/mz3.cpp: 24 strict moves + 32 free sinks
ROW = 448
ROW_DTYPE = np.dtype([('s', 'u1', (204,)), ('pi', '<f4', (NA,)), ('z', '<f4'), ('q', '<f4'), ('legal', '<u8'), ('kind', '<u4')])
assert ROW_DTYPE.itemsize == ROW
STOP = False

CORPUS = ['runs/azl1/corpus/corpus_tours.txt']  # 9,100 strict tours of 0-6,400 minutes (make_corpus.py there)


def _sigint(sig, frm):
    global STOP
    if STOP:
        raise KeyboardInterrupt
    STOP = True
    print('\nstopping...', flush=True)


def load_lib(path):
    L = C.CDLL(path)
    vp, d, i, i64, u = C.c_void_p, C.c_double, C.c_int, C.c_longlong, C.c_uint
    for name, res, args in [('mz2_init', None, [i, u, d]), ('mz2_reset', None, []), ('mz2_set', i, [C.c_char_p, d]),
                            ('mz2_step_range', None, [i, i, vp, vp, vp]), ('mz2_stats', None, [vp]),
                            ('mz2_best', i, [C.c_char_p, i]), ('mz2_check', None, [vp]),
                            ('mz2_harvest', i64, [vp, i64, d, vp, i, d, u, vp]),
                            ('mz2_corpus', i64, [C.c_char_p, i, i, i, i, u, vp, i64, vp]),
                            ('mz2_sites', i64, [i, i, i, d, C.c_char_p, vp]), ('mz2_sites_load', i64, [C.c_char_p]),
                            ('mz2_import', i64, [C.c_char_p, vp])]:
        f = getattr(L, name)
        f.restype, f.argtypes = res, args
    return L


def verify(text):
    """(ok, minutes or error, number of free sinks): a legal tour (check_tour: at most 3 visits) whose every free sink
    passes the user's rule in its ceil form, hence also the gt form (tools/rule_check.py, exact Fractions)."""
    from check_tour import check
    from rule_check import moves_of, check_text
    try:
        ok, T, mv, bad = check(text, show=False)
        r = check_text(moves_of(text))
        nf = len(r.get('notpinned', {})) if r.get('legal') else -1
        return bool(ok) and mv <= 3 and bool(r.get('legal')) and bool(r.get('ceil')) and bool(r.get('gt')), int(T), nf
    except Exception as e:
        return False, str(e), -1


def record_minutes():
    """the best tour so far under the rules: data/tours/rules_<T>.txt, and the strict records (record_*: strict tours
    pass the rules)"""
    d = os.path.join(ROOT, 'data', 'tours')
    best = max(int(open(os.path.join(d, f)).readline()) for f in os.listdir(d) if f.startswith('record_') and f.endswith('.txt'))
    for f in os.listdir(d):
        if f.startswith('rules_') and f.endswith('.txt') and f[6:-4].isdigit():
            best = max(best, int(f[6:-4]))
    return best


def tour_pairs(path):
    """(minutes, tour) of every complete tour in a file of any of our formats (pairs, "T tour" lines, # comments)"""
    from rule_check import moves_of
    out = []
    try:
        lines = open(path, errors='ignore').read().split('\n')
    except OSError:
        return out
    prev = ''
    for line in lines:
        if '(' in line and line.rstrip().endswith('h8)'):
            k = line.index('(')
            head = line[:k].strip()
            T = int(head) if head.isdigit() else int(prev) if prev.strip().isdigit() else None
            t = line[k:].strip()
            if T is None:
                from fractions import Fraction
                T = int(sum(Fraction(x) for x, _ in moves_of(t)))
            out.append((T, t))
        prev = line
    return out


def rss_gb():
    for line in open('/proc/self/status'):
        if line.startswith('VmRSS'):
            return int(line.split()[1]) / 1e6
    return 0.0


class Governor(threading.Thread):
    """Reads GPU utilisation/temperature (nvidia-smi, every second) and CPU Tctl, and sets `pause`, the seconds to sleep
    after each search step pair: up when GPU utilisation is above target or anything runs hot, down when there is room."""

    def __init__(self, util, gpu_temp, cpu_temp):
        super().__init__(daemon=True)
        self.util_t, self.gpu_t, self.cpu_t = util, gpu_temp, cpu_temp
        self.pause = 0.0
        self.pmax = 0.25  # lowered during a push so the search keeps a share while NRPA takes the rest of the heat
        self.lock = threading.Lock()
        self.win = []  # (util, gtemp, ctemp, power, mem)
        self.hist = []
        self.cpu_path = None
        for h in sorted(os.listdir('/sys/class/hwmon')):
            try:
                if open(f'/sys/class/hwmon/{h}/name').read().strip() == 'k10temp':
                    self.cpu_path = f'/sys/class/hwmon/{h}/temp1_input'
            except OSError:
                pass

    def cpu_temp(self):
        try:
            return int(open(self.cpu_path).read()) / 1000 if self.cpu_path else 0.0
        except OSError:
            return 0.0

    def run(self):
        p = subprocess.Popen(['nvidia-smi', '--query-gpu=utilization.gpu,temperature.gpu,power.draw,memory.used',
                              '--format=csv,noheader,nounits', '-lms', '1000'], stdout=subprocess.PIPE, text=True)
        last = time.time()
        for line in p.stdout:
            try:
                u, t, w, m = [float(x) for x in line.strip().split(',')]
            except ValueError:
                continue
            with self.lock:
                self.win.append((u, t, self.cpu_temp(), w, m))
                self.hist.append(self.win[-1])
            if time.time() - last >= 5:
                last = time.time()
                with self.lock:
                    w5 = self.win[-5:]
                    self.win = self.win[-5:]
                ut = np.mean([x[0] for x in w5])
                gt = max(x[1] for x in w5)
                ct = max(x[2] for x in w5)
                hot = gt > self.gpu_t or ct > self.cpu_t
                if ut > self.util_t + 2 or hot:
                    self.pause = min(self.pmax, max(0.002, self.pause * (1.5 if hot else 1.25)))
                elif ut < self.util_t - 4 and gt < self.gpu_t - 3 and ct < self.cpu_t - 3:
                    self.pause = self.pause * 0.8 if self.pause > 0.0005 else 0.0
                self.pause = min(self.pause, self.pmax)

    def window(self):
        """Mean util, max GPU temp, max CPU temp, mean power, max memory since the last call."""
        with self.lock:
            h, self.hist = self.hist, []
        if not h:
            return 0, 0, self.cpu_temp(), 0, 0
        a = np.array(h)
        return a[:, 0].mean(), a[:, 1].max(), a[:, 2].max(), a[:, 3].mean(), a[:, 4].max()


def read_pairs(path):
    """(minutes, tour) pairs of a "minutes\ntour" file."""
    try:
        L = open(path, errors='ignore').read().split('\n')
    except OSError:
        return []
    return [(int(L[i]), L[i + 1]) for i in range(len(L) - 1) if L[i].isdigit() and L[i + 1].startswith('(')]


class Push:
    """A frontier push: a search method as child processes on a few CPUs of each CCD (one process group), paused and
    resumed every second so the CPU stays below a temperature (these searches run much hotter than the tree search).
    Methods: nrpa_early / nrpa_mid / nrpa_late = cold level-L NRPA restarts from a random anchor (in that range) of a
    random site tour, its pool of finished tours read as it grows; plns = one whole-tour LNS / annealing per CPU, each
    from a different top site tour (donors: that tour and the strict best tours), its 40 elite tours collected at the end."""

    def __init__(self, a, n, run, sites, pool_min, gov, rng, minutes, method='nrpa_mid'):
        self.dir = os.path.join(run, f'push{n}')
        os.makedirs(self.dir, exist_ok=True)
        self.pool = os.path.join(self.dir, 'pool.txt')
        self.chunk = os.path.join(self.dir, 'chunk.txt')
        self.log_path = os.path.join(self.dir, 'nrpa_log.txt')
        open(self.pool, 'w').close()
        self.gov, self.limit = gov, a.push_cpu_temp
        self.t0, self.t_end = time.time(), time.time() + minutes * 60
        self.minutes = minutes
        self.duty, self.dsum, self.dn, self.done, self.off = 0.15, 0.0, 0, False, 0
        self.tours, self.best = 0, 0
        self.method, self.grace, self.n_lns = method, 0, 0
        if method.startswith('nrpa'):
            lo, hi = {'nrpa_early': a.push_anchor_early, 'nrpa_mid': a.push_anchor,
                      'nrpa_late': a.push_anchor_late}[method]
            self.anchors = (lo, hi)
            inner = [os.path.join(ROOT, 'build', 'nrpa'), '--level', str(a.push_level), '--iters', str(a.push_iters),
                     '--alpha', f'{a.push_alpha:.4g}', '--threads', str(a.push_threads), '--time', str(int(minutes * 60) + 600), '--rng', str(rng),
                     '--seed-tours', sites, '--anchor-min', str(lo), '--anchor-max', str(hi),
                     '--no-warm', '--pool', self.pool, '--pool-min', str(int(pool_min)),
                     '--out', os.path.join(self.dir, 'nrpa_best.txt')]
            script = 'exec ' + ' '.join(shlex.quote(x) for x in inner)
        elif method == 'plns':
            # starts: the best distinct site tours (the sites are spread over the tree's depth levels)
            seen, starts = set(), []
            for T, t in sorted(read_pairs(sites), key=lambda x: -x[0]):
                if t not in seen:
                    seen.add(t)
                    starts.append((T, t))
            starts = starts[:max(1, a.push_threads)]
            T_run = max(30, int(minutes * 60) - 20)
            self.grace = 90
            jobs = []
            for i, (T, t) in enumerate(starts):
                sf = os.path.join(self.dir, f'start{i}.txt')
                open(sf, 'w').write(f'{T}\n{t}\n')
                inner = ['setpriv', '--pdeathsig', 'KILL', 'timeout', '--foreground', str(T_run + 60), os.path.join(ROOT, 'build', 'plns'),  # --foreground: stays in the push's process group (the throttle signals the group)
                         '--start', sf, '--tours', sf] + list(a.best_tours_abs) + [
                         '--seed', str(rng * 100 + i), '--t0', str(a.plns_t0), '--time', str(T_run),
                         '--out', os.path.join(self.dir, f'lns{i}.txt')]
                jobs.append(' '.join(shlex.quote(x) for x in inner) + f' > {shlex.quote(os.path.join(self.dir, f"lns{i}.log"))} 2>&1 &')
            self.n_lns = len(jobs)
            script = ' '.join(jobs) + ' wait'
        elif method in ('rlns', 'rplns', 'rmix'):
            # deep rule-aware searches (as runs/rule1 runs them), one per CPU, each from a different top site tour:
            # rplns = prefix LNS scored by the template dance of the best rule tour (a.gbest_file), rulelns = whole-tour
            # LNS with the best rule tours as donors (a.donor_files); free sinks of at most 4 units (the tree's moves)
            import random as _r
            R = _r.Random(rng)
            # starts: the best --push-top site tours, then diverse ones (best first, each sharing fewer than
            # --push-div opening moves with every start chosen so far), filled up by the best left if too few
            seen, cand = set(), []
            for T, t in sorted(read_pairs(sites), key=lambda x: -x[0]):
                if t not in seen:
                    seen.add(t)
                    cand.append((T, t, t.split('), ')))
            def cpl(x, y):
                k = 0
                while k < min(len(x), len(y)) and x[k] == y[k]:
                    k += 1
                return k
            nmax = max(1, a.push_threads)
            starts = cand[:min(nmax, max(1, a.push_top))]
            for c in cand:
                if len(starts) >= nmax:
                    break
                if c not in starts and all(cpl(c[2], s[2]) < a.push_div and cpl(c[2][::-1], s[2][::-1]) < a.push_div_end for s in starts):
                    starts.append(c)
            for c in cand:
                if len(starts) >= nmax:
                    break
                if c not in starts:
                    starts.append(c)
            self.start_info = ' '.join(f'{T}/{max([cpl(c, s[2]) for s in starts[:i]] or [0])}/{max([cpl(c[::-1], s[2][::-1]) for s in starts[:i]] or [0])}' for i, (T, t, c) in enumerate(starts))
            starts = [(T, t) for T, t, c in starts]
            T_run = max(30, int(minutes * 60) - 20)
            self.grace = 90
            jobs = []
            for i, (T, t) in enumerate(starts):
                kind = method if method != 'rmix' else ('rplns' if i % 2 == 0 else 'rlns')
                sf = os.path.join(self.dir, f'start{i}.txt')
                open(sf, 'w').write(f'{T}\n{t}\n')
                out = os.path.join(self.dir, f'lns{i}.txt')
                seed = str(rng * 100 + i)
                common = ['--xover', '0', '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8',
                          '--skel', '0.5', '--reroute', '0.05', '--seed', seed, '--time', str(T_run), '--out', out]
                if kind == 'rplns':
                    eng = [os.path.join(ROOT, 'build', 'rplns'), '--rule', 'ceil', '--prefix', '--minalive', '60',
                           '--template', sf, '-1', '--template', a.gbest_file, '-1', '--tours', sf, '--t0', '40',
                           '--free', str(R.choice([0, 2, 4]))] + common
                else:
                    foc = R.choice([(1, 190, 0.0), (1, 95, 0.8), (40, 130, 0.8), (90, 190, 0.8), (1, 190, 0.0)])
                    if i < a.push_top or a.donor_mode == 'top':
                        donors = list(a.donor_files)
                    else:  # a diverse start: donors = the other diverse starts (the top tours pull every run onto the best line)
                        donors = []
                        for j, (Tj, tj) in enumerate(starts):
                            if j >= a.push_top and j != i:
                                dfp = os.path.join(self.dir, f'start{j}_donor.txt')
                                open(dfp, 'w').write(f'{Tj}\n{tj}\n')
                                donors.append(dfp)
                    eng = [os.path.join(ROOT, 'build', 'rulelns'), '--rule', 'ceil', '--tours', sf] + donors + [
                           '--start', sf, '--t0', str(int(R.choice([15, 30, 45, 60]) * (a.plns_t0 / 30.0))),
                           '--free', str(R.choice([2, 3, 4])), '--fsp', '1',
                           '--focus', str(foc[0]), str(foc[1]), str(foc[2])] + common
                inner = ['setpriv', '--pdeathsig', 'KILL', 'timeout', '--foreground', str(T_run + 60)] + eng  # --foreground: stays in the push's process group (the throttle signals the group)
                jobs.append(' '.join(shlex.quote(x) for x in inner) + f' > {shlex.quote(os.path.join(self.dir, f"lns{i}.log"))} 2>&1 &')
            self.n_lns = len(jobs)
            script = ' '.join(jobs) + ' wait'
        else:
            raise ValueError(f'unknown push method {method}')
        cmd = ['setpriv', '--pdeathsig', 'KILL', 'taskset', '-c', a.push_cpus, 'nice', '-n', '5', 'bash', '-c', script]
        self.proc = subprocess.Popen(cmd, stdout=open(self.log_path, 'w'), stderr=subprocess.STDOUT, start_new_session=True)
        self.th = threading.Thread(target=self._throttle, daemon=True)
        self.th.start()

    def _throttle(self):
        pid = self.proc.pid  # process group leader
        while not self.done and self.proc.poll() is None:
            t = self.gov.cpu_temp()
            if t > self.limit:
                self.duty = max(0.05, self.duty * 0.8)
            elif t < self.limit - 2:
                self.duty = min(1.0, self.duty + 0.05)
            self.dsum += self.duty
            self.dn += 1
            try:
                os.killpg(pid, signal.SIGCONT)
                time.sleep(self.duty)
                if self.duty < 0.999 and not self.done:
                    os.killpg(pid, signal.SIGSTOP)
                    time.sleep(1 - self.duty)
            except ProcessLookupError:
                break
        try:
            os.killpg(pid, signal.SIGCONT)
        except ProcessLookupError:
            pass

    def mean_duty(self):
        return self.dsum / max(1, self.dn)

    def take(self):
        """New complete lines of the pool, written to the chunk file; False if none."""
        try:
            with open(self.pool, 'rb') as f:
                f.seek(self.off)
                b = f.read()
        except OSError:
            return False
        k = b.rfind(b'\n')
        if k < 0:
            return False
        b = b[:k + 1]
        self.off += len(b)
        open(self.chunk, 'wb').write(b)
        for line in b.split(b'\n'):
            if line[:1].isdigit():
                self.tours += 1
                self.best = max(self.best, int(line))
        return True

    def restarts(self):
        if self.method in ('plns', 'rlns', 'rplns', 'rmix'):
            return sum(1 for i in range(self.n_lns) if os.path.exists(os.path.join(self.dir, f'lns{i}.txt.elite')))
        try:
            return sum(1 for line in open(self.log_path, errors='ignore') if 'restart' in line)
        except OSError:
            return 0

    def describe(self):
        if self.method in ('plns', 'rlns', 'rplns', 'rmix'):
            return f'{self.n_lns} {self.method} runs done'
        return f'{self.restarts()} NRPA restarts (anchors {self.anchors[0]}-{self.anchors[1]})'

    def finished(self):
        return self.proc.poll() is not None or time.time() >= self.t_end + self.grace

    def gather(self):
        """plns / rule searches: every run's complete tours (elite, best, realised best) into the pool."""
        if self.method not in ('plns', 'rlns', 'rplns', 'rmix'):
            return
        with open(self.pool, 'a') as g:
            for i in range(self.n_lns):
                for suf in ('.elite', '.feas_best.txt', '.full.txt', ''):
                    for T, t in tour_pairs(os.path.join(self.dir, f'lns{i}.txt{suf}')):
                        g.write(f'{T}\n{t}\n')

    def stop(self):
        self.done = True
        pid = self.proc.pid
        for sig in (signal.SIGCONT, signal.SIGTERM):
            try:
                os.killpg(pid, sig)
            except ProcessLookupError:
                pass
        try:
            self.proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            pass
        try:
            os.killpg(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        self.gather()


def unpack_rows(rec):
    d = unpack(rec[:, :204])
    tail = rec[:, 204:].contiguous()
    pi = tail[:, :4 * NA].contiguous().view(torch.float32)
    zq = tail[:, 4 * NA:4 * NA + 8].contiguous().view(torch.float32)
    lg = tail[:, 4 * NA + 8:4 * NA + 16].contiguous().view(torch.int64)
    legal = ((lg >> torch.arange(NA, device=rec.device)) & 1).bool()
    kind = tail[:, 4 * NA + 16:4 * NA + 20].contiguous().view(torch.int32)[:, 0]
    return d, pi, zq[:, 0], zq[:, 1], legal, kind


def net_in(d):
    return featurize(d['alt'], d['vis'], d['pos'], d['T']).to(memory_format=torch.channels_last)


def losses(model, rec, tau, pos_share=0.5):
    """Value: fin (BCE, alive vs proven dead, balanced) + fut (quantile smooth-L1 on alive rows); policy: CE on rows with
    a target. Rows without a verified value (z < 0) give no value loss."""
    d, pi, z, q, legal, kind = unpack_rows(rec)
    with torch.autocast('cuda', dtype=torch.bfloat16):
        logit, fin, fut = model(net_in(d), d['pos'])
    fin, fut, logit = fin.float(), fut.float(), logit.float()
    hv = z >= 0
    alive = z > 0
    dead = hv & ~alive
    na, nd = alive.sum(), dead.sum()
    w = torch.zeros_like(z)
    if na > 0:
        w = torch.where(alive, (pos_share if nd > 0 else 1.0) / na.float(), w)
    if nd > 0:
        w = torch.where(dead, ((1 - pos_share) if na > 0 else 1.0) / nd.float(), w)
    l_fin = (F.binary_cross_entropy_with_logits(fin, alive.float(), reduction='none') * w).sum()
    tgt = (z - d['T'].float()).clamp(min=0) / FUT_SCALE
    l_fut = fut_loss(fut[alive], tgt[alive], tau) if na > 0 else fut.sum() * 0
    hp = ((kind >> 8) & 1).bool()
    if hp.any():
        lsm = F.log_softmax(logit.masked_fill(~legal, -1e9), 1)
        lp = -(pi[hp] * lsm[hp]).sum(1).mean()
        ent = -(pi[hp] * torch.log(pi[hp].clamp(min=1e-9))).sum(1).mean()
        pmax = lsm[hp].exp().max(1).values.mean()
    else:
        lp = ent = pmax = logit.sum() * 0
    with torch.no_grad():
        mae = ((fut[alive].clamp(min=0) - tgt[alive]).abs().mean() * FUT_SCALE) if na > 0 else torch.zeros((), device=z.device)
        acc = ((fin[hv] > 0) == alive[hv]).float().mean() if hv.any() else torch.zeros((), device=z.device)
    return l_fin, l_fut, lp, dict(mae=mae, acc=acc, kl=lp - ent, ent=ent, pmax=pmax)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/azl')
    p.add_argument('--lib', default=os.path.join(ROOT, 'build', 'libmz3.so'))
    p.add_argument('--live-tours', nargs='*', default=[], help='tour files that change while we run (e.g. runs/rule1/pool_ceil.txt): '
                   're-read for every fresh tree (imported) and every training round (best-tour rows) ')
    p.add_argument('--warm-steps', type=int, default=600, help='when the network gets the free-sink outputs (24 -> 56): this many '
                   'steps on the best rule tours and push rows before the search starts')
    p.add_argument('--free-logit', type=float, default=3.0, help='new free-sink outputs start at the knight move\'s logit minus this '
                   '(minus 0.5 per extra unit)')
    p.add_argument('--donors', type=int, default=8, help='rulelns pushes: the best this many rule tours are the donors')
    p.add_argument('--push-top', type=int, default=3, help='rule pushes: starts from the best this many site tours...')
    p.add_argument('--push-div', type=int, default=40, help='...the others share fewer than this many opening moves with every other start')
    p.add_argument('--push-div-end', type=int, default=60, help='...and fewer than this many final moves')
    p.add_argument('--donor-mode', default='diverse', help='rlns donors: top = the best rule tours for every run; diverse = the '
                   'other diverse starts for runs from a diverse start (the top runs keep the best tours)')
    p.add_argument('--hours', type=float, default=168)
    p.add_argument('--blind', action='store_true', help='the search never looks at known tours: push policy targets and the '
                   'exploration ramp compare with this run\'s own best (the best known tour is only reported)')
    p.add_argument('--seed', type=int, default=1)
    # corpus / pretraining
    p.add_argument('--corpus', nargs='*', default=CORPUS)
    p.add_argument('--corpus-max', type=int, default=6400, help='tours above this many minutes are left out')
    p.add_argument('--corpus-per-file', type=int, default=50000)
    p.add_argument('--corpus-branch', type=int, default=6, help='random branch-offs per corpus tour')
    p.add_argument('--corpus-budget', type=int, default=2000, help='dead_lookahead budget that proves branch-offs dead')
    p.add_argument('--pretrain-steps', type=int, default=8000)
    p.add_argument('--init-model', default='', help='start from this model.pt instead of pretraining')
    p.add_argument('--channels', type=int, default=64)
    p.add_argument('--blocks', type=int, default=6)
    # search
    p.add_argument('--games', type=int, default=4096)
    p.add_argument('--sims', type=int, default=1024)
    p.add_argument('--cpuct', type=float, default=4.0)
    p.add_argument('--cpuct-sigma', type=float, default=0.6, help='per-game CPUCT x exp(N(0, sigma))')
    p.add_argument('--c-visit', type=float, default=50)
    p.add_argument('--c-scale', type=float, default=0.1)
    p.add_argument('--pi-temp', type=float, default=50)
    p.add_argument('--pi-prior', type=float, default=0.0)
    p.add_argument('--root-all', type=int, default=1)
    p.add_argument('--dir-alpha', type=float, default=0.3)
    p.add_argument('--dir-eps', type=float, default=0.35)
    p.add_argument('--tau', type=float, default=2.0)
    p.add_argument('--greedy', type=float, default=0.05)
    p.add_argument('--dead-budget', type=int, default=200)
    p.add_argument('--stuck-budget', type=int, default=10000, help='a game that gets stuck: walk back up its path proving positions dead with this lookahead budget (0: off)')
    p.add_argument('--p-fork', type=float, default=0.35)
    p.add_argument('--fork-margin', type=float, default=100)
    p.add_argument('--fork-stale', type=float, default=10)
    p.add_argument('--fork-cap', type=float, default=250000)
    p.add_argument('--max-nodes', type=float, default=170e6)
    p.add_argument('--prune-at', type=float, default=0.93)
    p.add_argument('--prune-to', type=float, default=0.78)
    p.add_argument('--bonus-mult', type=float, default=2.0, help='pruning: a verified floor at the best tour adds this x the last prune window to a node\'s age')
    p.add_argument('--bonus-width', type=float, default=1500, help='pruning: floors more than this below the best get no bonus')
    p.add_argument('--q-cap', type=float, default=300, help='no search value above the best tour + this unless verified (0: off); against the max-backup winner\'s curse')
    p.add_argument('--gamma', type=float, default=1.0, help='search value = p_fin^gamma * (T + future)')
    p.add_argument('--threads', type=int, default=22)
    # training
    p.add_argument('--first-train-min', type=float, default=10)
    p.add_argument('--train-every-min', type=float, default=15)
    p.add_argument('--harvest', type=float, default=1.5e6, help='rows sampled from the tree per round')
    p.add_argument('--share', type=float, nargs=3, default=[0.45, 0.2, 0.35], help='harvest shares: alive, proven dead, policy only')
    p.add_argument('--nmin', type=int, default=32, help='visits for a policy target')
    p.add_argument('--pi-eps', type=float, default=0.1, help='policy target: share spread evenly over the legal moves')
    p.add_argument('--replay', type=float, default=6e6)
    p.add_argument('--reuse', type=float, default=2.0, help='training draws per new row')
    p.add_argument('--max-steps', type=int, default=6000)
    p.add_argument('--corpus-frac', type=float, default=0.05, help='share of each batch from the pretraining corpus')
    p.add_argument('--best-tours', nargs='*', default=[], help='tour files (e.g. the strict records) whose positions and branch-offs are in every training batch')
    p.add_argument('--best-frac', type=float, default=0.1, help='share of each batch from --best-tours')
    p.add_argument('--batch', type=int, default=1024)
    p.add_argument('--lr', type=float, default=5e-4)
    p.add_argument('--wd', type=float, default=1e-4)
    p.add_argument('--fut-tau', type=float, default=0.5, help='quantile of the future-minutes loss (> 0.5: optimistic; max backups already are)')
    p.add_argument('--guard', type=float, default=0.5, help='rollback: if the share of games that finish falls below this x its level before the last training round (5-minute window), go back to the previous network (0: off)')
    p.add_argument('--push-methods', default='rmix', help='comma list, used in turn: rmix (half rplns, half rlns), rplns, rlns, nrpa_early, nrpa_mid, nrpa_late, plns')
    p.add_argument('--push-anchor-early', type=int, nargs=2, default=[2, 16])
    p.add_argument('--push-anchor-late', type=int, nargs=2, default=[64, 150])
    p.add_argument('--plns-t0', type=float, default=30)
    p.add_argument('--push-policy-margin', type=float, default=600, help='push rows: value labels from every tour, but a '
                   'policy target only where the best tour through the position is within this of the best (no imitation of weak tours)')
    p.add_argument('--push-rows-init', nargs='*', default=[], help='tour files whose rows start the push-row set (e.g. earlier push pools)')
    p.add_argument('--fresh-tree', action='store_true', help='after every training round: a fresh tree, with every verified tour '
                   '(--import-tours, this run\'s push pools and bests) imported again')
    p.add_argument('--guard-min', type=float, default=0.2, help='the guard is armed when the share before the round was at least this')
    # frontier push (see Push and src/mz2.cpp's header)
    p.add_argument('--import-tours', nargs='*', default=[], help='tour files put into the tree at the start (verified floors)')
    p.add_argument('--round-push-min', type=float, default=0, help='> 0: before every training round, a push of this many minutes with the search paused (exploration from AZ, exploitation from NRPA); its tours go into the tree and the next training batches')
    p.add_argument('--push-first-min', type=float, default=30, help='the first push starts this many minutes in (<= 0: never)')
    p.add_argument('--push-min', type=float, default=40, help='length of a push')
    p.add_argument('--push-stall-min', type=float, default=60, help='a later push starts after this long without a new best...')
    p.add_argument('--push-gap-min', type=float, default=120, help='...and this long after the last push ended')
    p.add_argument('--push-threads', type=int, default=8)
    p.add_argument('--push-cpus', default='0-3,8-11', help='CPUs for NRPA (4 cores on each CCD)')
    p.add_argument('--push-level', type=int, default=3)
    p.add_argument('--push-iters', type=int, default=40)
    p.add_argument('--push-anchor', type=int, nargs=2, default=[16, 64], help='NRPA anchors and AZ site depths')
    p.add_argument('--push-dstep', type=int, default=4, help='sites: depth levels every this many moves...')
    p.add_argument('--push-dmax', type=int, default=64, help='...up to this depth')
    p.add_argument('--push-per-level', type=int, default=16, help='sites: tours per depth level')
    p.add_argument('--push-margin', type=float, default=700, help='sites: tours within this many minutes of the best')
    p.add_argument('--push-pool-margin', type=float, default=600, help='NRPA results within this of the best are imported')
    p.add_argument('--push-cpu-temp', type=float, default=85, help='NRPA is paused and resumed to keep the CPU below this')
    p.add_argument('--push-az-cpu-temp', type=float, default=78, help='during a push the search backs off (down to --push-az-pause-max) above this CPU temperature, leaving the rest of the heat to NRPA')
    p.add_argument('--push-az-pause-max', type=float, default=0.015, help='during a push the search pauses at most this long per step pair (keeps ~1/3 of its speed)')
    p.add_argument('--p-site-push', type=float, default=0.5, help='share of games that restart at a site during a push')
    p.add_argument('--p-site-after', type=float, default=0.15, help='...and after it')
    p.add_argument('--push-frac', type=float, default=0.15, help='share of each batch from push tours (positions, branch-offs) after a push')
    p.add_argument('--push-frac-rounds', type=int, default=4, help='for this many training rounds')
    p.add_argument('--push-rows-max', type=float, default=3e6)
    p.add_argument('--explore-cpuct', type=float, default=5.0, help='after the first push: CPUCT...')
    p.add_argument('--explore-dir-eps', type=float, default=0.5, help='...root noise...')
    p.add_argument('--explore-sigma', type=float, default=0.8, help='...and per-game CPUCT spread')
    # exploration ramp: every training round without a new record raises the exploration a little (level + 1); every
    # knob goes from its base (the --explore-* values, --tau, --plns-t0, --push-alpha) toward its cap in steps of
    # --ramp-step of the way; a new record resets the level to 0; a cycle whose games finish too rarely steps back
    p.add_argument('--ramp-step', type=float, default=0, help='share of the way to the caps per round without a new record (0: no ramp)')
    p.add_argument('--ramp-level', type=int, default=0, help='level to start at')
    p.add_argument('--ramp-min-gain', type=float, default=1, help='a new best resets the ramp only if it beats the best at the last reset by this many minutes (smaller gains count as no progress)')
    p.add_argument('--ramp-min-finish', type=float, default=0.5, help='a cycle with a lower share of finished games steps back')
    p.add_argument('--ramp-back', type=int, default=2, help='...this many levels')
    p.add_argument('--ramp-cpuct', type=float, default=10)
    p.add_argument('--ramp-dir-eps', type=float, default=0.6)
    p.add_argument('--ramp-sigma', type=float, default=0.9)
    p.add_argument('--ramp-tau', type=float, default=5)
    p.add_argument('--ramp-plns-t0', type=float, default=120)
    p.add_argument('--ramp-push-alpha', type=float, default=0.4, help='NRPA learning rate (lower: slower to settle, wider)')
    p.add_argument('--push-alpha', type=float, default=1.0, help='NRPA learning rate')
    # resources
    p.add_argument('--gpu-util', type=float, default=75)
    p.add_argument('--gpu-temp', type=float, default=76)
    p.add_argument('--cpu-temp', type=float, default=88)
    p.add_argument('--train-duty', type=float, default=0.75, help='training sleeps so the GPU is busy at most this share')
    p.add_argument('--report-seconds', type=float, default=60)
    p.add_argument('--check', action='store_true')
    a = p.parse_args()
    os.makedirs(a.run, exist_ok=True)
    json.dump(vars(a), open(os.path.join(a.run, 'args.json'), 'w'), indent=1)
    logf = open(os.path.join(a.run, 'log.txt'), 'a')
    t0 = time.time()

    def log(m):
        line = f'[{time.strftime("%m-%d %H:%M:%S")} {time.time() - t0:8.0f}s] {m}'
        print(line, flush=True)
        logf.write(line + '\n')
        logf.flush()

    signal.signal(signal.SIGINT, _sigint)
    signal.signal(signal.SIGTERM, _sigint)
    torch.manual_seed(a.seed)
    torch.set_num_threads(2)
    torch.backends.cudnn.benchmark = True
    L = load_lib(a.lib)
    record = record_minutes()
    ref = 0 if a.blind else record  # what the search itself compares with (--blind: only this run's own tours)
    log(json.dumps(vars(a)))
    log(f'best tour so far under the rules (to beat): {record}' + (' (blind run: used only for reporting)' if a.blind else ''))
    gov = Governor(a.gpu_util, a.gpu_temp, a.cpu_temp)
    gov.start()

    for k, v in [('sims', a.sims), ('cpuct', a.cpuct), ('c_visit', a.c_visit), ('c_scale', a.c_scale), ('tau', a.tau),
                 ('greedy', a.greedy), ('dead_budget', a.dead_budget), ('threads', a.threads), ('dir_alpha', a.dir_alpha),
                 ('dir_eps', a.dir_eps), ('pi_temp', a.pi_temp), ('pi_prior', a.pi_prior), ('root_all', a.root_all),
                 ('p_fork', a.p_fork), ('fork_margin', a.fork_margin), ('fork_stale', a.fork_stale), ('fork_cap', a.fork_cap),
                 ('prune_at', a.prune_at), ('prune_to', a.prune_to), ('cpuct_sigma', a.cpuct_sigma),
                 ('bonus_mult', a.bonus_mult), ('bonus_width', a.bonus_width), ('reeval', 1), ('net_version', 0),
                 ('stuck_budget', a.stuck_budget), ('q_cap', a.q_cap)]:
        assert L.mz2_set(k.encode(), float(v)) == 0, k

    # ---------------------------------------------------------------- corpus
    tc = time.time()
    files = [f if os.path.isabs(f) else os.path.join(ROOT, f) for f in a.corpus]
    files = [f for f in files if os.path.exists(f)]
    cap = 2_000_000
    crow = np.zeros(cap, ROW_DTYPE)
    cst = np.zeros(8)
    n = L.mz2_corpus('\n'.join(files).encode(), a.corpus_max, a.corpus_per_file, a.corpus_branch, a.corpus_budget, a.seed,
                     crow.ctypes.data, cap, cst.ctypes.data)
    crow = crow[:n].copy()
    kinds = crow['kind'] & 255
    zc = crow['z']
    log(f'corpus: {len(files)} files, {cst[0]:.0f} tours <= {a.corpus_max}, {n} rows ({(kinds == 3).sum()} tour positions, '
        f'{(kinds == 4).sum()} on finished branch-offs, {(kinds == 5).sum()} proven dead) | branch-offs {cst[4]:.0f}: '
        f'{cst[6]:.0f} finished, {cst[5]:.0f} stuck, {cst[7]:.0f} easy-dead dropped | {time.time() - tc:.0f}s')
    alive_z = zc[zc > 0]
    if len(alive_z):
        log('  corpus value bands: ' + ' '.join(f'{lo}-{lo + 1000}:{((alive_z >= lo) & (alive_z < lo + 1000)).sum()}' for lo in range(0, 7000, 1000)))
    corpus = torch.from_numpy(crow.view(np.uint8).reshape(-1, ROW)).to(DEV)
    band = np.where(zc > 0, 1 + np.minimum(12, (zc // 500).astype(np.int64)), 0)  # 0 dead, 1..13 value bands of 500
    cnt = np.bincount(band, minlength=14).astype(np.float64)
    wts = 1.0 / np.maximum(1, cnt[band])
    ccdf = torch.from_numpy(np.cumsum(wts) / wts.sum()).to(DEV)
    del crow

    def corpus_idx(k):
        return torch.searchsorted(ccdf, torch.rand(k, device=DEV, dtype=ccdf.dtype)).clamp(max=len(corpus) - 1)

    best_rows = None
    a.best_tours_abs = [f if os.path.isabs(f) else os.path.join(ROOT, f) for f in a.best_tours]
    a.live_abs = [f if os.path.isabs(f) else os.path.join(ROOT, f) for f in a.live_tours]
    live_m = {}

    def build_best_rows(why):
        nonlocal best_rows
        bf = a.best_tours_abs + [f for f in a.live_abs if os.path.exists(f)]
        if not bf:
            return
        for f in a.live_abs:
            live_m[f] = os.path.getmtime(f) if os.path.exists(f) else 0
        brw = np.zeros(1_000_000, ROW_DTYPE)
        bst = np.zeros(8)
        k = L.mz2_corpus('\n'.join(bf).encode(), 10 ** 6, 10 ** 6, 12, a.corpus_budget, a.seed + 7, brw.ctypes.data, len(brw), bst.ctypes.data)
        bk = brw['kind'][:k] & 255
        best_rows = torch.from_numpy(brw[:k].view(np.uint8).reshape(-1, ROW)).to(DEV)
        nfs = int(((brw['pi'][:k, 24:].sum(1) > 0) & ((brw['kind'][:k] & 256) != 0)).sum())
        log(f'best tours ({why}): {bst[0]:.0f} tours -> {k} rows ({(bk == 3).sum()} tour positions, {nfs} of them with a free-sink move, '
            f'{(bk == 4).sum()} on finished branch-offs, {(bk == 5).sum()} proven dead), {a.best_frac:.0%} of every batch')

    def live_changed():
        return any((os.path.getmtime(f) if os.path.exists(f) else 0) != live_m.get(f) for f in a.live_abs)
    build_best_rows('start')

    # ---------------------------------------------------------------- networks
    ck = torch.load(a.init_model, map_location='cpu') if a.init_model else None
    if ck:
        a.channels, a.blocks = ck['cfg']['channels'], ck['cfg']['blocks']
    model = AZNet2(a.channels, a.blocks, na=NA).to(DEV).to(memory_format=torch.channels_last)
    emodel = AZNet2(a.channels, a.blocks, na=NA).to(DEV).to(memory_format=torch.channels_last)
    expanded = False
    if ck:
        sd = dict(ck['model'])
        w, b = sd['phead.2.weight'], sd['phead.2.bias']
        if w.shape[0] == 24:  # a strict network: free sink k in direction d starts as that knight move, less likely
            W = torch.zeros(NA, w.shape[1], dtype=w.dtype)
            B = torch.zeros(NA, dtype=b.dtype)
            W[:24], B[:24] = w, b
            for act in range(24, NA):
                k, d = (act - 24) // 8 + 1, (act - 24) % 8
                W[act], B[act] = w[d], b[d] - a.free_logit - 0.5 * (k - 1)
            sd['phead.2.weight'], sd['phead.2.bias'] = W, B
            expanded = True
        model.load_state_dict(sd)
    opt = torch.optim.AdamW(model.parameters(), lr=a.lr, weight_decay=a.wd)
    log(f'network AZNet2 {a.channels}x{a.blocks}, {NA} actions: {n_params(model) / 1e3:.0f}k parameters'
        + (f' (free-sink outputs added to {a.init_model}: knight logit - {a.free_logit} - 0.5/unit)' if expanded else ''))

    replay = torch.zeros((int(a.replay), ROW), dtype=torch.uint8, device=DEV)
    rp = {'n': 0, 'at': 0}
    prow = {'t': None, 'left': 0}  # push tours as training rows

    def strip_weak_policy(rw, best):
        """rows from tours far below the best keep their value label but lose the policy target (bit 8)"""
        thr = best - a.push_policy_margin
        weak = (rw['z'] < thr) & ((rw['kind'] & 256) != 0)
        rw['kind'][weak] &= ~np.uint32(256)
        return int(weak.sum()), int(((rw['kind'] & 256) != 0).sum())
    if a.push_rows_init:
        pf = [f if os.path.isabs(f) else os.path.join(ROOT, f) for f in a.push_rows_init]
        cap_p = int(a.push_rows_max)
        prw = np.zeros(cap_p, ROW_DTYPE)
        pst = np.zeros(8)
        k = L.mz2_corpus('\n'.join(pf).encode(), 10 ** 6, 20000, 4, a.corpus_budget, a.seed + 11, prw.ctypes.data, cap_p, pst.ctypes.data)
        nw, npol = strip_weak_policy(prw[:k], ref) if k > 0 else (0, 0)
        if k > 0:
            prow['t'] = torch.from_numpy(prw[:k].view(np.uint8).reshape(-1, ROW)).to(DEV)
            prow['left'] = a.push_frac_rounds
        log(f'push rows to start with: {k} from {pst[0]:.0f} tours in {len(pf)} files (policy targets {npol}; {nw} dropped: '
            f'best tour through the position below {ref - a.push_policy_margin:.0f})')
        del prw

    def add_replay(t):
        cap_r = len(replay)
        t = t[-cap_r:]
        k = min(len(t), cap_r - rp['at'])
        replay[rp['at']:rp['at'] + k] = t[:k]
        if k < len(t):
            replay[:len(t) - k] = t[k:]
        rp['at'] = (rp['at'] + len(t)) % cap_r
        rp['n'] = min(cap_r, rp['n'] + len(t))

    def train_steps(nsteps, corpus_only=False):
        model.train()
        tot = np.zeros(8)
        nc = a.batch if corpus_only or rp['n'] == 0 else max(1, int(round(a.batch * a.corpus_frac)))
        npu = 0 if corpus_only or rp['n'] == 0 or prow['left'] <= 0 or prow['t'] is None else int(round(a.batch * a.push_frac))
        nbe = 0 if corpus_only or rp['n'] == 0 or best_rows is None else int(round(a.batch * a.best_frac))
        for _ in range(nsteps):
            ts = time.time()
            parts = [corpus[corpus_idx(nc)]]
            if npu:
                parts.append(prow['t'][torch.randint(0, len(prow['t']), (npu,), device=DEV)])
            if nbe:
                parts.append(best_rows[torch.randint(0, len(best_rows), (nbe,), device=DEV)])
            if nc + npu + nbe < a.batch:
                parts.append(replay[torch.randint(0, rp['n'], (a.batch - nc - npu - nbe,), device=DEV)])
            rec = torch.cat(parts) if len(parts) > 1 else parts[0]
            l_fin, l_fut, lp, m = losses(model, rec, a.fut_tau)
            opt.zero_grad(set_to_none=True)
            (l_fin + l_fut + lp).backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            opt.step()
            tot += [l_fin.item(), l_fut.item(), lp.item(), m['mae'].item(), m['acc'].item(), m['kl'].item(), m['ent'].item(), m['pmax'].item()]
            if a.train_duty < 1:
                time.sleep((time.time() - ts) * (1 / a.train_duty - 1))
        model.eval()
        return tot / max(1, nsteps)

    @torch.no_grad()
    def forward_test(rows_t, nmax=200_000):
        """The current network on rows it has not trained on yet (the honest test)."""
        model.eval()
        out = np.zeros(8)
        k = 0
        for s in range(0, min(len(rows_t), nmax), 8192):
            l_fin, l_fut, lp, m = losses(model, rows_t[s:s + 8192], a.fut_tau)
            out += [l_fin.item(), l_fut.item(), lp.item(), m['mae'].item(), m['acc'].item(), m['kl'].item(), m['ent'].item(), m['pmax'].item()]
            k += 1
        return out / max(1, k)

    def fmt(r):
        return (f'fin loss {r[0]:.3f} (acc {r[4]:.1%}), fut loss {r[1]:.3f} (mae {r[3]:.0f} min), policy CE {r[2]:.3f} '
                f'(KL {r[5]:.3f}, target entropy {r[6]:.2f}, top prior {r[7]:.2f})')

    if not ck:
        tp = time.time()
        r = train_steps(a.pretrain_steps, corpus_only=True)
        log(f'pretrained {a.pretrain_steps} steps on the corpus ({time.time() - tp:.0f}s): {fmt(r)}')
        torch.save({'model': model.state_dict(), 'cfg': model.cfg}, os.path.join(a.run, 'init_model.pt'))
    if expanded and a.warm_steps > 0 and best_rows is not None:
        tw = time.time()
        model.train()
        tot = np.zeros(8)
        for _ in range(a.warm_steps):
            parts = [best_rows[torch.randint(0, len(best_rows), (a.batch // 2,), device=DEV)]]
            src_t = prow['t'] if prow['t'] is not None else corpus
            parts.append(src_t[torch.randint(0, len(src_t), (a.batch - a.batch // 2,), device=DEV)])
            l_fin, l_fut, lp, m = losses(model, torch.cat(parts), a.fut_tau)
            opt.zero_grad(set_to_none=True)
            (l_fin + l_fut + lp).backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            opt.step()
            tot += [l_fin.item(), l_fut.item(), lp.item(), m['mae'].item(), m['acc'].item(), m['kl'].item(), m['ent'].item(), m['pmax'].item()]
        model.eval()
        log(f'warm-up {a.warm_steps} steps on the best rule tours + push rows ({time.time() - tw:.0f}s): {fmt(tot / a.warm_steps)}')
        torch.save({'model': model.state_dict(), 'cfg': model.cfg}, os.path.join(a.run, 'init_model.pt'))
    emodel.load_state_dict(model.state_dict())
    emodel.eval()
    for q in emodel.parameters():
        q.requires_grad_(False)
    version = 0

    # ---------------------------------------------------------------- search
    L.mz2_init(a.games, a.seed, a.max_nodes)
    G = a.games
    halves = [(0, G // 2), (G // 2, G)]
    leaves = np.zeros((G, 204), np.uint8)
    logit_np = np.zeros((G, NA), np.float32)
    val_np = np.zeros(G, np.float32)
    pins = [torch.zeros((hi - lo, 204), dtype=torch.uint8).pin_memory() for lo, hi in halves]
    hcap = int(a.harvest * 1.3) + 1
    hbuf = np.zeros(hcap, ROW_DTYPE)
    share = np.array(a.share, np.float64)
    hst = np.zeros(16)
    ist = np.zeros(8)
    for f in a.import_tours + [x for x in a.live_abs if os.path.exists(x)]:
        f = f if os.path.isabs(f) else os.path.join(ROOT, f)
        L.mz2_import(f.encode(), ist.ctypes.data)
        log(f'imported {f}: {ist[0]:.0f} tours read, {ist[1]:.0f} put in the tree ({ist[2]:.0f} nodes made, conflicts {ist[3]:.0f}), best {ist[4]:.0f}')
    L.mz2_step_range(0, G, None, None, leaves.ctypes.data)
    fresh = {'n': 0}

    @torch.inference_mode()
    def evaluate(j):
        lo, hi = halves[j]
        pins[j].numpy()[:] = leaves[lo:hi]
        d = unpack(pins[j].to(DEV, non_blocking=True))
        with torch.autocast('cuda', dtype=torch.bfloat16):
            lg, fin, fut = emodel(net_in(d), d['pos'])
        logit_np[lo:hi] = lg.float().cpu().numpy()
        val_np[lo:hi] = search_value2(fin, fut, d['T'], a.gamma).cpu().numpy()

    def step(j):
        lo, hi = halves[j]
        L.mz2_step_range(lo, hi, logit_np[lo:].ctypes.data, val_np[lo:].ctypes.data, leaves[lo:].ctypes.data)

    evaluate(0)  # the first step feeds half 0 its answers

    def fresh_tree():
        tf = time.time()
        L.mz2_reset()
        files = [f if os.path.isabs(f) else os.path.join(ROOT, f) for f in a.import_tours] + [x for x in a.live_abs if os.path.exists(x)]
        k = 1
        while os.path.exists(os.path.join(a.run, f'push{k}')):
            pf = os.path.join(a.run, f'push{k}', 'pool.txt')
            if os.path.exists(pf) and os.path.getsize(pf) > 0:
                files.append(pf)
            k += 1
        bp = os.path.join(a.run, 'bests.txt')
        if os.path.exists(bp):
            files.append(bp)
        nt = nn = 0
        for f in files:
            L.mz2_import(f.encode(), ist.ctypes.data)
            nt += ist[1]
            nn += ist[2]
        L.mz2_step_range(0, G, None, None, leaves.ctypes.data)
        evaluate(0)
        fresh['n'] += 1
        log(f'  FRESH TREE {fresh["n"]}: {nt:.0f} verified tours imported again from {len(files)} files '
            f'({nn / 1e6:.2f}M nodes), games go on from their positions, in {time.time() - tf:.1f}s')

    def train_round():
        nonlocal version
        if live_changed():
            build_best_rows('live tour files changed')
        tr = time.time()
        n = L.mz2_harvest(hbuf.ctypes.data, hcap, a.harvest, share.ctypes.data, a.nmin, a.pi_eps, a.seed * 1000 + version, hst.ctypes.data)
        rows = hbuf[:n]
        zz = rows['z']
        rows_t = torch.from_numpy(rows.view(np.uint8).reshape(-1, ROW)).to(DEV)
        idx = torch.randperm(len(rows_t), device=DEV)
        rows_t = rows_t[idx]
        ft = forward_test(rows_t)
        add_replay(rows_t)
        steps = int(min(a.max_steps, max(200, a.reuse * n / a.batch)))
        with_push = prow['left'] > 0 and prow['t'] is not None
        guard['prev'] = ({k: v.detach().clone() for k, v in model.state_dict().items()}, copy.deepcopy(opt.state_dict()))
        guard['base'] = float(np.median(guard['fin'][-10:])) if len(guard['fin']) >= 3 else None  # just before the round
        guard['after'] = []
        r = train_steps(steps)
        if with_push:
            prow['left'] -= 1
        emodel.load_state_dict(model.state_dict())
        version += 1
        L.mz2_set(b'net_version', float(version))
        torch.save({'model': model.state_dict(), 'cfg': model.cfg, 'version': version}, os.path.join(a.run, 'model.pt'))
        if version % 8 == 0:
            torch.save({'model': model.state_dict(), 'cfg': model.cfg, 'version': version}, os.path.join(a.run, f'model_v{version}.pt'))
        al = zz[zz > 0]
        log(f'ROUND {version}: harvest {n} rows in {hst[7]:.1f}s from {hst[8] / 1e6:.0f}M nodes (verified alive {hst[0] / 1e6:.2f}M, '
            f'proven dead {hst[1] / 1e6:.2f}M, policy-only {hst[2] / 1e6:.2f}M) -> alive {hst[3]:.0f} (labels mean {al.mean() if len(al) else 0:.0f}, '
            f'max {al.max() if len(al) else 0:.0f}), dead {hst[4]:.0f}, policy-only {hst[5]:.0f}, with policy {hst[6]:.0f} | replay {rp["n"] / 1e6:.2f}M')
        log(f'  forward test (new rows, before training): {fmt(ft)}')
        log(f'  trained {steps} steps in {time.time() - tr:.0f}s total: {fmt(r)}' + (f' | finish share before: {guard["base"]:.0%}' if guard['base'] is not None else '')
            + (f' | {a.push_frac:.0%} of each batch from {len(prow["t"])} push rows ({prow["left"]} rounds left)' if with_push else ''))

    def rollback():
        nonlocal version
        st_d, op_d = guard['prev']
        model.load_state_dict(st_d)
        opt.load_state_dict(op_d)
        emodel.load_state_dict(model.state_dict())
        version += 1
        L.mz2_set(b'net_version', float(version))
        torch.save({'model': model.state_dict(), 'cfg': model.cfg, 'version': version}, os.path.join(a.run, 'model.pt'))
        guard['prev'] = None
        guard['rollbacks'] += 1

    pz = {'cur': None, 'n': 0, 'end_t': None, 'explore': False, 'round': False, 'train_due': False}
    sst = np.zeros(8)

    def export_sites(path):
        k = L.mz2_sites(a.push_dstep, a.push_dmax, a.push_per_level, a.push_margin, path.encode(), sst.ctypes.data)
        log(f'  sites: {k} tours (floors {sst[4]:.0f}-{sst[3]:.0f}) from {sst[0]:.0f} candidates at depths {a.push_dstep}-{a.push_dmax} '
            f'({sst[5]:.0f} nodes visited, {sst[2]:.0f} lines lost to pruning)')
        return k

    def start_push(rnd=False):
        n = pz['n'] + 1
        d = os.path.join(a.run, f'push{n}')
        os.makedirs(d, exist_ok=True)
        sites = os.path.join(d, 'sites.txt')
        log(f'PUSH {n}: start')
        if export_sites(sites) <= 0:
            log('  no sites: push skipped')
            pz['end_t'] = time.time()
            return False
        L.mz2_sites_load(sites.encode())
        for k, v in [('site_kmin', a.push_anchor[0]), ('site_kmax', a.push_anchor[1]), ('p_site', a.p_site_push)]:
            L.mz2_set(k.encode(), float(v))
        pool_min = max(1, best_saved - a.push_pool_margin)
        # the best rule tours known (this run's bests, the live files, the imports): template and donors
        allt = {}
        for f in [os.path.join(a.run, 'bests.txt')] + a.best_tours_abs + [x for x in a.live_abs if os.path.exists(x)]:
            for T, t in tour_pairs(f):
                allt[t] = max(T, allt.get(t, 0))
        top = sorted(allt.items(), key=lambda x: -x[1])[:max(1, a.donors)]
        if top:
            ddir = os.path.join(d, 'donors')
            os.makedirs(ddir, exist_ok=True)
            a.donor_files = []
            for i, (t, T) in enumerate(top):
                fp = os.path.join(ddir, f'd{i}.txt')
                open(fp, 'w').write(f'{T}\n{t}\n')
                a.donor_files.append(fp)
            a.gbest_file = a.donor_files[0]
            log(f'  template / donors: the best {len(top)} rule tours known ({top[0][1]}-{top[-1][1]})')
        gov.pmax = a.push_az_pause_max
        gov.cpu_t = a.push_az_cpu_temp
        mins = a.round_push_min if rnd else a.push_min
        methods = [m.strip() for m in a.push_methods.split(',') if m.strip()]
        method = methods[(n - 1) % len(methods)]
        pz['cur'] = Push(a, n, a.run, sites, pool_min, gov, a.seed * 100 + n, mins, method)
        pz['n'] = n
        pz['round'] = rnd
        P = pz['cur']
        what = (f'NRPA level {a.push_level} x {a.push_iters} on {a.push_threads} threads, anchors {P.anchors[0]}-{P.anchors[1]}'
                if method.startswith('nrpa') else f'{P.n_lns} {method} runs (one per CPU, each from a different top site tour)')
        if getattr(P, 'start_info', None):
            log(f'  starts (minutes/most opening/final moves shared with an earlier start): {P.start_info}')
        log(f'  method {method}: {what} (CPUs {a.push_cpus}) for {mins:g} min, pool >= {pool_min:.0f}, CPU held below '
            f'{a.push_cpu_temp:.0f}C; ' + ('the search pauses meanwhile, training follows' if rnd else f'{a.p_site_push:.0%} of games restart at a site'))
        return True

    def push_import():
        P = pz['cur']
        if P is None or not P.take():
            return
        L.mz2_import(P.chunk.encode(), ist.ctypes.data)
        log(f'  push {pz["n"]}: {(time.time() - P.t0) / 60:.0f} min, {P.method} duty {P.duty:.0%} (mean {P.mean_duty():.0%}), pool {P.tours} tours '
            f'(best {P.best}) | imported {ist[1]:.0f} ({ist[2]:.0f} nodes made, conflicts {ist[3]:.0f}, best {ist[4]:.0f})')

    def end_push():
        P = pz['cur']
        P.stop()
        gov.pmax = 0.25
        gov.cpu_t = a.cpu_temp
        gov.pause = min(gov.pause, 0.002)  # NRPA's heat is gone: the search starts again at full speed
        push_import()
        log(f'PUSH {pz["n"]} ({P.method}) done: {P.describe()}, {P.tours} pool tours, best {P.best}, mean duty {P.mean_duty():.0%}')
        pz['cur'] = None
        pz['end_t'] = time.time()
        # sites again (now with the push's tours) for the share of games that keep restarting there
        sites = os.path.join(P.dir, 'sites_after.txt')
        if export_sites(sites) > 0:
            L.mz2_sites_load(sites.encode())
        L.mz2_set(b'p_site', float(a.p_site_after))
        if not pz['explore'] and a.ramp_step > 0:
            pz['explore'] = True
            ramp_apply('first push done')
        if not pz['explore']:
            pz['explore'] = True
            for k, v in [('cpuct', a.explore_cpuct), ('dir_eps', a.explore_dir_eps), ('cpuct_sigma', a.explore_sigma)]:
                L.mz2_set(k.encode(), float(v))
            log(f'  more exploration from now on: CPUCT {a.explore_cpuct}, root noise {a.explore_dir_eps}, CPUCT spread {a.explore_sigma}')
        # the push's tours as training rows (positions with the tour's move and minutes; branch-offs)
        cap_p = 3_000_000
        prw = np.zeros(cap_p, ROW_DTYPE)
        pst = np.zeros(8)
        k = L.mz2_corpus(P.pool.encode(), 10 ** 6, 20000, 4, a.corpus_budget, a.seed + pz['n'], prw.ctypes.data, cap_p, pst.ctypes.data)
        if k > 0:
            nw, npol = strip_weak_policy(prw[:k], max(best_saved, ref))
            log(f'  push rows: policy targets {npol}, {nw} dropped (best tour through the position below '
                f'{max(best_saved, ref) - a.push_policy_margin:.0f}; their value labels stay)')
            new = torch.from_numpy(prw[:k].view(np.uint8).reshape(-1, ROW)).to(DEV)
            prow['t'] = new if prow['t'] is None else torch.cat([prow['t'], new])[-int(a.push_rows_max):]
            prow['left'] = a.push_frac_rounds
            log(f'  push rows: {k} from {pst[0]:.0f} tours (now {len(prow["t"])}), {a.push_frac:.0%} of each batch for {a.push_frac_rounds} rounds')
        pz['train_due'] = True  # train now

    ctl = {'path': os.path.join(a.run, 'control.json'), 'mtime': 0.0}

    ramp = {'level': a.ramp_level, 'ref': ref, 'fin': [], 'x': 0.0,
            'base': {'cpuct': a.explore_cpuct, 'dir_eps': a.explore_dir_eps, 'cpuct_sigma': a.explore_sigma, 'tau': a.tau,
                     'plns_t0': a.plns_t0, 'push_alpha': a.push_alpha},
            'cap': {'cpuct': a.ramp_cpuct, 'dir_eps': a.ramp_dir_eps, 'cpuct_sigma': a.ramp_sigma, 'tau': a.ramp_tau,
                    'plns_t0': a.ramp_plns_t0, 'push_alpha': a.ramp_push_alpha}}

    def ramp_apply(why):
        x = min(1.0, max(0.0, ramp['level'] * a.ramp_step))
        ramp['x'] = x
        v = {k: ramp['base'][k] + x * (ramp['cap'][k] - ramp['base'][k]) for k in ramp['base']}
        for k in ('cpuct', 'dir_eps', 'cpuct_sigma', 'tau'):
            L.mz2_set(k.encode(), float(v[k]))
        a.plns_t0, a.push_alpha = v['plns_t0'], v['push_alpha']
        ramp['now'] = {k: round(val, 3) for k, val in v.items()}
        log(f'  EXPLORATION level {ramp["level"]} ({x:.0%} of the way to the caps; {why}): CPUCT {v["cpuct"]:.2f}, root noise '
            f'{v["dir_eps"]:.3f}, CPUCT spread {v["cpuct_sigma"]:.3f}, move temperature {v["tau"]:.2f}, plns t0 {v["plns_t0"]:.0f}, '
            f'NRPA alpha {v["push_alpha"]:.3f}')

    def ramp_round():
        """after a training round: one level more if nothing new was found, back to 0 on a new record, a step back if
        too few games finished in the cycle"""
        if a.ramp_step <= 0:
            return
        fs = ramp['fin']
        share = sum(x[1] for x in fs) / max(1, sum(x[0] for x in fs))
        ramp['fin'] = []
        if best_saved >= ramp['ref'] + a.ramp_min_gain:
            ramp['ref'] = best_saved
            ramp['level'] = 0
            why = f'new record {best_saved}: back to the base'
        elif sum(x[0] for x in fs) >= 100 and share < a.ramp_min_finish:
            ramp['level'] = max(0, ramp['level'] - a.ramp_back)
            why = f'only {share:.0%} of the cycle\'s games finished: {a.ramp_back} back'
        else:
            ramp['level'] = min(ramp['level'] + 1, int(math.ceil(1 / a.ramp_step)))  # past the caps a level means nothing
            why = f'nothing {a.ramp_min_gain:g}+ above {ramp["ref"]} yet, {share:.0%} of the cycle\'s games finished'
        ramp_apply(why)

    def control():
        """Live changes without a restart: control.json may hold {"args": {name: value}} (this run's arguments, e.g.
        push_cpu_temp, push_az_cpu_temp, push_min, push_stall_min, cpu_temp), {"mz2": {name: value}} (search settings,
        as mz2_set takes them) and {"push_now": true}."""
        try:
            mt = os.path.getmtime(ctl['path'])
        except OSError:
            return False
        if mt == ctl['mtime']:
            return False
        ctl['mtime'] = mt
        try:
            c = json.load(open(ctl['path']))
        except (OSError, ValueError) as e:
            log(f'  control.json unreadable: {e!r}')
            return False
        for k, v in c.get('args', {}).items():
            if hasattr(a, k):
                cur = getattr(a, k)  # an int default (e.g. ramp_step 0) must not truncate a float
                setattr(a, k, float(v) if isinstance(cur, int) and not isinstance(cur, bool) and isinstance(v, float) else type(cur)(v))
        for k, v in c.get('mz2', {}).items():
            if L.mz2_set(k.encode(), float(v)) != 0:
                log(f'  control: unknown search setting {k}')
        gov.cpu_t = a.push_az_cpu_temp if pz['cur'] is not None else a.cpu_temp
        if pz['cur'] is not None:
            pz['cur'].limit = a.push_cpu_temp
            pz['cur'].t_end = pz['cur'].t0 + a.push_min * 60
        log(f'  control.json applied: {json.dumps(c)}')
        if 'ramp_level' in c and a.ramp_step > 0:
            ramp['level'] = int(c['ramp_level'])
            ramp_apply('set by control.json')
        if c.get('rollback_now'):
            if guard['prev'] is not None:
                log('  ROLLBACK to the previous network (control.json)')
                rollback()
            else:
                log('  rollback_now: no previous network kept (already rolled back?)')
        return bool(c.get('push_now'))

    pool = ThreadPoolExecutor(1)
    evaluate(0)
    best_saved = 0
    best_t = 0.0
    hour_best = {}
    t_rep = time.time()
    t_train = time.time() + a.first_train_min * 60 - a.train_every_min * 60
    tsec = {'net': 0.0, 'wait': 0.0, 'pause': 0.0}
    st = np.zeros(48)
    chk = np.zeros(48)
    win_best = 0
    guard = {'prev': None, 'base': None, 'after': [], 'fin': [], 'rollbacks': 0}
    def train_now():
        try:
            train_round()
        except Exception as e:  # keep searching
            log(f'  training round failed: {e!r}')
        if a.fresh_tree:
            fresh_tree()
        ramp_round()

    while not STOP and time.time() - t0 < a.hours * 3600:
        if pz['cur'] is not None and pz['round']:
            time.sleep(1.0)  # a round push: NRPA has the CPU (and the heat) to itself
            tsec['pause'] += 1.0
        else:
            for j in range(2):
                t1 = time.time()
                fut = pool.submit(step, j)
                evaluate(1 - j)
                t2 = time.time()
                fut.result()
                tsec['net'] += t2 - t1
                tsec['wait'] += time.time() - t2
            if gov.pause > 0:
                time.sleep(gov.pause)
                tsec['pause'] += gov.pause
        if pz['train_due'] and pz['cur'] is None:
            pz['train_due'] = False
            t_train = time.time()
            train_now()
        elif time.time() - t_train >= a.train_every_min * 60 and pz['cur'] is None:
            if a.round_push_min > 0 and not STOP and start_push(rnd=True):
                pass  # trains when the push ends
            else:
                t_train = time.time()
                train_now()
        if time.time() - t_rep >= a.report_seconds:
            L.mz2_stats(st.ctypes.data)
            dt = time.time() - t_rep
            g, fin, ev, mv = st[0], st[1], st[4], st[7]
            win_best = max(win_best, st[3])
            gu, gt, ct, gw, gm = gov.window()
            if g > 0:
                ramp['fin'].append((g, fin))
            if g >= 20:  # rollback guard: the share of games that finish, before vs after the last training round
                guard['fin'].append(fin / g)
                guard['fin'] = guard['fin'][-120:]
                guard['after'].append((g, fin))
                aft = guard['after'][-5:]
                ng, nf = sum(x[0] for x in aft), sum(x[1] for x in aft)
                if (a.guard > 0 and guard['prev'] is not None and guard['base'] is not None and guard['base'] >= a.guard_min
                        and len(aft) == 5 and ng >= 100 and nf / ng < a.guard * guard['base']):
                    log(f'  ROLLBACK to the previous network: finish share {nf / ng:.0%} over the last 5 windows, {guard["base"]:.0%} before the round')
                    rollback()
            log(f'games {g:.0f} ({st[24]:.0f} from a1, {st[19]:.0f} from forks, {st[38]:.0f} from sites, start depth {st[25] / max(1, st[19] + st[38]):.0f}), finished {fin / max(1, g):.0%}, '
                f'mean finish {st[2] / max(1, fin):.0f}, best game {st[3]:.0f}, length {st[9] / max(1, g):.0f} | evals {ev / dt / 1e3:.0f}k/s '
                f'(re-evals {st[31] / max(1, ev):.1%}), blocked {st[8] / max(1, ev + st[8]):.1%}, cursor depth {st[27] / max(1, ev):.0f}, '
                f'leaf +{st[26] / max(1, ev):.1f}, in-tree finishes {st[5] / 1e3:.0f}k (rule checks {st[42]:.0f} ok / {st[43]:.0f} failed), stuck proofs {st[37]:.0f}/{st[36]:.0f} | root value {st[34]:.0f} floor {st[33]:.0f} | net v{st[32]:.0f} | best {st[10]:.0f}')
            log(f'  tree {st[11] / 1e6:.0f}M/{st[13] / 1e6:.0f}M (ovf {st[12] / 1e6:.1f}M), prunes {st[14]:.0f} (last freed {st[15] / 1e6:.0f}M in {st[16]:.1f}s, dead moves kept {st[40] / 1e6:.2f}M, '
                f'unvisited {st[17]:.0f}s+), oom {st[28]:.0f} | forks q {st[18]:.0f} taken {st[19]:.0f} queue {st[22]:.0f} (top {st[23]:.0f}) | '
                f'gpu {gu:.0f}% {gt:.0f}C {gw:.0f}W {gm / 1024:.1f}GB, cpu {ct:.0f}C, pause {gov.pause * 1e3:.1f}ms | '
                f'net {tsec["net"]:.0f}s wait {tsec["wait"]:.0f}s paused {tsec["pause"]:.0f}s | RSS {rss_gb():.1f} GB')
            if a.check:
                L.mz2_check(chk.ctypes.data)
                log(f'  check: reachable {chk[0]:.0f}, live {chk[1]:.0f}, twice {chk[2]:.0f}, free but linked {chk[3]:.0f}, '
                    f'max depth {chk[4]:.0f}, key above parent {chk[5]:.0f}, child on a dead move {chk[6]:.0f}')
            tsec = {k: 0.0 for k in tsec}
            t_rep = time.time()
            buf_text = C.create_string_buffer(1 << 16)
            sc = L.mz2_best(buf_text, len(buf_text))
            if sc > best_saved:
                text = buf_text.value.decode()
                ok, vt, nfw = verify(text)
                if ok and vt == sc:
                    best_saved = sc
                    best_t = time.time() - t0
                    open(os.path.join(a.run, 'best.txt'), 'w').write(f'{sc}\n{text}\n')
                    with open(os.path.join(a.run, 'bests.txt'), 'a') as bf:
                        bf.write(f'{time.time() - t0:.0f}\t{sc}\t{text}\n')
                    log(f'  new best tour: {sc} minutes (verified: legal, both rules; {nfw} sinks not pinned by the next jump)')
                    if sc > record:
                        open(os.path.join(a.run, f'NEW_RECORD_{sc}.txt'), 'w').write(f'{sc}\n{text}\n')
                        log(f'  NEW RECORD {sc} (best under the rules was {record})')
                else:
                    log(f'  best tour {sc} FAILED verification: {vt} (free sinks {nfw})')
            # frontier push
            push_now = control()
            el = time.time() - t0
            if push_now and pz['cur'] is None and not STOP:
                start_push()
            elif pz['cur'] is not None:
                if pz['cur'].finished():
                    end_push()
                else:
                    push_import()
            elif a.push_first_min > 0 and not STOP:
                if pz['n'] == 0 and pz['end_t'] is None and el >= a.push_first_min * 60:
                    start_push()
                elif (pz['end_t'] is not None and el - best_t >= a.push_stall_min * 60
                      and time.time() - pz['end_t'] >= a.push_gap_min * 60):
                    start_push()
            hr = int((time.time() - t0) // 3600)
            hour_best[hr] = max(hour_best.get(hr, 0), int(st[3]))
            json.dump({'time': time.strftime('%Y-%m-%d %H:%M:%S'), 'elapsed_h': round((time.time() - t0) / 3600, 3),
                       'best': best_saved, 'best_found_at_h': round(best_t / 3600, 3), 'record': record,
                       'best_game_last_window': int(st[3]), 'best_game_by_hour': hour_best, 'net_version': version,
                       'evals_per_s': round(ev / dt), 'tree_nodes_M': round(st[11] / 1e6, 1), 'rss_gb': round(rss_gb(), 1),
                       'gpu_util': round(gu), 'gpu_temp': gt, 'cpu_temp': ct, 'pause_ms': round(gov.pause * 1e3, 2),
                       'finish_share_last_window': round(fin / max(1, g), 3), 'rollbacks': guard['rollbacks'],
                       'pushes': pz['n'], 'push_active': pz['cur'] is not None, 'push_duty': round(pz['cur'].duty, 2) if pz['cur'] else None,
                       'imported_tours': int(st[39]), 'exploring': pz['explore'], 'fresh_trees': fresh['n'],
                       'dead_moves_kept_M': round(st[40] / 1e6, 2), 'explore_level': ramp['level'],
                       'explore_x': round(ramp['x'], 3), 'explore_now': ramp.get('now')},
                      open(os.path.join(a.run, 'status.json'), 'w'), indent=1)
    if pz['cur'] is not None:
        pz['cur'].stop()
    torch.save({'model': model.state_dict(), 'cfg': model.cfg, 'version': version}, os.path.join(a.run, 'model.pt'))
    log(f'done: best {best_saved}')
    os._exit(0)


if __name__ == '__main__':
    main()
