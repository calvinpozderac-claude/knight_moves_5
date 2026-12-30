#!/usr/bin/env bash
# scan.sh NAME HOURS FILES: whole tours for many patterns side by side (SCAN in patterns.cpp); FILES: tours (from aimlns/, separated by commas), e.g. ../runs/plans/wl/stored.tours
# environment: SCANMOST, SCANLEAST, SCANBLIND, SPREADMOST, NEAR, EXPLORE, UNIT, LEAST, MARGIN, WAYS, WALKS, ROOM, T, NETS, CUT
cd /home/calvinpozderac/code/knight_moves_5
export SCAN=$3 LINE_LEVELS=3 CUT=${CUT:-10383} T=${T:-22} STORE_DIR=../runs/plans/pt/x/none BIN=${BIN:-patterns_g}
bash runs/plans/pt/solve2.sh $1 ${NETS:-F1,F2,F3} $2 > runs/plans/pt/$1.log 2>&1
tail -n 1 runs/plans/pt/$1.log | cut -c1-600
