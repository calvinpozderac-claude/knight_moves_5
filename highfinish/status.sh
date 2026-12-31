#!/bin/bash
# status.sh: tours and designs by height for every island, last line of each log, new maxima
cd "$(dirname "$0")"; cat found/NEW_MAXIMUM.log 2>/dev/null
for d in islands/*/; do n=$(basename $d); echo "== $n"; for x in 23 24 25 26 27; do r=$(python3 fam.py $x $d/runs/plans.txt | tail -1); case "$r" in 0*) ;; *) echo "   height $x: $r";; esac; done; grep "s best" $d/runs/plan.log 2>/dev/null | tail -1 | grep -o -E "^[^|]*|X=[0-9]+ won [0-9]+|lowest [0-9.]+" | tr '\n' ' '; echo; done
