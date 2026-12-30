# fitcount.py RUN..: near misses of a run with a fixed bar: different boards (and pairs) with none, one and two visits too many, and when the first ones came
import sys,re
for n in sys.argv[1:]:
    b={}; pairs={}
    for l in open(f'runs/plans/pt/{n}.near'):
        c=l.split('\t',5); k=int(c[1]); b.setdefault(k,{}).setdefault(c[3]+c[4],float(c[2])); pairs[k]=pairs.get(k,0)+1
    log=open(f'runs/plans/pt/{n}.log').read(); m=re.findall(r'begun, (\d+) minutes',log); s=re.findall(r'^(ways|walks) +(\d+) times, +(\d+) ms',log.replace('\n  ','\n'),re.M)
    print(f'{n}: {m[-1] if m else 0} minutes;','; '.join(f'{k} too many: {len(b[k])} boards ({pairs[k]} pairs), first after {min(b[k].values()):.1f}' for k in sorted(b)),' '.join(' '.join(x)+' ms' for x in s))
