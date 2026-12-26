#!/usr/bin/env bash
# Mean best finish over a fixed set of randomized start boards (same seeds for every network).
# Usage: bash scripts/vb_bench.sh NET.bin [beams per process] [Wtot]
cd "$(dirname "$0")/.."; NET=$1; NB=${2:-5}; WT=${3:-8000}; mkdir -p runs/bench; printf 'pmv 5\npmg 1.5\npmk 0.3\n' > runs/bench/ctl.txt
bash scripts/in_slice.sh bash -c '
  for i in 1 2 3 4 5 6 7 8; do build/vbeam --pool data/tours/rules_9902.txt data/tours/rules_9580.txt --minT 9000 --run runs/bench --net '"$NET"' --pm 1 --k0 28 92 --multi 0 --W 200 --Wtot '"$WT"' --dancew 0.4 --distc 30 --noise 0 --nsmp 0 --beams '"$NB"' --seed $((1000 + i)) --id $((900 + i)) > runs/bench/b$i.log 2>&1 & done; wait'
grep -h " pt k0 " runs/bench/b?.log | awk '{for(i=1;i<=NF;i++) if($i=="best") b=$(i+1); s+=b; n++; if(b>9000) g++; if(b>m) m=b} END{printf "%d boards: mean %.0f, max %d, %d above 9000\n", n, s/n, m, g}'
