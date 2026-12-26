#!/usr/bin/env python3
"""Score gathered boards in clusters (2026-12-25). Boards with the same groups, the same lost squares and the same used dance visits share one merge
search (build/merge --clusters): about 30 boards for the price of one. Dominated boards (same square and mode, no visit fewer, no minute more) are
dropped first. Clusters are taken in the order of a model trained on real finished totals; every finished tour above --realmin is kept.
usage: cluster_scan.py OUT_DIR --lib DIR.. [--data DATA.npz ..] [--need 1440] [--size 32] [--W 1000000] [--hours 1] [--extra ".." ..]     stop: touch OUT_DIR/STOP"""
import argparse, collections, glob, os, re, shlex, subprocess, time
import numpy as np, torch, torch.nn as nn
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('--lib', nargs='+', required=True, help='directories with lib.bin and b_*.bin'); ap.add_argument('--data', nargs='*', default=['runs/glR/data.npz']); ap.add_argument('--type', default='data/dance_sets/D.txt'); ap.add_argument('--need', type=float, default=1440); ap.add_argument('--size', type=int, default=32); ap.add_argument('--W', type=float, default=1e6); ap.add_argument('--hours', type=float, default=1); ap.add_argument('--extra', nargs='*', default=['--swaps "c3 d5" --ends "c3 d3 d4"']); ap.add_argument('--procs', type=int, default=22); ap.add_argument('--batch', type=int, default=220, help='clusters per batch'); ap.add_argument('--real', type=int, default=400); ap.add_argument('--dw', type=int, default=600); ap.add_argument('--realmin', type=int, default=10020); ap.add_argument('--seed', type=int, default=0); ap.add_argument('--exe', default='build/merge'); ap.add_argument('--half', type=int, default=23); ap.add_argument('--relax', action='store_true', help='score patterns: every board of a cluster gets the fewest visits seen in it (an upper bound; the tours are not real)'); ap.add_argument('--anydance', action='store_true', help='with --relax: ignore which dance visits were used'); ap.add_argument('--strat', action='store_true', help='take the best clusters of every height split in turn (ranked by the bound, not by the model)'); ap.add_argument('--learn', action='store_true', help='refit the model after every batch on what was scored so far; half of the next batch by the model, half spread over the splits'); ap.add_argument('--only', nargs='*', default=[], help='only these height splits, e.g. 8/9/11/13'); ap.add_argument('--stop0', type=int, default=0, help='stop after this many batches without a new best'); a = ap.parse_args(); os.makedirs(a.out, exist_ok=True); t0 = time.time()
if not os.path.exists(a.exe): raise SystemExit(a.exe + ' is missing')
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')]); sq = lambda s: ord(s[0]) - 97 + 8 * (int(s[1]) - 1); dev = 'cuda'; rng = np.random.default_rng(a.seed)
chi = np.array([(i % 8 + i // 8) & 1 for i in range(64)], np.uint8); N64 = np.arange(64, dtype=np.uint64); bits = lambda v: ((v[:, None] >> N64) & np.uint64(1)).astype(np.uint8)
def log(s): s = f'{time.strftime("%H:%M:%S")} {s}'; print(s, flush=True); open(f'{a.out}/log.txt', 'a').write(s + '\n')
def derived(L): un = L['un'].astype(np.float32) - 1000; pot = L['scr'].astype(np.float32) - 1000 - un; return un, pot, un + 0.87 * pot + 96
def feats(L): un, pot, _ = derived(L); g = bits(L['g']); return np.concatenate([g * 2.0 - 1, (g ^ chi) * 2.0 - 1, bits(L['d0']) * 2.0 - 1, bits(L['d1']) * 2.0 - 1, np.eye(64, dtype=np.float32)[L['pos']] * 4, np.eye(3, dtype=np.float32)[L['mode']] * 2, (un[:, None] - 650) / 60, (pot[:, None] - 900) / 100, (L['m'].astype(np.float32)[:, None] - 50) / 4], 1).astype(np.float32)
TA = open(a.type).read().strip(); w = shlex.split(TA); XS = sorted(sq(q) for q in w[w.index('--ord') + 1].split()); Ls, Rs = [], []
for d in a.lib:
    L = np.fromfile(d + '/lib.bin', DT); r = np.concatenate([np.fromfile(f, np.uint8).reshape(-1, 128) for f in sorted(glob.glob(d + '/b_*.bin'), key=lambda f: int(re.findall(r'_(\d+)\.bin', f)[0]))]); r = r[(r[:, 0] >= 20) & (r[:, 0] <= 62)]
    if len(L) and L['src'].max() >= len(r): log(f'{d}: library and boards do not fit, skipped'); continue
    s = derived(L)[2] >= a.need; Ls.append(L[s]); Rs.append(r[L['src'][s]])
L = np.concatenate(Ls); R = np.concatenate(Rs); n0 = len(L); key = np.stack([L['g'], L['d0'], L['d1'], L['dead'], L['pos'].astype(np.uint64) * 1024 + L['mode'].astype(np.uint64) * 256 + L['pend']], 1); o = np.argsort(-L['un'].astype(int), kind='stable'); _, u = np.unique(key[o], axis=0, return_index=True); u = o[u]; L, R = L[u], R[u]; n1 = len(L)
vis = np.zeros((len(R), 64), np.uint8); vis[:, 0] = 1
for k in range(62): ok = R[:, 0] > k; np.add.at(vis, (np.where(ok)[0], R[ok, 2 + 2 * k]), 1)
vis = np.minimum(vis, 3); sv = vis[:, XS].astype(np.uint64); sig = (sv * (np.uint64(4) ** np.arange(len(XS), dtype=np.uint64))).sum(1); hashk = np.stack([L['g'], L['dead'], sig, L['pos'].astype(np.uint64) * 1024 + L['mode'].astype(np.uint64) * 256 + L['pend']], 1)
_, inv = np.unique(hashk, axis=0, return_inverse=True); inv = inv.ravel(); o = np.lexsort((-L['un'].astype(int), inv)); b = np.concatenate([[0], np.where(np.diff(inv[o]))[0] + 1, [len(o)]]); keep = np.zeros(len(L), bool)
for i in range(len(b) - 1):  # best first; keep a board unless a kept one has at least as many minutes and no visit more anywhere
    s = o[b[i]:b[i + 1]]; K = np.zeros((0, 64), np.uint8)
    for j in s:
        if len(K) and (K <= vis[j]).all(1).any(): continue
        K = np.vstack([K, vis[j]]); keep[j] = True
L, R, vis, sig = L[keep], R[keep], vis[keep], sig[keep]; log(f'{n0} boards in {len(a.lib)} libraries, {n1} distinct, {len(L)} not dominated ({time.time() - t0:.0f}s)')
D = [np.load(f) for f in a.data]; DL = np.concatenate([z['L'] for z in D]); DY = np.concatenate([z['Y'] for z in D])
def model(X):
    global DL, DY
    y = DY; un = derived(DL)[0]; ok = y > 0; xt = torch.from_numpy(feats(DL)).to(dev); t = torch.from_numpy(np.where(ok, (y - un - 700) / 130, 0)).float().to(dev); s = torch.from_numpy(ok.astype(np.float32)).to(dev); P = []; S = []; w0 = torch.from_numpy(np.where(y > 1300, 2.0, 1.0)).float().to(dev); X = [torch.from_numpy(feats(X[i:i + 65536])) for i in range(0, len(X), 65536)]
    for k in range(6):
        net = nn.Sequential(nn.Linear(xt.shape[1], 384), nn.ReLU(), nn.Dropout(0.3), nn.Linear(384, 128), nn.ReLU(), nn.Dropout(0.2), nn.Linear(128, 2)).to(dev); op = torch.optim.AdamW(net.parameters(), lr=1.5e-3, weight_decay=0.05); w = torch.from_numpy(rng.exponential(1.0, len(y)).astype(np.float32)).to(dev) * w0
        for ep in range(26):
            if ep == 18: op.param_groups[0]['lr'] = 4e-4
            for q in torch.randperm(len(y), device=dev).split(192): p = net(xt[q]); l = (w[q] * (s[q] * nn.functional.smooth_l1_loss(p[:, 0], t[q], reduction='none') + 0.5 * nn.functional.binary_cross_entropy_with_logits(p[:, 1], s[q], reduction='none'))).mean(); op.zero_grad(); l.backward(); op.step()
        net.eval()
        with torch.no_grad(): p = torch.cat([net(x.to(dev)) for x in X]); P.append((p[:, 0] * 130 + 700).cpu()); S.append(torch.sigmoid(p[:, 1]).cpu())
    P = torch.stack(P).numpy(); return P.mean(0), P.std(0), torch.stack(S).mean(0).numpy()
P, SD, SO = model(L); un, pot, need = derived(L); acq = un + P + 1.0 * SD + 0.1 * (need - 1550) + 50 * np.log(SO + 1e-3)
# clusters: same groups, lost squares and dance visits; big ones are cut by the model's order
_, inv = np.unique(np.stack([L['g'], L['dead'], sig * np.uint64(not a.anydance)], 1), axis=0, return_inverse=True); inv = inv.ravel(); o = np.lexsort((-acq, inv)); b = np.concatenate([[0], np.where(np.diff(inv[o]))[0] + 1, [len(o)]]); C = []
for i in range(len(b) - 1): s = o[b[i]:b[i + 1]]; C += [s[j:j + a.size] for j in range(0, len(s), a.size)] if not a.relax else [s]
val = np.array([acq[c].max() + 6 * np.log2(len(c)) for c in C])
H0 = np.array([v for r in reversed([[9, 8, 10, 12, 11, 8, 10, 17], [7, 9, 11, 9, 10, 12, 14, 12], [4, 7, 5, 8, 8, 6, 13, 10], [4, 10, 7, 9, 6, 8, 7, 9], [2, 6, 4, 2, 5, 9, 8, 11], [0, 3, 1, 4, 2, 7, 10, 7], [1, 2, 0, 1, 2, 5, 7, 6], [0, 2, 4, 3, 5, 6, 2, 4]]) for v in r]); SPQ = [q for q in range(63) if H0[q] >= 5 and not (q % 8 <= 3 or q in (60, 52, 61, 53))]
def split(L): G = bits(L['g']); G ^= G[:, 63:64]; k = np.zeros(len(L), int); [k.__iadd__((G[:, [q for q in SPQ if H0[q] == l]].mean(1) > 0.5).astype(int) << l) for l in range(5, 15)]; return k  # bit l: height l is not with h8
sname = lambda k: '/'.join(str(l) for l in range(5, 15) if k >> l & 1) or 'none'; CS = split(L[[c[0] for c in C]])
if a.only: s_ = [i for i in range(len(C)) if sname(CS[i]) in a.only]; C = [C[i] for i in s_]; CS = CS[s_]; val = val[s_]
if a.strat:
    pen = need + 25 * np.log(SO + 1e-2) * 0; val = np.array([np.sort(pen[c])[-3:].mean() + 6 * np.log2(len(c)) for c in C]); o = np.argsort(-val); rk = np.zeros(len(C), int); seen = collections.Counter()
    for i in o: rk[i] = seen[CS[i]]; seen[CS[i]] += 1
    o = np.lexsort((-val, rk)); C = [C[i] for i in o]; CS = CS[o]; log(f'{len(seen)} height splits; boards per split: ' + ', '.join(f'{sname(k)} {v}' for k, v in collections.Counter(split(L).tolist()).most_common(24)))
else: o = np.argsort(-val); C = [C[i] for i in o]; CS = CS[o]
bys = {}
def rows(cs):  # one row per cluster: its best board; with --relax the fewest visits of the cluster
    F = L[[c[np.argmax(L['un'][c])] for c in cs]].copy()
    if a.relax:
        mv = np.stack([vis[c].min(0) for c in cs]).astype(np.uint64); ot = np.ones(64, bool); ot[XS] = False; ot[63] = False; w_ = np.uint64(1) << N64; m = np.uint64(sum(1 << q for q in range(64) if ot[q]))
        d0 = ((mv & np.uint64(1)) * w_)[:, ot].sum(1); d1 = ((mv >> np.uint64(1)) * w_)[:, ot].sum(1); F['d0'] = (F['d0'] & ~m) | d0; F['d1'] = (F['d1'] & ~m) | d1
    return F
if a.learn: LC = rows(C); left = np.ones(len(C), bool); CS0 = CS; C0 = C
def pick(n):  # next clusters: half by the model over all splits, half the best of every split in turn
    P, SD, SO = model(LC); un = derived(LC)[0]; q = un + P + SD + 50 * np.log(SO + 1e-3) + rng.normal(0, 10, len(LC)); q[~left] = -1e9; o = np.argsort(-q); one = o[:n // 2].tolist(); st = set(one); cnt = collections.Counter(); rk = []
    for i in o:
        if not left[i]: break
        if i in st: continue
        rk.append((cnt[CS0[i]] + len(bys.get(int(CS0[i]), [])) / 3 - 6 * (max(bys.get(int(CS0[i]), [0])) > 9900), i)); cnt[CS0[i]] += 1
    rk.sort(); two = [i for _, i in rk[:n - len(one)]]; return np.array(one + two)
log(f'{len(C)} clusters, sizes: median {int(np.median([len(c) for c in C]))}, largest {max(len(c) for c in C)}; first {a.batch} hold {sum(len(c) for c in C[:a.batch])} boards ({time.time() - t0:.0f}s)')
res = []; best = 0; since = 0; LX, RX, YX = [], [], []; hist = collections.Counter()
NC = len(C)
for bt in range(0, NC, a.batch):
    if time.time() - t0 > a.hours * 3600 or os.path.exists(f'{a.out}/STOP') or (a.stop0 and since >= a.stop0): break
    if a.learn: pk = pick(a.batch); left[pk] = False; C = C[:bt] + [C0[i] for i in pk]; CS = np.concatenate([CS[:bt], CS0[pk]])
    cl = C[bt:bt + a.batch]; tb = time.time(); top = np.zeros(len(cl), int); bs = np.full(len(cl), -1)
    for x, ex in enumerate(a.extra):
        with open(f'{a.out}/run.sh', 'w') as f:
            for p in range(a.procs):
                idx = np.concatenate([cl[i] for i in range(p, len(cl), a.procs)] or [np.zeros(0, int)]); ids = np.concatenate([np.full(len(cl[i]), i, np.int32) for i in range(p, len(cl), a.procs)] or [np.zeros(0, np.int32)]); R[idx].tofile(f'{a.out}/c_{p}.bin'); ids.tofile(f'{a.out}/c_{p}.ids'); open(f'{a.out}/c_{p}.txt', 'w').close()
                if len(idx): f.write(f'{a.exe} --boards {a.out}/c_{p}.bin --clusters {a.out}/c_{p}.ids --pattern -1 --W {int(a.W)} --rho 0 --half {a.half} --jmax 27 --scan 0 1000000 --threads 1 --quiet {TA} --exactn {ex} {'--relax' if a.relax else ''} --real {a.real} --dw {a.dw} --realout {a.out}/pool_real{p}.txt --realmin {a.realmin} --scanout {a.out}/c_{p}.txt > /dev/null 2>&1 &\n')
            f.write('wait\n')
        subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', f'{a.out}/run.sh'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for p in range(a.procs):
            idx = np.concatenate([cl[i] for i in range(p, len(cl), a.procs)] or [np.zeros(0, int)]); mine = list(range(p, len(cl), a.procs))
            for l in open(f'{a.out}/c_{p}.txt'):
                q = l.replace('|', ' ').split(); k = mine[int(q[0])]; v = int(q[6])
                if v > top[k]: top[k] = v; bs[k] = idx[int(q[1])]
    for k in range(len(cl)):
        if bs[k] >= 0: LX.append(L[bs[k]]); RX.append(R[bs[k]]); YX.append(top[k])
        hist[(top[k] + 8566) // 10 * 10 if top[k] else 0] += 1; bys.setdefault(int(CS[bt + k]), []).append(int(top[k]) + 8566 if top[k] else 0)
    if a.learn: DL = np.concatenate([DL, LC[pk]]); DY = np.concatenate([DY, top.astype(float)])
    m = int(top.max()) + 8566 if top.max() else 0; since = 0 if m > best else since + 1; best = max(best, m); np.savez(f'{a.out}/data.npz', L=np.array(LX, DT), R=np.array(RX, np.uint8).reshape(-1, 128), Y=np.array(YX, float)); rec = '(relaxed)' if a.relax else subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1]
    if a.strat or a.relax: log('  best by split: ' + ', '.join(f'{sname(k)} {max(v)} ({sum(x > 0 for x in v)}/{len(v)})' for k, v in sorted(bys.items(), key=lambda x: -max(x[1]))[:22]))
    log(f'batch {bt // a.batch + 1}: {len(cl)} clusters, {sum(len(c) for c in cl)} boards, {(top > 0).mean():.0%} solved, best {m}, tens: {sorted(hist.items(), reverse=True)[:7]} | {rec} | {time.time() - tb:.0f}s')
log('done')
