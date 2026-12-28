#!/usr/bin/env bash
# selfloop.sh NAME ROUNDS MINUTES START.tsv NETS_DIR : rounds of the fast search for one kind of tour, each followed by lessons for the walk network from its own boards.
# Environment: E exchanges (1), GIFT price of a bought visit (0: none), MINY least value of a lesson (2.0), MIX options for walklab2 rank (--exchanges 1), ARGS more options
# for boards, THREADS (18), WIDTHS (25,80,300).      stop: touch runs/cb/NAME.STOP
cd /home/calvinpozderac/code/knight_moves_5
N=$1 ROUNDS=$2 MIN=$3 START=$4 D=$5
E=${E:-1} GIFT=${GIFT:-0} MINY=${MINY:-2.0} MIX=${MIX:---exchanges 1} THREADS=${THREADS:-18} WIDTHS=${WIDTHS:-25,80,300}
LOG=runs/cb/$N.loop
for ((n = 1; n <= ROUNDS; n++)); do
  [ -e runs/cb/$N.STOP ] && break
  R=runs/cb/$N$n; mkdir -p $R
  P=$([ $n -gt 1 ] && echo runs/cb/$N$((n - 1)) || echo ${MERGENETS:-runs/cb/hop4})
  for f in net.bin merge1.bin merge2.bin; do cp --update=none $P/$f $R/; done
  bash scripts/in_slice.sh bash -c "cd aimlns; WALK_EXCHANGES=$E WALK_GIFT=$GIFT WALK_GIFTS=6 DATA=../$D ./build/rejudge ../$R.start.tsv 16 300 $(for x in $START; do echo ../$x; done | tr '\n' ' ')" >> $LOG 2>&1
  head -4000 $R.start.tsv > $R.s.tsv
  echo "$(date '+%m-%d %H:%M') round $n: network $D" >> $LOG
  E=$E WALK_GIFT=$GIFT WALK_GIFTS=5 BOARD_WIDTHS=$WIDTHS DATA=../$D BIN=./build/boards27 nohup bash runs/cb/start2.sh $N$n --threads $THREADS --openings ../runs/cb/climbs/open_plus.txt --fair 0.2 --open 5 --fast 1 --hours $(python3 -c "print($MIN/60)") \
    --archive-share 0.4 --main-share 0.3 --learn 0.15 --new 0.35 --kinds 1500 --breaks 0 --stall 2500 --floor 9500 --reroute ${REROUTE:-1000000} --reroute-below 12 --reroute-walks 40 --reroute-keep 800 --reroute-extra 1 --seed $((n + 40)) $ARGS ../$R.s.tsv > /dev/null 2>&1 < /dev/null &
  b=$!
  sleep $((MIN * 60 - 320)); touch $R/STOP; wait $b      # the samples are written at the end
  bash scripts/in_slice.sh --mem 4G bash -c "cd aimlns && WALK_EXCHANGES=$E WALK_GIFT=$GIFT WALK_GIFTS=6 ./build/walklabg rank ../$R/samples2.bin ../runs/cb/giftnet/$N$n.bin --net ../$D/walknet2.bin --old ../runs/cb/data5/walknet.bin --seconds 270 --width 2000 --min $MINY $MIX --threads 18 --teach 0 --seed $n" >> $LOG 2>&1
  T=runs/cb/data_$N$n; mkdir -p $T; cp --update=none $D/* $T/; cp $D/walknet2.bin $T/walknet2b.bin
  bash scripts/in_slice.sh --mem 5G bash -c "cd aimlns && ./build/walklabg tune ../runs/cb/giftnet/$N$n.bin --net ../$D/walknet2.bin --out ../runs/cb/giftnet/$N$n.net --epochs 5 --rate 3e-4" >> $LOG 2>&1
  cp runs/cb/giftnet/$N$n.net $T/walknet2.bin
  [ $n -gt 1 ] && : > runs/cb/giftnet/$N$((n - 1)).bin
  D=$T START="$R/archive.tsv $R/niches.tsv"
  echo "$(date '+%m-%d %H:%M') round $n: best $(tail -5 $R/log.txt | grep -o 'top [0-9 ]*' | tail -1); $(grep 'bought\|\*\*\*' $R/log.txt | tail -1 | cut -c16-90)" >> $LOG
done
echo "$(date '+%m-%d %H:%M') $N finished" >> $LOG
