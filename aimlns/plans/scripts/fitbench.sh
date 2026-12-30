#!/usr/bin/env bash
# fitbench.sh NAME MINUTES BAR [VAR=value ..]: the best pattern from nothing with a fixed bar, for so many minutes of the processor; fitcount.py counts the near misses
cd /home/calvinpozderac/code/knight_moves_5
n=$1 m=$2 b=$3; shift 3
env PATTERNS="${PATTERN:-ULLUUULULLLLLLL LLU -7/-8}" SCANBLIND=1 CUTFROM=$b NEARMOST=2 NEARLEAST=$b WAYS=120 WALKS=50 KEPT=16 ROOM=400 STARTS=0 LEAST=10383 COUNTS=1 BIN=${BIN:-patterns_n} T=${T:-22} MOSTTIME=$m UNIT=4 "$@" bash runs/plans/pt/scan.sh $n 2 /dev/null > /dev/null
python3 runs/plans/pt/fitcount.py $n
