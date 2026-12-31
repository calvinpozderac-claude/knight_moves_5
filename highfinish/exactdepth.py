#!/usr/bin/env python3
"""exactdepth.py X SECONDS: fixed order and squares of the waits, all depths free within +-DD, boards within +-W of the base plan: is there a legal tour with h8 at X?
Depths and walks are solved together with CP-SAT. solve(plan, X, ...) returns (status, tour, minutes)."""
import sys, time
from ortools.sat.python import cp_model
from exactroute import J, H0, nm, boards, load
def solve(w, X, DD=2, W=3, ERR=2, tl=60, workers=4, obj=None, log=False):   # obj: one weight per wait, the sum of weight * depth is maximized (for sideways moves)
    n=len(w); B=boards(w); P=[0]+[p for p,_ in w]+[63]; m=cp_model.CpModel(); d=[]
    for p,x in w: v=m.NewIntVar(max(0,x-DD),x+DD,''); m.AddHint(v,x); d.append(v)
    h=[[H0[q] for q in range(64)]]; dom=[[(H0[q],H0[q]) for q in range(64)]]
    lo=lambda v: v
    for i,(p,x) in enumerate(w):
        cur,D=h[-1],dom[-1]; nx=[None]*64; nd=[None]*64; o=63-p; a=cur[p]; al,ah=D[p]
        for q in range(64):
            l,u=D[q]
            if q==p: nd[q]=(max(l-x-DD,B[i+1][q]-W),min(u-max(0,x-DD),B[i+1][q]+W)); v=m.NewIntVar(*nd[q],''); m.Add(v==cur[q]-d[i]); nx[q]=v; continue
            can= not (u<al or l>ah)   # may be level with the knight
            if not can and q!=o: nx[q]=cur[q]; nd[q]=(l,u); continue
            s=-1 if q!=o else 1
            r=(B[i+1][q]-W,B[i+1][q]+W); v=m.NewIntVar(*r,''); m.AddHint(v,B[i+1][q]); nx[q]=v; nd[q]=r
            if not can: m.Add(v==cur[q]+d[i]); continue
            if isinstance(cur[q],int) and isinstance(a,int): e=int(cur[q]==a)
            else:
                e=m.NewBoolVar(''); lt=m.NewBoolVar(''); m.Add(cur[q]==a).OnlyEnforceIf(e); m.Add(cur[q]<=a-1).OnlyEnforceIf([e.Not(),lt]); m.Add(cur[q]>=a+1).OnlyEnforceIf([e.Not(),lt.Not()]); m.AddImplication(e,lt); m.AddHint(e,B[i][q]==B[i][p])
            if isinstance(e,int): m.Add(v==(cur[q]-d[i] if e and q!=o else cur[q]+d[i] if not e and q==o else cur[q])); continue
            if q!=o: m.Add(v==cur[q]-d[i]).OnlyEnforceIf(e); m.Add(v==cur[q]).OnlyEnforceIf(e.Not())
            else: m.Add(v==cur[q]).OnlyEnforceIf(e); m.Add(v==cur[q]+d[i]).OnlyEnforceIf(e.Not())
        h.append(nx); dom.append(nd)
    m.Add(h[-1][63]==X); vis=[[] for _ in range(64)]; A=[]; bad=[]
    for i in range(n+1):
        s,g=P[i],P[i+1]; Y={}; cur,D=h[i],dom[i]
        if s==g: A.append(Y); continue   # the first wait is on a1 itself
        for u,q,t in J:
            if q==s or u==g or (q==63 and g!=63) or u==63: continue
            du,dq=D[u],D[q]
            for sg in ((1,-1) if t else (1,)):   # h[q]-h[u] = sg*t
                if abs(B[i][q]-B[i][u]-sg*t)>ERR or dq[1]-du[0]<sg*t or dq[0]-du[1]>sg*t: continue
                x=m.NewBoolVar(''); Y[u,q,sg]=x
                if isinstance(cur[u],int) and isinstance(cur[q],int):
                    if cur[q]-cur[u]!=sg*t: m.Add(x==0)
                else: m.Add(cur[q]-cur[u]==sg*t).OnlyEnforceIf(x)
        for q in range(64):
            I=[v for k,v in Y.items() if k[1]==q]; O=[v for k,v in Y.items() if k[0]==q]
            if q==s: m.AddExactlyOne(O)
            elif q==g: m.AddExactlyOne(I)
            else: m.Add(sum(I)==sum(O)); m.AddAtMostOne(I)
            vis[q]+=I
        A.append(Y)
    for q in range(63): m.Add(sum(vis[q])<=(2 if q==0 else 3))
    if obj: m.Maximize(sum(c*v for c,v in zip(obj,d)))
    s=cp_model.CpSolver(); s.parameters.max_time_in_seconds=tl; s.parameters.num_workers=workers; s.parameters.log_search_progress=log; r=s.Solve(m)
    if r not in (cp_model.OPTIMAL,cp_model.FEASIBLE): return s.StatusName(r),None,0
    w2=[(p,s.Value(d[i])) for i,(p,_) in enumerate(w)]; B2=boards(w2); seq=[]; t=0
    for i in range(n+1):
        nx={u:q for (u,q,_),v in A[i].items() if s.Value(v)}; u=P[i]
        while u!=P[i+1]: q=nx[u]; seq.append((t,q)); t=0; u=q
        if i<n: p,x=w2[i]; b=B2[i]; t+=x*sum(1 for k in range(64) if b[k]==b[p] and k!=63-p)
    return 'LEGAL',seq,sum(a for a,_ in seq)
if __name__=='__main__':
    pass
