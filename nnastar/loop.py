#!/usr/bin/env python3
"""Self-contained learning loop: the NN-guided search is the only source of data.

Each round:
  1. search   best-first search on the frozen network, f = T + predicted future minutes - novelty penalty (--guide
              expected; the finish probability is not used; --guide logp weights by it). The tree persists across
              rounds, so every expansion is a position never expanded before, and the novelty penalty moves effort
              away from subtrees that have already had a lot of it. The open list is a bounded buffer of the most
              promising positions: when it fills, the lowest f move to a reserve in memory (--reserve-cap), whose own
              lowest f go to disk (--spill-dir, up to --disk-cap-gb). When the buffer runs dry the reserve comes
              back, or once it is empty, files from disk; either way rescored by the current network. It starts wide, since a
              narrow one drains before the network knows anything, and narrows in rounds that finish many tours
              without a new best.
  2. targets  every position on a finished path: future = max(current, new). --target final (default): one output, the
              best final score reachable from a position (T + minutes to go), 0 for positions ruled out; T is an
              input. --target future: minutes to go on finishing positions only, plus a finish probability.
              Every position on a finished path: reach 1, future = max(current, new). Reach 0 only for what the search
              has ruled out: dead ends, and expanded positions with nothing left below them (no open entry, nothing
              thrown out, nothing skipped as a duplicate). "No finish yet" is not evidence (--neg-unfinished).
  3. measure  score the round's new positions with the network that has never trained on them.
  4. train    one network for the whole run, updated each round on the store with the round's new finishes in it
              (--fresh-each-round: a new network from scratch each round), drawing rows evenly across depth x final-score strata (the store is
              mostly near-copies of a few tours; drawn uniformly, the best tours' positions were barely fit), early-
              stopped on held-out branches drawn the same way: an update that doesn't beat the network it started
              from on them is not kept. The fit on the best tours is logged every round.
  5. rescore  the whole open list with the new network, then back to 1.

  .venv/bin/python -m nnastar.loop --hours 1 --run runs/nnloop
"""
import argparse
import copy
import json
import math
import os
import signal
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import torch
import torch.nn.functional as F

from . import lib as K
from .model import TinyNet, class_weights, featurize, fut_loss, n_params, unpack, FUT_SCALE, REC
from .replay import row_hash

sys.path.insert(0, os.path.join(K.ROOT, 'tools'))
HOLD = 0x80
F_REF = 8000.0
TARGET = 'future'  # 'final': one output, the best final score reachable from the position (0 if none can finish); see --target
STOP = False
DEV = 'cuda'


def _sigint(sig, frm):
    global STOP
    if STOP:
        raise KeyboardInterrupt
    STOP = True
    print('\nstopping after the current step (Ctrl-C again to abort)...', flush=True)


def as_bytes(arr):
    return torch.from_numpy(np.ascontiguousarray(arr).view(np.uint8).reshape(-1, REC))


class Store:
    """Every labelled position, identified without its minutes so far. `label` holds the best known future minutes,
    or -1 if no finish is known. Targets only rise and are never cleared."""

    def __init__(self, cap):
        self.cap = int(cap)
        self.a = np.empty(self.cap, K.SAMPLE_DTYPE)
        self.round = np.empty(self.cap, np.int32)
        self.n = 0
        self.keys = np.zeros(0, np.uint64)  # sorted
        self.idx = np.zeros(0, np.int64)

    @staticmethod
    def to_future(arr):
        """Engine labels are final scores (0: none known) -> future minutes (-1: none known)."""
        arr = arr.copy()
        arr['label'] = np.where(arr['label'] > 0, np.maximum(arr['label'] - arr['T'], 0), -1)
        return arr

    @staticmethod
    def dedup(arr):
        """One row per position, with the best future among its copies."""
        if len(arr) == 0:
            return arr
        h = row_hash(arr, with_T=False)
        order = np.lexsort((-arr['label'], h))
        hs = h[order]
        first = np.ones(len(hs), bool)
        first[1:] = hs[1:] != hs[:-1]
        return arr[order[first]]

    def _reindex(self):
        h = row_hash(self.a[:self.n], with_T=False)
        o = np.argsort(h)
        self.keys, self.idx = h[o], o

    def evict(self, room):
        """Make room, keeping the reach 1 / reach 0 mix: reach-1 rows of the lowest final scores go (not the lowest futures,
        which would strip the late positions of every tour, the best ones included), and a random share of reach-0 rows."""
        keep = int(self.cap * 0.8) if self.n + room > self.cap else self.n
        if keep >= self.n:
            return 0
        lab = self.a['label'][:self.n]
        pos, neg = np.flatnonzero(lab >= 0), np.flatnonzero(lab < 0)
        kp = int(round(keep * len(pos) / self.n))
        kn = keep - kp
        tot = lab[pos] + self.a['T'][:self.n][pos]
        k = np.concatenate([pos[np.argpartition(-tot, kp - 1)[:kp]] if kp else pos[:0],
                            np.random.default_rng(self.n).permutation(neg)[:kn]])
        k.sort()
        self.a[:keep] = self.a[k]
        self.round[:keep] = self.round[k]
        dropped = self.n - keep
        self.n = keep
        self._reindex()
        return dropped

    def _find(self, h):
        if len(self.keys) == 0:
            return np.zeros(len(h), bool), np.zeros(len(h), np.int64)
        pc = np.minimum(np.searchsorted(self.keys, h), len(self.keys) - 1)
        return self.keys[pc] == h, self.idx[pc]

    def merge(self, arr, r):
        """arr: rows with future labels. Returns (new rows, futures raised, reach 0 -> 1).
        A position that arrives in training at least once (e.g. on a finished best tour) is never held out: the
        held-out bit comes from the branch a copy was found in, and the best tours must be fit."""
        if len(arr) == 0:
            return 0, 0, 0
        train_keys = np.unique(row_hash(arr[(arr['src'] & HOLD) == 0], with_T=False))
        arr = self.dedup(arr)
        h = row_hash(arr, with_T=False)
        trainable = np.isin(h, train_keys)
        arr['src'][trainable] &= ~np.uint8(HOLD)
        known, _ = self._find(h)
        self.evict(int((~known).sum()))  # room for the new positions only (eviction renumbers rows, so look up again)
        known, at = self._find(h)
        raised = flipped = 0
        if known.any():
            at = at[known]
            old = self.a['label'][at]
            nw = arr['label'][known]
            up = nw > old
            raised = int(up.sum())
            flipped = int((up & (old < 0)).sum())
            self.a['label'][at[up]] = nw[up]
            self.a['T'][at[up]] = arr['T'][known][up]
            self.a['src'][at[trainable[known]]] &= ~np.uint8(HOLD)
        fresh = np.flatnonzero(~known)[:self.cap - self.n]
        m = len(fresh)
        if m:
            s = self.n
            self.a[s:s + m] = arr[fresh]
            self.round[s:s + m] = r
            self.n += m
            keys = np.concatenate([self.keys, h[fresh]])
            idx = np.concatenate([self.idx, np.arange(s, s + m)])
            o = np.argsort(keys)
            self.keys, self.idx = keys[o], idx[o]
        return m, raised, flipped


@torch.inference_mode()
def score(model, rec, gamma, chunk=32768):
    """rec: (n, REC) uint8 -> (f, p, future minutes), T is not an input. gamma None: f = T + future."""
    model.eval()
    fs, ps, us = [], [], []
    for s in range(0, len(rec), chunk):
        d = unpack(rec[s:s + chunk].to(DEV, non_blocking=True))
        with torch.autocast('cuda', dtype=torch.bfloat16):
            x = featurize(d['alt'], d['vis'], d['pos'], d['T'] * (TARGET == 'final')).to(memory_format=torch.channels_last)
            fl, fu = model(x)
        p = torch.sigmoid(fl.float())
        if TARGET == 'final':  # the output is the final score itself (0: no finish); minutes to go = that - T
            fut = FUT_SCALE * fu.float() - d['T'].float()
        else:
            fut = FUT_SCALE * fu.float().clamp(min=0)
        # p^gamma * value on a log scale, in minutes near p = 1: same order, but it doesn't flatten to 0 when every p is
        # tiny, which would leave the novelty penalty to decide what is expanded and thrown out
        v = d['T'].float() + fut
        if gamma is None:  # expected final score alone
            fs.append(v)
        else:
            fs.append(F_REF * (1 + gamma * F.logsigmoid(fl.float()) + torch.log(v.clamp(min=1) / F_REF)))
        ps.append(p)
        us.append(fut)
    return torch.cat(fs), torch.cat(ps), torch.cat(us)


def batch_loss(model, rec, fut_w):
    d = unpack(rec)
    reach = (d['label'] >= 0).float()
    if TARGET == 'final':  # the best final score reachable (T + minutes to go), 0 when nothing can finish; T is an input
        with torch.autocast('cuda', dtype=torch.bfloat16):
            x = featurize(d['alt'], d['vis'], d['pos'], d['T']).to(memory_format=torch.channels_last)
            fl, fu = model(x)
        tgt = torch.where(reach > 0, d['T'].float() + d['label'], torch.zeros_like(d['label']))
        lu = fut_loss(fu.float(), tgt / FUT_SCALE)
        return lu, lu.detach() * 0, lu.detach()
    with torch.autocast('cuda', dtype=torch.bfloat16):
        x = featurize(d['alt'], d['vis'], d['pos'], d['T'] * 0).to(memory_format=torch.channels_last)
        fl, fu = model(x)
    w = class_weights(reach, 0.5)
    lf = (F.binary_cross_entropy_with_logits(fl.float(), reach, reduction='none') * w).mean()
    m = reach > 0
    lu = fut_loss(fu.float()[m], d['label'][m] / FUT_SCALE) if m.any() else fu.float().sum() * 0
    return lf + fut_w * lu, lf.detach(), lu.detach()


@torch.inference_mode()
def metrics(model, arr, fut_w, gamma=1.0):
    """Losses and accuracy on rows the caller chose (reach: balanced accuracy; future: error and correlation)."""
    if len(arr) == 0:
        return {}
    rec = as_bytes(arr)
    model.eval()
    tl = tf = tu = 0.0
    nb = 0
    for s in range(0, len(rec), 32768):
        l, lf, lu = batch_loss(model, rec[s:s + 32768].to(DEV), fut_w)
        tl, tf, tu, nb = tl + l.item(), tf + lf.item(), tu + lu.item(), nb + 1
    _, p, fut = score(model, rec, gamma)
    lab = torch.from_numpy(arr['label'].copy()).to(DEV)
    pos = lab >= 0
    o = dict(n=len(arr), pos=pos.float().mean().item(), loss=tl / nb, fin=tf / nb, fut=tu / nb)
    o['tpr'] = (p[pos] > 0.5).float().mean().item() if pos.any() else float('nan')
    o['tnr'] = (p[~pos] <= 0.5).float().mean().item() if (~pos).any() else float('nan')
    if TARGET == 'final' and (~pos).sum() > 10:  # predicted final score where nothing can finish (target 0)
        T = torch.from_numpy(arr['T'].astype(np.float32)).to(DEV)
        o['neg_final'] = (T[~pos] + fut[~pos]).mean().item()
    if pos.sum() > 10:
        o['mae'] = (fut[pos] - lab[pos]).abs().mean().item()
        o['bias'] = (fut[pos] - lab[pos]).mean().item()
        o['corr'] = torch.corrcoef(torch.stack([fut[pos], lab[pos]]))[0, 1].item()
    return o


def fmt(m):
    if not m:
        return 'n/a'
    return (f"n {m['n'] / 1e3:.0f}k pos {m['pos']:.0%} loss {m['loss']:.4f} (fin {m['fin']:.4f} fut {m['fut']:.4f}) "
            f"tpr {m['tpr']:.3f} tnr {m['tnr']:.3f} mae {m.get('mae', float('nan')):.0f} bias {m.get('bias', float('nan')):+.0f} "
            f"corr {m.get('corr', float('nan')):.3f}" + (f" | final where none: {m['neg_final']:.0f}" if 'neg_final' in m else ''))


def new_model(a, seed):
    torch.manual_seed(seed)
    m = TinyNet(a.channels, a.blocks, dropout=a.dropout).to(DEV)
    return m.to(memory_format=torch.channels_last)


def strata(arr, kind):
    """Stratum per row. strat: depth bin (10 moves) x final-score bin (median, 90th, 99th, 99.9th percentile); depth: depth
    bin only. Sampling strata equally keeps the few positions of the best tours from drowning among near-copies."""
    keys = np.minimum(arr['depth'] // 10, 14).astype(np.int64) * 10
    if kind == 'strat' and len(arr):
        tot = arr['T'] + arr['label']
        keys = keys + np.searchsorted(np.quantile(tot, [.5, .9, .99, .999]), tot)
    return keys


def strat_weights(arr, kind):
    """Per-row sampling weights giving every stratum the same total (sum 1)."""
    if kind == 'uniform' or len(arr) == 0:
        return np.full(len(arr), 1.0 / max(1, len(arr)))
    _, inv, cnt = np.unique(strata(arr, kind), return_inverse=True, return_counts=True)
    w = 1.0 / cnt[inv]
    return w / w.sum()


class Fast:
    """Row draws on the GPU, uniform or equal per stratum."""

    def __init__(self, arr, kind, dev, seed):
        self.kind, self.n, self.dev = kind, len(arr), dev
        self.g = torch.Generator(device=dev).manual_seed(seed)
        if kind != 'uniform':
            self.w = torch.from_numpy(strat_weights(arr, kind)).float().to(dev)

    def draw(self, n):
        if self.kind == 'uniform':
            return torch.randint(0, self.n, (n,), device=self.dev, generator=self.g)
        return torch.multinomial(self.w, n, replacement=True, generator=self.g)


def stratified_pick(arr, k, rng, kind):
    """k rows: reach-1 rows by stratum, reach-0 rows by depth, half each (as in training batches)."""
    pos, neg = np.flatnonzero(arr['label'] >= 0), np.flatnonzero(arr['label'] < 0)
    out = []
    for ix, kd, m in ((pos, kind, k // 2 if len(neg) else k), (neg, 'depth' if kind != 'uniform' else 'uniform', k - k // 2)):
        if len(ix) and m:
            out.append(ix[rng.choice(len(ix), min(m, len(ix)), replace=False, p=strat_weights(arr[ix], kd))])
    return arr[np.concatenate(out)] if out else arr[:0]


def train(a, store, r, log, model=None, opt=None):
    """Train on the non-held-out rows; held-out branches decide when to stop. With a model, it is updated in place from where
    it is (fewer steps, lower rate), and kept as it was unless the update beats it on the held-out rows."""
    arr = store.a[:store.n]
    hold = (arr['src'] & HOLD) != 0
    tr_idx = np.flatnonzero(~hold)
    rng = np.random.default_rng(a.seed + r)
    h_idx = np.flatnonzero(hold)
    h_all = arr[h_idx]
    h_arr = stratified_pick(h_all, a.eval_samples, rng, a.sampler)  # judged the way it is trained: by stratum, not by near-copy count
    t_arr = arr[rng.permutation(tr_idx)[:a.eval_samples]]
    pos_i = tr_idx[arr['label'][tr_idx] >= 0]
    neg_i = tr_idx[arr['label'][tr_idx] < 0]
    pos = as_bytes(arr[pos_i]).to(DEV)
    neg = as_bytes(arr[neg_i]).to(DEV) if len(neg_i) else None
    sp = Fast(arr[pos_i], a.sampler, DEV, a.seed + r)
    sn = Fast(arr[neg_i], 'depth' if a.sampler != 'uniform' else 'uniform', DEV, a.seed + r + 1) if len(neg_i) else None

    warm = model is not None
    if warm:
        lr0, total = a.warm_lr, a.warm_steps
    else:
        model = new_model(a, a.seed + r)
        opt = torch.optim.AdamW(model.parameters(), lr=a.lr, weight_decay=a.wd)
        lr0, total = a.lr, int(max(a.min_steps, a.passes * len(tr_idx) / a.batch))
    every = max(50, total // 12)
    best = (float('inf'), 0, None)
    bad = step = 0
    t0 = time.time()
    why = 'pass limit'
    # stopping needs both classes: on reach-0 rows alone, predicting "nothing finishes" looks perfect
    h_pos = int((h_arr['label'] >= 0).sum())  # (the stratified pick is half reach-1 when both exist)
    can_stop = min(h_pos, len(h_arr) - h_pos) >= a.min_holdout
    stop_on = 'held-out' if can_stop else f'none (held-out has {h_pos} reach-1 and {len(h_arr) - h_pos} reach-0 rows)'
    if warm and can_stop:  # the network as it stands is the one to beat
        best = (metrics(model, h_arr, a.fut_w)['loss'], 0, copy.deepcopy(model.state_dict()))
    while step < total and not STOP:
        lr = lr0 * (0.05 + 0.95 * 0.5 * (1 + math.cos(math.pi * step / total)))
        for g in opt.param_groups:
            g['lr'] = lr
        nn_ = a.batch // 2 if neg is not None else 0
        parts = [pos[sp.draw(a.batch - nn_)]]
        if nn_:
            parts.append(neg[sn.draw(nn_)])
        model.train()
        loss, _, _ = batch_loss(model, torch.cat(parts), a.fut_w)
        opt.zero_grad(set_to_none=True)
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        opt.step()
        step += 1
        if time.time() - t0 > a.train_minutes * 60:
            why = 'time limit'
            break
        if step % every == 0 and can_stop:
            vl = metrics(model, h_arr, a.fut_w)['loss']
            if vl < best[0] - 1e-4:
                best, bad = (vl, step, copy.deepcopy(model.state_dict())), 0
            else:
                bad += 1
                if bad >= a.patience:
                    why = f'held-out loss stopped improving ({bad} checks)'
                    break
    if best[2] is not None:
        model.load_state_dict(best[2])
    kept = best[1] if best[2] is not None else step
    mt, mh = metrics(model, t_arr, a.fut_w), metrics(model, h_arr, a.fut_w)
    log(f'  train ({"update" if warm else "from scratch"}): stopped at step {step}/{total} ({why}), kept step {kept}{" (unchanged)" if warm and kept == 0 else ""}, {(time.time() - t0):.0f}s, stop on {stop_on}; '
        f'{len(pos_i) / 1e6:.2f}M pos + {len(neg_i) / 1e6:.2f}M neg, {hold.sum() / 1e6:.2f}M held out')
    log(f'  train set: {fmt(mt)}')
    log(f'  held out:  {fmt(mh)}')
    del pos, neg
    torch.cuda.empty_cache()
    return model.eval(), opt, mt, mh, kept


def top_fit(model, arr, seed_rows, best, log):
    """Fit on the training rows that matter most, the positions of the best tours. Averages over the store can't show
    this: it is mostly near-copies. Returns error, bias and reach on them, and the top predicted vs true final score."""
    tot = arr['T'] + arr['label']
    top = arr[(arr['label'] >= 0) & (tot >= best) & ((arr['src'] & HOLD) == 0)]
    top = Store.dedup(np.concatenate([seed_rows, top[:50_000]])) if len(seed_rows) else top[:50_000]
    if len(top) == 0:
        return {}
    _, p, u = score(model, as_bytes(top), 1.0)
    p, u = p.cpu().numpy(), u.cpu().numpy()
    o = dict(n=len(top), mae=float(np.abs(u - top['label']).mean()), bias=float((u - top['label']).mean()), p=float(p.mean()), p_low=float(np.mean(p < .5)),
             top_pred=float((top['T'] + u).max()), top_true=float((top['T'] + top['label']).max()))
    k = top['depth'] < 60
    o['mae_shallow'] = float(np.abs(u[k] - top['label'][k]).mean()) if k.any() else float('nan')
    log(f"  fit on best tours: {o['n']} rows, mae {o['mae']:.0f} (depth < 60: {o['mae_shallow']:.0f}) bias {o['bias']:+.0f}, reach {o['p']:.3f} ({o['p_low']:.0%} below .5), top {o['top_pred']:.0f} vs {o['top_true']:.0f}")
    return o


def rescore(a, astar, model):
    st = astar.stats()
    total, chunk, t0 = int(st['open']), 1 << 20, time.time()
    buf = np.zeros(chunk, K.SAMPLE_DTYPE)
    top = -1e18
    for start in range(0, total, chunk):
        m = astar.heap_export(start, chunk, a.expand_threads, buf)
        v, _, _ = score(model, as_bytes(buf[:m]), a.G)
        v = v.cpu().numpy()
        astar.heap_import(start, v)
        top = max(top, float(v.max()))
    astar.heap_rebuild()
    return total, time.time() - t0, top


def available_gb():
    with open('/proc/meminfo') as f:
        for line in f:
            if line.startswith('MemAvailable'):
                return int(line.split()[1]) / 2**20
    return float('inf')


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


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--run', default='runs/nnloop')
    p.add_argument('--hours', type=float, default=1)
    p.add_argument('--max-rounds', type=int, default=0, help='0: no limit')
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--round-expansions', type=float, default=5e6, help='expansions per round')
    p.add_argument('--first-finish-limit', type=float, default=2e8, help='unseeded: give up if no tour has finished after this many expansions')
    p.add_argument('--seed-tours', nargs='*', default=[], help='finished tours whose positions are the only starting data (none: cold start)')
    p.add_argument('--spill-dir', default='', help='where positions pushed out of the memory reserve go (default: RUN/spill; "none": thrown out)')
    p.add_argument('--disk-cap-gb', type=float, default=10, help='disk the spilled positions may take; beyond it they are thrown out')
    p.add_argument('--disk-refill', type=float, default=20e6, help='positions read back from disk when the buffer and the reserve are both empty')
    p.add_argument('--target', choices=['final', 'future'], default='final', help='final: one output trained on the best completed score '
                   'from each position (0 if none can finish), T an input; future: minutes to go on finishing positions plus a finish probability')
    p.add_argument('--guide', choices=['expected', 'logp'], default='expected', help='expected: f = T + future; logp: weighted by finish probability^gamma')
    p.add_argument('--gamma', type=float, default=1.0, help='--guide logp: f = p^gamma * (T + future), on a log scale')
    p.add_argument('--novelty-w', type=float, default=10, help='minutes of priority lost per doubling of expansions in a subtree')
    p.add_argument('--novelty-k1', type=int, default=8)
    p.add_argument('--novelty-k2', type=int, default=32)
    p.add_argument('--expand-threads', type=int, default=8)
    p.add_argument('--pop-batch', type=int, default=4096)
    p.add_argument('--max-nodes', type=int, default=300_000_000, help='search tree nodes (12 bytes each); the reserve keeps branches alive')
    p.add_argument('--reserve-cap', type=float, default=100e6, help='positions pushed out of the buffer kept in memory (20 bytes each) to refill it when it runs dry; 0: thrown out')
    p.add_argument('--max-open', type=int, default=4_000_000, help='search buffer once narrowed: when full, the least promising positions are thrown out')
    p.add_argument('--start-open', type=int, default=40_000_000, help='search buffer until rounds are finishing tours')
    p.add_argument('--narrow', type=float, default=0.7, help='buffer multiplier per round that finishes enough tours without a new best')
    p.add_argument('--narrow-finishes', type=int, default=10_000, help='finishes in a round that count as enough')
    p.add_argument('--prune-keep', type=float, default=0.9, help='share of the buffer kept when it fills')
    p.add_argument('--neg-unfinished', action='store_true', help='also label reach 0 expanded positions with no finish below them after a round')
    p.add_argument('--min-free-gb', type=float, default=4, help='stop cleanly if the machine has less memory available than this')
    p.add_argument('--dedup-log2', type=int, default=27)
    p.add_argument('--hold-rate', type=float, default=0.1, help='share of branches held out of training')
    p.add_argument('--dead-rate', type=float, default=0.2, help='share of dead ends kept as reach-0 rows')
    p.add_argument('--min-neg', type=int, default=200_000, help='expanded positions sampled per round (at least)')
    p.add_argument('--store-cap', type=float, default=10e6, help='labelled positions kept (204 bytes each)')
    p.add_argument('--channels', type=int, default=32)
    p.add_argument('--blocks', type=int, default=4)
    p.add_argument('--dropout', type=float, default=0.1)
    p.add_argument('--wd', type=float, default=1e-2)
    p.add_argument('--lr', type=float, default=2e-3)
    p.add_argument('--no-pretrain', action='store_true', help='with seed tours: search round 0 on the untrained network instead of training on the seeds first')
    p.add_argument('--fresh-each-round', action='store_true', help='train a new network from scratch every round instead of updating one')
    p.add_argument('--warm-steps', type=int, default=3000, help='steps per round when updating the network')
    p.add_argument('--warm-lr', type=float, default=5e-4)
    p.add_argument('--batch', type=int, default=2048)
    p.add_argument('--passes', type=float, default=3, help='most passes over the training rows per round')
    p.add_argument('--sampler', choices=['strat', 'depth', 'uniform'], default='strat', help='how training rows are drawn')
    p.add_argument('--min-steps', type=int, default=4000)
    p.add_argument('--train-minutes', type=float, default=5)
    p.add_argument('--patience', type=int, default=3)
    p.add_argument('--fut-w', type=float, default=1.0)
    p.add_argument('--eval-samples', type=int, default=100_000)
    p.add_argument('--min-holdout', type=int, default=2000)
    p.add_argument('--report-seconds', type=float, default=30)
    p.add_argument('--save-store-minutes', type=float, default=0, help='snapshot the labelled positions for offline training tests this often (0: never)')
    a = p.parse_args()
    a.G = None if a.guide == 'expected' else a.gamma
    global TARGET
    TARGET = a.target
    if a.target == 'final' and a.guide != 'expected':
        p.error('--target final has no finish probability: use --guide expected')
    a.run = a.run if os.path.isabs(a.run) else os.path.join(K.ROOT, a.run)
    os.makedirs(a.run, exist_ok=True)
    signal.signal(signal.SIGINT, _sigint)
    torch.backends.cudnn.benchmark = True
    torch.set_num_threads(2)

    f_log = open(os.path.join(a.run, 'log.txt'), 'a')
    t0 = time.time()

    def log(m):
        line = f'[{time.strftime("%H:%M:%S")} {time.time() - t0:7.0f}s] {m}'
        print(line, flush=True)
        f_log.write(line + '\n')
        f_log.flush()

    f_rounds = open(os.path.join(a.run, 'rounds.jsonl'), 'a')
    json.dump(vars(a), open(os.path.join(a.run, 'args.json'), 'w'), indent=1)

    K.init(a.seed)
    for name, v in dict(novelty_w=a.novelty_w, novelty_k1=a.novelty_k1, novelty_k2=a.novelty_k2, lookahead=0, p_label=0,
                        dead_rate=a.dead_rate, hold_rate=a.hold_rate, pool_min=7000, prune_keep=a.prune_keep, reserve_cap=a.reserve_cap,
                        neg_skip_pruned=0 if a.neg_unfinished else 1, neg_exhausted=0 if a.neg_unfinished else 1).items():
        K.set_param(name, v)
    rec_best = record_minutes()
    open_cap = max(a.start_open, a.max_open)
    astar = K.AStar('', 0, a.max_nodes, open_cap, a.dedup_log2)
    spill = '' if a.spill_dir == 'none' else (a.spill_dir or os.path.join(a.run, 'spill'))
    if spill:
        os.makedirs(spill, exist_ok=True)
        astar.spill_dir(spill, a.disk_cap_gb * 2**30)
    store = Store(a.store_cap)
    model = new_model(a, a.seed).eval()
    seeded = False
    seed_rows = np.zeros(0, K.SAMPLE_DTYPE)
    for t in a.seed_tours:
        K.load_tours(t if os.path.isabs(t) else os.path.join(K.ROOT, t), 1.0)
    if a.seed_tours:
        raw = K.tour_samples(0)
        seed_rows = Store.dedup(Store.to_future(raw))
        store.merge(seed_rows, 0)
        seeded = True
        log(f'seed: {store.n} positions from {K.lib().km_num_tours()} tours, best {int(raw["label"].max())}; used as data only, the search starts from a1 without them')
    log(f'== learning loop from a1, {"seeded" if seeded else "cold start"}: {n_params(model) / 1e3:.0f}k parameters ({a.channels} channels x {a.blocks} blocks), '
        f'{a.round_expansions / 1e6:.1f}M expansions per round, buffer {open_cap / 1e6:.1f}M -> {a.max_open / 1e6:.1f}M, reserve {a.reserve_cap / 1e6:.0f}M'
        f'{f" + disk up to {a.disk_cap_gb:.0f} GB" if spill else ""}, target {a.target}, guide {a.guide}, '
        f'{"new network each round" if a.fresh_each_round else "one network updated each round"}, novelty {a.novelty_w}, record to beat {rec_best}')

    cap = 24 * a.pop_batch + 64
    bufs = [torch.empty((cap, REC), dtype=torch.uint8).pin_memory() for _ in range(2)]
    ex = ThreadPoolExecutor(1)
    last_save = time.time()
    best_score = -1
    best_path = os.path.join(a.run, 'best.txt')
    slot = 0
    n_cur = astar.expand(slot, a.pop_batch, a.expand_threads, bufs[slot].numpy())
    nodes_prev = 1
    r = 0
    trained = False
    opt = None
    if seeded and not a.no_pretrain:  # learn what finishing looks like from the seed tours before the network guides anything
        log('  training on the seed tours before the first search')
        model, opt, mt, mh, steps = train(a, store, 0, log)
        trained = True
        top_fit(model, store.a[:store.n], seed_rows, -1, log)
        if n_cur:
            astar.push(slot, score(model, bufs[slot][:n_cur], a.G)[0].cpu().numpy())
        slot, n_cur = 0, astar.expand(0, a.pop_batch, a.expand_threads, bufs[0].numpy())

    while not STOP and time.time() - t0 < a.hours * 3600 and (a.max_rounds == 0 or r < a.max_rounds):
        # 1. search on the frozen network
        t_s = time.time()
        st0 = astar.stats()
        pending = []
        last_drain = last_rep = time.time()
        best_at_start = best_score
        exhausted = False
        while not STOP:
            st = astar.stats() if n_cur == 0 else None
            if st is not None and st['open'] == 0:
                if st['reserve'] == 0 and st['disk'] == 0:
                    exhausted = True
                    break
                t_r = time.time()
                src = 'the reserve' if st['reserve'] > 0 else 'disk'
                n_back = astar.refill() if st['reserve'] > 0 else astar.disk_refill(a.disk_refill)
                total, _, top = rescore(a, astar, model)
                astar.trim()
                n_cur = astar.expand(slot, a.pop_batch, a.expand_threads, bufs[slot].numpy())
                st = astar.stats()
                log(f"  buffer ran dry: {n_back / 1e6:.1f}M positions back from {src}, rescored in {time.time() - t_r:.0f}s (best f {top:.0f}); "
                    f"buffer {st['open'] / 1e6:.2f}M, reserve {st['reserve'] / 1e6:.1f}M, disk {st['disk'] / 1e6:.1f}M")
                continue
            nxt = 1 - slot
            fut_exp = ex.submit(astar.expand, nxt, a.pop_batch, a.expand_threads, bufs[nxt].numpy())
            f = score(model, bufs[slot][:n_cur], a.G)[0].cpu().numpy() if n_cur else np.zeros(0, np.float32)
            n_next = fut_exp.result()
            astar.push(slot, f)
            slot, n_cur = nxt, n_next
            astar.found()  # the engine's queue of good tours: only the best is kept here
            sc = int(astar.stats()['best'])
            if sc > best_score:
                text = astar.best()
                ok, T = verify(text)
                if not ok or T != sc:
                    log(f'WARNING: tour of {sc} failed the exact check ({T})')
                best_score = sc
                open(best_path, 'w').write(f'{sc}\n{text}\n')
                log(f'  new best tour: {sc} minutes (verified)')
                if sc > rec_best:
                    open(os.path.join(a.run, f'NEW_RECORD_{sc}.txt'), 'w').write(f'{sc}\n{text}\n')
                    log(f'*** NEW RECORD {sc} > {rec_best} ***')
            now = time.time()
            if now - last_drain >= 2:
                pending.append(Store.to_future(astar.tree_samples()))
                pending.append(Store.to_future(astar.elite_samples()))
                if sum(map(len, pending)) > 4_000_000:
                    pending = [Store.dedup(np.concatenate(pending))]
                last_drain = now
            s = astar.stats()
            done = s['expansions'] - st0['expansions']
            if now - last_rep >= a.report_seconds:
                log(f"  search: {done / 1e6:.2f}M expanded this round, {done / (now - t_s) / 1e3:.1f}k/s | buffer {s['open'] / 1e6:.2f}M (cut at f {s['drop_f']:.0f}, reserve {s['reserve'] / 1e6:.1f}M, disk {s['disk'] / 1e6:.1f}M {s['disk_bytes'] / 2**30:.1f} GB, {s['dropped'] / 1e6:.1f}M thrown out) nodes {s['nodes'] / 1e6:.1f}M "
                    f"depth {s['maxdepth']:.0f} | finishes {s['finishes']:.0f} dead {s['dead']:.0f} | best {s['best']:.0f} top f {s['top_f']:.0f}")
                last_rep = now
                if available_gb() < a.min_free_gb:
                    if s['reserve'] > 1e6:  # the reserve gives way before the run stops
                        astar.trim_reserve(s['reserve'] // 2)
                        log(f"  low memory ({available_gb():.1f} GB): reserve halved to {astar.stats()['reserve'] / 1e6:.1f}M")
                    else:
                        log(f'stopping: only {available_gb():.1f} GB of memory available')
                        exhausted = True
                        break
            if (s['finishes'] > 0 or seeded) and done >= a.round_expansions:
                break
            if s['finishes'] == 0 and done >= a.first_finish_limit:
                log(f'no tour finished after {done / 1e6:.0f}M expansions on the untrained network: stopping')
                exhausted = True
                break
        s = astar.stats()
        t_search = time.time() - t_s

        # 2. targets
        pending.append(Store.to_future(astar.tree_samples()))
        pending.append(Store.to_future(astar.elite_samples()))
        positives = sum(int((x['label'] >= 0).sum()) for x in pending)
        # (a gc inside the round renumbered the nodes, so "existed before this round" can't be told: skip the sample once)
        k = max(a.min_neg, positives) if a.neg_unfinished is False or (nodes_prev > 1 and s['gc'] == st0['gc']) else 0
        sampled = 0
        if k:
            rows = Store.to_future(astar.sample_positions(min(k, 4_000_000), nodes_prev if a.neg_unfinished else s['nodes'], a.expand_threads))
            sampled = len(rows)
            pending.append(rows)
        new_rows, raised, flipped = store.merge(np.concatenate(pending), r)
        del pending
        if s['nodes'] > a.max_nodes / 2:  # free the branches of positions thrown out (only now: their expanded nodes feed the sample above)
            astar.gc()
        nodes_prev = int(astar.stats()['nodes'])
        arr = store.a[:store.n]
        npos = int((arr['label'] >= 0).sum())
        dep = arr['depth'][store.round[:store.n] == r]

        rec = dict(round=r, time=time.time() - t0, search_s=t_search, expansions=s['expansions'], finishes=s['finishes'], dead=s['dead'],
                   open=s['open'], nodes=s['nodes'], prunes=s['prune'], gcs=s['gc'], dedup_clears=s['dedup_clears'], best=best_score,
                   new_rows=new_rows, raised=raised, flipped=flipped, store=store.n, store_pos=npos, top_f=s['top_f'],
                   dropped=s['dropped'], drop_f=s['drop_f'], reserve=s['reserve'], spilled=s['spilled'], restored=s['restored'], disk=s['disk'], disk_gb=s['disk_bytes'] / 2**30,
                   disk_out=s['disk_out'], disk_in=s['disk_in'], sampled=sampled, nodes_kept=nodes_prev, free_gb=available_gb())
        log(f"round {r}: {t_search:.0f}s search, {(s['expansions'] - st0['expansions']) / 1e6:.2f}M expanded, {s['finishes'] - st0['finishes']:.0f} finishes, "
            f"best {best_score}{' (new)' if best_score > best_at_start else ''}, top f {s['top_f']:.0f}, deepest {s['maxdepth']:.0f} | targets: {new_rows / 1e6:.2f}M new positions "
            f"(mean depth {dep.mean() if len(dep) else 0:.0f}), {raised / 1e3:.0f}k raised, {flipped / 1e3:.0f}k went 0 -> 1 | store {store.n / 1e6:.2f}M, {npos / max(1, store.n):.0%} reach | "
            f"{sampled / 1e3:.0f}k sampled | buffer cut at f {s['drop_f']:.0f}, {(s['dropped'] - st0['dropped']) / 1e6:.2f}M thrown out, reserve {s['reserve'] / 1e6:.1f}M, disk {s['disk'] / 1e6:.1f}M ({s['disk_bytes'] / 2**30:.1f} GB), nodes {s['nodes'] / 1e6:.0f}M -> {nodes_prev / 1e6:.0f}M, {available_gb():.1f} GB free")

        # narrow only once the wide search has stopped climbing: narrowing while the best still rose locked runs in early
        if s['finishes'] - st0['finishes'] >= a.narrow_finishes and best_score == best_at_start and open_cap > a.max_open:
            open_cap = max(a.max_open, int(open_cap * a.narrow))
            K.set_param('max_open', open_cap)
            log(f'  buffer narrowed to {open_cap / 1e6:.1f}M')
        rec['open_cap'] = open_cap

        if a.save_store_minutes and time.time() - last_save >= a.save_store_minutes * 60:
            np.save(os.path.join(a.run, f'store_{(time.time() - t0) / 60:03.0f}m.npy'), store.a[:store.n])
            last_save = time.time()

        # 3. out-of-sample check: this round's new positions, which the current network has never trained on
        if trained:
            ix = np.flatnonzero(store.round[:store.n] == r)
            ix = np.random.default_rng(r).permutation(ix)[:a.eval_samples]
            rec['forward'] = metrics(model, arr[ix], a.fut_w, a.G)
            log(f"  new positions on last round's network: {fmt(rec['forward'])}")
        if exhausted or STOP:
            f_rounds.write(json.dumps(rec) + '\n')
            f_rounds.flush()
            break

        # 4. train (update the network, or a new one); 5. rescore the whole open list
        if npos == 0:
            log('  no finished path yet: keeping the network')
        else:
            warm = trained and not a.fresh_each_round
            model, opt, mt, mh, steps = train(a, store, r, log, model if warm else None, opt if warm else None)
            trained = True
            rec.update(train=mt, holdout=mh, steps=steps, top_fit=top_fit(model, store.a[:store.n], seed_rows, best_score, log))
            torch.save({'cfg': model.cfg, 'state': model.state_dict(), 'round': r}, os.path.join(a.run, 'model.pt'))
            if n_cur:
                astar.push(slot, score(model, bufs[slot][:n_cur], a.G)[0].cpu().numpy())
            total, secs, top = rescore(a, astar, model)
            slot, n_cur = 0, astar.expand(0, a.pop_batch, a.expand_threads, bufs[0].numpy())
            rec.update(rescored=total, rescore_s=secs, top_after=top)
            log(f'  rescored {total / 1e6:.2f}M open positions in {secs:.0f}s; best predicted {top:.0f} vs best found {best_score}')
        f_rounds.write(json.dumps(rec) + '\n')
        f_rounds.flush()
        r += 1

    log(f'done after {r} rounds: best {best_score} ({os.path.relpath(best_path, K.ROOT)})')
    if spill:
        astar.spill_dir('', 0)  # the spilled positions are of no use without the tree: free the disk


if __name__ == '__main__':
    main()
