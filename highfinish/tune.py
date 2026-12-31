import sys
R=[l.split() for l in open('runs/tune.txt')]; R=[r for r in R if r[0]==sys.argv[1]]
print(len(R),'anneals',sum(r[1]=='1' for r in R),'wins')
for i,n in ((3,'MU2'),(4,'NU'),(5,'steps'),(6,'heat'),(7,'elite')):
    for v in sorted({r[i] for r in R}): S=[r for r in R if r[i]==v]; w=sum(r[1]=='1' for r in S); m=sum(int(r[2]) for r in S)/1e6; print(f'  {n}={v}: {w} wins in {len(S)} anneals, {m:.0f}M plans, {1000*w/m:.1f} per billion')
