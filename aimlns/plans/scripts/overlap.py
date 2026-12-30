# overlap.py RUN_A RUN_B [LEAST]: how many of the near misses (NAME.near of the scan) do two runs from nothing have in common? Compared as: boards; boards at the start of the dance with the minutes; sets of waits
import re,sys
from collections import Counter
def sq(s): return (ord(s[0])-97)+8*(int(s[1])-1)
RAW=[[9,8,10,12,11,8,10,17],[7,9,11,9,10,12,14,12],[4,7,5,8,8,6,13,10],[4,10,7,9,6,8,7,9],[2,6,4,2,5,9,8,11],[0,3,1,4,2,7,10,7],[1,2,0,1,2,5,7,6],[0,2,4,3,5,6,2,4]]
z0=[RAW[7-i//8][i%8] for i in range(64)]
def read(n,least):
    r=dict(pairs=set(),boards=set(),waits=set(),squares=set())
    for l in open(f'runs/plans/pt/{n}.near'):
        c=l.rstrip('\n').split('\t')
        T,over=int(c[0]),int(c[1])
        if T<least: continue
        a,b=c[5].split(' | '); a,w=a.split(' / ')
        A=[(int(x),sq(y)) for x,y in re.findall(r'\((\d+), ([a-h][1-8])\)',a)]; B=[(int(x),sq(y)) for x,y in re.findall(r'\((\d+), ([a-h][1-8])\)',b)]
        z=list(z0); pos=0; ws=[]
        def wait(s):
            O=63-pos; m=[k for k in range(64) if z[k]==z[pos] and k!=O]; og=z[O]==z[pos]
            for k in m: z[k]-=s
            if not og: z[O]+=s
        for t,q in A:
            m=sum(1 for k in range(64) if z[k]==z[pos] and k!=63-pos); s=t//m
            if s: ws.append((pos,s)); wait(s)
            pos=q
        s=int(w)
        for i,(t,q) in enumerate(B):
            if i: s=t
            if s: ws.append((pos,s)); wait(s)
            pos=q
        v=Counter(q for t,q in A+B); v[0]+=1
        r['boards'].add((T,c[4])); r['waits'].add((T,frozenset(Counter(ws).items()))); r['squares'].add((T,tuple(sorted(q for q in range(63) if v[q]>3)))); r['pairs'].add((T,c[4],tuple(v[q] for q in range(63))))
    return r
least=int(sys.argv[3]) if len(sys.argv)>3 else 0
a,b=read(sys.argv[1],least),read(sys.argv[2],least)
for k in a:
    n=len(a[k]&b[k]); print(f'{k}: {len(a[k])} and {len(b[k])}, {n} in both'+(f'; so about {len(a[k])*len(b[k])/n:.0f} in all' if n else ''))
