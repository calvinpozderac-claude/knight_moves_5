# near2tours.py MOSTOVER LEAST FILE.. : near misses of the scan (NAME.near) as whole tours, "(minutes, square), ..", for the general search with bought visits
import re,sys
RAW=[[9,8,10,12,11,8,10,17],[7,9,11,9,10,12,14,12],[4,7,5,8,8,6,13,10],[4,10,7,9,6,8,7,9],[2,6,4,2,5,9,8,11],[0,3,1,4,2,7,10,7],[1,2,0,1,2,5,7,6],[0,2,4,3,5,6,2,4]]
z0=[RAW[7-i//8][i%8] for i in range(64)]
def sq(s): return (ord(s[0])-97)+8*(int(s[1])-1)
most,least=int(sys.argv[1]),int(sys.argv[2]); had=set(); n=0
for fn in sys.argv[3:]:
    for l in open(fn):
        c=l.rstrip('\n').split('\t')
        if len(c)!=6 or int(c[1])>most or int(c[0])<least: continue
        a,b=c[5].split(' | '); a,w=a.split(' / ')
        z=list(z0); pos=0; out=[]; T=0
        def group(): return [k for k in range(64) if z[k]==z[pos] and k!=63-pos]
        def wait(s):
            g=group(); O=63-pos; og=z[O]==z[pos]
            for k in g: z[k]-=s
            if not og: z[O]+=s
            return s*len(g)
        for t,q in re.findall(r'\((\d+), ([a-h][1-8])\)',a):
            s=int(t)//len(group()); t2=wait(s) if s else 0; T+=t2; out.append(f'({t2}, {q})'); pos=sq(q)
        s=int(w)
        for i,(t,q) in enumerate(re.findall(r'\((\d+), ([a-h][1-8])\)',b)):
            if i: s=int(t)
            t2=wait(s) if s else 0; T+=t2; out.append(f'({t2}, {q})'); pos=sq(q)
        line=', '.join(out)
        if T!=int(c[0]) or line in had: continue
        had.add(line); print(line)
