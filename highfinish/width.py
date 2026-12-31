import subprocess, random, re, time, threading, sys, collections
secs=float(sys.argv[1]); X=int(sys.argv[2]); W=[int(w) for w in sys.argv[3].split(',')]
P=[l.strip() for l in open(f'runs/pre{X}.txt') if l.startswith('(')]; end=time.time()+secs; C=collections.defaultdict(lambda:[0,0,0.0])
def work(k):
    R=random.Random(k*7919+int(time.time()))
    while time.time()<end:
        w0=min(W,key=lambda w:C[w][2]); t=P[int(len(P)*R.random()**1.5)]; m=re.findall(r'\(\d+, \w\d\)',t); w=[i for i,z in enumerate(m) if not z.startswith('(0,')]; cut=R.choice(w[len(w)//4:])+R.choice([0,1,1]) if w else 0; f=f'runs/w{k}.txt'; open(f,'w').write(t+'\n'); t0=time.time()
        r=subprocess.run(['./hf',str(X),str(w0),'25',str(R.randrange(10**9)),'THR=1','STALL=5',f'FROM={f}',f'CUT={cut}',f'WR={R.choice([1,2,2])}',f'A1P={R.choice([.5,1])}',f'NOISE={R.choice([.3,1,2])}',f'WVIS={R.choice([.01,.03,.08])}',f'PERTER={R.choice([1,2,4])}'],capture_output=True,text=True).stdout
        q=re.search(r'FOUND.*?: (\(.*)',r); c=C[w0]; c[0]+=1; c[2]+=time.time()-t0
        if q: c[1]+=1; open('runs/hybrid.txt','a').write(f'{X} {q[1]}\n'); print('FOUND',X,'width',w0,q[1] if X>23 else '',flush=True)
T=[threading.Thread(target=work,args=(k,)) for k in range(4)]; [q.start() for q in T]; [q.join() for q in T]
for w in W: c=C[w]; print(f'width {w}: {c[0]} runs, {c[1]} found, {c[2]:.0f} s, {1000*c[1]/max(c[2],1):.1f} per 1000 s')
