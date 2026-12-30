# tours2rows.py FILE.. : whole tours, "(minutes, square), ..", some with visits too many, as rows for SCAN: minutes, visits too many, dance squares, last square, moves
import re,sys
from collections import Counter
RAW=[[9,8,10,12,11,8,10,17],[7,9,11,9,10,12,14,12],[4,7,5,8,8,6,13,10],[4,10,7,9,6,8,7,9],[2,6,4,2,5,9,8,11],[0,3,1,4,2,7,10,7],[1,2,0,1,2,5,7,6],[0,2,4,3,5,6,2,4]]
z0=[RAW[7-i//8][i%8] for i in range(64)]
def sq(s): return (ord(s[0])-97)+8*(int(s[1])-1)
had=set(); n=Counter()
for fn in sys.argv[1:]:
    for l in open(fn):
        if not l.startswith('('): continue
        mv=re.findall(r'\((\d+), ([a-h][1-8])\)',l)
        t=l.strip()
        if t in had: continue
        had.add(t); z=list(z0); pos=0; T=0; big=Counter(); vis=Counter([0])
        for i,(w,q) in enumerate(mv):
            g=[k for k in range(64) if z[k]==z[pos] and k!=63-pos]; O=63-pos; s=int(w)//len(g); og=z[O]==z[pos]
            for k in g: z[k]-=s
            if not og: z[O]+=s
            T+=s*len(g)
            if i>60 and s>=3: big[pos]+=s
            pos=sq(q); vis[pos]+=1
        d=sorted((q for q in big if big[q]>=6),key=lambda q:-big[q])
        D=0
        for q in d: D|=1<<q
        over=sum(max(0,vis[q]-3) for q in range(63))
        if len(d)!=30: n['other sets',len(d)]+=1; continue
        n[f'{D:016x}',over]+=1
        print(f'{T}\t{over}\t{D:016x}\t{mv[-2][1]}\t{t}')
for k,v in n.most_common(20): print(k,v,file=sys.stderr)
