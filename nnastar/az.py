#!/usr/bin/env python3
"""AlphaZero-style self-play with max backups (src/mz.cpp) and a policy + value network trained as it plays.

  - Many games are played side by side; each move gets --sims simulations of PUCT over a tree whose values are final
    scores backed up by max (see src/mz.cpp). Every h8 the search reaches is a real tour and is kept if it is the best.
  - Each played position gives a row: the completed-Q policy pi' (policy target), the game's outcome raised to any
    finish found from that position or later (z), and the search value at the root (q).
    Value target = z + --wq * (max(q, z) - z); 0 means "no finish".
  - The network trains continuously on a replay buffer of the latest --replay rows: after every --train-every new rows,
    enough steps that each row is drawn about --reuse times.
  - Before self-play the network is pretrained on --seed-tours (the move played, and the tour's minutes as value);
    those tours also seed the restart archive.

  .venv/bin/python -m nnastar.az --run runs/az1 --hours 8 --seed-tours runs/seeds/diverse.txt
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
import torch.nn.functional as F

from .lib import ROOT
from .model import AZNet, featurize, fut_loss, n_params, unpack, FUT_SCALE

sys.path.insert(0, os.path.join(ROOT, 'tools'))
DEV = 'cuda'
NA = 24
ROW = 316
ROW_DTYPE = np.dtype([('s', 'u1', (204,)), ('pi', '<f4', (NA,)), ('z', '<f4'), ('q', '<f4'), ('legal', '<u4'), ('game', '<u4')])
assert ROW_DTYPE.itemsize == ROW
STOP = False


def _sigint(sig, frm):
    global STOP
    if STOP:
        raise KeyboardInterrupt
    STOP = True
    print('\nstopping...', flush=True)


def load_lib(path):
    L = C.CDLL(path)
    vp, i64, d, i = C.c_void_p, C.c_longlong, C.c_double, C.c_int
    for name, res, args in [('mz_init', None, [i, C.c_uint]), ('mz_set', i, [C.c_char_p, d]), ('mz_archive_tours', i, [C.c_char_p]),
                            ('mz_tour_rows', i64, [C.c_char_p, vp, i64]), ('mz_step', None, [vp, vp, vp]), ('mz_step_range', None, [i, i, vp, vp, vp]),
                            ('mz_rows', i64, [vp, i64]), ('mz_pending_rows', i64, []), ('mz_stats', None, [vp]),
                            ('mz_best', i, [C.c_char_p, i])]:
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


def unpack_rows(rec):
    """(B, 316) uint8 GPU tensor -> features, pos, pi, value target pieces, legal mask."""
    d = unpack(rec[:, :204])
    tail = rec[:, 204:].contiguous()
    pi = tail[:, :96].contiguous().view(torch.float32)
    zq = tail[:, 96:104].contiguous().view(torch.float32)
    legal = tail[:, 104:108].contiguous().view(torch.int32).squeeze(1)
    bits = ((legal[:, None] >> torch.arange(NA, device=rec.device)) & 1).bool()
    return d, pi, zq[:, 0], zq[:, 1], bits


def net_in(d):
    return featurize(d['alt'], d['vis'], d['pos'], d['T']).to(memory_format=torch.channels_last)


def losses(model, rec, wq):
    d, pi, z, q, legal = unpack_rows(rec)
    with torch.autocast('cuda', dtype=torch.bfloat16):
        logit, v = model(net_in(d), d['pos'])
    tgt = z + wq * (torch.maximum(q, z) - z)
    lv = fut_loss(v.float(), tgt / FUT_SCALE)
    lp = -(pi * F.log_softmax(logit.float().masked_fill(~legal, -1e9), 1)).sum(1).mean()
    ent = -(pi * torch.log(pi.clamp(min=1e-9))).sum(1).mean()
    mae = (v.float() * FUT_SCALE - tgt).abs().mean()
    return lv, lp, lp - ent, mae


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/az')
    p.add_argument('--lib', default=os.path.join(ROOT, 'build', 'libmz.so'))
    p.add_argument('--hours', type=float, default=1)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--seed-tours', nargs='*', default=['runs/seeds/diverse.txt'])
    p.add_argument('--games', type=int, default=2048, help='games played side by side (= network batch per step)')
    p.add_argument('--sims', type=int, default=64, help='new simulations per move')
    p.add_argument('--cpuct', type=float, default=1.5)
    p.add_argument('--c-visit', type=float, default=50)
    p.add_argument('--c-scale', type=float, default=0.1, help='weight of the search values in the improved policy (only with --pi-temp 0)')
    p.add_argument('--pi-temp', type=float, default=50, help='policy target: P(a) exp((q(a) - q_best) / pi_temp), q in minutes; 0: completed-Q with --c-scale')
    p.add_argument('--pi-prior', type=float, default=1.0, help='weight of log P in the policy target (0: search values only)')
    p.add_argument('--pi-smooth', type=float, default=0.0, help='share of the stored policy target spread evenly over legal moves')
    p.add_argument('--root-all', type=int, default=0, help='1: every legal root move gets one visit before PUCT selection')
    p.add_argument('--dir-alpha', type=float, default=0.3, help='Dirichlet noise at every root (not in greedy games)')
    p.add_argument('--dir-eps', type=float, default=0.25, help='weight of the root noise (0: off)')
    p.add_argument('--restart-k', type=int, default=32, help='restart candidates; the least-played (square, depth, T) cell wins')
    p.add_argument('--restart-tail', type=int, default=10, help='restarts begin at least this many moves before the game ended')
    p.add_argument('--cell-t', type=float, default=50, help='minutes per T bucket of a restart cell')
    p.add_argument('--no-overlap', dest='overlap', action='store_false', help='step all games, then evaluate (no CPU/GPU overlap)')
    p.add_argument('--tau', type=float, default=1.0, help='move sampling temperature on the improved policy (0: greedy)')
    p.add_argument('--greedy', type=float, default=0.05, help='share of games that play the improved policy greedily')
    p.add_argument('--p-restart', type=float, default=0.25, help='share of games that start partway along an earlier game')
    p.add_argument('--dead-budget', type=int, default=200, help='dead_lookahead budget at each new node (0: off)')
    p.add_argument('--threads', type=int, default=8)
    p.add_argument('--channels', type=int, default=64)
    p.add_argument('--blocks', type=int, default=6)
    p.add_argument('--lr', type=float, default=1e-3)
    p.add_argument('--wd', type=float, default=1e-4)
    p.add_argument('--batch', type=int, default=1024)
    p.add_argument('--replay', type=float, default=3e6, help='rows kept for training (newest)')
    p.add_argument('--train-every', type=int, default=32768, help='new rows between training bursts')
    p.add_argument('--reuse', type=float, default=4, help='times each row is drawn, on average')
    p.add_argument('--min-rows', type=int, default=100000, help='rows needed before training on self-play starts')
    p.add_argument('--wq', type=float, default=0.5, help='weight of the search value above the outcome in the value target')
    p.add_argument('--pretrain-steps', type=int, default=3000, help='ignored with --init-model')
    p.add_argument('--init-model', default='', help='start from this model.pt (its channels/blocks are used) instead of pretraining')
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
    torch.manual_seed(a.seed)
    torch.backends.cudnn.benchmark = True
    L = load_lib(a.lib)
    record = record_minutes()
    log(json.dumps(vars(a)))

    ck = torch.load(a.init_model, map_location='cpu') if a.init_model else None
    if ck:
        a.channels, a.blocks = ck['cfg']['channels'], ck['cfg']['blocks']
    model = AZNet(a.channels, a.blocks).to(DEV).to(memory_format=torch.channels_last)
    if ck:
        model.load_state_dict(ck['model'])
        log(f'network loaded from {a.init_model}')
    opt = torch.optim.AdamW(model.parameters(), lr=a.lr, weight_decay=a.wd)
    log(f'network: {n_params(model) / 1e3:.0f}k parameters; record {record}')

    cap = int(a.replay)
    buf = torch.zeros((cap, ROW), dtype=torch.uint8, device=DEV)
    n_buf = 0
    at = 0

    def add(rows):
        nonlocal n_buf, at
        t = torch.from_numpy(rows.view(np.uint8).reshape(-1, ROW)).to(DEV)
        for s in range(0, len(t), cap):
            c = t[s:s + cap]
            k = min(len(c), cap - at)
            buf[at:at + k] = c[:k]
            if k < len(c):
                buf[:len(c) - k] = c[k:]
            at = (at + len(c)) % cap
            n_buf = min(cap, n_buf + len(c))

    def train_steps(n, src=None):
        model.train()
        tot = np.zeros(4)
        for _ in range(n):
            idx = torch.randint(0, n_buf if src is None else len(src), (a.batch,), device=DEV)
            rec = buf[idx] if src is None else src[idx]
            lv, lp, kl, mae = losses(model, rec, a.wq)
            opt.zero_grad(set_to_none=True)
            (lv + lp).backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            opt.step()
            tot += [lv.item(), lp.item(), kl.item(), mae.item()]
        model.eval()
        return tot / max(1, n)

    # pretraining on the seed tours
    seed_rows = []
    for f in a.seed_tours:
        out = np.zeros(400000, ROW_DTYPE)
        n = L.mz_tour_rows(f.encode(), out.ctypes.data, len(out))
        seed_rows.append(out[:n])
        k = L.mz_archive_tours(f.encode())
        log(f'seed tours {f}: {k} tours, {n} rows')
    seed_rows = np.concatenate(seed_rows) if seed_rows else np.zeros(0, ROW_DTYPE)
    if len(seed_rows) and a.pretrain_steps and not ck:
        src = torch.from_numpy(seed_rows.view(np.uint8).reshape(-1, ROW)).to(DEV)
        r = train_steps(a.pretrain_steps, src)
        log(f'pretrained {a.pretrain_steps} steps on {len(seed_rows)} seed rows: value loss {r[0]:.4f} (mae {r[3]:.0f}) policy CE {r[1]:.3f}')
    model.eval()

    for k, v in [('sims', a.sims), ('cpuct', a.cpuct), ('c_visit', a.c_visit), ('c_scale', a.c_scale), ('tau', a.tau),
                 ('greedy', a.greedy), ('p_restart', a.p_restart), ('dead_budget', a.dead_budget), ('threads', a.threads),
                 ('dir_alpha', a.dir_alpha), ('dir_eps', a.dir_eps), ('pi_temp', a.pi_temp), ('restart_k', a.restart_k),
                 ('restart_tail', a.restart_tail), ('cell_t', a.cell_t),
                 ('pi_prior', a.pi_prior), ('pi_smooth', a.pi_smooth), ('root_all', a.root_all)]:
        assert L.mz_set(k.encode(), float(v)) == 0, k
    L.mz_init(a.games, a.seed)  # after the settings: the first games already start with them (p_restart, greedy)
    G = a.games
    parts = [(0, G // 2), (G // 2, G)] if a.overlap else [(0, G)]
    leaves = np.zeros((G, 204), np.uint8)
    logit_np = np.zeros((G, NA), np.float32)
    val_np = np.zeros(G, np.float32)
    rows_np = np.zeros(1 << 20, ROW_DTYPE)
    pins = [torch.zeros((hi - lo, 204), dtype=torch.uint8).pin_memory() for lo, hi in parts]
    L.mz_step(None, None, leaves.ctypes.data)

    def evaluate(j):
        lo, hi = parts[j]
        with torch.inference_mode():
            pins[j].numpy()[:] = leaves[lo:hi]
            d = unpack(pins[j].to(DEV, non_blocking=True))
            with torch.autocast('cuda', dtype=torch.bfloat16):
                lg, v = model(net_in(d), d['pos'])
            logit_np[lo:hi] = lg.float().cpu().numpy()
            val_np[lo:hi] = (v.float() * FUT_SCALE).cpu().numpy()

    def step(j):  # ctypes releases the GIL: this runs in a worker thread while the main thread drives the GPU
        lo, hi = parts[j]
        L.mz_step_range(lo, hi, logit_np[lo:].ctypes.data, val_np[lo:].ctypes.data, leaves[lo:].ctypes.data)

    pool = ThreadPoolExecutor(1)
    evaluate(0)
    best, best_saved = 0, 0
    since_train = 0
    t_rep = time.time()
    t_save = time.time()
    tsec = {'tree': 0.0, 'net': 0.0, 'wait': 0.0, 'train': 0.0}
    trn = np.zeros(4)
    n_trn = 0
    total_rows = 0
    st = np.zeros(16)
    while not STOP and time.time() - t0 < a.hours * 3600:
        for j in range(len(parts)):
            t1 = time.time()
            if len(parts) > 1:  # search half j on the CPU while the network evaluates the other half
                fut = pool.submit(step, j)
                evaluate(1 - j)
                t2 = time.time()
                fut.result()
                t3 = time.time()
                tsec['net'] += t2 - t1
                tsec['wait'] += t3 - t2
            else:
                step(0)
                t2 = time.time()
                evaluate(0)
                tsec['tree'] += t2 - t1
                tsec['net'] += time.time() - t2
        n = L.mz_rows(rows_np.ctypes.data, len(rows_np))
        if n:
            add(rows_np[:n])
            since_train += n
            total_rows += n
        if n_buf >= a.min_rows and since_train >= a.train_every:
            t4 = time.time()
            steps = max(1, int(since_train * a.reuse / a.batch))
            trn += train_steps(steps) * steps
            n_trn += steps
            since_train = 0
            tsec['train'] += time.time() - t4
        if time.time() - t_rep >= a.report_seconds:
            L.mz_stats(st.ctypes.data)
            dt = time.time() - t_rep
            g, fin = st[0], st[1]
            buf_t = ''
            if n_buf:
                with torch.no_grad():
                    idx = torch.randint(0, n_buf, (min(n_buf, 65536),), device=DEV)
                    _, _, z, q, _ = unpack_rows(buf[idx])
                    buf_t = f'buffer {n_buf / 1e6:.2f}M rows, z>0 {(z > 0).float().mean():.0%}, mean z {z.mean():.0f}, mean q {q.mean():.0f}'
            r = trn / max(1, n_trn)
            log(f'games {g:.0f} ({g / dt * 60:.0f}/min), finished {fin / max(1, g):.0%}, mean finish {st[2] / max(1, fin):.0f}, best game {st[3]:.0f}, '
                f'mean length {st[9] / max(1, g):.0f} | evals {st[4] / dt / 1e3:.0f}k/s, in-tree finishes {st[5] / 1e3:.0f}k, solved-root moves {st[6] / max(1, st[7]):.1%}, '
                f'restarts {st[8]:.0f} (mean depth {st[12] / max(1, st[8]):.0f}), nodes {st[11] / 1e6:.1f}M (trees {st[13] / 1e9:.2f} GB), '
                f'RSS {rss_gb():.1f} GB | best {st[10]:.0f}')
            log(f'  train: {n_trn} steps, value loss {r[0]:.4f} (mae {r[3]:.0f}), policy CE {r[1]:.3f} (KL {r[2]:.3f}) | {buf_t} | '
                f'time tree {tsec["tree"]:.0f}s net {tsec["net"]:.0f}s waiting on tree {tsec["wait"]:.0f}s train {tsec["train"]:.0f}s')
            trn[:] = 0
            n_trn = 0
            tsec = {k: 0.0 for k in tsec}
            t_rep = time.time()
            buf_text = C.create_string_buffer(1 << 16)
            sc = L.mz_best(buf_text, len(buf_text))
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
        if time.time() - t_save > 600:
            torch.save({'model': model.state_dict(), 'cfg': model.cfg}, os.path.join(a.run, 'model.pt'))
            t_save = time.time()
    torch.save({'model': model.state_dict(), 'cfg': model.cfg}, os.path.join(a.run, 'model.pt'))
    log(f'done: best {best_saved}, {total_rows} rows')


if __name__ == '__main__':
    main()
