# deepcount.py RUN_A RUN_B : for every pattern the boards of near misses that two independent runs have found, and how complete that makes them
import sys
def read(n):
    r={}
    for l in open(f'runs/plans/pt/{n}.near'):
        c=l.split('\t',5); r.setdefault(c[3],{}).setdefault(c[4],99); r[c[3]][c[4]]=min(r[c[3]][c[4]],int(c[1]))
    return r
def scan(n): return {l.split('\t')[9]:l.rstrip('\n').split('\t') for l in open(f'runs/plans/pt/{n}.scan')}
a,b=read(sys.argv[1]),read(sys.argv[2]); sa,sb=scan(sys.argv[1]),scan(sys.argv[2])
rows=[]
for p in sorted(set(sa)|set(sb)):
    x,y=a.get(p,{}),b.get(p,{}); both=len(set(x)&set(y)); u={**x,**{k:min(v,x.get(k,99)) for k,v in y.items()}}
    share=both/max(1,len(y)); share2=both/max(1,len(x))
    few=min((int(s[p][11]),-int(s[p][12])) for s in (sa,sb) if p in s)
    rows.append((few,p,sum(v==1 for v in u.values()),len(u),len(x),len(y),both,share2,share,max(int(s[p][0]) for s in (sa,sb) if p in s)))
print('fewest too many, minutes | boards with one too many, with one or two | in each run, in both | share found by A, by B | chance that both miss a board | longest legal tour | pattern')
for few,p,one,all_,x,y,both,s1,s2,legal in sorted(rows): print(f'{few[0]} {-few[1]} | {one} {all_} | {x} {y} {both} | {s1:.2f} {s2:.2f} | {(1-s2)*(1-s1):.3f} | {legal} | {p}')
