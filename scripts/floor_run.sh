#!/usr/bin/env bash
# Floor-first search (tools/floor_search.py, 2026-12-21): rule-aware LNS with a bonus per unit of floor descent, looking for
# the first rule-valid tour with F = 183 (the best per floor rose ~30-35 per unit up to F = 182 = 9,499).
# The driver and its single-threaded LNS jobs run in one systemd scope, pinned to one SMT sibling of all 16 cores (CPUs 0-15)
# so the jobs spread over both CCDs; scripts/thermal_gov.py holds the scope at Tctl TARGET_C with small quota steps.
# Stop: touch RUN_DIR/STOP (no new jobs; the running ones end within their time limit).
# Usage: bash scripts/floor_run.sh RUN_DIR [HOURS] [TARGET_C] [SLOTS] [floor_search.py options...]
set -euo pipefail
cd "$(dirname "$0")/.."
R=${1:-runs/floor1}; H=${2:-24}; TGT=${3:-86}; N=${4:-10}
U=$(basename "$R")
[ -x build/rulelns_fb ] || g++ -O3 -march=native -std=c++17 -o build/rulelns_fb src/rulelns.cpp
mkdir -p "$R"
systemctl --user reset-failed "$U.scope" 2>/dev/null || true
MAXQ=$(( (N + 1) * 100 )); MINQ=$(( N * 50 ))
nohup systemd-run --user --scope --unit="$U" -p MemoryMax=22G -p MemorySwapMax=0 -p CPUQuota=${MINQ}% \
  taskset -c 0-15 nice -n 5 .venv/bin/python tools/floor_search.py --run "$R" --hours "$H" --slots "$N" "${@:5}" \
  > "$R/stdout.txt" 2>&1 &
sleep 3
echo "{\"target\": $TGT, \"max\": $MAXQ, \"min\": $MINQ}" > "$R/gov.json"
nohup .venv/bin/python scripts/thermal_gov.py --unit "$U.scope" --target "$TGT" --min "$MINQ" --max "$MAXQ" --start "$MINQ" \
    --step 100 --period 10 --control "$R/gov.json" --log "$R/gov.log" > /dev/null 2>&1 &
echo "$R"
