#!/usr/bin/env python3
"""Expert iteration for `snrpa --policy hybrid --prior-k K`: a bootstrapped ensemble of policy priors, trained on a GPU by
advantage-weighted regression (AWR) on every tour the search finishes.

The expert is NRPA (src/snrpa.cpp): each restart draws one ensemble member as its GNRPA prior (Thompson sampling over
plausible priors) and the restart's result tour, good or bad, is appended to a pool file. This script is the apprentice.

Objective (per member k, on its bootstrap resample of the replay buffer):
  value   V_k(s) ~ R, the minutes of the finished tour through s (Huber loss); a large state MLP that only lives here.
  policy  maximize  sum_rows w * log pi_k(a|s)  with  w = min(exp(A / beta_k), wclip),  A = R - V_k(s),
          beta_k = std of A over member k's rows. This is the M-projection of the KL-regularized improvement step
          pi* ~ pi_data * exp(A / beta) (Peng et al. 2019): moves that beat what the position was expected to give are
          imitated, and the baseline keeps easy positions (late anchors that always rebuild the record) from dominating.
Regularization (no fixed holdout is needed):
  - bootstrap: member k sees each tour Poisson(1) times (online bagging; the draw is a hash of the tour and k, so it is
    stable across rounds). Tours a member never sees are its out-of-bag (OOB) set, a true holdout for that member.
  - early stopping on the OOB loss, per member and per round (the best epoch's weights are kept).
  - weight decay (AdamW), an entropy bonus, and a trust region: KL(previous round's member || member) on each batch.
  - prequential check: before each round, the ensemble is scored on the tours that arrived since the last round
    (never trained on): the honest measure of how well it generalizes to what the search does next.
The policy network is exactly src/snrpa.cpp's (24 move features from snrpa itself, so C++ and PyTorch cannot drift; a
parity check compares the two losses). Rows come from `snrpa --export-rows --export-v2`.

  .venv/bin/python tools/nrpa_awr.py --seed-tours S --rules --pool runs/x/pool_a.txt --pool runs/x/pool_b.txt \
      --out runs/x/prior.bin --k 8 --hidden 128
"""
import argparse
import copy
import hashlib
import math
import os
import re
import subprocess
import sys
import time

import numpy as np
import torch
import torch.nn.functional as F

PAIR = re.compile(r'\((\d+), ([a-h][1-8])\)')


def log(msg):
    print(f'[{time.strftime("%H:%M:%S")}] {msg}', flush=True)


# ---------------- replay buffer: every distinct finished tour, with its arrival order ----------------
class Replay:
    def __init__(self):
        self.tours = {}   # key (canonical text) -> [minutes, arrival seq]
        self.seq = 0
        self.offsets = {}

    def _add_line(self, line):
        ps = PAIR.findall(line)
        if len(ps) < 2 or ps[-1][1] != 'h8':
            return False
        key = ', '.join(f'({w}, {s})' for w, s in ps)
        if key in self.tours:
            return False
        self.tours[key] = [sum(int(w) for w, _ in ps), self.seq]
        self.seq += 1
        return True

    def read(self, fn):
        """read new lines of fn (pools grow; static files are read once)"""
        if not os.path.exists(fn):
            return 0
        off = self.offsets.get(fn, 0)
        n = 0
        with open(fn) as f:
            f.seek(off)
            while True:
                line = f.readline()
                if not line or not line.endswith('\n'):
                    break
                off = f.tell()
                n += self._add_line(line)
        self.offsets[fn] = off
        return n

    def select(self, n_best, n_recent):
        items = list(self.tours.items())
        best = sorted(items, key=lambda kv: -kv[1][0])[:n_best]
        recent = sorted(items, key=lambda kv: -kv[1][1])[:n_recent]
        sel = dict(best)
        sel.update(recent)
        return list(sel.items())


def khash(key):
    return hashlib.blake2b(key.encode(), digest_size=16).hexdigest()


def poisson1_counts(keys, k):
    """Poisson(1) bootstrap multiplicity of each tour for each member: deterministic in (tour, member)"""
    cdf = np.cumsum([math.exp(-1) / math.factorial(i) for i in range(8)])
    out = np.zeros((k, len(keys)), np.float32)
    for j, key in enumerate(keys):
        h = hashlib.blake2b(key.encode(), digest_size=8 * k).digest()
        for m in range(k):
            u = int.from_bytes(h[8 * m:8 * m + 8], 'little') / 2.0 ** 64
            out[m, j] = float(np.searchsorted(cdf, u))
    return out


# ---------------- rows from snrpa ----------------
def read_rows(fn):
    b = open(fn, 'rb').read()
    mg = b[:8]
    assert mg in (b'NRPAROWS', b'NRPAROW2'), fn
    nf, nr, nc = (int(v) for v in np.frombuffer(b[8:20], np.int32))
    o = 20
    def take(dt, n):
        nonlocal o
        a = np.frombuffer(b, dt, n, o); o += a.nbytes; return a
    d = dict(nf=nf)
    d['rs'], d['rt'], d['rm'] = take(np.int32, nr + 1), take(np.int32, nr), take(np.int32, nr)
    d['fx'], d['ix'] = take(np.float32, nc * nf).reshape(nc, nf), take(np.int16, nc * 3).reshape(nc, 3)
    if mg == b'NRPAROW2':
        nt = int(take(np.int32, 1)[0])
        d['src'] = take(np.int32, nt)
        d['rti'], d['rmi'], d['rTs'] = take(np.int32, nr), take(np.int32, nr), take(np.int32, nr)
        d['alt'], d['vis'] = take(np.int16, nr * 64).reshape(nr, 64), take(np.uint8, nr * 64).reshape(nr, 64)
    assert o == len(b), 'row file size mismatch'
    return d


def export(args, rows_file, tours_file, elite_n, v2=True, prior=None):
    cmd = [args.snrpa, '--seed-tours', args.seed_tours, '--export-rows', rows_file, '--elite-n', str(elite_n),
           '--nn-tmax', str(args.tmax), '--nn-hidden', str(args.hidden), '--rows-from', tours_file]
    if v2:
        cmd.append('--export-v2')
    if args.rules:
        cmd.append('--rules')
    if args.dance_tour:
        cmd += ['--dance-tour', args.dance_tour]
    if prior:
        cmd += ['--prior-file', prior]
    out = subprocess.run(cmd, capture_output=True, text=True)
    if out.returncode != 0:
        sys.exit(f'export failed: {" ".join(cmd)}\n{out.stdout}{out.stderr}')
    return out.stdout


# ---------------- networks: K members as stacked tensors ----------------
class PolicyEns(torch.nn.Module):
    """snrpa's move scorer, K copies: h = relu(W1 x + b1 + Ep[p] + Eq[q] + Ed[d]); logit = w2 . h + b2"""
    def __init__(self, k, nf, nh, gen):
        super().__init__()
        P = torch.nn.Parameter
        self.W1 = P(torch.randn(k, nh, nf, generator=gen) * math.sqrt(2.0 / nf))
        self.b1 = P(torch.zeros(k, nh))
        self.Ep, self.Eq = P(torch.randn(k, 64, nh, generator=gen) * 0.1), P(torch.randn(k, 64, nh, generator=gen) * 0.1)
        self.Ed = P(torch.randn(k, 32, nh, generator=gen) * 0.1)
        self.w2 = P(torch.zeros(k, nh))
        self.b2 = P(torch.zeros(k))

    def forward(self, x, p, q, d):  # x (C, nf) -> (K, C)
        h = torch.einsum('cf,khf->kch', x, self.W1) + self.b1[:, None, :] + self.Ep[:, p, :] + self.Eq[:, q, :] + self.Ed[:, d, :]
        return torch.einsum('kch,kh->kc', F.relu(h), self.w2) + self.b2[:, None]

    def flat(self, m):
        """member m in snrpa's layout: W1[NH][NF] b1 Ep[64][NH] Eq[64][NH] Ed[32][NH] w2[NH] b2"""
        parts = [self.W1[m], self.b1[m], self.Ep[m], self.Eq[m], self.Ed[m], self.w2[m], self.b2[m:m + 1]]
        return torch.cat([t.detach().float().reshape(-1).cpu() for t in parts]).numpy()


class ValueEns(torch.nn.Module):
    def __init__(self, k, din, nh, gen):
        super().__init__()
        P = torch.nn.Parameter
        self.W1 = P(torch.randn(k, din, nh, generator=gen) * math.sqrt(2.0 / din)); self.b1 = P(torch.zeros(k, 1, nh))
        self.W2 = P(torch.randn(k, nh, nh, generator=gen) * math.sqrt(2.0 / nh)); self.b2 = P(torch.zeros(k, 1, nh))
        self.W3 = P(torch.zeros(k, nh, 1)); self.b3 = P(torch.full((k, 1, 1), 9.0))  # minutes / 1000

    def forward(self, x):  # x (B, din) -> (K, B)
        h = F.relu(torch.einsum('bd,kdh->kbh', x, self.W1) + self.b1)
        h = F.relu(torch.bmm(h, self.W2) + self.b2)
        return (torch.bmm(h, self.W3) + self.b3).squeeze(-1)


def state_features(d, dev):
    """value-network input per row: knight square (one-hot), altitudes relative to the knight, level squares, visits,
    move number and minutes so far"""
    alt = torch.from_numpy(d['alt'].astype(np.float32)).to(dev)
    vis = torch.from_numpy(d['vis'].astype(np.int64)).to(dev)
    pos = torch.from_numpy(d['ix'][d['rs'][:-1], 0].astype(np.int64)).to(dev)
    n = alt.shape[0]
    f = [F.one_hot(pos, 64).float(), (alt / 8).clamp(-6, 6), (alt == 0).float(),
         F.one_hot(vis.clamp(max=3), 4).float().reshape(n, 256),
         torch.from_numpy(d['rmi'].astype(np.float32)).to(dev)[:, None] / 150,
         torch.from_numpy(d['rTs'].astype(np.float32)).to(dev)[:, None] / 10000]
    return torch.cat(f, 1)


def write_prior(pol, m, nf, nh, out):
    w = pol.flat(m)
    tmp = out + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(b'NRPAPRI1'); f.write(np.array([nf, nh], np.int32).tobytes()); f.write(w.astype(np.float32).tobytes())
    os.replace(tmp, out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--snrpa', default='build/snrpa')
    ap.add_argument('--seed-tours', required=True, help="the search's --seed-tours (sets the dance-square feature)")
    ap.add_argument('--dance-tour', default='', help="the search's --dance-tour, if any")
    ap.add_argument('--rules', action='store_true')
    ap.add_argument('--pool', action='append', default=[], help='snrpa pool files (every finished restart; repeatable)')
    ap.add_argument('--extra', action='append', default=[], help='other tour files (read once: seeds, older pools)')
    ap.add_argument('--out', required=True, help='prior files OUT.0 .. OUT.K-1 (snrpa --prior-file OUT --prior-k K)')
    ap.add_argument('--k', type=int, default=8)
    ap.add_argument('--hidden', type=int, default=128, help='policy hidden units (snrpa --nn-hidden)')
    ap.add_argument('--vhidden', type=int, default=512, help='value network hidden units (GPU only)')
    ap.add_argument('--tmax', type=int, default=110)
    ap.add_argument('--n-best', type=int, default=2500, help='replay: the best tours ever')
    ap.add_argument('--n-recent', type=int, default=5000, help='replay: the most recent tours')
    ap.add_argument('--batch', type=int, default=2048)
    ap.add_argument('--lr', type=float, default=1e-3)
    ap.add_argument('--wd', type=float, default=1e-4, help='AdamW weight decay')
    ap.add_argument('--ent', type=float, default=0.01, help='entropy bonus')
    ap.add_argument('--kl', type=float, default=0.1, help='trust region: KL(previous round || new) weight')
    ap.add_argument('--wclip', type=float, default=20.0, help='largest AWR weight')
    ap.add_argument('--max-epochs', type=int, default=25)
    ap.add_argument('--patience', type=int, default=3)
    ap.add_argument('--min-new', type=int, default=100, help='new tours needed for a round')
    ap.add_argument('--max-wait', type=float, default=600, help='seconds: train anyway after this long')
    ap.add_argument('--rounds', type=int, default=0)
    ap.add_argument('--device', default='cuda' if torch.cuda.is_available() else 'cpu')
    a = ap.parse_args()
    dev = torch.device(a.device)
    torch.backends.cuda.matmul.allow_tf32 = False
    log(f'device {dev}' + (f' ({torch.cuda.get_device_name(0)})' if dev.type == 'cuda' else '') +
        f'; ensemble of {a.k}, policy {a.hidden} hidden, value {a.vhidden}x2')
    rep = Replay()
    for f in a.extra:
        log(f'{f}: {rep.read(f)} tours')
    gen = torch.Generator().manual_seed(12345)
    pol = val = popt = vopt = prev = None
    work = a.out + '.work'
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    seen_keys = set()   # hashes of tours trained on in an earlier round (for the prequential check)
    rnd, last, n_new = 0, 0.0, 0
    while a.rounds <= 0 or rnd < a.rounds:
        n_new += sum(rep.read(f) for f in a.pool)
        if rnd > 0 and n_new < a.min_new and time.time() - last < a.max_wait:
            time.sleep(15); continue
        n_new = 0
        t0 = time.time()
        sel = rep.select(a.n_best, a.n_recent)
        keys = [k for k, _ in sel]
        with open(work + '.tours', 'w') as f:
            for k in keys:
                f.write(k + '\n')
        msg = export(a, work + '.rows', work + '.tours', len(keys) + 10)
        d = read_rows(work + '.rows')
        nf, nr = d['nf'], len(d['rt'])
        if nr == 0:
            log('no rows yet'); time.sleep(30); continue
        tkeys = [keys[s & ((1 << 24) - 1)] for s in d['src']]   # exported tours (best first, one per prefix)
        cnt = torch.from_numpy(poisson1_counts(tkeys, a.k)).to(dev)            # (K, ntours)
        rti = torch.from_numpy(d['rti'].astype(np.int64)).to(dev)
        M = cnt[:, rti]                                                         # (K, rows) bootstrap multiplicity
        OOB = M == 0
        R = torch.from_numpy(d['rm'].astype(np.float32)).to(dev)
        Xs = state_features(d, dev)
        X = torch.from_numpy(d['fx'].copy()).to(dev)
        I = torch.from_numpy(d['ix'].astype(np.int64)).to(dev)
        rs = d['rs']; ncand = np.diff(rs); C = int(ncand.max())
        cid = rs[:-1, None] + np.arange(C)[None, :]
        mask = np.arange(C)[None, :] < ncand[:, None]
        CID = torch.from_numpy(np.where(mask, cid, 0).astype(np.int64)).to(dev)
        MASK = torch.from_numpy(mask).to(dev)
        TGT = torch.from_numpy(d['rt'].astype(np.int64)).to(dev)
        uni = float(np.log(ncand).mean())
        if pol is None:
            pol = PolicyEns(a.k, nf, a.hidden, gen).to(dev)
            val = ValueEns(a.k, Xs.shape[1], a.vhidden, gen).to(dev)
            popt = torch.optim.AdamW(pol.parameters(), lr=a.lr, weight_decay=a.wd)
            vopt = torch.optim.AdamW(val.parameters(), lr=a.lr, weight_decay=a.wd)
            ck = a.out + '.pt'
            if os.path.exists(ck):
                st = torch.load(ck, map_location=dev)
                if st.get('k') == a.k and st.get('hidden') == a.hidden and st.get('vhidden') == a.vhidden and st.get('din') == Xs.shape[1]:
                    pol.load_state_dict(st['pol']); val.load_state_dict(st['val']); popt.load_state_dict(st['popt']); vopt.load_state_dict(st['vopt'])
                    seen_keys = set(st.get('seen', [])); rnd = st.get('round', 0)
                    log(f'resumed from {ck} (round {rnd})')

        thash = [khash(k) for k in tkeys]   # after a resume, seen_keys is restored above
        is_new = torch.tensor([h not in seen_keys for h in thash], device=dev)

        def logits(sel, net):  # (K, B, C) masked
            c, m = CID[sel], MASK[sel]
            cf = c[m]
            lg = net(X[cf], I[cf, 0], I[cf, 1], I[cf, 2])
            full = torch.full((a.k, len(sel), C), -1e9, device=dev)
            full[:, m] = lg
            return full

        # prequential: the current ensemble on tours it has never trained on (they arrived since the last round)
        pre = ''
        if rnd > 0:
            with torch.no_grad():
                fr = torch.nonzero(is_new[rti]).squeeze(1)
                if len(fr):
                    fr = fr[torch.randperm(len(fr), device=dev)[:20000]]
                    lp = torch.log_softmax(logits(fr, pol), -1)                    # (K, B, C)
                    mix = torch.logsumexp(lp, 0) - math.log(a.k)                    # ensemble mixture
                    nll = -mix.gather(1, TGT[fr][:, None]).squeeze(1)
                    v = val(Xs[fr]).mean(0) * 1000
                    pre = (f'fresh {int(is_new.sum())} tours: policy NLL {float(nll.mean()):.3f} (uniform {uni:.3f}), '
                           f'value RMSE {float(((v - R[fr]) ** 2).mean().sqrt()):.0f} min; ')

        allrows = torch.arange(nr, device=dev)
        def oob_eval(fn_loss):
            with torch.no_grad():
                tot = torch.zeros(a.k, device=dev); wsum = torch.zeros(a.k, device=dev)
                for i in range(0, nr, 8192):
                    s_ = allrows[i:i + 8192]
                    l, w = fn_loss(s_)
                    w = w * OOB[:, s_]
                    tot += (l * w).sum(1); wsum += w.sum(1)
                return tot / wsum.clamp(min=1e-9)

        def fit(net, opt, step_loss, eval_loss, label):
            best = oob_eval(eval_loss); bstate = {n: p.detach().clone() for n, p in net.named_parameters()}
            stale = torch.zeros(a.k, dtype=torch.long, device=dev); ep = 0
            steps = max(1, nr // a.batch)
            for ep in range(1, a.max_epochs + 1):
                perm = torch.randperm(nr, device=dev)
                for i in range(steps):
                    s_ = perm[i * a.batch:(i + 1) * a.batch]
                    loss = step_loss(s_)
                    opt.zero_grad(); loss.backward(); opt.step()
                cur = oob_eval(eval_loss)
                imp = cur < best - 1e-4
                best = torch.where(imp, cur, best); stale = torch.where(imp, 0, stale + 1)
                with torch.no_grad():
                    for n, p in net.named_parameters():
                        bstate[n][imp] = p.detach()[imp]
                if bool((stale >= a.patience).all()):
                    break
            with torch.no_grad():
                for n, p in net.named_parameters():
                    p.copy_(bstate[n])
            return best, ep

        # 1. value: Huber on R (thousands of minutes), member k weighted by its bootstrap counts
        def v_step(s_):
            pv = val(Xs[s_]); w = M[:, s_]
            l = F.huber_loss(pv, (R[s_] / 1000).expand_as(pv), reduction='none', delta=0.2)
            return (l * w).sum() / w.sum().clamp(min=1)
        def v_eval(s_):
            pv = val(Xs[s_]); return (pv - R[s_] / 1000) ** 2, torch.ones_like(pv)
        vbest, vep = fit(val, vopt, v_step, v_eval, 'value')
        # 2. advantages with each member's own value network; beta_k = std of A over member k's rows
        with torch.no_grad():
            V = torch.cat([val(Xs[allrows[i:i + 8192]]) for i in range(0, nr, 8192)], 1) * 1000   # (K, rows)
            A = R[None, :] - V
            wsum = M.sum(1, keepdim=True)
            mu = (A * M).sum(1, keepdim=True) / wsum
            beta = (((A - mu) ** 2 * M).sum(1, keepdim=True) / wsum).sqrt().clamp(min=10.0)
            AW = torch.exp(A / beta).clamp(max=a.wclip)                                              # (K, rows)
        prevnet = None
        if rnd > 0:  # the trust region's reference: this member as the search used it last round
            prevnet = copy.deepcopy(pol)
            for p in prevnet.parameters(): p.requires_grad_(False)
        def prev_logits(s_):
            with torch.no_grad():
                return logits(s_, prevnet)
        def p_step(s_):
            lg = logits(s_, pol); lp = torch.log_softmax(lg, -1)
            nll = -lp.gather(2, TGT[s_][None, :, None].expand(a.k, -1, 1)).squeeze(2)            # (K, B)
            pr = lp.exp(); ent = -(pr * lp).masked_fill(~MASK[s_][None], 0).sum(2)
            w, aw = M[:, s_], AW[:, s_]
            loss = (nll * w * aw).sum(1) / (w * aw).sum(1).clamp(min=1e-9) - a.ent * (ent * w).sum(1) / w.sum(1).clamp(min=1)
            if prevnet is not None and a.kl > 0:
                lq = torch.log_softmax(prev_logits(s_), -1); q = lq.exp()
                kl = (q * (lq - lp)).masked_fill(~MASK[s_][None], 0).sum(2)
                loss = loss + a.kl * (kl * w).sum(1) / w.sum(1).clamp(min=1)
            return loss.sum()
        def p_eval(s_):
            lp = torch.log_softmax(logits(s_, pol), -1)
            nll = -lp.gather(2, TGT[s_][None, :, None].expand(a.k, -1, 1)).squeeze(2)
            return nll, AW[:, s_]
        pbest, pep = fit(pol, popt, p_step, p_eval, 'policy')
        for m in range(a.k):
            write_prior(pol, m, nf, a.hidden, f'{a.out}.{m}')
        seen_keys.update(thash)
        rnd += 1; last = time.time()
        torch.save({'pol': pol.state_dict(), 'val': val.state_dict(), 'popt': popt.state_dict(), 'vopt': vopt.state_dict(),
                    'k': a.k, 'hidden': a.hidden, 'vhidden': a.vhidden, 'din': Xs.shape[1], 'round': rnd,
                    'seen': sorted(seen_keys)}, a.out + '.pt')
        # parity: snrpa's loss of member 0 on a small row set must equal PyTorch's
        chk = ''
        if rnd == 1 or rnd % 10 == 0:
            out = export(a, work + '.chk', work + '.tours', 30, v2=False, prior=f'{a.out}.0')
            m_ = re.search(r'prior loss ([0-9.]+)', out)
            dc = read_rows(work + '.chk')
            with torch.no_grad():
                Xc = torch.from_numpy(dc['fx'].copy()).to(dev); Ic = torch.from_numpy(dc['ix'].astype(np.int64)).to(dev)
                o = pol(Xc, Ic[:, 0], Ic[:, 1], Ic[:, 2])[0].cpu().numpy()
            tl = [-(o[dc['rs'][r] + dc['rt'][r]] - np.logaddexp.reduce(o[dc['rs'][r]:dc['rs'][r + 1]])) for r in range(len(dc['rt']))]
            cpp, py = (float(m_.group(1)) if m_ else float('nan')), float(np.mean(tl))
            chk = f'; C++ check {cpp:.5f} vs {py:.5f}'
            if not math.isnan(cpp) and abs(cpp - py) > 1e-3 * max(1.0, abs(cpp)):
                sys.exit('C++ and PyTorch disagree on the prior: stop (features or layout changed?)')
        tm = re.search(r'from (\d+) tours \((\d+)-(\d+) minutes', msg)
        log(f'round {rnd}: {pre}{nr} positions from {tm.group(1) if tm else "?"} tours ({tm.group(2) if tm else "?"}-'
            f'{tm.group(3) if tm else "?"} min; replay {len(rep.tours)} seen); value {vep} epochs, OOB RMSE '
            f'{float(vbest.mean().sqrt()) * 1000:.0f} min; beta {float(beta.mean()):.0f} min, mean weight {float(AW.mean()):.2f}; '
            f'policy {pep} epochs, OOB weighted NLL {float(pbest.mean()):.3f} [{float(pbest.min()):.3f}-{float(pbest.max()):.3f}] '
            f'(uniform {uni:.3f}){chk}; {time.time() - t0:.0f}s')
        # release this round's data before the next export: otherwise old and new tensors coexist on the GPU
        d = X = I = CID = MASK = TGT = Xs = M = OOB = R = cnt = rti = V = A = AW = is_new = prevnet = allrows = None
        if dev.type == 'cuda':
            torch.cuda.empty_cache()


if __name__ == '__main__':
    main()
