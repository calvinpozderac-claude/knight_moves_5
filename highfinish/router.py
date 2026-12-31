#!/usr/bin/env python3
"""router.py SECONDS X: watches runs/elite.txt and routes the walks exactly for plans at height X or more whose only faults are extra visits (or one jump one level off)."""
import sys, time
from exactroute import solve, nm
end=time.time()+float(sys.argv[1]); X=int(sys.argv[2]); done=set(); n=0
while time.time()<end:
    L=[]
    try:
        for l in open('runs/elite.txt'):
            z=l.split(); x=int(z[0]); V=float(z[1])
            if x<X or min(abs(V-.6*k) for k in range(7))>.01: continue
            k=int(z[2]); w=tuple((int(z[3+2*i]),int(z[4+2*i])) for i in range(k))
            if w not in done: L.append((-x,V,w))
    except (ValueError,IndexError,FileNotFoundError): pass
    for x,V,w in sorted(L)[:40]:
        done.add(w); r=solve(list(w)); n+=1
        if r and r[0]==0 and r[3]>=180:
            t=', '.join(f'({a}, {nm(q)})' for a,q in r[1]); print('LEGAL',r[2],r[3],t,flush=True); open('runs/plans.txt','a').write(f'{r[2]} {t}\n'); open('runs/routed.txt','a').write(f'{r[2]} {t}\n')
        elif r and r[0]==0: print('short',r[2],r[3],flush=True)
    if not L: time.sleep(20)
print('checked',n)
