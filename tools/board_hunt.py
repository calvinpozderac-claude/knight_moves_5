#!/usr/bin/env python3
"""Model-guided hunt for gathered boards with a good merge (2026-12-25). A library of gathered boards (build/vbeam --boards, exported by
build/mitm2 --export) is scored in batches by the meet-in-the-middle merge search (build/mitm2 --scan); an ensemble of small networks learns
the scores and picks the next batch. Boards scoring near the best get a wide search, their merges are finished by build/vbeam --each, and
tours above the record are checked exactly and saved (tools/vb_record.py).
usage: board_hunt.py OUT_DIR LIB.bin FILES.txt HOURS [--W 500000] [--batch 160] [--wide 6000000] [--thr 1484]      stop: touch OUT_DIR/STOP"""
import argparse, os, re, subprocess, sys, time
import numpy as np, torch, torch.nn as nn
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('lib'); ap.add_argument('files'); ap.add_argument('hours', type=float); ap.add_argument('--W', type=float, default=500000); ap.add_argument('--batch', type=int, default=160); ap.add_argument('--wide', type=float, default=6e6); ap.add_argument('--thr', type=int, default=1500); ap.add_argument('--mid', type=float, default=1500000); ap.add_argument('--scores', nargs='*', default=[]); ap.add_argument('--minun', type=int, default=-9999); ap.add_argument('--need', type=float, default=1540); ap.add_argument('--rand', type=float, default=0.1); ap.add_argument('--first', type=int, default=600)
a = ap.parse_args(); os.makedirs(a.out, exist_ok=True); t0 = time.time(); dev = 'cuda'; rng = np.random.default_rng(int(t0))
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')])
L = np.fromfile(a.lib, DT); raw = np.concatenate([np.fromfile(f.strip(), np.uint8).reshape(-1, 128) for f in open(a.files) if f.strip()]); raw = raw[(raw[:, 0] >= 20) & (raw[:, 0] <= 62)][L['src']]
N = len(L); un = L['un'].astype(np.float32) - 1000; pot = L['scr'].astype(np.float32) - 1000 - un; need = un + 0.87 * pot + 96; OK = (un >= a.minun) & (need >= a.need)


def log(s): s = f'{time.strftime("%H:%M:%S")} {s}'; print(s, flush=True); open(f'{a.out}/log.txt', 'a').write(s + '\n')


def bits(v): return ((v[:, None] >> np.arange(64, dtype=np.uint64)) & np.uint64(1)).astype(np.uint8)


chi = np.array([(i % 8 + i // 8) & 1 for i in range(64)], np.uint8); g = bits(L['g'])
X = np.concatenate([g * 2.0 - 1, (g ^ chi) * 2.0 - 1, bits(L['d0']) * 2.0 - 1, bits(L['d1']) * 2.0 - 1, np.eye(64, dtype=np.float32)[L['pos']] * 4, np.eye(3, dtype=np.float32)[L['mode']] * 2, (un[:, None] - 650) / 60, (pot[:, None] - 900) / 100, (L['m'].astype(np.float32)[:, None] - 50) / 4], 1).astype(np.float32); X = torch.from_numpy(X).to(dev)
key = {}; [key.setdefault((int(r['g']), int(r['d0']), int(r['d1']), int(r['pos']), int(r['mode'])), i) for i, r in enumerate(L)]
Y = np.full(N, -1.0)  # -1 not scored, 0 no merge found, else best value


def score(idx, W, name, P=16):  # P single-threaded searches side by side
    idx = np.asarray(idx); sh = f'{a.out}/{name}.sh'
    with open(sh, 'w') as f:
        for p in range(P):
            raw[idx[p::P]].tofile(f'{a.out}/{name}_{p}.bin'); open(f'{a.out}/{name}_{p}.txt', 'w').close()
            f.write(f'build/mitm4 --boards {a.out}/{name}_{p}.bin --pattern -1 --W {int(W)} --rho 0 --half 23 --jmax 26 --scan 0 1000000 --threads 1 --quiet --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', sh], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    n = 0; out = open(f'{a.out}/scores.txt', 'a')
    for p in range(P):
        for l in open(f'{a.out}/{name}_{p}.txt'):
            r = l.replace('|', ' ').split(); k = (int(r[26], 16), int(r[27], 16), int(r[28], 16), int(r[8]), int(r[9])); i = key.get(k)
            if i is not None: Y[i] = max(Y[i], int(r[6])); n += 1; out.write(f'{i} {r[6]} {int(W)}\n')
    out.close(); return n


def model(done):
    tr = np.array(done); y = Y[tr]; ok = y > 0; xt = X[tr]; t = torch.from_numpy(np.where(ok, (y - un[tr] - 700) / 130, 0)).float().to(dev); s = torch.from_numpy(ok.astype(np.float32)).to(dev); P = []; S = []
    for k in range(6):
        torch.manual_seed(k + int(time.time())); net = nn.Sequential(nn.Linear(X.shape[1], 256), nn.ReLU(), nn.Dropout(0.3), nn.Linear(256, 128), nn.ReLU(), nn.Dropout(0.2), nn.Linear(128, 2)).to(dev); o = torch.optim.AdamW(net.parameters(), lr=1.5e-3, weight_decay=0.05); w = torch.from_numpy(rng.exponential(1.0, len(tr)).astype(np.float32)).to(dev); E = 60 if len(tr) < 3000 else 30
        for ep in range(E):
            pm = torch.randperm(len(tr), device=dev)
            for q in pm.split(128):
                p = net(xt[q]); l = (w[q] * (s[q] * nn.functional.smooth_l1_loss(p[:, 0], t[q], reduction='none') + 0.5 * nn.functional.binary_cross_entropy_with_logits(p[:, 1], s[q], reduction='none'))).mean(); o.zero_grad(); l.backward(); o.step()
        net.eval()
        with torch.no_grad(): p = torch.cat([net(x) for x in X.split(65536)]); P.append(p[:, 0] * 130 + 700); S.append(torch.sigmoid(p[:, 1]))
    P = torch.stack(P).cpu().numpy() + un; S = torch.stack(S).mean(0).cpu().numpy(); return P.mean(0), P.std(0), S


def pick(sc, n, D=3):  # best scores first, boards that differ in at least D visit / group bits from the ones already taken
    out = []; sel = np.zeros((0, 3), np.uint64)
    for i in np.argsort(-np.where(OK, sc, -1e9))[:60000]:
        if Y[i] >= 0 or not OK[i]: continue
        v = np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64)
        if len(sel) and np.bitwise_count(sel ^ v).sum(1).min() < D: continue
        out.append(i); sel = np.vstack([sel, v])
        if len(out) >= n: break
    return np.array(out)


again = set()
def pick_scored(n, D=5):  # good boards to score again with more width: different from each other and from the ones already done
    out = []; sel = [np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64) for i in again]
    for i in np.argsort(-np.where((Y > 0) & OK, Y + 0.4 * (need - Y), -1e9))[:3000]:
        if int(i) in again or Y[i] < 900 or not OK[i]: continue
        v = np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64)
        if sel and np.bitwise_count(np.array(sel) ^ v).sum(1).min() < D: continue
        out.append(i); sel.append(v)
        if len(out) >= n: break
    return np.array(out, int)


wide = {}
def deep(i):  # wide search from one board, finish its merges
    f = f'{a.out}/w{i}'; raw[i:i + 1].tofile(f + '.bin'); m = int(L['m'][i])
    r = subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm4', '--boards', f + '.bin', '--W', str(int(a.wide)), '--rho', '0', '--m0', str(m + 23), '--jmax', '26', '--keep', '5000', '--out', f + '_m.txt', '--quiet'], capture_output=True, text=True).stdout
    v = re.search(r'merges by value: (\d+)', r); v = int(v.group(1)) if v else 0; b = 0
    if v: subprocess.run(['bash', 'runs/mitm1/each.sh', f + '_m.txt', f'{a.out}/pool_w{i}', '640', '20', '300', '1'], capture_output=True, text=True); T = [int(x.split()[2]) for x in open(f'{a.out}/pool_w{i}/totals.txt')]; b = max(T or [0])
    if v > Y[i]: Y[i] = v; open(f'{a.out}/scores.txt', 'a').write(f'{i} {v} {int(a.wide)}\n')
    if b > best[0]: best[0] = b
    if b > 9900: os.system(f'cat {a.out}/pool_w{i}/all.txt > {a.out}/pool_{i}.txt')
    wide[i] = (v, b); log(f'  board {i}: T {L["T"][i]} at move {m}, start value {un[i]:.0f}, merge value {v}, best tour {b}')


best = [0]
if os.path.exists(f'{a.out}/scores.txt'):
    for l in open(f'{a.out}/scores.txt'): i, v, w = l.split(); Y[int(i)] = max(Y[int(i)], float(v))
for fn in a.scores:
    for l in open(fn): i, v, w = l.split(); Y[int(i)] = max(Y[int(i)], float(v)); open(f'{a.out}/scores.txt', 'a').write(l)
log(f'{N} boards, {int((Y >= 0).sum())} already scored')
if (Y >= 0).sum() < a.first: score(pick(rng.random(N), a.first), a.W, 'first')
rd = 0
while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.out}/STOP'):
    rd += 1; done = np.where(Y >= 0)[0]; P, SD, S = model(done); acq = P + 0.7 * SD + 60 * np.log(S + 1e-3); nr = int(a.batch * a.rand); idx = np.concatenate([pick(acq, a.batch - nr), pick(rng.random(N), nr)]); n = score(idx, a.W, 'batch'); y = Y[idx[:a.batch - nr]]; yr = Y[idx[a.batch - nr:]]; ok = y > 0
    c = np.corrcoef(P[idx[:a.batch - nr]][ok], y[ok])[0, 1] if ok.sum() > 5 else 0
    log(f'round {rd}: {int((Y >= 0).sum())} scored | picked: {ok.mean():.0%} solved, mean {y[ok].mean() if ok.any() else 0:.0f}, best {y.max():.0f} (corr {c:.2f}) | random: {(yr > 0).mean():.0%} solved, best {yr.max():.0f} | best score {Y.max():.0f}, best tour {best[0]}')
    mid = pick_scored(16)
    if len(mid): b0 = Y[mid].copy(); score(mid, a.mid, 'mid'); log(f'  {len(mid)} boards again at {a.mid:.0f}: mean {b0.mean():.0f} -> {Y[mid].mean():.0f}, best {Y[mid].max():.0f}'); again.update(int(i) for i in mid)
    top = [int(i) for i in np.argsort(-Y)[:40] if Y[i] >= a.thr and int(i) not in wide][:4]
    for i in top: deep(i)
    if top:
        r = subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1]; log('  ' + r)
log('done')
