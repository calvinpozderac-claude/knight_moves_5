#!/usr/bin/env bash
# selfscan.sh FROM TO SCANHOURS SECONDS BAR : the scan with a fixed bar and its two networks learn from each other. Round r: scan xs<r> with the networks X<r> (patterns in the order of the last scan, the closest first),
# lessons xl<r> about the questions of fitter.h on its near misses, new networks X<r+1>, test on boards that are in no lesson. NAMES: file for the first round.   stop: touch runs/plans/pt/selfscan.STOP
cd /home/calvinpozderac/code/knight_moves_5
P=runs/plans/pt W=runs/plans/wl
for r in $(seq $1 $2); do
  [ -e $P/selfscan.STOP ] && exit
  n=$((r + 1))
  if [ $r != $1 ] || [ -z "$NAMES" ]; then
    NAMES=$P/names_x$r.txt
    python3 - $P/xs$((r - 1)).scan $NAMES <<'PY'
import sys
rows=[l.rstrip('\n').split('\t') for l in open(sys.argv[1])]
rows.sort(key=lambda c:(int(c[11]),-int(c[12]),-int(c[0])))
rows=[c for c in rows if len(c[9])>20]
open(sys.argv[2],'w').write(';'.join(c[9] for c in rows if int(c[11])<30 or float(c[2])<.5)[:3000000].rsplit(';',1)[0]+'\n')
PY
  fi
  [ -e $P/xs$r.scan ] || NETS=X$r T=${SCANT:-22} STARTS=0 WALKS=${WALKS:-40} WAYFIX=${WAYFIX:-30} MOSTTIME=${MOSTTIME:-4} NEARMOST=5 NEARPER=${NEARPER:-250} SPREADAFTER=30 NEAR=${NEAR:-130} UNIT=5 LOOK=3 FIRSTSHARE=${FIRST:-.5} BIN=${BIN:-patterns_n} bash $P/bar.sh xs$r $3 $5 $NAMES > /dev/null 2>&1
  echo "== round $r $(date +%H:%M): $(awk -F'\t' '{print $12}' $P/xs$r.scan | sort -n | uniq -c | head -8 | awk '{printf "%s with %s, ", $1, $2}') legal: $(cut -f1 $P/xs$r.scan | sort -nr | head -1)"
  awk -F'\t' '$12<=2' $P/xs$r.scan | sort -t$'\t' -k12,12n -k13,13nr | awk -F'\t' '{print "   " $12" "$13" "$3" min, legal "$1" "$10}' | head -20
  [ -e $P/selfscan.STOP ] && exit
  PAIRS=""; for k in $r $((r - 1)) $((r - 2)); do [ -s $P/xs$k.near ] && PAIRS="$PAIRS,../runs/plans/pt/xs$k.near"; done
  [ -e $W/xl$r.walks ] || PUPIL=0 FITTEACHER=${TEACHER:-400} BIN=${LAB:-patterns_l} bash $P/fitlab.sh lessons ../runs/plans/wl/xl$r ${SCANT:-22} X$r,${TEACHERS:-V2,Q6} $4 ${PAIRS#,},$EXTRAPAIRS > $W/xl$r.log 2>&1
  echo "   lessons: $(tail -n 1 $W/xl$r.log | cut -c1-160)"
  A=""; B=""; for k in $((r - 3)) $((r - 2)) $((r - 1)) $r; do [ -e $W/xl$k.ways ] && A="$A $W/xl$k.ways" && B="$B $W/xl$k.walks"; done
  (MOST=1500000 bash $W/train.sh ways $P/wayX$r.net $W/wayX$n.net ${EPOCHS:-8} $A $OLDWAYS | sed 's/^/   ways: /') &
  MOST=1500000 bash $W/train.sh walks $P/walkX$r.bin $W/walkX$n.bin ${EPOCHS:-8} $B $OLDWALKS | sed 's/^/   walks: /'
  wait
  cp $W/wayX$n.net $P/; cp $W/wayX$n.net.more $P/; cp $W/walkX$n.bin $P/; cp $W/walkX$n.bin.more $P/
  LABWIDTHS=30,120 BIN=${LAB:-patterns_l} bash $P/fitlab.sh test ${SCANT:-22} X$n 400 ../runs/plans/pt/xs$r.near 2>&1 | grep network | sed "s/network 0/X$n/;s/^/   /" | cut -c1-150
done
