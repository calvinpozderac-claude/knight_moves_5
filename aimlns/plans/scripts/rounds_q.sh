#!/usr/bin/env bash
# rounds_q.sh FROM TO SECONDS : walk network for the questions of fitter.h, one round after the other: lessons with the newest network walkQ<r> as pupil and the older ones as teachers (fitlab.sh), training, test on
# boards that are in no lesson. Round r makes Q<r+1> from Q<r>. PAIRS: files of near misses and stored tours.   stop: touch runs/plans/wl/rounds_q.STOP
cd /home/calvinpozderac/code/knight_moves_5
P=runs/plans/pt W=runs/plans/wl
export PAIRS=${PAIRS:-../runs/plans/pt/br3.near,../runs/plans/pt/st_near.near,../runs/plans/pt/c1c.near,../runs/plans/pt/c1d.near,../runs/plans/pt/c1e.near,../runs/plans/pt/c2a.near,../runs/plans/pt/c2b.near}
for r in $(seq $1 $2); do
  [ -e $W/rounds_q.STOP ] && exit
  n=$((r + 1))
  [ -e $W/q$r.walks ] || env -u TEACHER PUPIL=0 ONLYKIND=13 FITTEACHER=${TEACHER:-500} bash $P/fitlab.sh lessons ../runs/plans/wl/q$r ${T:-22} Q$r,${TEACHERS:-F1,F2} $3 $PAIRS > $W/q$r.log 2>&1
  echo "== round $r $(date +%H:%M): $(tail -n 1 $W/q$r.log | cut -c1-160)"
  L=""; for k in $((r - 3)) $((r - 2)) $((r - 1)) $r; do [ -e $W/q$k.walks ] && L="$L $W/q$k.walks"; done
  MOST=${MOST:-1500000} bash $W/train.sh walks $P/walkQ$r.bin $W/walkQ$n.bin ${EPOCHS:-10} $L $EXTRA
  cp $W/walkQ$n.bin $P/; cp $W/walkQ$n.bin.more $P/; cp $P/wayF1.net $P/wayQ$n.net; cp $P/wayF1.net.more $P/wayQ$n.net.more
  ONLYKIND=13 LABWIDTHS=30,60,250 bash $P/fitlab.sh test 22 Q$n,F2 300 $PAIRS 2>&1 | grep network | sed "s/network 0/Q$n/;s/network 1/F2/" | cut -c1-150
done
