#!/usr/bin/env bash
# Rule-aware AZ tree (src/mz3.cpp + nnastar/azrule.py) ALONE on the whole machine (2026-12-21, user: "do option 1. Make
# sure temps stay below 92"). This is the method that found the 9,497 dance (runs/azr1, 2026-12-15, cycle 2), which
# every later record kept. Settings are azr1's: 20-min tree phases, 12-min round pushes, moderate exploration
# (CPUCT 4, noise 0.25, spread 0.4), fresh tree every cycle. Added: an exploration ramp, 10% per round without a record.
# Imports, built by hand into RUN/import:
#   - the rules tours and the 188 family bests;
#   - 300 distinct climbs of the 9,499 line;
#   - 423 tours >= 9,000 whose last 30 moves differ from the record's ending (best 9,493).
# Network: azr3's last model.
# Thermal: the tree runs 20 threads; a round push runs 12 LNS processes on one SMT sibling of 12 cores.
# scripts/thermal_gov.py holds the scope at Tctl 86 with small quota steps (100%, min 1200%; big cuts spike Tctl).
# azrule's own pause governors are only a safety net at 90 C.
# Usage: bash scripts/azrule_run.sh RUN_DIR [HOURS] [TARGET_C]
set -euo pipefail
cd "$(dirname "$0")/.."
R=${1:-runs/azr4}; H=${2:-6}; TGT=${3:-86}
U=$(basename "$R")
make build/libmz3.so >/dev/null
for b in build/rplns build/rulelns; do [ -x "$b" ] || { echo "missing $b (built by hand: see README)"; exit 1; }; done
systemctl --user reset-failed "$U.scope" 2>/dev/null || true
nohup systemd-run --user --scope --unit="$U" -p MemoryMax=22G -p MemorySwapMax=0 -p CPUQuota=1600% nice -n 5 \
  .venv/bin/python -m nnastar.azrule --run "$R" --init-model runs/azr3/model.pt --seed 31 --hours "$H" \
  --import-tours data/tours/rules_*.txt "$R"/import/families.txt "$R"/import/record_line.txt "$R"/import/other_endings.txt \
  --best-tours data/tours/rules_*.txt --best-frac 0.1 \
  --push-rows-init runs/azr1/push*/pool.txt runs/azr2/push*/pool.txt runs/azr3/push*/pool.txt \
  --push-methods rmix --push-pool-margin 100000 --push-threads 12 --push-cpus 0-5,8-13 \
  --push-top 3 --push-div 40 --push-div-end 60 --donor-mode diverse \
  --push-cpu-temp 90 --push-az-cpu-temp 90 --fresh-tree --guard 0 \
  --games 2048 --sims 384 --threads 20 --max-nodes 150e6 --gpu-util 75 --gpu-temp 76 --cpu-temp 90 --q-cap 300 \
  --cpuct 4 --dir-eps 0.25 --cpuct-sigma 0.4 --explore-cpuct 4 --explore-dir-eps 0.25 --explore-sigma 0.4 --ramp-step 0.1 \
  --first-train-min 20 --train-every-min 20 --round-push-min 12 --push-first-min 0 --push-frac-rounds 2 \
  > "$R/stdout.txt" 2>&1 &
sleep 3
echo "{\"target\": $TGT, \"max\": 3200, \"min\": 1200}" > "$R/gov.json"
nohup .venv/bin/python scripts/thermal_gov.py --unit "$U.scope" --target "$TGT" --min 1200 --max 3200 --start 1600 \
    --step 100 --period 10 --control "$R/gov.json" --log "$R/gov.log" > /dev/null 2>&1 &
echo "$R"
