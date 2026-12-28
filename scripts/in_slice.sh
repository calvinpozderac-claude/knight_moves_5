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
# A new job starts at full power before the sensors catch up (95 C on one chiplet for a moment, and 93 C when one job took over from another). So every start
# first drops the quota to at most 800 %, or to a little above what is in use if that is less; the governor then raises it again step by step.
use() { awk '/^usage_usec/ {print $2}' "/sys/fs/cgroup$(systemctl --user show km5.slice -p ControlGroup --value)/cpu.stat"; }
a=$(use); sleep 1; b=$(use); used=$(( (b - a) / 10000 )) quota=$(tail -1 runs/gov/gov.log 2>/dev/null | sed -n 's/.*CPUQuota \([0-9]*\)%.*/\1/p')
if [ "${quota:-0}" -gt 600 ]; then
  python3 - "$used" <<'PY'
import json, os, sys, time
f = 'runs/gov/gov.json'; c = json.load(open(f)); c['kick'], c['kick_to'] = time.time(), max(600, min(800, int(sys.argv[1]) // 100 * 100 + 300))
open(f + '.new', 'w').write(json.dumps(c)); os.replace(f + '.new', f)
PY
  sleep 6   # the governor looks every 5 seconds
fi
exec 9>&-
# A few threads at full turbo heat one chiplet to 95 C within seconds, while the quota for all jobs does not even touch them. So every job also has a limit of
# its own: 65 % of a processor for each of its threads (in slices of 10 ms). KM5_THREADS says how many it has; otherwise the last --threads N of the command
# counts, 1 for the training of a walk network, or 8.
T=${KM5_THREADS:-$(printf '%s ' "$@" | grep -oE -- '--threads[ =][0-9]+' | tail -1 | grep -oE '[0-9]+$' || true)}
case " $* " in *walklab*" tune "*) T=${KM5_THREADS:-1};; esac
exec systemd-run --user -q --scope --expand-environment=no --slice=km5.slice -p MemoryMax="$MEM" -p MemorySwapMax=0 -p CPUQuota=$((${T:-8} * 65))% -p CPUQuotaPeriodSec=10ms \
  nice -n 5 taskset -c "$CPUS" "$@"
