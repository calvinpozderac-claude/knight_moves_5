#!/bin/bash
# island.sh NAME THREADS SECONDS MODE [START]: one independent search with its own pools in islands/NAME/runs
#   MODE new: different tours one level BELOW the target (more designs to climb from); solved designs are retired
#   MODE up:  the target itself, from the tours one level below and from near-solutions
#   START saved: begin with the saved near-solutions; fresh (default): begin with an empty pool of near-solutions
# The target is one level above the highest tour in tours/ or found/. Tours that any island finds at the top two levels are shared through found/.
H="$(cd "$(dirname "$0")" && pwd)"; NAME=$1 TH=$2 SECS=$3 MODE=$4 START=${5:-fresh}; D="$H/islands/$NAME"; mkdir -p "$D/runs" "$H/found"; cd "$D"; touch runs/plans.txt runs/routed.txt
top() { { ls "$H/tours" | grep -o -E '[0-9]+'; cat "$H"/found/*.txt runs/plans.txt 2>/dev/null | cut -d' ' -f1; } | grep -E '^[0-9]+$' | sort -n | tail -1; }
[ -f runs/base.txt ] || zcat "$H/seeds/tours.txt.gz" | awk -v s=$RANDOM$RANDOM 'BEGIN{srand(s)} rand()<'"${SHARE:-.6}" > runs/base.txt      # every island starts from another part of the known tours
[ "$START" = saved ] && [ ! -f runs/elite.txt ] && zcat "$H/seeds/near.txt.gz" | awk -v s=$RANDOM$RANDOM 'BEGIN{srand(s)} rand()<'"${SHARE:-.6}" > runs/elite.txt
END=$((SECONDS+SECS)); PART=${PART:-600}; nice python3 "$H/router.py" $SECS 24 >> runs/router.log 2>&1 & RP=$!; trap 'kill $RP 2>/dev/null; pkill -P $$ 2>/dev/null' EXIT
while [ $SECONDS -lt $END ]; do
  T=$(($(top)+1)); L=$((END-SECONDS)); P=$((L<PART?L:PART)); [ $P -lt 10 ] && break
  cat runs/base.txt runs/plans.txt "$H"/found/*.txt 2>/dev/null | grep -E "^($((T-3))|$((T-2))|$((T-1))|$T) " | sort -u > runs/seed.txt; [ -f runs/elite.txt ] && export ELITE=1 || unset ELITE
  X=$T; [ "$MODE" = new ] && X=$((T-1))
  if [ "$MODE" = new ]; then NOPUSH=1 SAME=0 NEXT=1 STEPS=20000 BEAM=.5 "$H/plan" $P $TH $X runs/seed.txt; else SAME=.3 NEXT=1 STEPS=20000 BEAM=.4 FMAX=${FMAX:-12} "$H/plan" $P $TH $X runs/seed.txt; fi 2>&1 | grep -E "NEW|s best|solved" | tail -4 | cut -c1-2500 >> runs/plan.log
  [ $SECONDS -lt $END ] && WK=$TH TOURN=3 python3 "$H/sweep.py" $X '[(0,3,4,4,30),(8,3,4,3,30),(16,2,3,3,40)]' $((P/4)) runs/elite.txt 7 2>&1 | cut -c1-2500 >> runs/sweep.log
  grep -E "^($((T-1))|$T|$((T+1))) " runs/plans.txt | sort -u > "$H/found/$NAME.tmp"; mv "$H/found/$NAME.tmp" "$H/found/$NAME.txt"
  N=$(top); [ "$N" -ge "$T" ] && for x in $(seq $T $N); do grep -h "^$x " runs/plans.txt | head -1 | sed "s/^$x //" > runs/best.txt; [ -s runs/best.txt ] && python3 "$H/check.py" runs/best.txt > runs/best_check.txt && echo "$(date +%F_%T) $NAME $x: $(cat runs/best_check.txt | tr '\n' ' ')" >> "$H/found/NEW_MAXIMUM.log"; done
done
