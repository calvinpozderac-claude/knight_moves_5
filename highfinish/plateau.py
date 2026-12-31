#!/usr/bin/env python3
"""plateau.py SECONDS WORKERS TOP: walks through the space of tours that finish at TOP-1 (and lower) with exact sideways moves, and tries one level higher from each.
Reads runs/plans.txt and runs/elite.txt; every new tour is appended to runs/plans.txt and runs/routed.txt."""
import sys, time, random, os
import multiprocessing as mp
from collections import Counter
from exactdepth import solve
from exactroute import load, nm
from moves import grow, waits, shake
secs,WK,TOP=float(sys.argv[1]),int(sys.argv[2]),int(sys.argv[3]); LOW=int(os.environ.get('LOW',TOP-2))
fam=lambda w:tuple(w[:4])
def job(a):
    kind,w,X,k,DD,W,E,tl,seed=a; R=random.Random(seed); t=time.time(); g=list(w)
    if kind.startswith('shake'): g=shake(w,R)
    if k: g=grow(list(g),k,R) or g
    obj=[R.choice((-1,0,0,1)) if x else R.choice((0,0,1)) for _,x in g] if kind=='side' else [0 if x else R.choice((0,1)) for _,x in g] if kind in ('side','shake') else None
    r=solve(g,X,DD,W,E,tl,1,obj); return r,time.time()-t
if __name__=='__main__':
    P={}; tried={}; C={}
    def add(X,w):
        w=tuple(w); 
        if w in P.setdefault(X,{}): return False
        P[X][w]=0; return True
    for f in ('runs/plans.txt','runs/seed23.txt'):
        for l in open(f):
            X=int(l.split()[0])
            if X>=LOW: add(X,waits(l))
    print({X:(len(v),len({fam(w) for w in v})) for X,v in P.items()},flush=True); t0=time.time(); last=t0; best=max(P)
    UP=[(0,3,4,3,40),(8,3,4,3,40),(15,2,3,2,40),(25,2,3,2,60)]; SD=[(4,2,3,2,6),(8,2,3,2,8),(12,1,3,2,8)]; SH=[(6,3,4,3,20),(12,3,4,3,25),(20,2,3,3,25),(12,5,5,5,30)]
    def pick(X):   # evenly over designs, then the least used
        by={}
        for w in P[X]: by.setdefault(fam(w),[]).append(w)
        L=by[random.choice(list(by))]; m=min(P[X][w] for w in L); return random.choice([w for w in L if P[X][w]<=m+1])
    def new():
        X=random.choices([best]+[x for x in P if x!=best],[3]+[1]*(len(P)-1))[0]; w=pick(X); P[X][w]+=1; u=random.random(); kind='up' if u<.12 else 'side' if u<.2 else 'shake' if u<.6 else 'shakeup'; up=kind.endswith('up')
        c=random.choice({'up':UP,'side':SD}.get(kind,SH)); return (kind,w,X+1 if up else X)+c+(random.randrange(10**9),)
    with mp.Pool(WK) as p:
        run=[]
        while time.time()-t0<secs or run:
            while len(run)<WK+1 and time.time()-t0<secs: a=new(); run.append((a,p.apply_async(job,(a,))))
            for z in run[:]:
                a,r=z
                if not r.ready(): continue
                run.remove(z); r,t=r.get(); c=C.setdefault((a[0],a[2],a[3:7]),Counter()); c[r[0]]+=1; c['time']+=t
                if r[0]=='LEGAL' and r[2]>=180:
                    s=', '.join(f'({x}, {nm(q)})' for x,q in r[1]); w=waits(s); X=a[2]
                    if add(X,w):
                        c['new']+=1; open('runs/plans.txt','a').write(f'{X} {s}\n'); open('runs/routed.txt','a').write(f'{X} {s}\n')
                        if X>best: best=X; print(f'{time.time()-t0:.0f}s NEW BEST {X} ({r[2]} minutes, {len(w)} waits): {s}',flush=True)
            if time.time()-last>120: last=time.time(); print(f'{last-t0:.0f}s',{X:(len(v),len({fam(w) for w in v})) for X,v in P.items()},flush=True)
            time.sleep(.02)
    for k,c in sorted(C.items()): print(k,{a:round(b) for a,b in c.items()})
