#!/usr/bin/env python3
"""GPU trainer for the prior network of `snrpa --policy hybrid --prior-file FILE`.

The hybrid search adds a network's opinion to every move's logit (logit = w[key]/tau + nn_w * g(s, m)); the table
still adapts as in plain NRPA. This script trains g on the best tours the search has found so far and keeps
rewriting FILE; every snrpa worker reloads it at the start of its next restart. A round, every --every-min minutes:

  1. `build/snrpa --export-rows`: the best --elite-n distinct tours from --rows-from files (snrpa pools, tour
     files) become training rows: one per position in the first --tmax moves, the target being the move the tour
     played among every legal move there. Features come from snrpa itself, so C++ and Python cannot drift apart.
  2. Train the same network as src/snrpa.cpp: hidden = relu(W1 x + b1 + Ep[square] + Eq[target] + Ed[wait]),
     logit = w2 . hidden + b2, by cross-entropy over each position's legal moves (Adam; it carries on from the
     previous round, and from FILE.pt if the script is restarted).
  3. Write FILE atomically ("NRPAPRI1", int32 features, int32 hidden units, float32 weights in snrpa's layout),
     then ask snrpa for the new prior's loss on the same rows: it must match the loss computed here.

  .venv/bin/python tools/nrpa_prior.py --seed-tours data/tours/rules_9497.txt --rules \
      --rows-from runs/x/pool.txt --rows-from data/tours/rules_9497.txt --out runs/x/prior.bin --hidden 128
"""
import argparse
import math
import os
import re
import subprocess
import sys
import time

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F


class Prior(nn.Module):
    def __init__(self, nf, nh):
        super().__init__()
        self.l1 = nn.Linear(nf, nh)
        self.ep, self.eq, self.ed = nn.Embedding(64, nh), nn.Embedding(64, nh), nn.Embedding(32, nh)
        for e in (self.ep, self.eq, self.ed):
            nn.init.normal_(e.weight, 0, 0.1)
        self.l2 = nn.Linear(nh, 1)
        nn.init.zeros_(self.l2.weight)
        nn.init.zeros_(self.l2.bias)

    def forward(self, x, p, q, d):
        h = F.relu(self.l1(x) + self.ep(p) + self.eq(q) + self.ed(d))
        return self.l2(h).squeeze(-1)

    def flat(self):
        """snrpa's layout: W1[NH][NF] b1 Ep[64][NH] Eq[64][NH] Ed[32][NH] w2[NH] b2"""
        parts = [self.l1.weight, self.l1.bias, self.ep.weight, self.eq.weight, self.ed.weight, self.l2.weight[0], self.l2.bias]
        return torch.cat([t.detach().float().reshape(-1).cpu() for t in parts]).numpy()


def read_rows(fn):
    b = open(fn, 'rb').read()
    assert b[:8] == b'NRPAROWS', fn
    nf, nr, nc = (int(v) for v in np.frombuffer(b[8:20], np.int32))
    o = 20
    def take(dt, n):
        nonlocal o
        a = np.frombuffer(b, dt, n, o); o += a.nbytes; return a
    rs, rt, rm = take(np.int32, nr + 1), take(np.int32, nr), take(np.int32, nr)
    fx, ix = take(np.float32, nc * nf).reshape(nc, nf), take(np.int16, nc * 3).reshape(nc, 3)
    assert o == len(b), 'row file size mismatch'
    return nf, rs, rt, rm, fx, ix


def write_prior(model, nf, nh, out):
    w = model.flat()
    tmp = out + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(b'NRPAPRI1'); f.write(np.array([nf, nh], np.int32).tobytes()); f.write(w.astype(np.float32).tobytes())
    os.replace(tmp, out)


def export(args, rows_file, prior=None):
    cmd = [args.snrpa, '--seed-tours', args.seed_tours, '--export-rows', rows_file, '--elite-n', str(args.elite_n),
           '--nn-tmax', str(args.tmax), '--nn-hidden', str(args.hidden)]
    if args.rules:
        cmd.append('--rules')
    for f in args.rows_from:
        cmd += ['--rows-from', f]
    if prior:
        cmd += ['--prior-file', prior]
    out = subprocess.run(cmd, capture_output=True, text=True)
    if out.returncode != 0:
        sys.exit(f'export failed: {" ".join(cmd)}\n{out.stdout}{out.stderr}')
    return out.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--snrpa', default='build/snrpa')
    ap.add_argument('--seed-tours', required=True, help='the search\'s --seed-tours (sets the dance-square feature)')
    ap.add_argument('--rows-from', action='append', required=True, help='pool or tour files (repeatable; missing files are skipped)')
    ap.add_argument('--rules', action='store_true', help='the search runs with --rules (free sinks are legal moves)')
    ap.add_argument('--out', required=True, help='the prior file the search reads (--prior-file)')
    ap.add_argument('--hidden', type=int, default=128, help='hidden units (pass the same --nn-hidden to snrpa)')
    ap.add_argument('--elite-n', type=int, default=400, help='train on the best this many distinct tours')
    ap.add_argument('--tmax', type=int, default=110, help='positions from the first this many moves of each tour')
    ap.add_argument('--every-min', type=float, default=5.0)
    ap.add_argument('--epochs', type=int, default=4, help='passes over the rows per round')
    ap.add_argument('--batch', type=int, default=512)
    ap.add_argument('--lr', type=float, default=1e-3)
    ap.add_argument('--rank-scale', type=float, default=0.0,
                    help='weight a tour by exp((minutes - best) / scale); 0 weighs the elite tours equally')
    ap.add_argument('--rounds', type=int, default=0, help='stop after this many rounds (0: run until killed)')
    ap.add_argument('--device', default='cuda' if torch.cuda.is_available() else 'cpu')
    args = ap.parse_args()
    dev = torch.device(args.device)
    rows_file = args.out + '.rows'
    model, opt, nf = None, None, None
    ckpt = args.out + '.pt'
    print(f'device {dev}' + (f' ({torch.cuda.get_device_name(0)})' if dev.type == 'cuda' else ''), flush=True)
    rnd = 0
    while args.rounds <= 0 or rnd < args.rounds:
        t0 = time.time()
        msg = export(args, rows_file)
        nf_, rs, rt, rm, fx, ix = read_rows(rows_file)
        nrows = len(rt)
        if nrows == 0:
            print(f'[{time.strftime("%H:%M:%S")}] no tours yet; waiting', flush=True)
            time.sleep(min(60.0, args.every_min * 60)); continue
        if model is None:
            nf = nf_
            model = Prior(nf, args.hidden).to(dev)
            opt = torch.optim.Adam(model.parameters(), lr=args.lr)
            if os.path.exists(ckpt):
                st = torch.load(ckpt, map_location=dev)
                if st.get('nf') == nf and st.get('hidden') == args.hidden:
                    model.load_state_dict(st['model']); opt.load_state_dict(st['opt'])
                    print(f'resumed from {ckpt}', flush=True)
        # padded candidate matrix: row r's candidates are rs[r] .. rs[r+1]-1
        n = np.diff(rs); C = int(n.max())
        cid = rs[:-1, None] + np.arange(C)[None, :]
        mask = np.arange(C)[None, :] < n[:, None]
        cid = np.where(mask, cid, 0)
        w = np.ones(nrows, np.float32)
        if args.rank_scale > 0:
            w = np.exp((rm - rm.max()) / args.rank_scale).astype(np.float32)
        X = torch.from_numpy(fx.copy()).to(dev)
        I = torch.from_numpy(ix.astype(np.int64)).to(dev)
        CID, M = torch.from_numpy(cid.astype(np.int64)).to(dev), torch.from_numpy(mask).to(dev)
        T, W = torch.from_numpy(rt.astype(np.int64)).to(dev), torch.from_numpy(w).to(dev)

        def loss_of(sel, train):
            c = CID[sel]; m = M[sel]
            lg = model(X[c], I[c, 0], I[c, 1], I[c, 2]).masked_fill(~m, -1e9)
            ce = F.cross_entropy(lg, T[sel], reduction='none')
            acc = (lg.argmax(1) == T[sel]).float()
            return ce, acc

        perm = torch.randperm(nrows, device=dev)
        nval = max(1, nrows // 10) if nrows >= 20 else 0
        val, tr = perm[:nval], perm[nval:]
        model.train()
        tl, tn = 0.0, 0
        for ep in range(args.epochs):
            p = tr[torch.randperm(len(tr), device=dev)]
            for i in range(0, len(p), args.batch):
                sel = p[i:i + args.batch]
                ce, _ = loss_of(sel, True)
                loss = (ce * W[sel]).sum() / W[sel].sum()
                opt.zero_grad(); loss.backward(); opt.step()
                tl += float(loss.detach()) * len(sel); tn += len(sel)
        model.eval()
        with torch.no_grad():
            vl, va = (loss_of(val, False) if nval else (torch.zeros(1), torch.zeros(1)))
            full, _ = loss_of(torch.arange(nrows, device=dev), False)
        uni = float(np.log(n).mean())
        write_prior(model, nf, args.hidden, args.out)
        torch.save({'model': model.state_dict(), 'opt': opt.state_dict(), 'nf': nf, 'hidden': args.hidden}, ckpt)
        chk = export(args, rows_file, prior=args.out)
        m = re.search(r'prior loss ([0-9.]+)', chk)
        cpp = float(m.group(1)) if m else float('nan')
        rnd += 1
        tours = re.search(r'from (\d+) tours \((\d+)-(\d+) minutes', msg)
        print(f'[{time.strftime("%H:%M:%S")}] round {rnd}: {nrows} positions from {tours.group(1) if tours else "?"} tours '
              f'({tours.group(2) if tours else "?"}-{tours.group(3) if tours else "?"} min); train loss {tl / max(1, tn):.4f}, '
              f'val loss {float(vl.mean()):.4f}, val top-1 {float(va.mean()):.1%} (uniform loss {uni:.3f}); '
              f'C++ check {cpp:.5f} vs {float(full.mean()):.5f}; {time.time() - t0:.1f}s', flush=True)
        if not math.isnan(cpp) and abs(cpp - float(full.mean())) > 1e-3 * max(1.0, abs(cpp)):
            sys.exit('C++ and PyTorch disagree on the prior: stop (features or layout changed?)')
        time.sleep(max(0.0, args.every_min * 60 - (time.time() - t0)))


if __name__ == '__main__':
    main()
