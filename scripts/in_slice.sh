#!/usr/bin/env bash
# Run a command inside km5.slice, whose CPUQuota scripts/thermal_gov.py holds at a CPU temperature target. Everything
# started this way shares one thermal limit. The governor is started on first use (runs/gov/gov.json: live target/min/max).
# Usage: bash scripts/in_slice.sh [--mem 20G] COMMAND...
set -euo pipefail
cd "$(dirname "$0")/.."
MEM=20G; if [ "${1:-}" = "--mem" ]; then MEM=$2; shift 2; fi
mkdir -p runs/gov
# 12 of the 16 cores (24 threads), six on each chiplet of the 9950X: never more than 75 % of the machine, and an even heat load.
# With all threads on one chiplet its sensor (Tccd) reached 92 C while Tctl still read 84.
# Small jobs: KM5_CPUS=8-13,24-29 keeps them on the second chiplet; left alone, Linux puts them all on the first one, which gets too hot.
CPUS=${KM5_CPUS:-0-5,8-13,16-21,24-29}; [ "$(nproc --all)" -ge 32 ] || CPUS=0-$(($(nproc --all) - 1))
systemctl --user start km5.slice
# the limit for all jobs together; --mem is the one for this job
systemctl --user set-property --runtime km5.slice MemoryMax="${KM5_MEM:-18G}" MemorySwapMax=0
if ! systemctl --user -q is-active km5-gov.service; then
  systemctl --user reset-failed km5-gov.service 2>/dev/null || true
  systemd-run --user -q --unit=km5-gov --working-directory="$PWD" "$PWD/.venv/bin/python" scripts/thermal_gov.py --unit km5.slice \
    --target 84 --min 400 --max 1600 --start 600 --step 100 --period 5 --control runs/gov/gov.json --log runs/gov/gov.log
fi
# Jobs that start at the same moment make the temperature jump (96 C for a few seconds on 2026-12-27), so they start one after another, 8 seconds apart.
exec 9> runs/gov/start.lock
flock 9
last=$(cat runs/gov/last_start 2>/dev/null || echo 0); now=$(date +%s)
[ $((now - last)) -lt 8 ] && sleep $((8 - now + last))
date +%s > runs/gov/last_start
# While the jobs so far use much less than the quota allows, the governor has raised it, and a new job would start at full
# power before the sensors catch up (95 C on one chiplet for a moment). So the quota first drops to a little above what is in use.
use() { awk '/^usage_usec/ {print $2}' "/sys/fs/cgroup$(systemctl --user show km5.slice -p ControlGroup --value)/cpu.stat"; }
a=$(use); sleep 1; b=$(use); used=$(( (b - a) / 10000 )) quota=$(tail -1 runs/gov/gov.log 2>/dev/null | sed -n 's/.*CPUQuota \([0-9]*\)%.*/\1/p')
if [ "$used" -lt $(( ${quota:-0} * 7 / 10 )) ]; then
  python3 - "$used" <<'PY'
import json, os, sys, time
f = 'runs/gov/gov.json'; c = json.load(open(f)); c['kick'], c['kick_to'] = time.time(), max(600, int(sys.argv[1]) // 100 * 100 + 300)
open(f + '.new', 'w').write(json.dumps(c)); os.replace(f + '.new', f)
PY
  sleep 6   # the governor looks every 5 seconds
fi
exec 9>&-
exec systemd-run --user -q --scope --expand-environment=no --slice=km5.slice -p MemoryMax="$MEM" -p MemorySwapMax=0 nice -n 5 taskset -c "$CPUS" "$@"
