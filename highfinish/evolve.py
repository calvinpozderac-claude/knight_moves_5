#!/usr/bin/env python3
"""evolve.py SECONDS [WORKERS [WIDTH]]: keeps a pool of tours (runs/pool.txt), cuts one at a random jump and lets hf search on from there
for a finish as high or higher. Now and then a search starts from the empty board."""
import subprocess, random, sys, re, os, time, threading
secs = float(sys.argv[1]); K = int(sys.argv[2]) if len(sys.argv) > 2 else 4; WID = int(sys.argv[3]) if len(sys.argv) > 3 else 500
POOL = 'runs/pool.txt'; lock = threading.Lock(); end = time.time() + secs; pool = {}; stat = {}
def add(x, line, how):
    with lock:
        if line in pool: return
        top = max(pool.values(), default=0); pool[line] = x; open(POOL, 'a').write(f'{x} {line}\n')
        if x > top: print(f'{time.time()-end+secs:.0f}s NEW BEST {x}: {how}', flush=True)
if os.path.exists(POOL):
    for l in open(POOL): x, t = l.split(' ', 1); pool[t.strip()] = int(x)
for f in os.listdir('tours'):
    if f.startswith('high_') and f.endswith('.txt'):
        for l in open('tours/' + f):
            if l.startswith('('): pool.setdefault(l.strip(), int(re.findall(r'\d+', f)[0]))
def work(k):
    R = random.Random(time.time() * 1000 + k)
    while time.time() < end - 2:
        with lock:
            top = max(pool.values()); c = [t for t, x in pool.items() if x == top] ; d = [t for t, x in pool.items() if x == top - 1]
        t = R.choice(c if R.random() < .75 or not d else d); x = pool[t]; n = t.count('('); cut = int(n * R.random() ** .8 * .8)
        X = x + R.choice([1, 1, 1, 2, 0]) if x == top else top + R.choice([0, 1])
        if R.random() < .05: cut = 0
        W = int(WID * R.choice([.3, 1, 1, 3])); open(f'runs/w{k}.txt', 'w').write(t + '\n')
        o = dict(WR=R.choice([1, 2, 2, 3]), WL=R.choice([1, 1, 2]), WVIS=R.choice([.01, .02, .05]), A1P=R.choice([.5, 1, 1, 2]), NOISE=R.choice([.3, 1, 1, 2, 4]), FREE=R.choice([3, 6]), PERTER=R.choice([1, 2, 4]), BUCK=R.choice([1, 1, 0]), KINDS=R.choice([1, 2]))
        a = ['./hf', str(X), str(W), '45', str(R.randrange(10**9)), 'THR=1', f'FROM=runs/w{k}.txt', f'CUT={cut}'] + [f'{p}={v}' for p, v in o.items()]
        try: r = subprocess.run(a, capture_output=True, text=True, timeout=max(3, end - time.time())).stdout
        except subprocess.TimeoutExpired: break
        m = re.search(r'FOUND.*?: (\(.*)', r); key = (X - top, 'hit' if m else 'miss'); stat[key] = stat.get(key, 0) + 1
        if m: add(X, m[1].strip(), f'from {x} cut {cut}/{n} W={W} {o}')
T = [threading.Thread(target=work, args=(k,)) for k in range(K)]; [q.start() for q in T]; [q.join() for q in T]
top = max(pool.values()); print('best', top, 'tours by height', {x: sum(v == x for v in pool.values()) for x in sorted(set(pool.values()))}, 'runs', stat)
