#!/usr/bin/env python3
"""Breeding of gathered boards (2026-12-25). Parents are the gathered boards with the best merge values so far; beams restarted from random
points of their paths (build/vbeam --boards) grow new boards; an ensemble of small networks trained on all scores picks the promising ones;
the meet-in-the-middle merge search (build/mitm4 --scan) scores them. Boards above --thr get a wide search, their merges are finished by
build/vbeam --each, and records are checked exactly and saved by tools/vb_record.py.
usage: board_breed.py OUT_DIR HOURS --init LIB.bin FILES.txt SCORES.txt [--n 640] [--gen 50] [--thr 1500]      stop: touch OUT_DIR/STOP"""
import argparse, glob, os, re, subprocess, time
import numpy as np, torch, torch.nn as nn
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('hours', type=float); ap.add_argument('--init', nargs=3, action='append', default=[]); ap.add_argument('--n', type=int, default=640); ap.add_argument('--gen', type=float, default=50); ap.add_argument('--thr', type=int, default=1500)
ap.add_argument('--W', type=int, default=200000); ap.add_argument('--mid', type=int, default=2500000); ap.add_argument('--wide', type=int, default=8000000); ap.add_argument('--need', type=float, default=1500); ap.add_argument('--parents', type=int, default=240); ap.add_argument('--resume', nargs='*', default=[]); ap.add_argument('--climbs', nargs='*', default=[]); ap.add_argument('--cut', type=int, nargs=2, default=[25, 47]); ap.add_argument('--net', default=''); ap.add_argument('--room', type=float, default=0.35)
a = ap.parse_args(); os.makedirs(a.out, exist_ok=True); t0 = time.time(); dev = 'cuda'; rng = np.random.default_rng(int(t0)); best = [0]
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')])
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
    new = []
    for i, k in enumerate(keys(L)):
        if k in KEY: DY[KEY[k]] = max(DY[KEY[k]], Y[i])
        else: KEY[k] = len(DY) + len(new); new.append(i)
    if new: DL = np.concatenate([DL, L[new]]); DR = np.concatenate([DR, R[new]]); DY = np.concatenate([DY, np.asarray(Y, float)[new]])


def scan(R, W, name, P=16):
    sh = f'{a.out}/{name}.sh'; Y = np.zeros(len(R)); D = {}
    with open(sh, 'w') as f:
        for p in range(P):
            R[p::P].tofile(f'{a.out}/{name}_{p}.bin'); open(f'{a.out}/{name}_{p}.txt', 'w').close()
            f.write(f'build/mitm4 --boards {a.out}/{name}_{p}.bin --pattern -1 --W {W} --rho 0 --half 23 --jmax 26 --scan 0 1000000 --threads 1 --quiet --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', sh], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for p in range(P):
        for l in open(f'{a.out}/{name}_{p}.txt'): r = l.replace('|', ' ').split(); D[(int(r[26], 16), int(r[27], 16), int(r[28], 16), int(r[8]), int(r[9]))] = int(r[6])
    return D


def model(X):  # predictions for boards X from an ensemble trained on everything scored so far
    n = len(DY); y = DY; un = DL['un'].astype(np.float32) - 1000; ok = y > 0; xt = torch.from_numpy(feats(DL)).to(dev); t = torch.from_numpy(np.where(ok, (y - un - 700) / 130, 0)).float().to(dev); s = torch.from_numpy(ok.astype(np.float32)).to(dev); X = torch.from_numpy(X).to(dev); P = []; S = []; w0 = torch.from_numpy(np.where(y > 1300, 2.0, 1.0)).float().to(dev)
    for k in range(6):
        net = nn.Sequential(nn.Linear(xt.shape[1], 384), nn.ReLU(), nn.Dropout(0.3), nn.Linear(384, 128), nn.ReLU(), nn.Dropout(0.2), nn.Linear(128, 2)).to(dev); o = torch.optim.AdamW(net.parameters(), lr=1.5e-3, weight_decay=0.05); w = torch.from_numpy(rng.exponential(1.0, n).astype(np.float32)).to(dev) * w0
        for ep in range(26):
            if ep == 18: o.param_groups[0]['lr'] = 4e-4
            for q in torch.randperm(n, device=dev).split(192):
                p = net(xt[q]); l = (w[q] * (s[q] * nn.functional.smooth_l1_loss(p[:, 0], t[q], reduction='none') + 0.5 * nn.functional.binary_cross_entropy_with_logits(p[:, 1], s[q], reduction='none'))).mean(); o.zero_grad(); l.backward(); o.step()
        net.eval()
        with torch.no_grad(): p = torch.cat([net(x) for x in X.split(65536)]); P.append(p[:, 0] * 130 + 700); S.append(torch.sigmoid(p[:, 1]))
    P = torch.stack(P).cpu().numpy(); return P.mean(0), P.std(0), torch.stack(S).mean(0).cpu().numpy()


def diverse(L, order, n, D, V=None):
    out = []; V = np.zeros((0, 3), np.uint64) if V is None else V
    for i in order:
        v = np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64)
        if len(V) and np.bitwise_count(V ^ v).sum(1).min() < D: continue
        out.append(int(i)); V = np.vstack([V, v])
        if len(out) >= n: break
    return np.array(out, int)


wide = set(); again = set()
def deep(i):
    f = f'{a.out}/w{i}'; DR[i:i + 1].tofile(f + '.bin'); m = int(DL['m'][i])
    r = subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm4', '--boards', f + '.bin', '--W', str(a.wide), '--rho', '0', '--m0', str(m + 23), '--jmax', '27', '--keep', '6000', '--out', f + '_m.txt', '--quiet'], capture_output=True, text=True).stdout
    v = re.search(r'merges by value: (\d+)', r); v = int(v.group(1)) if v else 0; b = 0
    if v: subprocess.run(['bash', 'runs/mitm1/each.sh', f + '_m.txt', f'{a.out}/pool_w{i}', '960', '20', '300', '1'], capture_output=True, text=True); b = max([int(x.split()[2]) for x in open(f'{a.out}/pool_w{i}/totals.txt')] or [0])
    DY[i] = max(DY[i], v); best[0] = max(best[0], b); wide.add(i)
    if b > 9900: os.system(f'cat {a.out}/pool_w{i}/all.txt > {a.out}/pool_{i}.txt')
    log(f'  board {i}: T {DL["T"][i]} at move {m}, start value {int(DL["un"][i]) - 1000}, merge value {v}, best tour {b}')


def prefix(r, k):  # first k moves as "(minutes, square)" text
    alt = [int(v) for row in reversed(ROWS) for v in row]; pos = 0; o = []
    for j in range(k):
        d, q = int(np.int8(r[1 + 2 * j])), int(r[2 + 2 * j]); h = alt[pos]; g = [i for i in range(64) if alt[i] == h and i != 63 - pos]
        if d:
            rise = alt[63 - pos] != h
            for i in g: alt[i] -= d
            if rise: alt[63 - pos] += d
        o.append(f'({d * len(g)}, {"abcdefgh"[q % 8]}{q // 8 + 1})'); pos = q
    return ', '.join(o)


ROWS = [[9, 8, 10, 12, 11, 8, 10, 17], [7, 9, 11, 9, 10, 12, 14, 12], [4, 7, 5, 8, 8, 6, 13, 10], [4, 10, 7, 9, 6, 8, 7, 9], [2, 6, 4, 2, 5, 9, 8, 11], [0, 3, 1, 4, 2, 7, 10, 7], [1, 2, 0, 1, 2, 5, 7, 6], [0, 2, 4, 3, 5, 6, 2, 4]]
for lib, files, sc in a.init:
    L = np.fromfile(lib, DT); Y = {}
    for l in open(sc): i, v, w = l.split(); Y[int(i)] = max(Y.get(int(i), 0), float(v))
    idx = np.array(sorted(Y)); add(L[idx], rawof([f.strip() for f in open(files) if f.strip()], L['src'][idx]), [Y[i] for i in idx])
for d in a.resume: z = np.load(d); add(z['L'].view(DT) if z['L'].dtype != DT else z['L'], z['R'], z['Y'])
log(f'{len(DY)} scored boards, best value {DY.max():.0f}'); rd = 0
while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.out}/STOP'):
    rd += 1; G = f'{a.out}/gen{rd % 2}'; os.makedirs(G, exist_ok=True)
    nd0 = derived(DL)[2]; pr = DY + a.room * (nd0 - DY) - 150 * (nd0 < a.need) + rng.normal(0, 30, len(DY)); par = diverse(DL, np.argsort(-np.where(DY > 0, pr, -1e9))[:4000], a.parents, 3); pre = set()
    for i in par:
        for k in rng.integers(a.cut[0], max(a.cut[0] + 1, min(a.cut[1], int(DL['m'][i]) - 1)), 4): pre.add((int(k), prefix(DR[i], int(k))))
    with open(f'{G}/climbs.txt', 'w') as f:
        for k, s in sorted(pre): f.write(f'0 {k}\n{s}\n')
        for c in a.climbs: f.write(open(c).read())
    net = a.net or subprocess.run('ls -dt runs/fam/r*_f8-25/net.bin runs/vb36/net.bin | head -1', shell=True, capture_output=True, text=True).stdout.strip()
    open(f'{G}/ctl.txt', 'w').write(f'pc 1\npo 0\np0 0\npm 0\nons 16\ncskew 1\ncl0 20\ncl1 60\nbeta 0\nbetaw 1.2\njit 1\nhz 58\nhzp 1\nnoise 25\nmulti 0\n')
    with open(f'{G}/run.sh', 'w') as f:
        for i in range(16): open(f'{G}/b_{i}.bin', 'w').close(); f.write(f'build/vbeam --pool data/tours/rules_10011.txt --cpool {G}/climbs.txt --pc 1 --cl 20 60 --run {G} --net {net} --beta 0 --distc 30 --dmax 12 --W 120 --Wtot 6000 --hz 58 --threads 1 --nsmp 0 --time {a.gen} --id {i} --seed {int(rng.integers(1, 2**31))} --minT 7000 --noise 25 --boards {G}/b_{i}.bin > {G}/log_{i}.txt 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', f'{G}/run.sh'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); files = [f'{G}/b_{i}.bin' for i in range(16)]
    subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm4', '--boards', *files, '--srho', '1.0', '--export', f'{G}/lib.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(f'{G}/lib.bin', DT); n0 = len(L); need = derived(L)[2]; L = L[need >= a.need]
    if not len(L): log('no usable boards'); continue
    old = np.array([k in KEY for k in keys(L)]); P, SD, S = model(feats(L)); un, pot, need = derived(L); acq = un + P + 1.0 * SD + 0.1 * (need - 1550) + 50 * np.log(S + 1e-3) - 1e9 * old; pick = diverse(L, np.argsort(-acq)[:30000], a.n, 2); pick = pick[~old[pick]]
    R = rawof(files, L['src'][pick]); D = scan(R, a.W, 'batch'); y = np.array([D.get(k, 0) for k in keys(L[pick])], float); ok = y > 0; add(L[pick], R, y); c = np.corrcoef((un + P)[pick][ok], y[ok])[0, 1] if ok.sum() > 5 else 0
    log(f'round {rd}: {len(pre)} starts, {n0} boards, {len(L)} promising, {int((~old).sum())} new | scored {len(pick)}: {ok.mean():.0%} solved, mean {y[ok].mean() if ok.any() else 0:.0f}, best {y.max():.0f} (corr {c:.2f}) | all {len(DY)}, best value {DY.max():.0f}, best tour {best[0]}')
    nd = derived(DL)[2]; q = [i for i in np.argsort(-np.where((DY > 0) & (nd >= a.thr), DY + 0.4 * (nd - DY), -1e9))[:3000] if i not in again and DY[i] > 0 and nd[i] >= a.thr]; V = np.stack([np.array([DL['g'][i], DL['d0'][i], DL['d1'][i]], np.uint64) for i in again]) if again else None; mid = diverse(DL, q, 16, 5, V)
    if len(mid): b0 = DY[mid].copy(); D = scan(DR[mid], a.mid, 'mid'); add(DL[mid], DR[mid], [D.get(k, 0) for k in keys(DL[mid])]); again.update(int(i) for i in mid); log(f'  {len(mid)} boards again at {a.mid}: mean {b0.mean():.0f} -> {DY[mid].mean():.0f}, best {DY[mid].max():.0f}')
    top = [int(i) for i in np.argsort(-DY)[:60] if DY[i] >= a.thr and int(i) not in wide]; top = top[:3]
    for i in top: deep(i)
    if top: log('  ' + subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1])
    np.savez(f'{a.out}/data.npz', L=DL, R=DR, Y=DY)
log('done')
