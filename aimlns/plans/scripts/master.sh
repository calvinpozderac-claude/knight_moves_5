#!/usr/bin/env bash
# master.sh NAME HOURS: the scan of all known patterns, all sets of dance squares with the best groups, and their neighbours. Tours of all scans: scan_all.tours
cd /home/calvinpozderac/code/knight_moves_5
export ALLSETS="ULLUUULULLLLLLL LLU -6/-7;ULLUUULULLLLULL LLU -6/-7;ULLLUULULLLLLLL LLU -6/-7;ULULUULULLLLLLL LLU -6/-7;ULUUUULULLLLLLL LLU -6/-7;ULUULLUULLLLLLL LLU -4/-5;ULLUUULULLLLLLL LLU -7/-8;ULLUUULULLLLLLL LUU -7/-8"
export KEPT=16 WAYS=${WAYS:-120} WALKS=${WALKS:-50} ROOM=250 SCANLEAST=9900 SPREADMOST=${SPREADMOST:-8000} NEAR=${NEAR:-80} LEAST=10000 COUNTS=1 BIN=${BIN:-patterns_s3}
bash runs/plans/pt/scan.sh $1 $2 ../runs/plans/wl/stored.tours,../runs/plans/pt/x/class0.tours,../runs/plans/pt/scan_all.tours
cat runs/plans/pt/$1.tours >> runs/plans/pt/scan_all.tours
grep "\*\*\*" runs/plans/pt/$1.log | cut -c1-60
