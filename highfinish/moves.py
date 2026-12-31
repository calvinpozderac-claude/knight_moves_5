"""moves.py: plans from tours (waits), optional extra waits (grow), destroy moves (shake), one exact job (jobg)."""
import time,re,sys,random
import exactroute
from exactdepth import solve
from exactroute import load, nm, H0, boards
def waits(l):
    m=[(int(a),b) for a,b in re.findall(r'\((\d+), ?([a-h][1-8])\)',l)]; h=H0[:]; p=0; w=[]
    for t,b in m:
        q='abcdefgh'.index(b[0])+8*(int(b[1])-1)
        if t: d=t//sum(1 for k in range(64) if h[k]==h[p] and k!=63-p); w.append((p,d)); h=boards2(h,p,d)
        p=q
    return w
def boards2(h,p,d):
    a=h[p]; o=63-p; up=h[o]!=a; h=[x-d if x==a and i!=o else x for i,x in enumerate(h)]
    if up: h[o]+=d
    return h
def grow(w,k,R):
    # k optional waits (depth 0) at squares that the walks pass
    r=exactroute.solve(list(w),True,10)
    if not r: return None
    seq=[q for _,q in r[1]]; w=list(w); out=[]; walks=[[]]; i=0
    if w and w[0][0]==0: i=1; walks.append([])
    for q in seq:
        if i<len(w) and q==w[i][0]: i+=1; walks.append([])
        elif q!=63: walks[-1].append(q)
    slots=[(i,j,q) for i,W in enumerate(walks) for j,q in enumerate(W)]
    S=sorted(R.sample(slots,min(k,len(slots))))
    for i in range(len(w)+1):
        out+=[(q,0) for a,_,q in S if a==i]
        if i<len(w): out.append(w[i])
    return [x for y,x in enumerate(out) if not y or x[0]!=out[y-1][0]]
def shake(w,R):
    # take out up to 4 waits (often neighbours in time), move one or two others
    w=list(w)
    for _ in range(R.choice((0,1,2,3,4))):
        if len(w)>6: i=R.randrange(len(w)); w.pop(i); 
        if len(w)>6 and R.random()<.4: w.pop(min(i,len(w)-1))
    for _ in range(R.choice((0,0,1,1,2))): i=R.randrange(len(w)); x=w.pop(i); w.insert(max(0,min(len(w),i+R.choice((-3,-2,-1,1,2,3)))),x)
    return [x for y,x in enumerate(w) if not y or x[0]!=w[y-1][0]]
def jobg(a):
    v,w,X,k,DD,W,E,tl,seed=a; t=time.time(); g=grow(w,k,random.Random(seed))
    if not g: return v,w,DD,('NOROUTE',None,0),0
    r=solve(g,X,DD,W,E,tl,1); return v,w,k,r,time.time()-t
def job(a):
    v,w,X,DD,W,E,tl=a; t=time.time(); r=solve(list(w),X,DD,W,E,tl,1); return v,w,DD,r,time.time()-t
