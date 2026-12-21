#!/usr/bin/env bash
# Restart portfolio (2026-12-20/21; user: "we often make progress early with new ideas/resetting but then plateau ... try
# many new ideas"). tools/portfolio.py runs fresh 40-min episodes in 2 lanes x 16 threads (lane i = CPUs 16i..16i+15, one
# SMT sibling of every core), each a drawn idea (IDEAS in tools/portfolio.py; live weights in RUN/weights.json) seeded with
# the current frontier, the family bests, or near-record tours with another dance; records are verified and saved at once.
# Everything (orchestrator and episodes) runs in km.slice, whose CPUQuota scripts/thermal_gov.py holds at a Tctl target.
# No quota kicks and no maxsink at episode changes (both caused Tctl spikes; see README "Thermal lessons").
# Usage: bash scripts/portfolio_run.sh RUN_DIR [HOURS] [TARGET_C]
set -euo pipefail
cd "$(dirname "$0")/.."
R=${1:-runs/portfolio1}; H=${2:-14}; TGT=${3:-84}
mkdir -p "$R"
make build/snrpa >/dev/null
[ -f "$R/gov.json" ] || echo "{\"target\": $TGT, \"max\": 3200}" > "$R/gov.json"
nohup .venv/bin/python scripts/thermal_gov.py --unit km.slice --target "$TGT" --min 400 --max 3200 --step 200 --period 10 \
    --control "$R/gov.json" --log "$R/gov.log" > /dev/null 2>&1 &
sleep 2
U=km-$(basename "$R")-orch
systemctl --user reset-failed "$U.scope" 2>/dev/null || true
nohup systemd-run --user --scope --slice=km.slice --unit="$U" -p MemorySwapMax=0 nice -n 5 \
    .venv/bin/python tools/portfolio.py --run "$R" --lanes 2 --threads 16 --minutes 40 --hours "$H" >> "$R/stdout.txt" 2>&1 &
echo "$R"
