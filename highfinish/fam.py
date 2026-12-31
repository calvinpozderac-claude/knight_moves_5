# fam.py HEIGHT FILE...: the tours of that height, grouped by their first five waits
import sys,re,os; sys.path.insert(0,os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','tools')); import sim
from collections import Counter,defaultdict
X=sys.argv[1]; F=defaultdict(list)
for f in sys.argv[2:]:
    for l in open(f):
        if not l.startswith(X+' '): continue
        t=[(int(a),b) for a,b in re.findall(r'\((\d+), ?(\w\d)\)',l)]
        alt=sim.init_alt(sim.MAIN_ROWS);p=(0,0);v=Counter({'a1':1});w8=[]
        for w,q in t:
            h=alt[p];sim.apply_wait(p,w,alt,8)
            if w:w8.append(f'{sim.name(p)}{alt[p]-h}')
            p=sim.parse(q);v[q]+=1
        dead=sum(v[sim.name((i,j))]==3 for i in range(4) for j in range(4)); up=[str(alt[sim.parse(s)]) for s in('h7','g8','g7','g6','h6','f8','f7')]
        a1=[x for x in w8 if x.startswith('a1')]
        F[' '.join(w8[:5])].append((len(w8),len(t),sum(w for w,_ in t),dead,' '.join(w8),'h7 g8 g7 g6 h6 f8 f7='+' '.join(up)))
for k,v in sorted(F.items(),key=lambda x:-len(x[1])): v.sort(); print(len(v),'waits %d moves %d T %d used-up %d | %s | %s'%v[0])
print(sum(map(len,F.values())),'tours',len(F),'openings')
