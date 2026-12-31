#!/bin/bash
# launch.sh HOURS [THREADS_PER_ISLAND] [CORES]: fills the machine with islands (three kinds in turn) and returns
cd "$(dirname "$0")"; HRS=${1:?hours} TH=${2:-4} C=${3:-$(nproc)}; N=$((C/TH)); [ $N -lt 1 ] && N=1; S=$(awk "BEGIN{print int($HRS*3600)}"); K=("new fresh" "up fresh" "up saved"); mkdir -p islands found
for i in $(seq 1 $N); do set -- ${K[$(((i-1)%3))]}; nohup ./island.sh $1$i $TH $S $1 $2 > islands/$1$i.out 2>&1 & echo "island $1$i: mode $1, start $2, $TH threads"; done
echo "for $HRS hours. ./status.sh shows the state; found/NEW_MAXIMUM.log appears with the first new maximum. Stop: pkill -f island.sh; pkill -x plan"
