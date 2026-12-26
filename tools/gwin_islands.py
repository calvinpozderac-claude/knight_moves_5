#!/usr/bin/env python3
"""Island evolution of gathering paths (2026-12-26). Boards are grouped by their trunk (the squares of moves 25-38); every trunk evolves on its own
with the window steps of tools/gwin_loop.py, so a new line gets time to improve before it has to compete with the record's line. Islands with a good
best board or few rounds so far are served first.
usage: gwin_islands.py OUT_DIR HOURS --resume DATA.npz .. [--libs DIR ..] [--isl 8] [--per 28] [--skipmain]      stop: touch OUT_DIR/STOP"""
import sys
src = open('tools/gwin_loop.py').read(); head = src[src.index('import argparse'):src.index('\nagain = ')]
head = head.replace("ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)", "").replace("a = ap.parse_args();", "ap.add_argument('--isl', type=int, default=8); ap.add_argument('--per', type=int, default=28); ap.add_argument('--par', type=int, default=6); ap.add_argument('--libs', nargs='*', default=[]); ap.add_argument('--newper', type=int, default=3); ap.add_argument('--skipmain', action='store_true'); ap.add_argument('--near', type=int, default=4); ap.add_argument('--c', type=float, default=100); ap.add_argument('--fair', type=int, default=3, help='half of the slots go to trunks with fewer rounds than this'); ap.add_argument('--rounds0', default='', help='npz of an earlier run: its trunks keep their round counts'); ap.add_argument('--maxnew', type=int, default=60); a = ap.parse_args();")
exec(head)
K0, K1 = 24, 38; reps = []; memo = {}
trunk = lambda r: tuple(int(r[2 + 2 * k]) for k in range(K0, min(K1, int(r[0]))))
nm = lambda q: 'abcdefgh'[q % 8] + str(q // 8 + 1)
def dist(x, y, lim=99):
    d = list(range(len(y) + 1))
    for i, u in enumerate(x):
        p = d[0]; d[0] = i + 1; lo = d[0]
        for j, v in enumerate(y): p, d[j + 1] = d[j + 1], min(d[j + 1] + 1, d[j] + 1, p + (u != v)); lo = min(lo, d[j + 1])
        if lo > lim: return 99
    return d[-1]
def island(t, new=True):
    if t in memo: return memo[t]
    best_, bj = 99, -1
    for j, g in enumerate(reps):
        e = dist(t, g, a.near)
        if e < best_: best_, bj = e, j
    if best_ > a.near:
        if not new: return -1
        reps.append(t); bj = len(reps) - 1
    memo[t] = bj; return bj
o = np.argsort(-DY); own = np.full(len(DY), -1)
for i in o: own[i] = island(trunk(DR[i])) if DY[i] > 0 else -1
def tops(): return np.array([DY[own == j].max() if (own == j).any() else 0 for j in range(len(reps))]) + 8566
main = int(np.argmax(np.bincount(own[own >= 0]))); log(f'{len(DY)} scored boards on {len(reps)} trunks; main trunk: {(own == main).sum()} boards, best {DY[own == main].max() + 8566:.0f}; others: ' + ' '.join(str(int(x)) for x in sorted(np.delete(tops(), main))[::-1][:40]))
if a.libs:  # new trunks from libraries of generated boards: the model picks a few boards for each
    Ls, Rs = [], []
    for d in a.libs:
        L = np.fromfile(d + '/lib.bin', DT); r = np.concatenate([np.fromfile(f, np.uint8).reshape(-1, 128) for f in sorted(glob.glob(d + '/b_*.bin'), key=lambda f: int(re.findall(r'_(\d+)\.bin', f)[0]))]); r = r[(r[:, 0] >= 20) & (r[:, 0] <= 62)]; s = derived(L)[2] >= a.need; Ls.append(L[s]); Rs.append(r[L['src'][s]])
    L = np.concatenate(Ls); R = np.concatenate(Rs); P, SD, S = model(feats(L)); q = derived(L)[0] + P + 50 * np.log(S + 1e-3); key = R[:, 2 + 2 * K0:2 + 2 * K1:2]; _, inv = np.unique(key, axis=0, return_inverse=True); inv = inv.ravel(); o = np.lexsort((-q, inv)); first = np.concatenate([[0], np.where(np.diff(inv[o]))[0] + 1]); n1 = len(reps); cand = [(q[o[f]], o[f:f + 40]) for f in first]; cand.sort(key=lambda x: -x[0]); cl = []; cj = []; cnt = collections.Counter(); log(f'{len(L)} library boards with {len(cand)} trunks')
    for v, idx in cand:
        t = trunk(R[idx[0]]); known = t in memo; j = island(t)
        if j < n1 or cnt[j] >= a.newper: continue
        if len(reps) - n1 > a.maxnew: break
        cnt[j] += 1; g0 = L['g'][idx[0]]; cl.append(np.array([i for i in idx if L['g'][i] == g0 and L['dead'][i] == L['dead'][idx[0]]][:12])); cj.append(j)
    del reps[n1 + a.maxnew + 1:]; Y, B = scanc(cl, L, R, a.W, 'batch', a.procs); add(L[B], R[B], Y); own = np.concatenate([own, np.full(len(DY) - len(own), -1)])
    for i in range(len(own)): own[i] = island(trunk(DR[i]), False) if own[i] < 0 and DY[i] > 0 else own[i]
    log(f'{len(reps) - n1} new trunks, {(Y > 0).sum()} of {len(Y)} clusters solved, best {Y.max() + 8566:.0f}: ' + ' '.join(str(int(x)) for x in sorted(tops()[n1:])[::-1][:40]))
rounds = np.zeros(len(reps))
if a.rounds0:
    z = np.load(a.rounds0, allow_pickle=True)
    for t, n in zip(z['reps'], z['rounds']):
        j = island(tuple(int(x) for x in t), False)
        if j >= 0: rounds[j] = max(rounds[j], min(n, 50))
seen2 = set(np.where(own == main)[0].tolist()); rd = 0; best = DY.max() + 8566
if a.skipmain: rounds[main] = 1e9
while time.time() - t0 < a.hours * 3600 and not os.path.exists(f'{a.out}/STOP'):
    rd += 1; tr = time.time(); tb = tops(); pri = np.where(tb > 8566, tb + a.c / np.sqrt(1 + rounds), -1e9); pri[rounds > 1e8] = -1e9; ch = [int(j) for j in np.argsort(-pri) if pri[j] > 0]; few = [j for j in np.argsort(rounds * 1e5 - tb) if pri[j] > 0 and rounds[j] < a.fair]; few = [int(j) for j in few[:a.isl // 2]]; ch = few + [j for j in ch if j not in few][:a.isl - len(few)]; cl = []; cj = []; AL, AR = [], []; off = 0; fresh = True; model(feats(DL[:16]), True)
    for j in ch:
        idx = np.where((own == j) & (DY > 0))[0]; v = DY[idx] + rng.normal(0, 25, len(idx)); PR = DR[idx[diverse(DL[idx], np.argsort(-v)[:400], a.par, 2)]]; ZL, ZR = [], []
        for st in range(a.steps):
            PR.tofile(f'{a.out}/par.bin'); subprocess.run(['timeout', '60', 'bash', 'scripts/in_slice.sh', 'build/gwin', f'{a.out}/par.bin', f'{a.out}/b_0.bin', '--len', str(int(rng.integers(5, 11)) if st == 0 else int(rng.integers(4, 9))), '--cap', str(int(rng.choice([4000, 12000])) if st == 0 else 4000), '--tail', '9', '--cross', '1', '--dance', TYPE[TYPE.index('--ord') + 1], '--threads', str(a.procs), '--dt', str(int(rng.choice([60, 140]))), '--seed', str(int(rng.integers(1 << 30)))], capture_output=True)
            x = np.fromfile(f'{a.out}/b_0.bin', np.uint8); x[:len(x) // 128 * 128].tofile(f'{a.out}/b_0.bin'); subprocess.run(['bash', 'scripts/in_slice.sh', 'build/merge', '--boards', f'{a.out}/b_0.bin', '--srho', '1.0', *TYPE, '--export', f'{a.out}/lib.bin'], stdout=subprocess.DEVNULL); L = np.fromfile(f'{a.out}/lib.bin', DT); L = L[derived(L)[2] >= a.need]
            if len(L) < 3: break
            ZL.append(L); ZR.append(rawof([f'{a.out}/b_0.bin'], L['src'])); XL, XR = np.concatenate(ZL), np.concatenate(ZR); P, SD, S = model(feats(XL), False); q = derived(XL)[0] + P + 0.7 * SD + 45 * np.log(S + 1e-3); q -= 1e9 * np.array([k in KEY for k in keys(XL)]); o = np.argsort(-(q + rng.normal(0, 20, len(q))))[:3000]; keep = []
            for i in o:
                if q[i] < -1e8: break
                if dist(trunk(XR[i]), reps[j], a.near) <= a.near: keep.append(i)
                if len(keep) >= 40 * a.per: break
            if not keep: break
            PR = XR[diverse(XL, keep, a.par * 2, 4)]
        if not ZL or not keep: rounds[j] += 1; continue
        keep = sorted(keep, key=lambda i: -q[i]); V = visits(XR[keep]); sg = (V[:, XSQ].astype(np.uint64) * (np.uint64(4) ** np.arange(len(XSQ), dtype=np.uint64))).sum(1); gr = {}
        for z_, i in enumerate(keep): gr.setdefault((int(XL['g'][i]), int(XL['dead'][i]), int(sg[z_])), []).append(i)
        gs = list(gr.values())[:a.per]; m_ = [i for g in gs for i in g[:a.size]]; pos = {i: off + z_ for z_, i in enumerate(m_)}; AL.append(XL[m_]); AR.append(XR[m_]); cl += [np.array([pos[i] for i in g[:a.size]]) for g in gs]; cj += [j] * len(gs); off += len(m_)
    if not cl: continue
    L, R = np.concatenate(AL), np.concatenate(AR); tg = time.time() - tr; Y, B = scanc(cl, L, R, a.W, 'batch', a.procs); n0 = len(DY); add(L[B], R[B], Y); own = np.concatenate([own, np.full(len(DY) - n0, -1)]); K = keys(L[B]); [own.__setitem__(KEY[k], j) for k, j in zip(K, cj) if own[KEY[k]] < 0]; t1 = tops(); two = []
    for j in ch:  # a wider look at the best new boards of every island
        i_ = [int(i) for i in np.where(own == j)[0] if DY[i] + 8566 >= t1[j] - 12 and int(i) not in seen2]; two += [i_[k] for k in diverse(DL[i_], np.argsort(-DY[i_]), 2, 3)] if i_ else []
    if two: D = scan(DR[two], a.mid, 'mid', a.procs, a.alt[1]); DY[two] = np.maximum(DY[two], [D.get(k, 0) for k in range(len(two))]); seen2.update(two)
    t2 = tops(); rounds[ch] += 1; rec = subprocess.run(['.venv/bin/python', 'tools/vb_record.py', a.out], capture_output=True, text=True).stdout.strip().split('\n')[-1]; cja = np.array(cj)
    log(f'round {rd} ({tg:.0f}+{time.time() - tr - tg:.0f}s): ' + ' | '.join(f'{j}: {tb[j]:.0f}' + (f' -> {t2[j]:.0f}' if t2[j] > tb[j] else '') + f' ({(Y[cja == j] > 0).mean():.0%}, r{int(rounds[j])})' for j in ch))
    if t2.max() > best or 'NEW' in rec: best = max(best, t2.max()); log(f'  *** best {best:.0f} | {rec}')
    if rd % 6 == 0: o = np.argsort(-t2)[:12]; log('  leaders: ' + ' | '.join(f'{j}: {t2[j]:.0f} ({(own == j).sum()} boards, r{min(999, int(rounds[j]))}) {" ".join(nm(q) for q in reps[j][:10])}' for j in o))
    np.savez(f'{a.out}/data.npz', L=DL, R=DR, Y=DY); rp = np.empty(len(reps), object); rp[:] = [list(t) for t in reps]; np.savez(f'{a.out}/isl.npz', reps=rp, rounds=rounds)
open(f'{a.out}/STOP', 'w').close(); log('done')
