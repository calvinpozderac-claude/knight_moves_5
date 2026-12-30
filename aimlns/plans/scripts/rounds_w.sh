#!/usr/bin/env bash
# rounds_w.sh FROM TO SECONDS : like rounds_q.sh for the ways: wayV<r+1>.net from wayV<r>.net, lessons about the questions of fitter.h (fixed boards and open groups)
cd /home/calvinpozderac/code/knight_moves_5
P=runs/plans/pt W=runs/plans/wl
for r in $(seq $1 $2); do
  [ -e $W/rounds_w.STOP ] && exit
  n=$((r + 1))
  [ -e $W/v$r.ways ] || env -u TEACHER PUPIL=0 ONLYKIND=2 FITTEACHER=${TEACHER:-500} bash $P/fitlab.sh lessons ../runs/plans/wl/v$r ${T:-22} V$r,F1 $3 $PAIRS > $W/v$r.log 2>&1
  echo "== round $r $(date +%H:%M): $(tail -n 1 $W/v$r.log | cut -c1-160)"
  L=""; for k in $((r - 3)) $((r - 2)) $((r - 1)) $r; do [ -e $W/v$k.ways ] && L="$L $W/v$k.ways"; done
  MOST=${MOST:-1500000} bash $W/train.sh ways $P/wayV$r.net $W/wayV$n.net ${EPOCHS:-10} $L $EXTRA
  cp $W/wayV$n.net $P/; cp $W/wayV$n.net.more $P/; cp $P/walkV$r.bin $P/walkV$n.bin; cp $P/walkV$r.bin.more $P/walkV$n.bin.more
  ONLYKIND=2 LABWIDTHS=15,30,120 bash $P/fitlab.sh test 22 V$n,F1 300 $PAIRS 2>&1 | grep network | sed "s/network 0/V$n/;s/network 1/F1/" | cut -c1-150
done
