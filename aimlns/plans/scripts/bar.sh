#!/usr/bin/env bash
# bar.sh NAME HOURS BAR FILE_WITH_NAMES: how close does every pattern come to a tour of BAR minutes, from nothing? The fewest visits too many decide who gets the time and whose neighbours come in.
# environment: MOSTTIME (minutes of the processor for one pattern), SPREADMOST, SPREADAFTER (seconds), NEAR (40 for every visit too many), SPREADLEVELS, NEARMOST, WAYS, WALKS, STARTS, T, HOPS
cd /home/calvinpozderac/code/knight_moves_5
export PATTERNS="$(cat $4)" SCANBLIND=1 CUTFROM=$3 NEARMOST=${NEARMOST:-1} NEARLEAST=$3 WAYS=${WAYS:-120} WALKS=${WALKS:-50} KEPT=16 ROOM=${ROOM:-250} STARTS=${STARTS:-300} LEAST=$3 COUNTS=1 BIN=${BIN:-patterns_n}
export MOSTTIME=${MOSTTIME:-15} SPREADMOST=${SPREADMOST:-20000} SPREADAFTER=${SPREADAFTER:-45} NEAR=${NEAR:-100} SPREADLEVELS=${SPREADLEVELS:-0} UNIT=${UNIT:-6}
bash runs/plans/pt/scan.sh $1 $2 /dev/null
