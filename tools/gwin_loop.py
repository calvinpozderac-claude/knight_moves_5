#!/usr/bin/env python3
"""Evolution of gathering paths (2026-12-25). Parents: the best gathered boards so far, varied. build/gwin changes a window of a path and follows the old
squares afterwards; the new boards are ranked by a model of real finished totals and scored in clusters by the exact merge and dance search.
usage: gwin_loop.py OUT_DIR HOURS --resume DATA.npz .. [--parents 40] [--n 200] [--W 350000]      stop: touch OUT_DIR/STOP"""
import argparse, collections, glob, os, re, shlex, subprocess, time
import numpy as np, torch, torch.nn as nn
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('hours', type=float); ap.add_argument('--resume', nargs='+', required=True); ap.add_argument('--parents', type=int, default=40); ap.add_argument('--n', type=int, default=200, help='clusters scored per round'); ap.add_argument('--size', type=int, default=32); ap.add_argument('--W', type=int, default=350000); ap.add_argument('--mid', type=int, default=1500000); ap.add_argument('--nmid', type=int, default=16); ap.add_argument('--midthr', type=float, default=10010); ap.add_argument('--procs', type=int, default=14); ap.add_argument('--type', default='file:data/dance_sets/D.txt'); ap.add_argument('--real', default='--real 300 --dw 600'); ap.add_argument('--realmin', type=int, default=10070); ap.add_argument('--alt', nargs='*', default=['--swaps "c3 d5" --ends "c3 d3 d4"', '--swaps "c3 d3 d4 d5" --xrep "c3 d3 d4 d5" --xcap 2 --ends "c3 d3 d4"']); ap.add_argument('--also', nargs='*', default=[]); ap.add_argument('--need', type=float, default=1300); ap.add_argument('--lenr', type=int, nargs=2, default=[5, 11]); ap.add_argument('--tnoise', type=float, default=25); ap.add_argument('--gensec', type=int, default=100); ap.add_argument('--sides', default=''); ap.add_argument('--loose', type=int, default=0); ap.add_argument('--maxd', type=int, default=3, help='smallest distance between parents'); ap.add_argument('--minpar', type=float, default=9850); ap.add_argument('--looked', action='store_true', help='the good boards of --resume had their second look already'); ap.add_argument('--steps', type=int, default=3, help='window steps per round; the parents of later steps are chosen by the model alone')
a = ap.parse_args(); os.makedirs(a.out, exist_ok=True); TYPE = shlex.split(open(a.type[5:]).read()) + ['--exactn']; TQ = ' '.join(x if x.startswith('--') else f'"{x}"' for x in TYPE); t0 = time.time(); dev = 'cuda'; rng = np.random.default_rng(int(t0))
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')])
ROWS = [[9, 8, 10, 12, 11, 8, 10, 17], [7, 9, 11, 9, 10, 12, 14, 12], [4, 7, 5, 8, 8, 6, 13, 10], [4, 10, 7, 9, 6, 8, 7, 9], [2, 6, 4, 2, 5, 9, 8, 11], [0, 3, 1, 4, 2, 7, 10, 7], [1, 2, 0, 1, 2, 5, 7, 6], [0, 2, 4, 3, 5, 6, 2, 4]]
chi = np.array([(i % 8 + i // 8) & 1 for i in range(64)], np.uint8); N64 = np.arange(64, dtype=np.uint64)


def log(s): s = f'{time.strftime("%H:%M:%S")} {s}'; print(s, flush=True); open(f'{a.out}/log.txt', 'a').write(s + '\n')


def bits(v): return ((v[:, None] >> N64) & np.uint64(1)).astype(np.uint8)


def derived(L): un = L['un'].astype(np.float32) - 1000; pot = L['scr'].astype(np.float32) - 1000 - un; return un, pot, un + 0.87 * pot + 96


def feats(L):
    un, pot, _ = derived(L); g = bits(L['g'])
    return np.concatenate([g * 2.0 - 1, (g ^ chi) * 2.0 - 1, bits(L['d0']) * 2.0 - 1, bits(L['d1']) * 2.0 - 1, np.eye(64, dtype=np.float32)[L['pos']] * 4, np.eye(3, dtype=np.float32)[L['mode']] * 2, (un[:, None] - 650) / 60, (pot[:, None] - 900) / 100, (L['m'].astype(np.float32)[:, None] - 50) / 4], 1).astype(np.float32)


def keys(L): return [(int(r['g']), int(r['d0']), int(r['d1']), int(r['pos']), int(r['mode'])) for r in L]


def rawof(files, src): r = np.concatenate([np.fromfile(f, np.uint8).reshape(-1, 128) for f in files]); return r[(r[:, 0] >= 20) & (r[:, 0] <= 62)][src]


DL = np.zeros(0, DT); DR = np.zeros((0, 128), np.uint8); DY = np.zeros(0); KEY = {}  # all scored boards: features, paths, values


def add(L, R, Y):
    global DL, DR, DY
    new = []; val = []; n0 = len(DY)  # one position can come twice in one batch (different paths)
    for i, k in enumerate(keys(L)):
        j = KEY.get(k)
        if j is None: KEY[k] = n0 + len(new); new.append(i); val.append(float(Y[i]))
        elif j < n0: DY[j] = max(DY[j], Y[i])
        else: val[j - n0] = max(val[j - n0], float(Y[i]))
    if new: DL = np.concatenate([DL, L[new]]); DR = np.concatenate([DR, R[new]]); DY = np.concatenate([DY, np.array(val)])


SPLA = ''
XSQ = sorted(ord(q[0]) - 97 + 8 * (int(q[1]) - 1) for q in TYPE[TYPE.index('--ord') + 1].split()); OTM = np.uint64(0)
for q in range(63):
    if q not in XSQ: OTM |= np.uint64(1) << np.uint64(q)
def splitof(L): H0 = np.array([v for r in reversed(ROWS) for v in r]); G = bits(L['g']); G ^= G[:, 63:64]; SQ = [q for q in range(63) if H0[q] >= 5 and not (q % 8 <= 3 or q in (60, 52, 61, 53))]; k = np.zeros(len(L), int); [k.__iadd__((G[:, [q for q in SQ if H0[q] == l]].mean(1) > 0.5).astype(int) << l) for l in range(5, 15)]; return k
WANT = sum(1 << int(l) for l in a.sides.split()) if a.sides else 0
def right(L): return np.ones(len(L), bool) if not a.sides else np.bitwise_count((splitof(L) ^ WANT).astype(np.uint64)) <= a.loose
def visits(R):
    v = np.zeros((len(R), 64), np.uint8); v[:, 0] = 1
    for k in range(62): ok = R[:, 0] > k; np.add.at(v, (np.where(ok)[0], R[ok, 2 + 2 * k]), 1)
    return np.minimum(v, 3)


def scanc(cl, L, R, W, name, P=16, X=''):  # clusters of boards: best value and best board of each
    sh = f'{a.out}/{name}.sh'; Y = np.zeros(len(cl)); B = np.array([c[0] for c in cl])
    with open(sh, 'w') as f:
        for p in range(P):
            mine = list(range(p, len(cl), P)); open(f'{a.out}/{name}_{p}.txt', 'w').close()
            if not mine: continue
            idx = np.concatenate([cl[i] for i in mine]); np.concatenate([np.full(len(cl[i]), i, np.int32) for i in mine]).tofile(f'{a.out}/{name}_{p}.ids'); R[idx].tofile(f'{a.out}/{name}_{p}.bin')
            f.write(f'build/merge --boards {a.out}/{name}_{p}.bin --clusters {a.out}/{name}_{p}.ids --pattern -1 --W {W} --rho 0 --half 23 --jmax 27 --scan 0 1000000 --threads 1 --quiet {TQ} {X} {a.real} --realout {a.out}/pool_real{p}.txt --realmin {a.realmin} --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', sh], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for p in range(P):
        mine = list(range(p, len(cl), P))
        if not mine: continue
        idx = np.concatenate([cl[i] for i in mine])
        for l in open(f'{a.out}/{name}_{p}.txt'):
            r = l.replace('|', ' ').split(); k = mine[int(r[0])]; v = int(r[6])
            if v > Y[k]: Y[k] = v; B[k] = idx[int(r[1])]
    return Y, B


def scan(R, W, name, P=16, X=''):  # X: more arguments (later ones win)
    sh = f'{a.out}/{name}.sh'; Y = np.zeros(len(R)); D = {}
    with open(sh, 'w') as f:
        for p in range(P):
            R[p::P].tofile(f'{a.out}/{name}_{p}.bin'); open(f'{a.out}/{name}_{p}.txt', 'w').close()
            f.write(f'build/merge --boards {a.out}/{name}_{p}.bin --pattern -1 --W {W} --rho 0 --half 23 --jmax 26 --scan 0 1000000 --threads 1 --quiet {TQ} {X} {a.real} --realout {a.out}/pool_real{p}.txt --realmin {a.realmin} --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', sh], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for p in range(P):
        for l in open(f'{a.out}/{name}_{p}.txt'): r = l.replace('|', ' ').split(); D[p + P * int(r[1])] = int(r[6])  # by position: keys change with the swap settings
    return D


ALSO = []
for d in a.also: z_ = np.load(d); s_ = np.arange(len(z_['Y'])) if len(z_['Y']) < 6000 else np.random.default_rng(0).choice(len(z_['Y']), 6000, replace=False); ALSO.append((z_['L'][s_], z_['Y'][s_]))


NETS = []


def model(X, fit=True):  # predictions for boards X from an ensemble trained on everything scored so far
    X = torch.from_numpy(X); ev = lambda net: torch.cat([net(x.to(dev)) for x in X.split(65536)]); P = []; S = []
    if fit:
        NETS.clear(); ML = np.concatenate([DL] + [q[0] for q in ALSO]); y = np.concatenate([DY] + [q[1] for q in ALSO]); n = len(y); un = ML['un'].astype(np.float32) - 1000; ok = y > 0; xt = torch.from_numpy(feats(ML)).to(dev); t = torch.from_numpy(np.where(ok, (y - un - 700) / 130, 0)).float().to(dev); s = torch.from_numpy(ok.astype(np.float32)).to(dev); w0 = torch.from_numpy(np.where(y > 1300, 2.0, 1.0)).float().to(dev)
        for k in range(6):
            net = nn.Sequential(nn.Linear(xt.shape[1], 384), nn.ReLU(), nn.Dropout(0.3), nn.Linear(384, 128), nn.ReLU(), nn.Dropout(0.2), nn.Linear(128, 2)).to(dev); o = torch.optim.AdamW(net.parameters(), lr=1.5e-3, weight_decay=0.05); w = torch.from_numpy(rng.exponential(1.0, n).astype(np.float32)).to(dev) * w0
            for ep in range(26):
                if ep == 18: o.param_groups[0]['lr'] = 4e-4
                for q in torch.randperm(n, device=dev).split(192): p = net(xt[q]); l = (w[q] * (s[q] * nn.functional.smooth_l1_loss(p[:, 0], t[q], reduction='none') + 0.5 * nn.functional.binary_cross_entropy_with_logits(p[:, 1], s[q], reduction='none'))).mean(); o.zero_grad(); l.backward(); o.step()
            net.eval(); NETS.append(net)
    with torch.no_grad():
        for net in NETS: p = ev(net); P.append(p[:, 0] * 130 + 700); S.append(torch.sigmoid(p[:, 1]))
    P = torch.stack(P).cpu().numpy(); return P.mean(0), P.std(0), torch.stack(S).mean(0).cpu().numpy()


def diverse(L, order, n, D, V=None):
    out = []; V = np.zeros((0, 3), np.uint64) if V is None else V
    for i in order:
        v = np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64)
        if len(V) and np.bitwise_count(V ^ v).sum(1).min() < D: continue
        out.append(int(i)); V = np.vstack([V, v])
        if len(out) >= n: break
    return np.array(out, int)


for d in a.resume: z = np.load(d); k_ = right(z['L']); add(z['L'][k_], z['R'][k_], z['Y'][k_])
again = set(np.where(DY >= a.midthr - 8566)[0].tolist()) if a.looked else set(); uses = collections.Counter(); rd = 0; best = DY.max() + 8566; log(f'{len(DY)} scored boards, best {best:.0f}, {(DY >= a.midthr - 8566).sum()} at {a.midthr:.0f} or more')
while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.out}/STOP'):
    rd += 1; tr = time.time(); mp = [a.minpar, best - 80, best - 20][rd % 3]; pr = DY + rng.normal(0, a.tnoise, len(DY)) - 12 * np.array([uses[i] for i in range(len(DY))]); o = np.argsort(-np.where(DY >= mp - 8566, pr, -1e9))[:3000]; o = o[DY[o] >= mp - 8566]; par = diverse(DL, o, a.parents, a.maxd if rd % 3 != 2 else 1)
    for i in par: uses[int(i)] += 1
    ln = int(rng.integers(a.lenr[0], a.lenr[1] + 1)); PR = DR[par]; AL, AR = [], []; nb = n0 = 0; fresh = True
    for st in range(a.steps):
        PR.tofile(f'{a.out}/par.bin'); subprocess.run(['timeout', str(a.gensec), 'bash', 'scripts/in_slice.sh', 'build/gwin', f'{a.out}/par.bin', f'{a.out}/b_0.bin', '--len', str(ln if st == 0 else int(rng.integers(4, 9))), '--cap', str(int(rng.choice([4000, 12000, 30000]) if st == 0 else 4000)), '--tail', str(int(rng.integers(6, 13)) if st == 0 else 6), '--cross', '1', '--dance', TYPE[TYPE.index('--ord') + 1], '--threads', str(a.procs), '--dt', str(int(rng.choice([40, 80, 140]))), '--seed', str(int(rng.integers(1 << 30)))], capture_output=True)
        x = np.fromfile(f'{a.out}/b_0.bin', np.uint8); x[:len(x) // 128 * 128].tofile(f'{a.out}/b_0.bin'); nb += len(x) // 128; subprocess.run(['bash', 'scripts/in_slice.sh', 'build/merge', '--boards', f'{a.out}/b_0.bin', '--srho', '1.0', *TYPE, '--export', f'{a.out}/lib.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(f'{a.out}/lib.bin', DT); n0 += len(L); un, _, need = derived(L); k_ = (need >= a.need) & right(L); L = L[k_]
        if len(L) < 10: break
        AL.append(L); AR.append(rawof([f'{a.out}/b_0.bin'], L['src']))
        if st + 1 < a.steps:  # the next parents: what the model likes best among everything seen in this round
            ZL, ZR = np.concatenate(AL), np.concatenate(AR); P, SD, S = model(feats(ZL), fresh); fresh = False; un, _, _ = derived(ZL); q = un + P + 0.5 * SD + 40 * np.log(S + 1e-3) + rng.normal(0, 25, len(ZL)); q -= 1e9 * np.array([k in KEY for k in keys(ZL)]); pk = diverse(ZL, np.argsort(-q)[:6000], a.parents, 4); PR = ZR[pk]
    if not AL: log(f'round {rd}: too few boards'); continue
    L, R_ = np.concatenate(AL), np.concatenate(AR); _, u_ = np.unique(np.stack([L['g'], L['d0'], L['d1'], L['pos'].astype(np.uint64) * 8 + L['mode']], 1), axis=0, return_index=True); L, R_ = L[u_], R_[u_]; tg = time.time() - tr
    old = np.array([k in KEY for k in keys(L)]); P, SD, S = model(feats(L), fresh); un, pot, need = derived(L); acq = un + P + 1.0 * SD + 0.1 * (need - 1550) + 50 * np.log(S + 1e-3) - 1e9 * old
    keep = np.argsort(-acq)[:60000]; keep = keep[~old[keep]]
    if len(keep) < 10: log(f'round {rd}: only {len(keep)} new boards'); continue
    Lk = L[keep]; Rk = R_[keep]; V = visits(Rk); sg = (V[:, XSQ].astype(np.uint64) * (np.uint64(4) ** np.arange(len(XSQ), dtype=np.uint64))).sum(1); _, inv = np.unique(np.stack([Lk['g'], Lk['dead'], sg], 1), axis=0, return_inverse=True); inv = inv.ravel(); groups = {}
    for i, c in enumerate(inv): groups.setdefault(int(c), []).append(i)  # in the order of acq
    cl = [];  used = np.zeros((0, 3), np.uint64)
    for c, v in groups.items():  # one board per position in a cluster unless it is better somewhere
        v = v[:4 * a.size]; k_ = []; K = np.zeros((0, 65), np.int32)
        for i in v:
            r = np.concatenate([V[i], [int(Lk['pos'][i]) * 1024 + int(Lk['mode'][i])]]).astype(np.int32); m = K[:, 64] == r[64]
            if m.any() and (K[m][:, :64] <= r[:64]).all(1).any(): continue
            K = np.vstack([K, r]); k_.append(i)
            if len(k_) >= a.size: break
        cl.append(np.array(k_))
        if len(cl) >= 3 * a.n: break
    pickc = cl[:int(0.85 * a.n)]; rest = cl[len(pickc):]; pickc += [rest[i] for i in rng.choice(len(rest), min(len(rest), a.n - len(pickc)), replace=False)] if rest else []
    Yc, Bc = scanc(pickc, Lk, Rk, a.W, 'batch', a.procs); add(Lk[Bc], Rk[Bc], Yc); ok = Yc > 0; pr = (un + P)[keep][Bc]; c = np.corrcoef(pr[ok], Yc[ok])[0, 1] if ok.sum() > 5 else 0
    m = Yc.max() + 8566 if Yc.max() > 0 else 0; pv = DY[par] + 8566
    log(f'round {rd}: {len(par)} parents ({pv.min():.0f}-{pv.max():.0f}), {a.steps} steps from windows of {ln}: {nb} boards, {n0} usable, {int((~old).sum())} new in {len(groups)} clusters ({tg:.0f}s) | scored {len(pickc)} clusters with {sum(len(c) for c in pickc)} boards: {ok.mean():.0%} solved, mean {Yc[ok].mean() + 8566 if ok.any() else 0:.0f}, best {m:.0f} (corr {c:.2f}), {(Yc >= a.midthr - 8566).sum()} at {a.midthr:.0f}+ | {time.time() - tr:.0f}s')
    q = [int(i) for i in np.argsort(-DY) if DY[i] >= a.midthr - 8566 and int(i) not in again][:400]
    if q:
        mid = diverse(DL, q, a.nmid, 3); b0 = DY[mid].copy(); best3 = np.zeros(len(mid))
        for x in a.alt: D = scan(DR[mid], a.mid, 'mid', a.procs, x); best3 = np.maximum(best3, [D.get(k, 0) for k in range(len(mid))])
        DY[mid] = np.maximum(DY[mid], best3); again.update(int(i) for i in mid); log(f'  second look at {len(mid)}: mean {b0.mean() + 8566:.0f} -> {DY[mid].mean() + 8566:.0f}, best {best3.max() + 8566:.0f}')
    rec = subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1]
    if DY.max() + 8566 > best or 'NEW' in rec: best = max(best, DY.max() + 8566); log(f'  *** best {best:.0f} | {rec}')
    np.savez(f'{a.out}/data.npz', L=DL, R=DR, Y=DY)
open(f'{a.out}/STOP', 'w').close(); log('done')
