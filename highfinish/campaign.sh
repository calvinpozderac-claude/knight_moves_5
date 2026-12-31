#!/bin/bash
# campaign.sh SECONDS: annealing of plans and beams from their near-solutions in turn, always one level above the best height so far
END=$((SECONDS+$1)); touch runs/hybrid.txt
while [ $SECONDS -lt $END ]; do
  cat runs/plans.txt runs/hybrid.txt runs/seed.txt | grep "^2[2-9] " | sort -u > runs/seed_c.txt; B=$(cut -d' ' -f1 runs/seed_c.txt | sort -n | tail -1); X=$((B+1))
  ELITE=1 SAME=.2 STEPS=20000 ./plan 70 4 $X runs/seed_c.txt | grep -E "NEW|s best" | tail -2 | cut -c1-1400
  N=$(cut -d' ' -f1 runs/plans.txt | sort -n | tail -1); [ "$N" -gt "$B" ] && continue
  for x in $B $X; do ELITE=1 SHOW=$x PREFIX=6.5 ./plan_show 1 1 $X > runs/pre$x.txt; done
  python3 hybrid.py 40 4 $B 200 | cut -c1-60; python3 hybrid.py 240 4 $X 400 | cut -c1-1400
done
