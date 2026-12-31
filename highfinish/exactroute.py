#!/usr/bin/env python3
"""exactroute.py X MAXPRICE [slack]: for near-solutions at height X: fixed waits, so fixed boards; are there walks with at most 3 visits per square?
Reports the smallest number of faults (jump one level off or an extra visit = 1 each) with exact joint routing (CP-SAT)."""
import sys
from ortools.sat.python import cp_model
RAW=[[9,8,10,12,11,8,10,17],[7,9,11,9,10,12,14,12],[4,7,5,8,8,6,13,10],[4,10,7,9,6,8,7,9],[2,6,4,2,5,9,8,11],[0,3,1,4,2,7,10,7],[1,2,0,1,2,5,7,6],[0,2,4,3,5,6,2,4]]
H0=[RAW[7-q//8][q%8] for q in range(64)]; nm=lambda q:'abcdefgh'[q%8]+str(q//8+1)
J=[]
for u in range(64):
    for q in range(64):
        a,b=abs(u%8-q%8),abs(u//8-q//8); t={(1,2):0,(2,1):0,(0,1):2,(1,0):2,(0,2):1,(2,0):1}.get((a,b))
        if t is not None: J.append((u,q,t))
def boards(w):
    h=H0[:]; B=[h[:]]
    for p,d in w:
        a=h[p]; o=63-p; up=h[o]!=a
        h=[x-d if x==a and i!=o else x for i,x in enumerate(h)]
        if up: h[o]+=d
        B.append(h[:])
    return B
def solve(w,soft=True,tl=20):
    B=boards(w); P=[0]+[p for p,_ in w]+[63]; m=cp_model.CpModel(); vis={q:[] for q in range(64)}; cost=[]; A=[]
    for i in range(len(P)-1):
        s,g=P[i],P[i+1]; h=B[i]; X={}
        if s==g: A.append(X); continue   # the first wait is on a1 itself
        for u,q,t in J:
            e=abs(abs(h[u]-h[q])-t)
            if e>(5 if soft else 0) or q==s or u==g or (q==63 and g!=63) or u==63: continue
            X[u,q]=m.NewBoolVar(''); 
            if e: cost.append(e*X[u,q])
        for q in range(64):
            I=[X[k] for k in X if k[1]==q]; O=[X[k] for k in X if k[0]==q]
            if q==s: m.Add(sum(O)==1)
            elif q==g: m.Add(sum(I)==1)
            else: m.Add(sum(I)==sum(O)); 
            if I: m.Add(sum(I)<=1)
            vis[q]+=I
        A.append(X)
    for q in range(63):
        x=m.NewIntVar(0,5,'') if soft else 0; m.Add(sum(vis[q])<=(2 if q==0 else 3)+x)
        if soft: cost.append(x)
    m.Minimize(1000*sum(cost)+sum(v for X in A for v in X.values())); s=cp_model.CpSolver(); s.parameters.max_time_in_seconds=tl; s.parameters.num_workers=1; r=s.Solve(m)
    if r not in (cp_model.OPTIMAL,cp_model.FEASIBLE): return None
    bad=round(s.ObjectiveValue())//1000; seq=[]; t=0
    for i,X in enumerate(A):
        nx={u:q for (u,q),v in X.items() if s.Value(v)}; u=P[i]; faults=[]
        while u!=P[i+1]: q=nx[u]; seq.append((t,q)); t=0; u=q
        if i<len(w): p,d=w[i]; h=B[i]; t=d*sum(1 for k in range(64) if h[k]==h[p] and k!=63-p)
    return bad,seq,B[-1][63],sum(x for x,_ in seq),s.BestObjectiveBound()/1000
def load(f,X,mx):
    for l in open(f):
        z=l.split()
        if z[0]==str(X) and float(z[1])<=mx: n=int(z[2]); yield float(z[1]),[(int(z[3+2*i]),int(z[4+2*i])) for i in range(n)]
if __name__=='__main__':
    import multiprocessing as mp, glob, collections
    X=int(sys.argv[1]); mx=float(sys.argv[2]); S={tuple(w):v for f in glob.glob('runs/elite*.txt') for v,w in load(f,X,mx)}; L=sorted(S,key=lambda w:S[w]); print(len(L),'plans')
    with mp.Pool(int(__import__('os').environ.get('WK','4'))) as pool:
        C=collections.Counter()
        for w,r in zip(L,pool.imap(solve,[list(w) for w in L])):
            if not r: C['none']+=1; continue
            C[S[w],r[0]]+=1
            if r[0]==0: print('LEGAL',r[2],r[3],', '.join(f'({t}, {nm(q)})' for t,q in r[1]),flush=True)
        print(sorted(C.items(),key=str))
