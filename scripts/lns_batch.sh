#!/usr/bin/env bash
# Run whole-tour LNS (build/rulelns_fb, rule gt) on every DIR/s*.txt for SEC seconds, one process each, in the governed slice.
# Usage: bash scripts/lns_batch.sh DIR SEC [T0]
cd "$(dirname "$0")/.."; D=$1; SEC=$2; T0=${3:-60}
bash scripts/in_slice.sh bash -c 'D=$1; SEC=$2; T0=$3; for f in $D/s*.txt; do b=${f%.txt}; build/rulelns_fb --rule gt --tours $f --start $f --xover 0 --budget 400000 --dmax 8 --pdmax 4 --rmax 8 --wide 8 --skel 0.5 --reroute 0.05 --t0 $T0 --free 4 --fsp 1 --seed $RANDOM --time $SEC --focus 20 190 0 --out $b.best > $b.log 2>&1 & done; wait' _ "$D" "$SEC" "$T0"
