#!/usr/bin/env bash
# Many short runs of the general search from nothing, to see which kinds of tours there are. Each has its own random network and no tours to learn from.
#   general/seeds.sh OUT FIRST LAST MINUTES THREADS      stop: touch OUT/STOP
# OUT/kinds.txt gets for each run: minutes, jumps, the way up (squares), the square on which the knight first waits level with h8, and the squares of the dance in their order.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=$1 FIRST=$2 LAST=$3 MIN=$4 THREADS=$5
mkdir -p "$OUT"
for ((s = FIRST; s <= LAST; s++)); do
  [ -e "$OUT/STOP" ] && break
  D="$OUT/seed$s"
  [ -e "$D/log.txt" ] && continue
  bash general/run.sh "$D" "$(python3 -c "print($MIN/60)")" --threads "$THREADS" --seed "$((s * 7919 + 13))" --strata 0.3 --style 0.2 --whim 0.15 --themes 9500 --stall 2500
  sleep 30
  until grep -q " end: best" "$D/log.txt" 2>/dev/null; do sleep 5; [ -e "$OUT/STOP" ] && touch "$D/STOP"; done
  touch "$D/STOP"
  echo "seed $s: $(python3 general/kind.py "$D/best.txt")" >> "$OUT/kinds.txt"
  sleep 8
done
echo "$(date '+%m-%d %H:%M') finished" >> "$OUT/kinds.txt"
