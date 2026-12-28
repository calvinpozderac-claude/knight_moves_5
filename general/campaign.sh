#!/usr/bin/env bash
# One short run of the general search for every kind of tour, each with a fresh network, so that no kind is pulled towards another.
#   general/campaign.sh OUT KINDS_DIR FIRST LAST HOURS THREADS       (KINDS_DIR from clusters.py)      stop: touch OUT/STOP
# OUT/results.txt gets one line per kind: where it began and where it ended.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$1 KINDS=$2 FIRST=$3 LAST=$4 HOURS=$5 THREADS=$6
mkdir -p "$OUT"
for f in $(ls "$KINDS"/*.txt | sort | sed -n "$((FIRST + 1)),$((LAST + 1))p"); do
  [ -e "$OUT/STOP" ] && break
  n=$(basename "$f" .txt); D="$OUT/$n"
  [ -e "$D/log.txt" ] && continue
  bash general/run.sh "$D" "$HOURS" --threads "$THREADS" --start "$f" --main 0.6 --slope 20 --stall 2500 --whim 0.2 --style 0.2 --strata 0.3 --wild 0.02 --themes 20000 --seed "$((RANDOM + 1))"
  sleep 30
  until grep -q " end: best" "$D/log.txt" 2>/dev/null; do sleep 5; [ -e "$OUT/STOP" ] && touch "$D/STOP"; done
  touch "$D/STOP"
  echo "$(date '+%m-%d %H:%M') kind $n: $(grep ' end: best' "$D/log.txt" | sed 's/.*best //')" >> "$OUT/results.txt"
  sleep 8
done
echo "$(date '+%m-%d %H:%M') campaign finished" >> "$OUT/results.txt"
