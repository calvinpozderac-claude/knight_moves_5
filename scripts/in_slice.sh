#!/usr/bin/env bash
# Run a command inside km5.slice, whose CPUQuota scripts/thermal_gov.py holds at a CPU temperature target. Everything
# started this way shares one thermal limit. The governor is started on first use (runs/gov/gov.json: live target/min/max).
# Usage: bash scripts/in_slice.sh [--mem 20G] COMMAND...
set -euo pipefail
cd "$(dirname "$0")/.."
MEM=20G; if [ "${1:-}" = "--mem" ]; then MEM=$2; shift 2; fi
mkdir -p runs/gov
systemctl --user start km5.slice
if ! systemctl --user -q is-active km5-gov.service; then
  systemctl --user reset-failed km5-gov.service 2>/dev/null || true
  systemd-run --user -q --unit=km5-gov --working-directory="$PWD" "$PWD/.venv/bin/python" scripts/thermal_gov.py --unit km5.slice \
    --target 84 --min 400 --max 1600 --start 600 --step 100 --period 5 --control runs/gov/gov.json --log runs/gov/gov.log
fi
exec systemd-run --user -q --scope --expand-environment=no --slice=km5.slice -p MemoryMax="$MEM" -p MemorySwapMax=0 nice -n 5 "$@"
