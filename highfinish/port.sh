#!/bin/bash
# port.sh X W seconds worker : many small randomized beams
X=$1 W=$2 END=$((SECONDS+$3)) K=$4 ; RANDOM=$((K*977+X)); n=0
pick() { local a=("$@"); echo ${a[$((RANDOM%${#a[@]}))]}; }
while [ $SECONDS -lt $END ]; do n=$((n+1)); s=$RANDOM$RANDOM
 o="WR=$(pick 1 2 3 4) WL=$(pick 1 1 2 3) WVIS=$(pick 0.01 0.02 0.05 0.1) A1P=$(pick 0 0.5 1 2) NOISE=$(pick 0.3 1 2 4) FREE=$(pick 3 6 10) PERTER=$(pick 1 2 4) BUCK=$(pick 0 1)"
 r=$(timeout $((END-SECONDS+1)) ./hf $X $W ${LAY:-50} $s THR=1 $o | grep -a FOUND); [ -n "$r" ] && echo "$o seed=$s $r"; done; echo "worker $K X=$X runs $n"
