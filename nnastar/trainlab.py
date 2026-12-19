#!/usr/bin/env python3
"""Offline training tests on a snapshot of nnastar/loop.py's store: does a network fit the positions that matter?

The score is taken on what the search depends on, not on an average dominated by near-copies of one tour family:
  elite     every position of the best tours in the snapshot's seeds and best.txt: trained on, so this measures fit
  held out  branches kept out of training, reported per depth and for the best final scores among them

  .venv/bin/python -m nnastar.trainlab runs/nndata/store_036m.npy --tours data/tours/record_8123.txt --set dropout=0 --set sampler=strat
"""
import argparse
import json
import math
import os
import sys
import time

import numpy as np
import torch

from . import lib as K
from .loop import HOLD, Fast, Store, as_bytes, fmt, metrics, score
from .model import REC, TinyNet, featurize, fut_loss, n_params, unpack, FUT_SCALE

DEV = 'cuda'
DEPTHS = [(0, 20), (20, 40), (40, 60), (60, 80), (80, 100), (100, 120), (120, 300)]


def tours_rows(paths):
    for t in paths:
        K.load_tours(t, 1.0)
    return Store.dedup(Store.to_future(K.tour_samples(0)))  # tours share openings: a position's target is its best


def depth_table(a, p, u, name):
    rows = []
    for lo, hi in DEPTHS:
        k = (a['depth'] >= lo) & (a['depth'] < hi)
        if k.any():
            rows.append(f"  {name} depth {lo:3d}-{hi:3d} n {k.sum():8d} true {a['label'][k].mean():6.0f} pred {u[k].mean():6.0f} "
                        f"mae {np.abs(u[k] - a['label'][k]).mean():6.0f} p {p[k].mean():.3f} p<.5 {np.mean(p[k] < .5):.2f}")
    return rows


def evaluate(model, elite, held):
    o, lines = {}, []
    f, p, u = (x.cpu().numpy() for x in score(model, as_bytes(elite), 1.0))
    v = elite['T'] + u
    top = elite['T'] + elite['label']
    o.update(elite_mae=float(np.abs(u - elite['label']).mean()), elite_bias=float((u - elite['label']).mean()), elite_p=float(p.mean()),
             elite_p_low=float(np.mean(p < .5)), elite_top_pred=float(f.max()), elite_top_true=float(top.max()))
    lines += depth_table(elite, p, u, 'elite')
    pos = held[held['label'] >= 0]
    neg = held[held['label'] < 0]
    if len(pos):
        _, ph, uh = (x.cpu().numpy() for x in score(model, as_bytes(pos), 1.0))
        o.update(held_mae=float(np.abs(uh - pos['label']).mean()), held_tpr=float(np.mean(ph > .5)))
        lines += depth_table(pos, ph, uh, 'held ')
        tot = pos['T'] + pos['label']
        k = tot >= np.quantile(tot, .99)
        o.update(held_top_mae=float(np.abs(uh[k] - pos['label'][k]).mean()), held_top_bias=float((uh[k] - pos['label'][k]).mean()))
    if len(neg):
        _, pn, _ = (x.cpu().numpy() for x in score(model, as_bytes(neg), 1.0))
        o['held_tnr'] = float(np.mean(pn <= .5))
    return o, lines


def loss_fn(model, rec, c):
    d = unpack(rec)
    reach = (d['label'] >= 0).float()
    with torch.autocast('cuda', dtype=torch.bfloat16):
        x = featurize(d['alt'], d['vis'], d['pos'], d['T'] * 0).to(memory_format=torch.channels_last)
        fl, fu = model(x)
    lf = torch.nn.functional.binary_cross_entropy_with_logits(fl.float(), reach)
    m = reach > 0
    lu = fut_loss(fu.float()[m], d['label'][m] / FUT_SCALE, tau=c['tau']) if m.any() else fu.float().sum() * 0
    return lf + c['fut_w'] * lu


def run(c, arr, elite, log):
    torch.manual_seed(c['seed'])
    hold = (arr['src'] & HOLD) != 0
    held_all = arr[hold]
    rng = np.random.default_rng(c['seed'])
    held = held_all[rng.permutation(len(held_all))[:100_000]]
    tr = arr[~hold]
    if c['add_elite']:
        tr = np.concatenate([tr, elite])
    pos, neg = tr[tr['label'] >= 0], tr[tr['label'] < 0]
    log(f"train rows {len(pos) / 1e6:.2f}M pos + {len(neg) / 1e6:.2f}M neg, held out {len(held_all) / 1e6:.2f}M")
    rp, rn = as_bytes(pos).to(DEV), as_bytes(neg).to(DEV) if len(neg) else None
    sp = Fast(pos, c['sampler'], DEV, c['seed'])
    sn = Fast(neg, 'depth' if c['sampler'] != 'uniform' else 'uniform', DEV, c['seed'] + 1) if len(neg) else None
    model = TinyNet(c['channels'], c['blocks'], dropout=c['dropout']).to(DEV).to(memory_format=torch.channels_last)
    opt = torch.optim.AdamW(model.parameters(), lr=c['lr'], weight_decay=c['wd'])
    t0 = time.time()
    hist = []
    for step in range(1, c['steps'] + 1):
        lr = c['lr'] * (0.02 + 0.98 * 0.5 * (1 + math.cos(math.pi * step / c['steps'])))
        for g in opt.param_groups:
            g['lr'] = lr
        k = c['batch'] // 2 if rn is not None else 0
        parts = [rp[sp.draw(c['batch'] - k)]]
        if k:
            parts.append(rn[sn.draw(k)])
        model.train()
        loss = loss_fn(model, torch.cat(parts), c)
        opt.zero_grad(set_to_none=True)
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        opt.step()
        if step % c['eval_every'] == 0 or step == c['steps']:
            o, lines = evaluate(model, elite, held)
            o.update(step=step, secs=time.time() - t0)
            hist.append(o)
            log(f"step {step} {time.time() - t0:.0f}s: elite mae {o['elite_mae']:.0f} bias {o['elite_bias']:+.0f} p {o['elite_p']:.3f} (low {o['elite_p_low']:.2f}) top {o['elite_top_pred']:.0f}/{o['elite_top_true']:.0f} | "
                f"held mae {o.get('held_mae', float('nan')):.0f} tpr {o.get('held_tpr', float('nan')):.3f} tnr {o.get('held_tnr', float('nan')):.3f} top1% mae {o.get('held_top_mae', float('nan')):.0f} bias {o.get('held_top_bias', float('nan')):+.0f}")
    for line in lines:
        log(line)
    return model, hist


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('store')
    p.add_argument('--tours', nargs='+', required=True, help='known tours whose positions must be fit')
    p.add_argument('--name', default='')
    p.add_argument('--set', action='append', default=[], help='key=value')
    a = p.parse_args()
    c = dict(sampler='uniform', dropout=0.1, wd=1e-2, lr=2e-3, batch=2048, steps=8000, eval_every=2000, fut_w=1.0, tau=0.5,
             channels=32, blocks=4, seed=1, add_elite=1, gpu_gb=3.0)
    for kv in a.set:
        k, v = kv.split('=')
        c[k] = type(c[k])(v)
    torch.set_num_threads(2)
    torch.cuda.set_per_process_memory_fraction(c['gpu_gb'] * 2**30 / torch.cuda.get_device_properties(0).total_memory)  # never starve a search running beside it
    K.init(1)
    arr = np.load(a.store)
    elite = tours_rows(a.tours)
    tag = a.name or ','.join(a.set) or 'base'

    def log(m):
        print(f'[{tag}] {m}', flush=True)
    log(json.dumps(c))
    log(f'{len(arr) / 1e6:.2f}M rows, {(arr["label"] >= 0).mean():.0%} reach; elite {len(elite)} rows, best {int((elite["T"] + elite["label"]).max())}')
    model, hist = run(c, arr, elite, log)
    log(f'{n_params(model) / 1e3:.0f}k parameters; final {json.dumps({k: round(v, 3) for k, v in hist[-1].items()})}')


if __name__ == '__main__':
    main()
