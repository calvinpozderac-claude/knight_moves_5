#!/usr/bin/env python3
"""Trainer for src/vbeam.cpp's value network (2026-12-24). Watches RUN/samples/*.bin (each file is one beam's sampled
states with backed-up values), keeps the newest --cap samples on the GPU, trains continuously and writes RUN/net.bin
(atomically) every --save seconds. Target: (backed-up value - analytic value) / 100. Every sample is also used
transposed (a1-h8 is a symmetry axis of the rules)."""
import argparse, glob, os, struct, time
import numpy as np, torch, torch.nn as nn, torch.nn.functional as TF
H, H2, H3, NCODE, NS = 256, 48, 32, 132, 24
NSQ, NPAIR = 64 * NCODE, 32 * 1024
NR = NSQ + NPAIR + 512
DT = np.dtype([('cd', 'u1', 64), ('pos', 'u1'), ('depth', 'u1'), ('dead', 'u1'), ('flag', 'u1'), ('sc', 'f4', NS), ('sc2', 'f4', NS), ('va', 'f4'), ('va2', 'f4'), ('y', 'f4')])


class Net(nn.Module):
    def __init__(self):
        super().__init__()
        self.E = nn.EmbeddingBag(NR, H, mode='sum')
        nn.init.normal_(self.E.weight, 0, 0.02)
        self.b1 = nn.Parameter(torch.zeros(H) + 0.1)
        self.l2 = nn.Linear(H + NS, H2)
        self.l3 = nn.Linear(H2, H3)
        self.l4 = nn.Linear(H3, 1)
        nn.init.zeros_(self.l4.weight); nn.init.zeros_(self.l4.bias)
        rel = torch.arange(NCODE) // 4 - 16; c = torch.arange(NCODE) % 4
        rc = torch.where(rel <= -3, 0, torch.where(rel <= 2, rel + 3, torch.where(rel <= 6, 6, 7)))
        self.register_buffer('c5', rc * 4 + c)
        self.register_buffer('off', torch.arange(64) * NCODE)
        self.register_buffer('poff', NSQ + torch.arange(32) * 1024)
        self.register_buffer('tr', torch.tensor([(q % 8) * 8 + q // 8 for q in range(64)]))

    def forward(self, cd, pos, sc):
        cd = cd.long(); c5 = self.c5[cd]; pos = pos.long()
        kl = ((cd.gather(1, pos[:, None]) >> 2) - 16 + 2).clamp(0, 7)  # the knight's level against the reference level
        idx = torch.cat([cd + self.off, self.poff + c5[:, :32] * 32 + c5.flip(1)[:, :32], NSQ + NPAIR + pos[:, None] * 8 + kl], 1)
        a = TF.relu(self.E(idx) + self.b1)
        return self.l4(TF.relu(self.l3(TF.relu(self.l2(torch.cat([a, sc], 1)))))).squeeze(1)


def write_net(m, fn):
    w = lambda t: t.detach().float().cpu().numpy().tobytes()
    with open(fn + '.tmp', 'wb') as f:
        f.write(struct.pack('4i', NR, H, H2 * 1000 + H3, NS))
        for t in (m.E.weight, m.b1, m.l2.weight, m.l2.bias, m.l3.weight, m.l3.bias, m.l4.weight.squeeze(0), m.l4.bias): f.write(w(t))
        f.write(b'\0' * 256)  # padding of the C++ struct is trailing only
    os.replace(fn + '.tmp', fn)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True); ap.add_argument('--cap', type=int, default=6_000_000); ap.add_argument('--bs', type=int, default=16384)
    ap.add_argument('--lr', type=float, default=1e-3); ap.add_argument('--save', type=float, default=30); ap.add_argument('--hours', type=float, default=12)
    ap.add_argument('--min', type=int, default=200_000); ap.add_argument('--ratio', type=float, default=4, help='max training passes per sample')
    ap.add_argument('--init', default=''); ap.add_argument('--top', type=float, default=9900); ap.add_argument('--wscale', type=float, default=350)
    a = ap.parse_args(); dev = 'cuda'; torch.manual_seed(1)
    m = Net().to(dev); ck = f'{a.run}/net.pt'
    if a.init: m.load_state_dict(torch.load(a.init, map_location=dev)['m'])
    elif os.path.exists(ck): m.load_state_dict(torch.load(ck, map_location=dev)['m'])
    opt = torch.optim.AdamW(m.parameters(), lr=a.lr, weight_decay=1e-4, betas=(0.9, 0.99))
    B = {'cd': torch.zeros((a.cap, 64), dtype=torch.uint8, device=dev), 'pos': torch.zeros(a.cap, dtype=torch.uint8, device=dev), 'dead': torch.zeros(a.cap, dtype=torch.uint8, device=dev),
         'depth': torch.zeros(a.cap, dtype=torch.uint8, device=dev), 'flag': torch.zeros(a.cap, dtype=torch.uint8, device=dev), 'sc': torch.zeros((a.cap, NS), device=dev), 'sc2': torch.zeros((a.cap, NS), device=dev), 'va': torch.zeros(a.cap, device=dev), 'va2': torch.zeros(a.cap, device=dev), 'y': torch.zeros(a.cap, device=dev)}
    n = w = 0; total = 0; seen = {}; t0 = time.time(); last = t0; steps = 0; used = 0; ls = []; stale = []
    log = open(f'{a.run}/train.log', 'a')
    while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.run}/STOP'):
        new = 0
        for fn in glob.glob(f'{a.run}/samples/s_*.bin'):
            try: mt = os.stat(fn).st_mtime_ns
            except OSError: continue
            if seen.get(fn) == mt: continue
            seen[fn] = mt
            try: x = np.fromfile(fn, dtype=DT)
            except (OSError, ValueError): continue
            if not len(x): continue
            k = len(x); x = x[np.random.permutation(k)]
            if total == 0 and np.isnan(x['y']).any(): raise SystemExit('bad samples')
            # out-of-sample error on fresh data before it is trained on
            with torch.no_grad():
                j = slice(0, min(4096, k)); T = lambda q: torch.from_numpy(x[q][j].copy()).to(dev)
                p = m(T('cd'), T('pos'), T('sc')) * 100; r = T('y') - T('va'); ok = (r.abs() < 1200) & (T('y') > a.top - 400)
                if ok.sum() < 20: ok = r.abs() < 1e9
                stale.append((float((p - r)[ok].abs().mean()), float(r[ok].abs().mean())))
            idx = (np.arange(k) + w) % a.cap; it = torch.from_numpy(idx).to(dev)
            for q in B: B[q][it] = torch.from_numpy(x[q].copy()).to(dev).to(B[q].dtype)
            w = (w + k) % a.cap; n = min(a.cap, n + k); total += k; new += k
        if n < a.min or used > a.ratio * total:
            time.sleep(1); continue
        for g in opt.param_groups: g['lr'] = a.lr * (0.2 + 0.8 * 0.5 ** (steps / 20000)) * min(1, (steps + 1) / 200)
        for _ in range(100):
            i = torch.randint(0, n, (a.bs,), device=dev)
            tr = torch.rand(a.bs, device=dev) < 0.5
            cd = B['cd'][i]; cd = torch.where(tr[:, None], cd[:, m.tr], cd); pos = B['pos'][i].long(); pos = torch.where(tr, m.tr[pos], pos)
            sc = torch.where(tr[:, None], B['sc2'][i], B['sc'][i]); va = torch.where(tr, B['va2'][i], B['va'][i])
            y = ((B["y"][i] - va) / 100).clamp(-60, 20)
            wt = (1 + B['flag'][i].float()) * (0.1 + torch.exp((B['y'][i] - a.top) / a.wscale).clamp(max=2.0))  # precision matters near the record
            loss = (TF.huber_loss(m(cd, pos, sc), y, delta=0.5, reduction='none') * wt).mean()
            opt.zero_grad(set_to_none=True); loss.backward(); nn.utils.clip_grad_norm_(m.parameters(), 1.0); opt.step(); steps += 1; used += a.bs; ls.append(loss.detach())
        if time.time() - last > a.save:
            last = time.time(); write_net(m, f'{a.run}/net.bin'); torch.save({'m': m.state_dict(), 'steps': steps}, ck)
            e = np.mean([s[0] for s in stale[-200:]]) if stale else 0; b = np.mean([s[1] for s in stale[-200:]]) if stale else 0
            s = f'{time.strftime("%H:%M:%S")} steps {steps} samples {total} buf {n} loss {torch.stack(ls).mean():.4f} | new-data abs err: net {e:.1f} min, analytic {b:.1f} min'
            print(s, flush=True); log.write(s + '\n'); log.flush(); ls = []


if __name__ == '__main__':
    main()
