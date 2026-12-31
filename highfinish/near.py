import sys,re; sys.path.insert(0,'../tools'); import sim
from collections import Counter
for l in open('runs/near.txt').read().splitlines()[-int(sys.argv[1]):]:
    x,c,T,t=l.split(' ',3); t=[(int(a),b) for a,b in re.findall(r'\((\d+), ?(\w\d)\)',t)]
    alt=sim.init_alt(sim.MAIN_ROWS);p=(0,0);v=Counter({'a1':1});w8=[]
    for w,q in t:
        h=alt[p];sim.apply_wait(p,w,alt,8)
        if w:w8.append(f'{sim.name(p)}{alt[p]-h}')
        p=sim.parse(q);v[q]+=1
    print(f'X={x} cost={c} T={T} at {sim.name(p)} waits',' '.join(w8))
    for y in range(7,-1,-1): print('  ',' '.join('%3s%s'%(alt[(i,y)],".'\"#"[min(3,v[sim.name((i,y))])]) for i in range(8)))
