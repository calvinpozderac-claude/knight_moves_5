#!/usr/bin/env python3
"""Hypothetical gathered boards (2026-12-25): real scored boards with a few visits given back or taken and a few dance squares moved to the
other group, scored exactly by the merge search. They teach the networks which changes of a board would unlock better merges.
usage: what_if.py DATA.npz OUT.npz N [--procs 16] [--W 200000] [--min 1150]"""
import argparse, os, subprocess, sys
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('data'); ap.add_argument('out'); ap.add_argument('n', type=int); ap.add_argument('--procs', type=int, default=16); ap.add_argument('--W', type=int, default=200000); ap.add_argument('--min', type=float, default=1150); ap.add_argument('--seed', type=int, default=0); ap.add_argument('--flips', type=float, default=-1, help='mean number of flipped dance squares (default: about half of the boards get one or two)'); ap.add_argument('--visits', type=float, default=1.6); ap.add_argument('--gifts', action='store_true', help='give one or two visits back on one or two used squares, sometimes flip one dance square'); a = ap.parse_args(); rng = np.random.default_rng(a.seed)
DS = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('str', 'u1'), ('sh', 'u1'), ('act', 'u1'), ('un', '<u2'), ('src', '<u4'), ('pad', '<u4')])
X30 = "a2 a3 a4 a5 a6 a7 a8 b2 b3 b4 b5 b6 b7 b8 c4 c5 c6 c7 c8 d4 d5 d6 d7 d8 e6 e7 e8 f6 f7 f8".split(); XS = [ord(q[0]) - 97 + 8 * (int(q[1]) - 1) for q in X30]; OS = [63 - x for x in XS if x != 63]
z = np.load(a.data); L, R, Y = z['L'], z['R'], z['Y']; ok = np.where((Y >= a.min) & (L['dead'] == 0) & (L['mode'] < 2))[0]; w = np.exp((Y[ok] - 1400) / 150)
# spread over classes: at most a share per (start value, bound)
cl = {}; [cl.setdefault((int(L['un'][i]) // 8, int(L['scr'][i]) // 16), []).append(k) for k, i in enumerate(ok)]
for v in cl.values(): w[v] /= max(1, len(v)) ** 0.7
base = rng.choice(ok, a.n, p=w / w.sum()); S = np.zeros(a.n, DS); M = np.zeros((a.n, 128), np.int8); NL = L[base].copy(); U = np.uint64
for k, i in enumerate(base):
    d = [((int(L['d0'][i]) >> q) & 1) + 2 * ((int(L['d1'][i]) >> q) & 1) for q in range(64)]; g = int(L['g'][i]); m = int(L['m'][i]); p0 = int(L['pos'][i]); pend = int(L['pend'][i]); mode = int(L['mode'][i]); dv = np.zeros(64, int); fl = np.zeros(64, int)
    if a.gifts:
        us = [q for q in OS if d[q] > 0]
        for q in rng.choice(us, 1 + int(rng.random() < 0.45), replace=False): dv[q] -= min(d[q] - (1 if q == p0 else 0), 1 + int(rng.random() < 0.5))
        if rng.random() < 0.35: q = int(rng.choice(OS)); dv[q] += 1 if d[q] + dv[q] < 3 else 0
    for _ in range(0 if a.gifts else (1 if a.flips < 0 else 0) + rng.poisson(a.visits)):
        q = int(rng.choice(OS)); s = 1 if rng.random() < 0.3 else -1
        if q == p0 and d[q] + dv[q] + s < 1: continue
        if 0 <= d[q] + dv[q] + s <= 3: dv[q] += s
    if a.flips >= 0 or rng.random() < (0.3 if a.gifts else 0.45):
        for _ in range(1 + rng.poisson(max(0, a.flips - 1)) if a.flips >= 0 else 1 + int(rng.random() < 0.35)):
            x = int(rng.choice(XS))
            if x in (p0, pend): continue
            up = (g >> x) & 1; g ^= 1 << x; fl[x] += -1 if up else 1
    d = [d[q] + int(dv[q]) for q in range(64)]; S['g'][k] = g; S['d0'][k] = sum((v & 1) << q for q, v in enumerate(d)); S['d1'][k] = sum((v >> 1) << q for q, v in enumerate(d)); S['pos'][k] = p0; S['mode'][k] = mode; S['pend'][k] = pend; S['str'][k] = 255; S['un'][k] = L['un'][i]; S['pad'][k] = m + int(dv.sum())
    M[k, :64] = dv; M[k, 64:] = fl * (2 if mode else 1)  # heights: groups are 2 apart in mode B, 1 in mode A
t = f'{a.out}.tmp'; S.tofile(t); P = a.procs; sh = ''.join(f'build/mitm6 --states {t} --part {p} {P} --W {a.W} --rho 0 --threads 1 --quiet --scanout {t}.l{p} > /dev/null 2>&1 &\n' for p in range(P)) + 'wait\n'; open(t + '.sh', 'w').write(sh)
subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', t + '.sh'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); G = np.zeros(a.n); PT = np.zeros(a.n)
for p in range(P):
    for l in open(f'{t}.l{p}'): i, v, b, pt = map(int, l.split()); G[i] = v; PT[i] = pt
un = L['un'][base].astype(float) - 1000; V = np.where(G > 0, un + G, 0); NL['g'] = S['g']; NL['d0'] = S['d0']; NL['d1'] = S['d1']; NL['m'] = np.clip(S['pad'], 0, 255); NL['scr'] = np.maximum(0, 1000 + un + np.maximum(PT, 0)).astype(np.uint32); keep = PT >= 0
np.savez(a.out, L=NL[keep], R=R[base][keep], M=M[keep], Y=V[keep], B=Y[base][keep]); s = V > 0
print(f'{a.n} hypothetical boards: {keep.mean():.0%} possible, {s.mean():.0%} solved, mean {V[s].mean():.0f}, values >= 1500: {(V >= 1500).sum()}, best {V.max():.0f}; better than their real board: {(V > Y[base]).mean():.0%}')
