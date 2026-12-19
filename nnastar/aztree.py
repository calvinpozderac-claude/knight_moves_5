#!/usr/bin/env python3
"""AlphaZero-style search on one shared tree (src/mz1.cpp) with a frozen network (no training).

  - The search of nnastar/az.py's self-play (PUCT with max backups, completed-Q moves sampled at --tau, root noise,
    root_all), but every game walks the same tree from a1 and nothing is discarded after a move: each game is a cursor
    that runs --sims simulations at its position, plays a move, and leaves the statistics for every later game.
  - Branching: the other searched moves within --fork-margin minutes of the best become forks in a bounded queue
    (best value first); an ended game restarts at the best fork (share --p-fork) or at a1.
  - Memory: 52-byte nodes in a preallocated array of --max-nodes; at --prune-at of it in use, the least recently
    visited subtrees are freed down to --prune-to and their slots reused.
  - Every h8 the search reaches is a real tour; the best is verified and saved (NEW_RECORD_<score>.txt if it beats
    the record).

  .venv/bin/python -m nnastar.aztree --run runs/aztree1 --model runs/az6/model.pt --hours 8
"""
import argparse
import ctypes as C
import json
import os
import signal
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import torch

from .lib import ROOT
from .model import AZNet, FUT_SCALE, featurize, unpack

sys.path.insert(0, os.path.join(ROOT, 'tools'))
DEV = 'cuda'
NA = 24
STOP = False


def _sigint(sig, frm):
    global STOP
    if STOP:
        raise KeyboardInterrupt
    STOP = True
    print('\nstopping...', flush=True)


def load_lib(path):
    L = C.CDLL(path)
    vp, d, i = C.c_void_p, C.c_double, C.c_int
    for name, res, args in [('mz1_init', None, [i, C.c_uint, d]), ('mz1_set', i, [C.c_char_p, d]),
                            ('mz1_step_range', None, [i, i, vp, vp, vp]), ('mz1_stats', None, [vp]),
                            ('mz1_best', i, [C.c_char_p, i]), ('mz1_check', None, [vp])]:
        f = getattr(L, name)
        f.restype, f.argtypes = res, args
    return L


def verify(text):
    from check_tour import check
    try:
        ok, T, mv, bad = check(text, show=False)
        return bool(ok) and mv <= 3 and not bad, int(T)
    except Exception as e:
        return False, str(e)


def record_minutes():
    d = os.path.join(ROOT, 'data', 'tours')
    return max(int(open(os.path.join(d, f)).readline()) for f in os.listdir(d) if f.startswith('record_'))


def rss_gb():
    for line in open('/proc/self/status'):
        if line.startswith('VmRSS'):
            return int(line.split()[1]) / 1e6
    return 0.0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/aztree')
    p.add_argument('--lib', default=os.path.join(ROOT, 'build', 'libmz1.so'))
    p.add_argument('--model', default='runs/az6/model.pt', help='AZNet checkpoint (az.py model.pt); used frozen')
    p.add_argument('--hours', type=float, default=8)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--games', type=int, default=4096, help='cursors in the tree (= network batch per step)')
    p.add_argument('--sims', type=int, default=2048, help='simulations at a cursor before it plays a move')
    p.add_argument('--cpuct', type=float, default=3.0)
    p.add_argument('--c-visit', type=float, default=50)
    p.add_argument('--c-scale', type=float, default=0.1, help='completed-Q weight (only with --pi-temp 0)')
    p.add_argument('--pi-temp', type=float, default=50, help='move policy: P(a)^pi_prior exp((q(a) - q_best) / pi_temp), q in minutes')
    p.add_argument('--pi-prior', type=float, default=0.0)
    p.add_argument('--root-all', type=int, default=1, help='1: every legal move at a cursor gets one visit before PUCT')
    p.add_argument('--dir-alpha', type=float, default=0.3)
    p.add_argument('--dir-eps', type=float, default=0.25, help='root noise weight at each cursor (0: off)')
    p.add_argument('--tau', type=float, default=2.0, help='move sampling temperature (0: greedy)')
    p.add_argument('--greedy', type=float, default=0.05, help='share of games that play greedily')
    p.add_argument('--dead-budget', type=int, default=200, help='dead_lookahead budget at each new node (0: off)')
    p.add_argument('--p-fork', type=float, default=0.5, help='share of ended games that restart at the best fork (else a1)')
    p.add_argument('--fork-margin', type=float, default=50, help='minutes below the best move a searched move may be and still fork (<0: off)')
    p.add_argument('--fork-stale', type=float, default=10, help='a fork whose value dropped by more than this is re-queued')
    p.add_argument('--fork-cap', type=float, default=250000)
    p.add_argument('--max-nodes', type=float, default=280e6, help='node array (52 bytes each)')
    p.add_argument('--prune-at', type=float, default=0.92)
    p.add_argument('--prune-to', type=float, default=0.6)
    p.add_argument('--threads', type=int, default=24)
    p.add_argument('--check', action='store_true', help='check the tree after every report (tests)')
    p.add_argument('--report-seconds', type=float, default=60)
    a = p.parse_args()
    os.makedirs(a.run, exist_ok=True)
    json.dump(vars(a), open(os.path.join(a.run, 'args.json'), 'w'), indent=1)
    logf = open(os.path.join(a.run, 'log.txt'), 'a')
    t0 = time.time()

    def log(m):
        line = f'[{time.strftime("%H:%M:%S")} {time.time() - t0:8.0f}s] {m}'
        print(line, flush=True)
        logf.write(line + '\n')
        logf.flush()

    signal.signal(signal.SIGINT, _sigint)
    signal.signal(signal.SIGTERM, _sigint)
    torch.backends.cudnn.benchmark = True
    L = load_lib(a.lib)
    record = record_minutes()
    log(json.dumps(vars(a)))

    ck = torch.load(a.model, map_location='cpu')
    model = AZNet(ck['cfg']['channels'], ck['cfg']['blocks']).to(DEV).to(memory_format=torch.channels_last)
    model.load_state_dict(ck['model'])
    model.eval()
    for q in model.parameters():
        q.requires_grad_(False)
    log(f'network {a.model} ({ck["cfg"]}), frozen; record to beat {record}')

    for k, v in [('sims', a.sims), ('cpuct', a.cpuct), ('c_visit', a.c_visit), ('c_scale', a.c_scale), ('tau', a.tau),
                 ('greedy', a.greedy), ('dead_budget', a.dead_budget), ('threads', a.threads), ('dir_alpha', a.dir_alpha),
                 ('dir_eps', a.dir_eps), ('pi_temp', a.pi_temp), ('pi_prior', a.pi_prior), ('root_all', a.root_all),
                 ('p_fork', a.p_fork), ('fork_margin', a.fork_margin), ('fork_stale', a.fork_stale), ('fork_cap', a.fork_cap),
                 ('prune_at', a.prune_at), ('prune_to', a.prune_to)]:
        assert L.mz1_set(k.encode(), float(v)) == 0, k
    L.mz1_init(a.games, a.seed, a.max_nodes)
    G = a.games
    parts = [(0, G // 2), (G // 2, G)]
    leaves = np.zeros((G, 204), np.uint8)
    logit_np = np.zeros((G, NA), np.float32)
    val_np = np.zeros(G, np.float32)
    pins = [torch.zeros((hi - lo, 204), dtype=torch.uint8).pin_memory() for lo, hi in parts]
    L.mz1_step_range(0, G, None, None, leaves.ctypes.data)

    @torch.inference_mode()
    def evaluate(j):
        lo, hi = parts[j]
        pins[j].numpy()[:] = leaves[lo:hi]
        d = unpack(pins[j].to(DEV, non_blocking=True))
        with torch.autocast('cuda', dtype=torch.bfloat16):
            x = featurize(d['alt'], d['vis'], d['pos'], d['T']).to(memory_format=torch.channels_last)
            lg, v = model(x, d['pos'])
        logit_np[lo:hi] = lg.float().cpu().numpy()
        val_np[lo:hi] = (v.float() * FUT_SCALE).cpu().numpy()

    def step(j):  # ctypes releases the GIL: this runs in a worker thread while the main thread drives the GPU
        lo, hi = parts[j]
        L.mz1_step_range(lo, hi, logit_np[lo:].ctypes.data, val_np[lo:].ctypes.data, leaves[lo:].ctypes.data)

    pool = ThreadPoolExecutor(1)
    evaluate(0)
    best_saved = 0
    t_rep = time.time()
    tsec = {'net': 0.0, 'wait': 0.0}
    st = np.zeros(32)
    chk = np.zeros(40)
    while not STOP and time.time() - t0 < a.hours * 3600:
        for j in range(2):  # search half j on the CPU while the network evaluates the other half
            t1 = time.time()
            fut = pool.submit(step, j)
            evaluate(1 - j)
            t2 = time.time()
            fut.result()
            tsec['net'] += t2 - t1
            tsec['wait'] += time.time() - t2
        if time.time() - t_rep >= a.report_seconds:
            L.mz1_stats(st.ctypes.data)
            dt = time.time() - t_rep
            g, fin, ev, mv = st[0], st[1], st[4], st[7]
            log(f'games {g:.0f} ({g / dt * 60:.0f}/min, {st[24]:.0f} from a1, {st[19]:.0f} from forks at mean depth {st[25] / max(1, st[19]):.0f}), '
                f'finished {fin / max(1, g):.0%}, mean finish {st[2] / max(1, fin):.0f}, best game {st[3]:.0f}, mean length {st[9] / max(1, g):.0f} | '
                f'evals {ev / dt / 1e3:.0f}k/s, blocked {st[8] / max(1, ev + st[8]):.1%}, cursor depth {st[27] / max(1, ev):.0f}, '
                f'leaf depth below it {st[26] / max(1, ev):.1f}, in-tree finishes {st[5] / 1e3:.0f}k, moves {mv:.0f}, solved-cursor {st[6] / max(1, mv):.1%}')
            log(f'  tree: {st[11] / 1e6:.0f}M nodes live of {st[13] / 1e6:.0f}M (high {st[29] / 1e6:.0f}M, overflow {st[12] / 1e6:.1f}M), '
                f'prunes {st[14]:.0f} (last freed {st[15] / 1e6:.0f}M in {st[16]:.1f}s, nodes unvisited for {st[17]:.0f}s+), oom {st[28]:.0f} | '
                f'forks queued {st[18]:.0f}, taken {st[19]:.0f}, stale {st[20]:.0f}, repeats {st[21]:.0f}, queue {st[22]:.0f} (top {st[23]:.0f}) | '
                f'net {tsec["net"]:.0f}s waiting on tree {tsec["wait"]:.0f}s | RSS {rss_gb():.1f} GB | best {st[10]:.0f}')
            if a.check:
                L.mz1_check(chk.ctypes.data)
                log(f'  check: reachable {chk[0]:.0f}, live {chk[1]:.0f}, twice {chk[2]:.0f}, free but linked {chk[3]:.0f}, '
                    f'max depth {chk[4]:.0f}, newer than parent {chk[5]:.0f} | legal moves of expanded nodes: '
                    + ' '.join(f'{k}:{chk[8 + k]:.3f}' for k in range(1, 25) if chk[8 + k] >= 0.0005))
            tsec = {k: 0.0 for k in tsec}
            t_rep = time.time()
            buf_text = C.create_string_buffer(1 << 16)
            sc = L.mz1_best(buf_text, len(buf_text))
            if sc > best_saved:
                text = buf_text.value.decode()
                ok, vt = verify(text)
                if ok and vt == sc:
                    best_saved = sc
                    open(os.path.join(a.run, 'best.txt'), 'w').write(f'{sc}\n{text}\n')
                    log(f'  new best tour: {sc} minutes (verified)')
                    if sc > record:
                        open(os.path.join(a.run, f'NEW_RECORD_{sc}.txt'), 'w').write(f'{sc}\n{text}\n')
                        log(f'  NEW RECORD {sc} (record was {record})')
                else:
                    log(f'  best tour {sc} FAILED verification: {vt}')
    log(f'done: best {best_saved}')


if __name__ == '__main__':
    main()
