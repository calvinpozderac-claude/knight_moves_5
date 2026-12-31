#!/usr/bin/env python3
"""hybrid.py SECONDS WORKERS X WIDTH: beam search (hf) from the legal opening moves of near-solutions of plan.cpp (runs/preX.txt)."""
import subprocess, random, sys, re, time, threading
secs, K, X, WID = float(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]); P = [l.strip() for l in open(f'runs/pre{X}.txt') if l.startswith('(')]
D = sorted({re.sub(r'^\d+ ', '', l.strip()) for f in ('runs/plans.txt', 'runs/hybrid.txt', 'runs/seed.txt') for l in open(f) if l.startswith(f'{X-1} ')})
end = time.time() + secs; st = [0, 0]; low = {}
def work(k):
    R = random.Random(time.time() * 1000 + k)
    while time.time() < end - 1:
        t = R.choice(D) if D and R.random() < .35 else P[int(len(P) * R.random() ** 1.5)]; m = re.findall(r'\(\d+, \w\d\)', t); w = [i for i, z in enumerate(m) if not z.startswith('(0,')]; cut = R.choice(w[len(w) // 4:]) + R.choice([0, 1, 1]) if w else 0; f = f'runs/h{k}.txt'; open(f, 'w').write(t + '\n')
        a = ['./hf', str(X), str(int(WID * R.choice([.5, 1, 2, 4]))), '25', str(R.randrange(10**9)), 'THR=1', 'STALL=5', f'FROM={f}', f'CUT={cut}', f'WR={R.choice([1,2,2])}', f'A1P={R.choice([.5,1])}', f'NOISE={R.choice([.3,1,2])}', f'WVIS={R.choice([.01,.03,.08])}', f'PERTER={R.choice([1,2,4])}']
        try: r = subprocess.run(a, capture_output=True, text=True, timeout=max(2, end - time.time())).stdout
        except subprocess.TimeoutExpired: break
        q = re.search(r'FOUND.*?: (\(.*)', r); st[0] += 1
        if q: st[1] += 1; open('runs/hybrid.txt', 'a').write(f'{X} {q[1]}\n'); print(f'FOUND {X} from {len(w)} waits, cut {cut}/{len(m)}: {q[1]}', flush=True)
T = [threading.Thread(target=work, args=(k,)) for k in range(K)]; [q.start() for q in T]; [q.join() for q in T]; print('runs', st[0], 'found', st[1])
