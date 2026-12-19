#!/usr/bin/env python3
"""Best-first (A*) search guided by a frozen AlphaZero value network (nnastar/az.py's AZNet). No training.

  - The search starts at a1. Every expanded position's children are scored by the network's value head, which
    predicts the final score of the tour (minutes so far + minutes to go), and the open list pops the highest first.
  - The open list is capped at --max-open: once it is full, the lowest-predicted entries are thrown out for good
    (the engine keeps the top --prune-keep share each time it overflows; no reserve, no disk tier).
  - Engine: src/nnastar.cpp (build/libnnastar.so) A* only; its NRPA workers are never started. Duplicate positions are
    skipped unless reached with more minutes; children proven dead by a bounded lookahead (--lookahead) are dropped.
  - Every jump into h8 is a finished tour; the best one is verified and saved (NEW_RECORD_<score>.txt if it beats
    the record).

  .venv/bin/python -m nnastar.azstar --run runs/azstar1 --model runs/az6/model.pt --hours 8
"""
import argparse
import json
import os
import signal
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import torch

from . import lib as K
from .model import AZNet, FUT_SCALE, featurize, unpack

sys.path.insert(0, os.path.join(K.ROOT, 'tools'))
DEV = 'cuda'
REC = 204
STOP = False


def _sigint(sig, frm):
    global STOP
    if STOP:
        raise KeyboardInterrupt
    STOP = True
    print('\nstopping...', flush=True)


def verify(text):
    from check_tour import check
    try:
        ok, T, mv, bad = check(text, show=False)
        return bool(ok) and mv <= 3 and not bad, int(T)
    except Exception as e:
        return False, str(e)


def record_minutes():
    d = os.path.join(K.ROOT, 'data', 'tours')
    return max(int(open(os.path.join(d, f)).readline()) for f in os.listdir(d) if f.startswith('record_'))


def rss_gb():
    for line in open('/proc/self/status'):
        if line.startswith('VmRSS'):
            return int(line.split()[1]) / 1e6
    return 0.0


@torch.inference_mode()
def value(model, rec, chunk):
    """rec: (n, 204) uint8 pinned CPU tensor of positions -> predicted final scores (minutes), float32 numpy."""
    out = []
    for s in range(0, len(rec), chunk):
        part = rec[s:s + chunk]
        n = len(part)
        m = -(-n // 4096) * 4096  # a few fixed batch shapes, so cudnn's autotuning is not redone for every batch
        g = torch.zeros((m, rec.shape[1]), dtype=torch.uint8, device=DEV)
        g[:n] = part.to(DEV, non_blocking=True)
        d = unpack(g)
        with torch.autocast('cuda', dtype=torch.bfloat16):
            x = featurize(d['alt'], d['vis'], d['pos'], d['T']).to(memory_format=torch.channels_last)
            _, v = model(x, d['pos'])
        out.append((v[:n].float() * FUT_SCALE).cpu())
    return torch.cat(out).numpy() if out else np.zeros(0, np.float32)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/azstar')
    p.add_argument('--model', default='runs/az6/model.pt', help='AZNet checkpoint (az.py model.pt); used frozen')
    p.add_argument('--hours', type=float, default=8)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--max-open', type=float, default=128e6, help='open-list (buffer) cap')
    p.add_argument('--prune-keep', type=float, default=0.95, help='share of the buffer kept (the best) when it overflows')
    p.add_argument('--max-nodes', type=float, default=500e6, help='node table (12 bytes each); full: unreferenced nodes are collected')
    p.add_argument('--dedup-log2', type=int, default=28, help='log2 of the duplicate table slots (12 bytes each)')
    p.add_argument('--lookahead', type=int, default=200, help='drop children proven dead within this many lookahead nodes (0: off)')
    p.add_argument('--pop-batch', type=int, default=4096, help='positions expanded per batch')
    p.add_argument('--threads', type=int, default=24)
    p.add_argument('--chunk', type=int, default=32768, help='network batch')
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
    record = record_minutes()
    log(json.dumps(vars(a)))

    ck = torch.load(a.model, map_location='cpu')
    model = AZNet(ck['cfg']['channels'], ck['cfg']['blocks']).to(DEV).to(memory_format=torch.channels_last)
    model.load_state_dict(ck['model'])
    model.eval()
    for q in model.parameters():
        q.requires_grad_(False)
    log(f'network {a.model} ({ck["cfg"]}), frozen; record to beat {record}')

    K.init(a.seed)
    for k, v in [('novelty_w', 0), ('p_label', 0), ('dead_rate', 0), ('lookahead', a.lookahead), ('reserve_cap', 0),
                 ('prune_keep', a.prune_keep), ('pool_min', 1e9)]:
        K.set_param(k, v)
    astar = K.AStar('', 0, int(a.max_nodes), int(a.max_open), a.dedup_log2)

    cap = 24 * a.pop_batch + 64
    bufs = [torch.empty((cap, REC), dtype=torch.uint8).pin_memory() for _ in range(2)]
    ex = ThreadPoolExecutor(1)
    slot = 0
    n_cur = astar.expand(slot, a.pop_batch, a.threads, bufs[slot].numpy())
    best_saved = 0
    t_rep = time.time()
    st_prev = astar.stats()
    tsec = {'net': 0.0, 'wait': 0.0}
    while not STOP and time.time() - t0 < a.hours * 3600:
        if n_cur == 0 and astar.stats()['open'] == 0:
            log('open list empty: the search is exhausted')
            break
        # expand the next batch on the CPU while the network scores this one
        nxt = 1 - slot
        t1 = time.time()
        fut = ex.submit(astar.expand, nxt, a.pop_batch, a.threads, bufs[nxt].numpy())
        f = value(model, bufs[slot][:n_cur], a.chunk) if n_cur else np.zeros(0, np.float32)
        t2 = time.time()
        n_next = fut.result()
        tsec['net'] += t2 - t1
        tsec['wait'] += time.time() - t2
        astar.push(slot, f)
        slot, n_cur = nxt, n_next

        if time.time() - t_rep >= a.report_seconds:
            astar.found()  # not used: keep the engine's queues empty
            astar.tree_samples()
            astar.elite_samples()
            st = astar.stats()
            dt = time.time() - t_rep
            de = st['expansions'] - st_prev['expansions']
            dc = st['children'] - st_prev['children']
            log(f"expansions {de / dt / 1e3:.0f}k/s, children scored {dc / dt / 1e3:.0f}k/s, finishes {st['finishes'] - st_prev['finishes']:.0f} | "
                f"open {st['open'] / 1e6:.1f}M (top f {st['top_f']:.0f}, last dropped f {st['drop_f']:.0f}, dropped {st['dropped'] / 1e6:.0f}M), "
                f"nodes {st['nodes'] / 1e6:.0f}M, gc {st['gc']:.0f}, max depth {st['maxdepth']:.0f}, proven dead {st['proven'] - st_prev['proven']:.0f}, "
                f"dup {st['dup'] - st_prev['dup']:.0f}, dedup clears {st['dedup_clears']:.0f} | net {tsec['net']:.0f}s waiting on search {tsec['wait']:.0f}s | "
                f"RSS {rss_gb():.1f} GB | best {st['best']:.0f}")
            tsec = {k: 0.0 for k in tsec}
            st_prev = st
            t_rep = time.time()
            sc = int(st['best'])
            if sc > best_saved:
                text = astar.best()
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
