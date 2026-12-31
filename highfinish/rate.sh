#!/bin/bash
# rate.sh X seconds "options" ... : hit rate of each option set at height X, four sets at a time on one core each
X=$1; T=$2; shift 2; k=0
for o in "$@"; do k=$((k+1)); ( e=$((SECONDS+T)); n=0; h=0; while [ $SECONDS -lt $e ]; do n=$((n+1)); r=$(timeout 60 ./hf $X 600 45 $((n*7919+k)) THR=1 $o | grep -a FOUND); [ -n "$r" ] && { h=$((h+1)); echo "$X ${r#*s: }" >> runs/scratch.txt; }; done; echo "$h/$n  $o" ) & [ $((k%4)) = 0 ] && wait; done; wait
