#!/usr/bin/env bash
# Runs of the general search that get the beginning of a tour and nothing else: a random network, and no tours to learn from.
#   general/climbs.sh OUT START_FILE FIRST LAST MINUTES THREADS      START_FILE: a tour, and in the next line how many of its jumps are played (see KM5_START in src/rules.h)
# The tours that it writes begin after these jumps.      stop: touch OUT/STOP
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$1 START=$(realpath "$2") FIRST=$3 LAST=$4 MIN=$5 THREADS=$6
mkdir -p "$OUT"
export KM5_START=$START
for ((s = FIRST; s <= LAST; s++)); do
  [ -e "$OUT/STOP" ] && break
  D="$OUT/$(basename "$START" .txt)_$s"
  [ -e "$D/log.txt" ] && continue
  bash general/run.sh "$D" "$(python3 -c "print($MIN/60)")" --threads "$THREADS" --seed "$((s * 104729 + 7))" --strata 0.3 --style 0.2 --whim 0.15 --themes 9500 --stall 2500
  sleep 30
  until grep -q " end: best" "$D/log.txt" 2>/dev/null; do sleep 5; [ -e "$OUT/STOP" ] && touch "$D/STOP"; done
  touch "$D/STOP"
  echo "$(date '+%m-%d %H:%M') $(basename "$D"): $(grep ' end: best' "$D/log.txt" | sed 's/.*best //')" >> "$OUT/results.txt"
  sleep 8
done
