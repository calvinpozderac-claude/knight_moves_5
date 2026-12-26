#!/usr/bin/env bash
# Wide beams from many cut points of one tour with several blends of the learned and the analytic value (16 threads).
# Usage: bash scripts/vb_scan.sh TOUR_FILE NET.bin OUT_DIR WTOT "K0 K0 ..." "BETA BETA ..."
cd "$(dirname "$0")/.."; T=$1; N=$2; O=$3; W=$4; mkdir -p "$O"
printf "%-9s" "from"; for b in $6; do printf "%7s" "$b"; done; echo
for k in $5; do printf "%-9s" "$k"; for b in $6; do
  r=$(bash scripts/in_slice.sh build/vbeam --pool "$T" --k0 "$k" "$k" --run "$O" --net "$N" --beta "$b" --distc 30 --dmax 10 --W 300 --Wtot "$W" --threads 16 --beams 1 --seed $((RANDOM)) --nsmp 0 --multi 0 --topn 3 --id "$k" --minT 9700 --dancew 0.4 | grep -oE "best [0-9]+ \(" | grep -oE "[0-9]+"); printf "%7s" "$r"; done; echo; done
