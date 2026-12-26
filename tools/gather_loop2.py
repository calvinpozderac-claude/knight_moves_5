#!/usr/bin/env python3
"""Learning loop for the gathering phase, version 2 (2026-12-25): scores clusters of boards instead of single boards and can hold the generator to one
height split (--sides "8 9 11 13": heights that end in the group without h8). Beams (build/vbeam_g --leafg) grow gathered boards from the climbs and from random points of
the best paths so far; the exact merge search (build/mitm15 --scan) scores the boards a small ensemble finds promising; the scores are training
labels for the value network that steers the beams (tools/vtrain2.py --lab), so the gathering learns what the merge can really use.
Boards above --thr get a wide search and finished tours, records are checked exactly and saved (tools/vb_record.py).
usage: gather_loop.py OUT_DIR HOURS --from_net RUN --resume DATA.npz .. [--n 480] [--need 1500] [--thr 1500]      stop: touch OUT_DIR/STOP"""
import argparse, collections, glob, os, re, subprocess, time
import numpy as np, torch, torch.nn as nn
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('hours', type=float); ap.add_argument('--from_net', required=True, help='run with net.pt net.bin teacher.pt'); ap.add_argument('--workers', type=int, default=10); ap.add_argument('--procs', type=int, default=10); ap.add_argument('--cycle', type=float, default=110); ap.add_argument('--base', type=float, default=8520); ap.add_argument('--lab', type=float, default=0.3); ap.add_argument('--seedfrom', nargs='*', default=[]); ap.add_argument('--nseed', type=int, default=2500); ap.add_argument('--fnet', default='runs/vbD2/net.bin'); ap.add_argument('--alt', nargs='*', default=[], help='further swap settings for the wider second look'); ap.add_argument('--nmid', type=int, default=0); ap.add_argument('--midthr', type=float, default=0, help='bound a board needs for the second look (default: --thr + 30)'); ap.add_argument('--real', default='', help='finish merges in every scan, e.g. "--real 300 --dw 600": boards are scored by real totals (minus 8,566)'); ap.add_argument('--realmin', type=int, default=10080); ap.add_argument('--type', default='S', help='dance set: S standard, D with c3 d3 instead of e6 f6'); ap.add_argument('--optim', type=float, default=0.35, help='share of the room under the bound added to the labels'); ap.add_argument('--bred', type=float, default=0.5); ap.add_argument('--init', nargs=3, action='append', default=[]); ap.add_argument('--n', type=int, default=640); ap.add_argument('--gen', type=float, default=50); ap.add_argument('--thr', type=int, default=1500)
ap.add_argument('--W', type=int, default=200000); ap.add_argument('--mid', type=int, default=2500000); ap.add_argument('--wide', type=int, default=8000000); ap.add_argument('--need', type=float, default=1500); ap.add_argument('--parents', type=int, default=240); ap.add_argument('--resume', nargs='*', default=[]); ap.add_argument('--climbs', nargs='*', default=[]); ap.add_argument('--cut', type=int, nargs=2, default=[25, 47]); ap.add_argument('--net', default=''); ap.add_argument('--room', type=float, default=0.35); ap.add_argument('--also', nargs='*', default=[], help='scored boards of other splits, only for the model that picks boards'); ap.add_argument('--sides', default='', help='height split the boards must have'); ap.add_argument('--spen', type=float, nargs=2, default=[80, 400]); ap.add_argument('--size', type=int, default=32); ap.add_argument('--loose', type=int, default=0, help='also accept splits that differ in this many heights'); ap.add_argument('--climbfile', default='', help='climbs to start from instead of the known ones')
a = ap.parse_args(); os.makedirs(a.out, exist_ok=True); TYPE = {'S': [], 'D': ['--ord', 'd3 c3 b3 b2 a2 a3 a4 b4 c4 d4 d5 c5 b5 a5 a6 b6 c6 d6 d7 c7 b7 a7 a8 b8 c8 d8 e8 e7 f7 f8', '--ordk', 'd3:1 c3:2 b3:3 b2:4 d4:3 c4:3 a2:5 a3:6', '--ends', 'd3 c3 d4', '--yr', 'e6 f6 e5 e4 f5 e3'],
    'B': ['--ord', 'c3 b3 b2 a2 a3 a4 b4 c4 d4 d5 c5 b5 a5 a6 b6 c6 d6 e6 e7 d7 c7 b7 a7 a8 b8 c8 d8 e8 f8 f7', '--ordk', 'c3:1 b3:2 c4:2 b2:3 d4:3 a2:4 a3:5', '--ends', 'c3 c4 d4', '--yr', 'f6 e5 e4 f5 f4 d3']}.get(a.type) if a.type.startswith('file:') is False and not a.type.isdigit() else __import__('shlex').split(open(a.type[5:]).read()) + ['--exactn'] if a.type.startswith('file:') else __import__('shlex').split(__import__('json').load(open('runs/synth/sets.json'))[a.type]); TQ = ' '.join(x if x.startswith('--') else f'"{x}"' for x in TYPE); t0 = time.time(); dev = 'cuda'; rng = np.random.default_rng(int(t0)); best = [0]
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


SPLA = f"--split 1 --sides '{a.sides}' --spen {a.spen[0]} {a.spen[1]}" if a.sides else ''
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
            f.write(f'build/mitm15 --boards {a.out}/{name}_{p}.bin --clusters {a.out}/{name}_{p}.ids --pattern -1 --W {W} --rho 0 --half 23 --jmax 27 --scan 0 1000000 --threads 1 --quiet {TQ} {X} {a.real} --realout {a.out}/pool_real{p}.txt --realmin {a.realmin} --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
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
            f.write(f'build/mitm15 --boards {a.out}/{name}_{p}.bin --pattern -1 --W {W} --rho 0 --half 23 --jmax 26 --scan 0 1000000 --threads 1 --quiet {TQ} {X} {a.real} --realout {a.out}/pool_real{p}.txt --realmin {a.realmin} --scanout {a.out}/{name}_{p}.txt > /dev/null 2>&1 &\n')
        f.write('wait\n')
    subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', sh], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for p in range(P):
        for l in open(f'{a.out}/{name}_{p}.txt'): r = l.replace('|', ' ').split(); D[p + P * int(r[1])] = int(r[6])  # by position: keys change with the swap settings
    return D


ALSO = []
for d in a.also: z_ = np.load(d); s_ = np.arange(len(z_['Y'])) if len(z_['Y']) < 6000 else np.random.default_rng(0).choice(len(z_['Y']), 6000, replace=False); ALSO.append((z_['L'][s_], z_['Y'][s_]))


def model(X):  # predictions for boards X from an ensemble trained on everything scored so far
    ML = np.concatenate([DL] + [q[0] for q in ALSO]); y = np.concatenate([DY] + [q[1] for q in ALSO]); n = len(y); un = ML['un'].astype(np.float32) - 1000; ok = y > 0; xt = torch.from_numpy(feats(ML)).to(dev); t = torch.from_numpy(np.where(ok, (y - un - 700) / 130, 0)).float().to(dev); s = torch.from_numpy(ok.astype(np.float32)).to(dev); X = torch.from_numpy(X).to(dev); P = []; S = []; w0 = torch.from_numpy(np.where(y > 1300, 2.0, 1.0)).float().to(dev)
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
    v = b = 0
    for n, x in enumerate(a.alt or ['']):
      f = f'{a.out}/w{i}' + ('_' + str(n) if n else ''); DR[i:i + 1].tofile(f + '.bin')
      r = subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm15', '--boards', f + '.bin', '--W', str(a.wide), '--rho', '0', '--m0', str(m + 23), '--jmax', '27', '--keep', '6000', '--out', f + '_m.txt', '--quiet', *TYPE, *__import__('shlex').split(x)], capture_output=True, text=True).stdout
      v1 = re.search(r'merges by value: (\d+)', r); v1 = int(v1.group(1)) if v1 else 0; v = max(v, v1)
      if v1 >= a.thr - 60: subprocess.run(['bash', 'runs/wideg/each2.sh', f + '_m.txt', f'{a.out}/pool_w{i}', '960', '20', '300', '1'], capture_output=True, text=True, env={**os.environ, 'NETF': a.fnet}); b1 = max([int(y.split()[2]) for y in open(f'{a.out}/pool_w{i}/totals.txt')] or [0]); os.system(f'cat {a.out}/pool_w{i}/all.txt >> {a.out}/pool_{i}.txt') if b1 > 9900 else None; b = max(b, b1)
    DY[i] = max(DY[i], v); best[0] = max(best[0], b); wide.add(i)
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



for d in a.resume: z = np.load(d); k_ = right(z['L']); add(z['L'][k_], z['R'][k_], z['Y'][k_])
for d in a.seedfrom:  # boards known from another dance set: score a varied choice of them under this one
    z = np.load(d); R0 = z['R']; Y0 = z['Y']; R0.tofile(f'{a.out}/seed.bin'); subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm15', '--boards', f'{a.out}/seed.bin', '--srho', '1.0', *TYPE, '--export', f'{a.out}/seed_lib.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(f'{a.out}/seed_lib.bin', DT); R1 = R0[(R0[:, 0] >= 20) & (R0[:, 0] <= 62)][L['src']]; nd = derived(L)[2]
    o = np.argsort(-(nd + rng.normal(0, 60, len(L)))); o = o[nd[o] >= 1400]; pick = diverse(L, o, a.nseed, 2); D = scan(R1[pick], a.W, 'seed', 16); y = np.array([D.get(k, 0) for k in range(len(pick))], float); add(L[pick], R1[pick], y); log(f'{d}: {len(L)} boards usable under dance set {a.type}, {len(pick)} scored, {(y > 0).mean():.0%} solved, best {y.max():.0f}')
np.savez(f'{a.out}/data.npz', L=DL, R=DR, Y=DY)
os.makedirs(f'{a.out}/samples', exist_ok=True); os.makedirs(f'{a.out}/boards', exist_ok=True); os.makedirs(f'{a.out}/logs', exist_ok=True)
for x in ('net.pt', 'net.bin', 'teacher.pt'):
    if not os.path.exists(f'{a.out}/{x}'): subprocess.run(['cp', f'{a.from_net}/{x}', f'{a.out}/{x}'])
CL = {}
for f in ([a.climbfile] if a.climbfile else sorted(glob.glob('runs/fam/r*_f8-*/climbs.txt'))):
    s = open(f).read().split('\n')
    for i in range(0, len(s) - 1, 2):
        if s[i + 1]: CL[s[i + 1]] = s[i]


def starts():  # climbs (dir c) and cut paths of the best boards (dir p)
    for d in 'cp': os.makedirs(f'{a.out}/{d}', exist_ok=True)
    with open(f'{a.out}/c/climbs.tmp', 'w') as f: f.writelines(f'{h}\n{m}\n' for m, h in CL.items())
    os.replace(f'{a.out}/c/climbs.tmp', f'{a.out}/c/climbs.txt'); nd0 = derived(DL)[2]; pr = DY + 0.35 * (nd0 - DY) - 150 * (nd0 < a.need) + rng.normal(0, 40, len(DY)); par = diverse(DL, np.argsort(-np.where(DY > 0, pr, -1e9))[:4000], a.parents, 3); pre = set()
    for i in par:
        for k in rng.integers(a.cut[0], max(a.cut[0] + 1, min(a.cut[1], int(DL['m'][i]) - 1)), 4): pre.add((int(k), prefix(DR[i], int(k))))
    with open(f'{a.out}/p/climbs.tmp', 'w') as f: f.writelines(f'0 {k}\n{s}\n' for k, s in sorted(pre))
    os.replace(f'{a.out}/p/climbs.tmp', f'{a.out}/p/climbs.txt'); return len(pre)


def labels():  # all scored boards as training samples
    DR.tofile(f'{a.out}/lab.bin'); un = DL['un'].astype(float) - 1000; np.savetxt(f'{a.out}/lab.txt', np.where(DY > 0, a.base + DY + a.optim * np.maximum(-60, derived(DL)[2] - DY), a.base + un + 300), fmt='%.0f')
    subprocess.run(['build/vbeam_g', '--pool', 'data/tours/rules_10011.txt', '--net', f'{a.out}/net.bin', '--label', f'{a.out}/lab.bin', f'{a.out}/lab.txt', f'{a.out}/labels.bin'], stdout=subprocess.DEVNULL)


CTL = 'pc 1\npo 0\np0 0\npm 0\nons 20\ncskew 1.3\ncl0 20\ncl1 60\nbeta 0.2\nbetaw 1.0\njit 0.7\nhz 58\nhzp 1\nnoise 20\nmulti 0\n'
np_ = starts(); labels(); log(f'{len(DY)} scored boards, best value {DY.max():.0f}; {len(CL)} climbs, {np_} cut paths')
for d in 'cp': open(f'{a.out}/{d}/ctl.txt', 'w').write(CTL)
subprocess.run(f'nohup nice -n 5 .venv/bin/python tools/vtrain2.py --run {a.out} --warm 0 --wfloor 0.4 --wscale 600 --slr 0.0007 --tlr 0.0015 --top 9700 --lab {a.lab} --cap 3000000 --min 100000 --hours {a.hours + 0.2} > {a.out}/logs/train.out 2>&1 &', shell=True)
with open(f'{a.out}/workers.sh', 'w') as f:
    for i in range(a.workers):
        d = 'p' if i < a.bred * a.workers else 'c'; open(f'{a.out}/boards/b_{i}.bin', 'w').close(); os.makedirs(f'{a.out}/{d}/samples', exist_ok=True) if not os.path.islink(f'{a.out}/{d}/samples') and not os.path.exists(f'{a.out}/{d}/samples') and os.symlink(os.path.abspath(f'{a.out}/samples'), f'{a.out}/{d}/samples') else None
        f.write(f'build/vbeam_t --pool data/tours/rules_10011.txt {SPLA} --cpool {a.out}/{d}/climbs.txt --pc 1 --cl 20 60 --run {a.out}/{d} --net {a.out}/net.bin --beta 0.2 --distc 30 --dmax 12 --W 150 --Wtot 8000 --hz 58 --leafg --threads 1 --nsmp 250 --time {a.hours * 3600:.0f} --id {i} --seed {int(rng.integers(1, 2**31))} --minT 7000 --noise 20 --boards {a.out}/boards/b_{i}.bin > {a.out}/logs/w{i}.log 2>&1 &\n')
    f.write('wait\n')
W = subprocess.Popen(['bash', 'scripts/in_slice.sh', 'bash', f'{a.out}/workers.sh'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); off = [0] * a.workers; rd = 0; tc = time.time()
while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.out}/STOP'):
    while time.time() - tc < a.cycle and not os.path.exists(f'{a.out}/STOP'): time.sleep(1)
    tc = time.time(); rd += 1; G = f'{a.out}/cyc{rd % 2}'; os.makedirs(G, exist_ok=True); nb = 0; src = []
    for i in range(a.workers):  # new boards of every worker since the last round
        fn = f'{a.out}/boards/b_{i}.bin'; e = os.path.getsize(fn) // 128 * 128
        with open(fn, 'rb') as f: f.seek(off[i]); x = f.read(e - off[i])
        off[i] = e; open(f'{G}/b_{i}.bin', 'wb').write(x); nb += len(x) // 128
    files = [f'{G}/b_{i}.bin' for i in range(a.workers)]
    if nb < 100: continue
    subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm15', '--boards', *files, '--srho', '1.0', *TYPE, '--export', f'{G}/lib.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(f'{G}/lib.bin', DT); n0 = len(L); un0, _, need = derived(L); L = L[(need >= a.need) & right(L)]
    if not len(L): log(f'round {rd}: {nb} records, {n0} boards, none promising'); continue
    old = np.array([k in KEY for k in keys(L)]); P, SD, S = model(feats(L)); un, pot, need = derived(L); acq = un + P + 1.0 * SD + 0.1 * (need - 1550) + 50 * np.log(S + 1e-3) - 1e9 * old
    keep = np.argsort(-acq)[:60000]; keep = keep[~old[keep]]
    if len(keep) < 10: log(f'round {rd}: only {len(keep)} new boards'); continue
    Lk = L[keep]; Rk = rawof(files, Lk['src']); V = visits(Rk); sg = (V[:, XSQ].astype(np.uint64) * (np.uint64(4) ** np.arange(len(XSQ), dtype=np.uint64))).sum(1); _, inv = np.unique(np.stack([Lk['g'], Lk['dead'], sg], 1), axis=0, return_inverse=True); inv = inv.ravel(); groups = {}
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
    log(f'round {rd}: {nb} records, {n0} boards, {len(L)} promising, {int((~old).sum())} new in {len(groups)}+ clusters | scored {len(pickc)} clusters with {sum(len(c) for c in pickc)} boards: {ok.mean():.0%} solved, mean {Yc[ok].mean() if ok.any() else 0:.0f}, best {Yc.max():.0f} = {Yc.max() + 8566:.0f} (corr {c:.2f}) | all {len(DY)}, best {DY.max() + 8566:.0f}')
    nd = derived(DL)[2]; mt = a.midthr or a.thr + 30; q = [i for i in np.argsort(-np.where((DY > 0) & (nd >= mt), DY + 0.4 * (nd - DY), -1e9))[:3000] if i not in again and DY[i] > 0 and nd[i] >= mt]; V = np.stack([np.array([DL['g'][i], DL['d0'][i], DL['d1'][i]], np.uint64) for i in again]) if again else None
    if a.nmid or rd % 3 == 0:  # second look: more width, every swap setting on its own
        mid = diverse(DL, q, a.nmid or a.procs, 3 if a.nmid else 5, V)
        if len(mid):
            b0 = DY[mid].copy(); best3 = np.zeros(len(mid))
            for x in (a.alt or ['']): D = scan(DR[mid], a.mid, 'mid', a.procs, x); best3 = np.maximum(best3, [D.get(k, 0) for k in range(len(mid))])
            add(DL[mid], DR[mid], best3); again.update(int(i) for i in mid); log(f'  {len(mid)} boards again at {a.mid}: mean {b0.mean():.0f} -> {DY[mid].mean():.0f}, best {best3.max():.0f}')
    top = [int(i) for i in np.argsort(-DY)[:60] if DY[i] >= a.thr and int(i) not in wide][:3]
    for i in top: deep(i)
    if top: log('  ' + subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1])
    if a.real: log('  ' + subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1])
    np.savez(f'{a.out}/data.npz', L=DL, R=DR, Y=DY); starts(); labels()
for d in 'cp': open(f'{a.out}/{d}/STOP', 'w').close()
open(f'{a.out}/STOP', 'w').close(); log('done')
