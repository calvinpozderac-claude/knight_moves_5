#!/usr/bin/env bash
# deep.sh NAME MINUTES BAR FILE_WITH_NAMES : every pattern of the list gets so many minutes of the processor, twice and independently (NAMEa, NAMEb), from nothing with a fixed bar. What both runs have in common
# tells how complete they are (deepcount.py): if a run finds a share x of all boards with one or two visits too many, two runs miss a board of that kind with a chance of (1-x)^2.
cd /home/calvinpozderac/code/knight_moves_5
for k in a b; do
  [ -e runs/plans/pt/$1.STOP ] && break
  env PATTERNS="$(cat $4)" SCANBLIND=1 CUTFROM=$3 NEARMOST=2 NEARLEAST=$3 WAYS=120 WALKS=${WALKS:-40} WAYFIX=${WAYFIX:-30} KEPT=16 ROOM=400 STARTS=0 LEAST=10383 COUNTS=1 EXPLORE=100000 FIRSTSHARE=1 BIN=${BIN:-patterns_n} NETS=${NETS:-Q4,Q5} T=${T:-22} \
    MOSTTIME=$2 UNIT=6 bash runs/plans/pt/scan.sh $1$k 12 /dev/null > /dev/null
done
python3 runs/plans/pt/deepcount.py $1a $1b
