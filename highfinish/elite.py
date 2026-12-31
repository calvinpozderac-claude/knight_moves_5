# elite.py X N: the best near-solutions of runs/elite.txt (waits only)
import sys
R=[l.split() for l in open('runs/elite.txt')]; R=[r for r in R if r[0]==sys.argv[1]]; R.sort(key=lambda r: float(r[1]))
nm=lambda q:'abcdefgh'[q%8]+str(q//8+1)
for r in R[:int(sys.argv[2])]:
    n=int(r[2]); w=[(int(r[3+2*i]),int(r[4+2*i])) for i in range(n)]; print(f'{float(r[1]):.1f}',n,' '.join(nm(p)+'-'+str(d) for p,d in w))
