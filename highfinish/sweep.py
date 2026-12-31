#!/usr/bin/env python3
"""sweep.py X CONFIGS SECONDS FILES MAXPRICE [SKIPSQUARE]: exact finishing (CP-SAT) of near-solutions at height X, drawn evenly over designs.
CONFIGS: python list of (optional waits, depth +-, board +-, jump error, seconds). FILES: comma separated, near-solutions (name has 'elite') and/or tours one level lower.
env WK: processes, TOURN: how many draws compete by price. Finds go to runs/plans.txt and runs/routed.txt (cwd: an island or highfinish/)."""
import sys,time,random,os
import multiprocessing as mp
from collections import Counter
from moves import jobg, waits
from exactroute import load, nm
X=int(sys.argv[1]); cfg=eval(sys.argv[2]); secs=float(sys.argv[3]); files=sys.argv[4].split(','); mx=float(sys.argv[5]); skip=sys.argv[6] if len(sys.argv)>6 else ''
S={tuple(w):v for f in files if 'elite' in f.split('/')[-1] for v,w in load(f,X,mx)}
for f in files:
    if not 'elite' in f.split('/')[-1]:
        for l in open(f):
            if l.startswith(f'{X-1} '): S[tuple(waits(l))]=0
L=[(v,w) for w,v in S.items() if not (skip and nm(w[0][0])==skip)]; random.shuffle(L); fam=lambda w:tuple(w[:4])
def gen():
    t0=time.time(); byf={}
    for v,w in L: byf.setdefault(fam(w),[]).append((v,w))
    K=list(byf); i=0
    while time.time()-t0<secs:
        v,w=min((random.choice(byf[random.choice(K)]) for _ in range(int(os.environ.get('TOURN','1')))),key=lambda z:z[0]); c=cfg[i%len(cfg)]; i+=1; yield (v,w,X)+c+(random.randrange(10**9),)
if __name__=='__main__':
    print(len(L),'plans',len({fam(w) for _,w in L}),'designs',flush=True); C={}; F={}
    with mp.Pool(int(os.environ.get('WK','4'))) as p:
        # keep the queue short, so that the clock works
        G=gen(); run=[]
        def nxt():
            a=next(G,None)
            if a: run.append((a,p.apply_async(jobg,(a,))))
        for _ in range(int(os.environ.get('WK','4'))+1): nxt()
        while run:
            for a,r in run[:]:
                if not r.ready(): continue
                run.remove((a,r)); nxt(); v,w,k,z,t=r.get(); c=C.setdefault(a[3:7],Counter()); c[z[0]]+=1; c['time']+=t
                if z[0]=='LEGAL' and z[2]>=180:
                    s=', '.join(f'({x}, {nm(q)})' for x,q in z[1]); f=fam(waits(s)); F[f]=F.get(f,0)+1; print('LEGAL' if X>24 else 'legal',X,z[2],'from',v,a[3:7],' '.join(nm(x)+'-'+str(d) for x,d in waits(s)) if X<25 else s,flush=True); open('runs/routed.txt','a').write(f'{X} {s}\n'); open('runs/plans.txt','a').write(f'{X} {s}\n')
            time.sleep(.02)
    for k,c in C.items(): print(k,{a:round(b,1) for a,b in c.items()})
    print(len(F),'designs')
