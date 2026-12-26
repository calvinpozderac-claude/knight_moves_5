#!/usr/bin/env python3
# start pool for another dance set: varied boards of several data files, scored with real totals under that set. seed_set.py TYPEFILE OUT N "ALT" DATA..
import numpy as np, sys, subprocess, shlex, collections, os
tf, out, n, alt = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]; T = shlex.split(open(tf).read()) + ['--exactn']; TQ = ' '.join(x if x.startswith('--') else f'"{x}"' for x in T); os.makedirs(out, exist_ok=True); P = 14; rng = np.random.default_rng(2)
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')]); B = []
for f in sys.argv[5:]:
    z = np.load(f); L, R, Y = z['L'], z['R'], z['Y']; o = np.argsort(-(Y + rng.normal(0, 40, len(Y)))); V = np.zeros((0, 3), np.uint64); k = 0
    for i in o[:9000]:
        if Y[i] <= 0: break
        v = np.array([L['g'][i], L['d0'][i], L['d1'][i]], np.uint64)
        if len(V) and np.bitwise_count(V ^ v).sum(1).min() < 5: continue
        V = np.vstack([V, v]); B.append(R[i]); k += 1
        if k >= n: break
B = np.unique(np.array(B, np.uint8), axis=0); B.tofile(out + '/s.bin'); subprocess.run(['build/gwin', out + '/s.bin', out + '/c.bin', '--canon', '--dance', T[T.index('--ord') + 1]]); subprocess.run(['build/merge', '--boards', out + '/c.bin', '--srho', '1.0', *T, '--export', out + '/l.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(out + '/l.bin', DT); R = np.fromfile(out + '/c.bin', np.uint8).reshape(-1, 128); R = R[(R[:, 0] >= 20) & (R[:, 0] <= 62)][L['src']]; print(len(B), 'boards,', len(L), 'usable under this dance set', flush=True)
[R[p::P].tofile(f'{out}/b_{p}.bin') for p in range(P)]; [open(f'{out}/b_{p}.txt', 'w').close() for p in range(P)]
open(out + '/run.sh', 'w').write(''.join(f'build/merge --boards {out}/b_{p}.bin --pattern -1 --W 400000 --rho 0 --half 23 --jmax 27 --scan 0 100000 --threads 1 --quiet {TQ} {alt} --real 300 --dw 600 --realout {out}/pool_{p}.txt --realmin 9900 --scanout {out}/b_{p}.txt > /dev/null 2>&1 &\n' for p in range(P)) + 'wait\n'); subprocess.run(['bash', 'scripts/in_slice.sh', 'bash', out + '/run.sh']); Y = np.zeros(len(R))
for p in range(P):
    for l in open(f'{out}/b_{p}.txt'): a = l.replace('|', ' ').split(); Y[p + P * int(a[1])] = int(a[6])
np.savez(out + '/data.npz', L=L, R=R, Y=Y); v = np.sort(Y[Y > 0] + 8566)[::-1]; print((Y > 0).sum(), 'solved; best', v[:12].astype(int).tolist(), 'median', np.median(v) if len(v) else 0)
