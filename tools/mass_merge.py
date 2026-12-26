#!/usr/bin/env python3
"""One wide merge search for thousands of gathered boards at once (2026-12-25). Boards that used the same dance visits share their backward search,
so all of them can start in one beam: the best board and its best merge win together. Boards are grouped by the dance visits already used and by the
minutes at the start; the merges are finished exactly by build/dance.
usage: mass_merge.py OUT_DIR --lib DIR.. (with lib.bin and b_*.bin) [--type FILE] [--W 8000000] [--need 1470] [--min 300] [--groups 12] [--extra ".."]"""
import argparse, collections, glob, os, re, shlex, subprocess, time
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('--lib', nargs='+', required=True); ap.add_argument('--type', default='runs/pipe/D2.txt'); ap.add_argument('--W', type=float, default=8e6); ap.add_argument('--need', type=float, default=1470); ap.add_argument('--maxneed', type=float, default=1e9); ap.add_argument('--min', type=int, default=300); ap.add_argument('--groups', type=int, default=12); ap.add_argument('--extra', nargs='*', default=['']); ap.add_argument('--rho', default='0'); ap.add_argument('--m0', type=int, default=0); ap.add_argument('--jmax', type=int, default=28); ap.add_argument('--keep', type=int, default=20000); ap.add_argument('--threads', type=int, default=22); ap.add_argument('--split', type=int, nargs='*', default=[700, 760, 830, 2000]); ap.add_argument('--dw', type=int, default=400); ap.add_argument('--min_T', type=int, default=10050); ap.add_argument('--dead', type=int, default=-1, help='1 / 0: only boards with / without a dead square'); a = ap.parse_args(); os.makedirs(a.out, exist_ok=True)
DT = np.dtype([('g', '<u8'), ('d0', '<u8'), ('d1', '<u8'), ('dead', '<u8'), ('src', '<u4'), ('un', '<u2'), ('T', '<u2'), ('pos', 'u1'), ('mode', 'u1'), ('pend', 'u1'), ('m', 'u1'), ('scr', '<u4')]); nm = lambda q: 'abcdefgh'[q % 8] + str(q // 8 + 1); sq = lambda s: ord(s[0]) - 97 + 8 * (int(s[1]) - 1)
TA = open(a.type).read().strip(); w = shlex.split(TA); XS = sorted(sq(q) for q in w[w.index('--ord') + 1].split()); Rs = []; Ls = []
for d in a.lib:
    L = np.fromfile(d + '/lib.bin', DT); r = np.concatenate([np.fromfile(f, np.uint8).reshape(-1, 128) for f in sorted(glob.glob(d + '/b_*.bin'), key=lambda f: int(re.findall(r'_(\d+)\.bin', f)[0]))]); r = r[(r[:, 0] >= 20) & (r[:, 0] <= 62)]; un = L['un'].astype(int) - 1000; pot = L['scr'].astype(int) - 1000 - un; need = un + 0.87 * pot + 96; s = (need >= a.need) & (need <= a.maxneed)
    if a.dead >= 0: s &= (L['dead'] != 0) == bool(a.dead)
    Ls.append(L[s]); Rs.append(r[L['src'][s]])
L = np.concatenate(Ls); R = np.concatenate(Rs); key = np.stack([L['g'], L['d0'], L['d1'], L['dead'], L['pos'].astype(np.uint64) * 8 + L['mode']], 1); _, u = np.unique(key, axis=0, return_index=True); L, R = L[u], R[u]
vis = np.zeros((len(R), 64), np.uint8); vis[:, 0] = 1
for k in range(62): ok = R[:, 0] > k; np.add.at(vis, (np.where(ok)[0], R[ok, 2 + 2 * k]), 1)
V = vis[:, XS]; band = np.digitize(L['T'], a.split); sig, inv, cnt = np.unique(np.concatenate([V, band[:, None].astype(np.uint8)], 1), axis=0, return_inverse=True, return_counts=True); inv = inv.ravel(); print(f'{len(L)} distinct boards in {len(sig)} groups', flush=True); allT = []
for n, j in enumerate(np.argsort(-cnt)[:a.groups]):
    if cnt[j] < a.min: break
    s = np.where(inv == j)[0]; R[s].tofile(f'{a.out}/g{n}.bin'); m = L['m'][s]; m0 = a.m0 or int(np.percentile(m, 20)) + 23; m0 = max(m0, int(m.min()) + 1); lab = ' '.join(f'{nm(XS[i])}{int(v)}' for i, v in enumerate(sig[j][:-1]) if v); t = time.time()
    for x, ex in enumerate(a.extra):
        o = f'{a.out}/m{n}_{x}.txt'; q = subprocess.run(['bash', 'scripts/in_slice.sh', 'build/mitm12', '--boards', f'{a.out}/g{n}.bin', '--pattern', '-1', '--W', str(int(a.W)), '--rho', a.rho, '--m0', str(m0), '--jmax', str(a.jmax), '--keep', str(a.keep), '--threads', str(a.threads), '--quiet', *w, '--exactn', *shlex.split(ex), '--out', o], capture_output=True, text=True); mv = re.search(r'merges by value:((?: \d+:\d+){1,4})', q.stdout)
        if not mv: print(f'group {n} [{lab}] T {L["T"][s].min()}-{L["T"][s].max()}: {len(s)} boards, no merge ({q.stdout.strip()[-150:]} {q.stderr.strip()[-150:]})', flush=True); continue
        d = subprocess.run(['bash', 'scripts/in_slice.sh', 'build/dance', o, f'{a.out}/d{n}_{x}.txt', '--W', str(a.dw), '--reps', '1', '--min', str(a.min_T), '--threads', str(a.threads)], capture_output=True, text=True).stdout; b = re.search(r'best ([\d ]+)', d); allT.append(int(b.group(1).split()[0]) if b else 0)
        print(f'group {n} [{lab}] T {L["T"][s].min()}-{L["T"][s].max()}, moves {m.min()}-{m.max()}, junction {m0}, "{ex}": {len(s)} boards | model{mv.group(1)} | tours {b.group(1).strip() if b else "-"} | {time.time() - t:.0f}s', flush=True)
os.system(f'cat {a.out}/d*_*.txt > {a.out}/pool_all.txt'); print(subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1]); print('best', max(allT or [0]))
