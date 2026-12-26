#!/usr/bin/env python3
"""What is every visit worth? (2026-12-25) For a gathered board: the exact merge value when one other-side square has 0..3 visits left and its
opposite dance square is or is not in the other group, everything else unchanged. Shows which squares the climb and the gathering should avoid.
usage: visit_prices.py DATA.npz INDEX|best [--W 300000] [--base "e1=2 e4=3"] [--flip "d8 .."]"""
import argparse, os, subprocess
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('data'); ap.add_argument('index'); ap.add_argument('--W', type=int, default=300000); ap.add_argument('--base', default=''); ap.add_argument('--flip', default=''); ap.add_argument('--procs', type=int, default=16); ap.add_argument('--type', default='', help='dance set number in runs/synth/sets.json'); ap.add_argument('--extra', default=''); ap.add_argument('--only-two', action='store_true', help='skip the table, only pairs'); ap.add_argument('--full', action='store_true', help='pairs: give all visits back instead of two'); ap.add_argument('--board', default='', help='take the board from this 128-byte record file (record INDEX) instead'); ap.add_argument('--two', action='store_true', help='also give two visits back on pairs of squares'); a = ap.parse_args()
DS = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('str', 'u1'), ('sh', 'u1'), ('act', 'u1'), ('un', '<u2'), ('src', '<u4'), ('pad', '<u4')])
nm = lambda q: 'abcdefgh'[q % 8] + str(q // 8 + 1); sq = lambda s: ord(s[0]) - 97 + 8 * (int(s[1]) - 1)
XS = [sq(q) for q in "a2 a3 a4 a5 a6 a7 a8 b2 b3 b4 b5 b6 b7 b8 c4 c5 c6 c7 c8 d4 d5 d6 d7 d8 e6 e7 e8 f6 f7 f8".split()]
TA = ''
if a.type.startswith('file:'):
    import shlex; TA = open(a.type[5:]).read().strip() + ' --exactn ' + a.extra; w = shlex.split(TA); XS = sorted(sq(q) for q in w[w.index('--ord') + 1].split())
elif a.type:
    import json, shlex; TA = json.load(open('runs/synth/sets.json'))[a.type]; w = shlex.split(TA); XS = sorted(sq(q) for q in w[w.index('--ord') + 1].split())
z = np.load(a.data); L, Y = z['L'], z['Y']; un = L['un'].astype(int) - 1000
if a.index == 'best': c = np.where((Y >= Y[L['dead'] == 0].max()) & (L['dead'] == 0))[0]; i = int(c[np.argmin(L['m'][c])])
else: i = int(a.index)
r = (np.fromfile(a.board, np.uint8).reshape(-1, 128)[int(a.index)] if a.board else z['R'][i]); d = [0] * 64; d[0] = 1; [d.__setitem__(int(r[2 + 2 * k]), d[int(r[2 + 2 * k])] + 1) for k in range(int(r[0]))]; SWP = XS
if '--swaps' in a.extra:
    w = shlex.split(TA); SWP = [sq(q) for o in ('--swaps', '--ends') for q in w[len(w) - 1 - w[::-1].index(o) + 1].split()]; ev = sum(d[q] for q in XS if q not in SWP and (q % 8 + q // 8) % 2 == 0); od = sum(d[q] for q in XS if q not in SWP and (q % 8 + q // 8) % 2 == 1); TA += f' --be {ev} --bo {od}'
d = [(min(v, 1) if q in SWP else 0) if q in XS else min(v, 3) for q, v in enumerate(d)]; g = int(L['g'][i]); p0 = int(L['pos'][i])  # visits from the path itself
for w in a.base.split(): d[sq(w[:2])] = 3 - int(w[3])
for w in a.flip.split(): g ^= 1 << sq(w)
T = [(None, None, None, d, g)]
for x in ([] if a.only_two else XS):
    o = 63 - x
    for f in (0, 1):
        for l in range(4):
            if o == p0 and l == 3: continue
            e = list(d); e[o] = 3 - l; T.append((o, l, f, e, g ^ (f << x)))
if a.two or a.only_two:
    import itertools
    us = [63 - x for x in XS if d[63 - x] > 0 and 63 - x != p0]
    for q, r in itertools.combinations(us, 2): e = list(d); e[q] = 0 if a.full else max(0, e[q] - 2); e[r] = 0 if a.full else max(0, e[r] - 2); T.append((nm(q) + '+' + nm(r), None, None, e, g))
S = np.zeros(len(T), DS)
for k, (o, l, f, e, h) in enumerate(T): e[p0] = max(1, e[p0]); S['g'][k] = h; S['d0'][k] = sum((v & 1) << q for q, v in enumerate(e)); S['d1'][k] = sum((v >> 1) << q for q, v in enumerate(e)); S['pos'][k] = p0; S['mode'][k] = L['mode'][i]; S['pend'][k] = L['pend'][i]; S['str'][k] = 255; S['un'][k] = L['un'][i]; S['pad'][k] = L['m'][i]
t = 'runs/synth/vp'; S.tofile(t + '.bin'); open(t + '.sh', 'w').write(''.join(f'build/mitm10 --states {t}.bin --part {p} {a.procs} --W {a.W} --rho 0 --threads 1 --quiet {TA} --scanout {t}.l{p} > /dev/null 2>&1 &\n' for p in range(a.procs)) + 'wait\n'); subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', t + '.sh']); V = {}
for p in range(a.procs):
    for l in open(f'{t}.l{p}'): k, v, b, pt = map(int, l.split()); V[k] = v + un[i] if v else 0
print(f'board {i}: value {V[0]} (start {un[i]}, move {L["m"][i]}, knight {nm(p0)}, mode {"ABC"[L["mode"][i]]})'); R = {(o, l, f): V[k] for k, (o, l, f, e, h) in enumerate(T) if o is not None and l is not None}
print('square: visits left now | value with 0 1 2 3 left, dance square as is | ... dance square in the other group')
for x in sorted(XS, key=lambda x: -max(R.get((63 - x, l, f), 0) for l in range(4) for f in (0, 1))):
    o = 63 - x; print(f'  {nm(o)} ({nm(x)}): {3 - d[o]} | ' + ' '.join(f'{R.get((o, l, 0), -1):5d}' for l in range(4)) + ' | ' + ' '.join(f'{R.get((o, l, 1), -1):5d}' for l in range(4)))
if a.two or a.only_two: print('visits back on both:', ', '.join(f'{T[k][0]} {V[k]}' for k in sorted((k for k in range(len(T)) if T[k][0] is not None and T[k][1] is None), key=lambda k: -V[k])[:24]))
