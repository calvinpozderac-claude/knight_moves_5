#!/usr/bin/env bash
# fitlab.sh test THREADS NETS CASES FILES         NETS=F1,F2,..   FILES: NAME.near of scans (from aimlns/, separated by commas)
# fitlab.sh lessons NAME THREADS NETS SECONDS FILES       lessons go to NAME.ways and NAME.walks (from aimlns/)
# environment: LABWIDTHS, ONLYKIND, FITTEACHER, LEAST, MOSTOVER, STARTS, BIN
cd /home/calvinpozderac/code/knight_moves_5
export LINE_LEVELS=3 STORE_DIR=../runs/plans/pt/x/none BIN=${BIN:-patterns_l}
if [ "$1" = test ]; then
  export FITLAB=test T=$2 CASES=$4 FITPAIRS=$5
  bash runs/plans/pt/solve2.sh lab_test_$$ $3 2
else
  export FITLAB=$2 T=$3 FITPAIRS=$6
  bash runs/plans/pt/solve2.sh lab_$(basename $2) $4 $(python3 -c "print($5/3600)")
fi
