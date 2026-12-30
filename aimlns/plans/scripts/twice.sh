#!/usr/bin/env bash
# twice.sh NAME HOURS THREADS FROM TO [PATTERNS]: one pattern from nothing, only pairs of FROM to TO minutes; every near miss with one visit too many goes to NAME.near. Two such runs side by side
# (NAMEa, NAMEb) tell how complete the near misses are.
cd /home/calvinpozderac/code/knight_moves_5
export PATTERNS="${6:-ULLUUULULLLLLLL LLU -7/-8}" SCANBLIND=1 CUTFROM=$4 TMAX=$5 NEARMOST=${NEARMOST:-1} NEARLEAST=$4 WAYS=${WAYS:-120} WALKS=${WALKS:-50} KEPT=16 ROOM=${ROOM:-400} STARTS=${STARTS:-300} LEAST=10383 COUNTS=1 BIN=${BIN:-patterns_n} T=$3
bash runs/plans/pt/scan.sh $1 $2 /dev/null
