#!/usr/bin/env python3
"""Teacher-student trainer for src/vbeam.cpp (2026-12-24). A residual network (teacher) that sees the board and its 180
degree rotation (so every square sees its opposite) learns the backed-up values of the beams; the fast embedding network
used inside the beams (student, tools/vtrain.py Net) learns the teacher's predictions plus a share of the raw targets.
Offline, the teacher's error on held-out beams was about half the student's. Same files as tools/vtrain.py: reads
RUN/samples/*.bin, writes RUN/net.bin; checkpoints RUN/net.pt (student) and RUN/teacher.pt."""
import argparse, glob, os, sys, time
import numpy as np, torch, torch.nn as nn, torch.nn.functional as F
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vtrain import DT, NS, Net, write_net


class Res(nn.Module):
    def __init__(s, ch=64, nb=6):
        super().__init__()
        s.lv = nn.Embedding(33, 16); s.vi = nn.Embedding(4, 8)
        s.inp = nn.Conv2d(24 * 2 + 2, ch, 3, padding=1)
        s.bl = nn.ModuleList([nn.ModuleList([nn.Conv2d(ch, ch, 3, padding=1), nn.BatchNorm2d(ch), nn.Conv2d(ch, ch, 3, padding=1), nn.BatchNorm2d(ch)]) for _ in range(nb)])
        s.out = nn.Sequential(nn.Linear(ch * 3 + NS, 128), nn.ReLU(), nn.Linear(128, 1))
        nn.init.zeros_(s.out[2].weight); nn.init.zeros_(s.out[2].bias)

    def forward(s, cd, pos, sc):
        cd = cd.long(); pos = pos.long()
        e = torch.cat([s.lv(cd >> 2), s.vi(cd & 3)], -1); kn = F.one_hot(pos, 64).to(e.dtype)[..., None]
        e = torch.cat([e, e.flip(1), kn, kn.flip(1)], -1)
        h = F.relu(s.inp(e.transpose(1, 2).reshape(len(cd), -1, 8, 8).contiguous(memory_format=torch.channels_last)))
        for a, b, c, d in s.bl: h = F.relu(h + d(c(F.relu(b(a(h))))))
        f = h.flatten(2); g = f.gather(2, pos[:, None, None].expand(-1, f.shape[1], 1)).squeeze(2)
        return s.out(torch.cat([f.mean(2), f.amax(2), g, sc], 1)).squeeze(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True); ap.add_argument('--cap', type=int, default=8_000_000); ap.add_argument('--hours', type=float, default=24)
    ap.add_argument('--tbs', type=int, default=8192); ap.add_argument('--sbs', type=int, default=32768); ap.add_argument('--tlr', type=float, default=1.5e-3); ap.add_argument('--slr', type=float, default=7e-4)
    ap.add_argument('--top', type=float, default=9900); ap.add_argument('--wscale', type=float, default=500); ap.add_argument('--wfloor', type=float, default=0.1); ap.add_argument('--raw', type=float, default=0.25, help="share of raw targets in the student's loss")
    ap.add_argument('--save', type=float, default=20); ap.add_argument('--min', type=int, default=300_000); ap.add_argument('--tratio', type=float, default=4)
    ap.add_argument('--warm', type=int, default=3000, help='teacher steps before the student copies it')
    ap.add_argument('--lab', type=float, default=0, help='share of every batch taken from RUN/labels.bin (boards with exact values, see tools/gather_loop.py)')
    a = ap.parse_args(); dev = 'cuda'; torch.backends.cudnn.benchmark = True; torch.set_float32_matmul_precision('high')
    st = Net().to(dev); te = Res().to(dev).to(memory_format=torch.channels_last); tsteps = 0
    if os.path.exists(f'{a.run}/net.pt'): st.load_state_dict(torch.load(f'{a.run}/net.pt', map_location=dev)['m'])
    if os.path.exists(f'{a.run}/teacher.pt'): c = torch.load(f'{a.run}/teacher.pt', map_location=dev); te.load_state_dict(c['m']); tsteps = c['steps']
    ema = Res().to(dev).to(memory_format=torch.channels_last); ema.load_state_dict(te.state_dict()); ema.eval()
    to = torch.optim.AdamW(te.parameters(), lr=a.tlr, weight_decay=1e-3); so = torch.optim.AdamW(st.parameters(), lr=a.slr, weight_decay=1e-4, betas=(0.9, 0.99))
    N = a.cap; B = {k: torch.zeros((N, *s), dtype=t, device=dev) for k, s, t in (('cd', (64,), torch.uint8), ('pos', (), torch.uint8), ('flag', (), torch.uint8), ('sc', (NS,), torch.float16), ('sc2', (NS,), torch.float16), ('va', (), torch.float32), ('va2', (), torch.float32), ('y', (), torch.float32))}
    B['yt'] = torch.full((N,), float('nan'), device=dev)
    n = w = 0; total = 0; seen = {}; t0 = last = time.time(); tused = 0; ssteps = 0; lt = []; ls = []; stale = []; log = open(f'{a.run}/train.log', 'a'); tr = st.tr

    LB = {}; lmt = 0

    def batch(k):
        if a.lab > 0 and LB and n:
            j = int(k * a.lab); u = batch0(k - j, B, n); v = batch0(j, LB, len(LB['y'])); m = [torch.cat([p, q]) for p, q in zip(u, v)]; m[0] = u[0]; m[6][k - j:] = 1.0 * m[6][:k - j].mean().clamp(min=0.2) / 0.5 * 0.5; return m
        return batch0(k, B, n)

    def batch0(k, B, n):
        i = torch.randint(0, n, (k,), device=dev); t = torch.rand(k, device=dev) < 0.5
        cd = B['cd'][i]; cd = torch.where(t[:, None], cd[:, tr], cd); pos = B['pos'][i].long(); pos = torch.where(t, tr[pos], pos)
        sc = torch.where(t[:, None], B['sc2'][i], B['sc'][i]).float(); va = torch.where(t, B['va2'][i], B['va'][i]); y = B['y'][i]
        return i, cd, pos, sc, va, y, (1 + B['flag'][i].float()) * (a.wfloor + torch.exp((y - a.top) / a.wscale).clamp(max=2.0))

    while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.run}/STOP'):
        for fn in glob.glob(f'{a.run}/samples/s_*.bin'):
            try: mt = os.stat(fn).st_mtime_ns
            except OSError: continue
            if seen.get(fn) == mt: continue
            seen[fn] = mt
            try: x = np.fromfile(fn, dtype=DT)
            except (OSError, ValueError): continue
            k = len(x)
            if not k: continue
            if k > N // 4: x = x[:N // 4]; k = len(x)
            x = x[np.random.permutation(k)]; T = lambda q: torch.from_numpy(x[q].copy()).to(dev)
            with torch.no_grad(), torch.autocast('cuda', dtype=torch.bfloat16):  # fresh beams: error before training on them
                m = min(2048, k); r = T('y')[:m] - T('va')[:m]; ok = (T('y')[:m] > a.top - 400) & (r.abs() < 1500)
                if ok.sum() >= 50:
                    ps = (st(T('cd')[:m], T('pos')[:m], T('sc')[:m]).float() * 100 - r).abs(); pt = (ema(T('cd')[:m], T('pos')[:m], T('sc')[:m]).float() * 100 - r).abs(); o2 = (T('dep' + 'th')[:m] < 38) & (r.abs() < 4000); stale.append((float(ps[ok].mean()), float(pt[ok].mean()), float(ps[o2].mean()) if o2.sum() > 30 else np.nan, float(pt[o2].mean()) if o2.sum() > 30 else np.nan))
            it = torch.from_numpy((np.arange(k) + w) % N).to(dev)
            for q in B:
                if q != 'yt': B[q][it] = T(q).to(B[q].dtype)
            B['yt'][it] = float('nan'); w = (w + k) % N; n = min(N, n + k); total += k
        if a.lab > 0 and os.path.exists(f'{a.run}/labels.bin') and os.stat(f'{a.run}/labels.bin').st_mtime_ns != lmt:
            lmt = os.stat(f'{a.run}/labels.bin').st_mtime_ns; x = np.fromfile(f'{a.run}/labels.bin', dtype=DT)
            if len(x):
                LB = {q: torch.from_numpy(x[q].copy()).to(dev).to(B[q].dtype) for q in B if q != 'yt'}
                with torch.no_grad(), torch.autocast('cuda', dtype=torch.bfloat16):
                    r = (LB['y'] - LB['va']); h = torch.cat([st(LB['cd'][q], LB['pos'][q], LB['sc'][q].float()).float() for q in torch.arange(len(r), device=dev).split(16384)]) * 100; e = r - h; ok = LB['y'] > 9200; print(f'{len(x)} labelled boards, student error {float(e[ok].abs().mean()):.0f}, correlation {float(torch.corrcoef(torch.stack([LB["y"][ok], (h + LB["va"])[ok]]))[0, 1]):.2f}', flush=True)
        if n < a.min: time.sleep(1); continue
        if tused < a.tratio * total + a.warm * a.tbs:
            for g in to.param_groups: g['lr'] = a.tlr * (0.15 + 0.85 * 0.5 ** (tsteps / 15000)) * min(1, (tsteps + 1) / 300)
            for _ in range(20):
                i, cd, pos, sc, va, y, wt = batch(a.tbs)
                with torch.autocast('cuda', dtype=torch.bfloat16): p = te(cd, pos, sc)
                loss = (F.huber_loss(p.float(), ((y - va) / 100).clamp(-60, 20), delta=0.5, reduction='none') * wt).mean()
                to.zero_grad(set_to_none=True); loss.backward(); nn.utils.clip_grad_norm_(te.parameters(), 1.0); to.step(); tsteps += 1; tused += a.tbs; lt.append(loss.detach())
                d = min(0.999, tsteps / (tsteps + 50))
                with torch.no_grad():
                    for q, v in zip(ema.state_dict().values(), te.state_dict().values()): q.lerp_(v, 1 - d) if q.dtype.is_floating_point else q.copy_(v)
        else: time.sleep(0.05)
        copy = tsteps > a.warm
        if copy:  # refresh teacher values (absolute: analytic + correction) of random samples
            for _ in range(3):
                i = torch.randint(0, n, (16384,), device=dev)
                with torch.no_grad(), torch.autocast('cuda', dtype=torch.bfloat16): p = ema(B['cd'][i], B['pos'][i], B['sc'][i].float())
                B['yt'][i] = B['va'][i] + 100 * p.float()
        for _ in range(12):
            i, cd, pos, sc, va, y, wt = batch(a.sbs); yt = torch.full_like(y, float('nan')); yt[:len(i)] = B['yt'][i]; has = ~yt.isnan()
            if copy: y = torch.where(has & (torch.rand_like(y) > a.raw), yt, y); w2 = torch.where(has, wt, wt * 0.5); w2[len(i):] = wt[len(i):]; wt = w2
            loss = (F.huber_loss(st(cd, pos, sc), ((y - va) / 100).clamp(-60, 20), delta=0.5, reduction='none') * wt).mean()
            for g in so.param_groups: g['lr'] = a.slr * min(1, (ssteps + 1) / 200)
            so.zero_grad(set_to_none=True); loss.backward(); nn.utils.clip_grad_norm_(st.parameters(), 1.0); so.step(); ssteps += 1; ls.append(loss.detach())
        if time.time() - last > a.save:
            last = time.time(); write_net(st, f'{a.run}/net.bin'); torch.save({'m': st.state_dict(), 'steps': ssteps}, f'{a.run}/net.pt'); torch.save({'m': te.state_dict(), 'steps': tsteps}, f'{a.run}/teacher.pt')
            z = np.array(stale[-150:] or [(0, 0, 0, 0)]); s = f'{time.strftime("%H:%M:%S")} teacher {tsteps} student {ssteps} samples {total} buf {n} labelled {float((~B["yt"][:n].isnan()).float().mean()):.2f} loss t {torch.stack(lt).mean() if lt else 0:.4f} s {torch.stack(ls).mean():.4f} | new beams abs err: student {z[:, 0].mean():.1f} teacher {z[:, 1].mean():.1f}, before move 38: {np.nanmean(z[:, 2]):.0f} / {np.nanmean(z[:, 3]):.0f}'
            print(s, flush=True); log.write(s + '\n'); log.flush(); lt = []; ls = []


if __name__ == '__main__':
    main()
