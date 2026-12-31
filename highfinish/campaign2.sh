#!/bin/bash
# campaign2.sh SECONDS: like campaign.sh, with the learned beams (hfl) for the finishing
END=$((SECONDS+$1)); touch runs/hybrid.txt
while [ $SECONDS -lt $END ]; do
  cat runs/plans.txt runs/hybrid.txt runs/pool.txt runs/seed.txt | grep "^2[2-9] " | sort -u > runs/seed_c.txt; B=$(cut -d' ' -f1 runs/seed_c.txt | sort -n | tail -1); X=$((B+1))
  ELITE=1 SAME=.05 STEPS=20000 ./plan 140 4 $X runs/seed_c.txt | grep -E "NEW|s best" | tail -2 | cut -c1-1400
  N=$(cut -d' ' -f1 runs/plans.txt | sort -n | tail -1); [ "$N" -gt "$B" ] && continue
  ELITE=1 SHOW=$X PREFIX=5.5 ./plan_show 1 1 $X > runs/pre$X.txt; grep "^$B " runs/seed_c.txt | shuf -n 400 > runs/top.txt
  LOW2=0.05 LOW1=.3 SIG=0 SEEDP=.8 ./hfl 420 4 300 $X runs/net.bin runs/top.txt runs/pre$X.txt runs/pre$X.txt | grep -E "NEW|beams" | tail -2 | cut -c1-1400
done
