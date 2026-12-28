#!/usr/bin/env bash
# Starts a general search with its trainer, inside the shared limits of scripts/in_slice.sh.
#   general/run.sh DIR HOURS [options of evolve]          stop: touch DIR/STOP
set -euo pipefail
cd "$(dirname "$0")/.."
D=$1 H=$2; shift 2
mkdir -p "$D/lessons"
nohup bash scripts/in_slice.sh --mem 6G .venv/bin/python general/train.py "$D" --minutes "$(python3 -c "print($H*60+3)")" ${TRAIN:-} >> "$D/train.out" 2>&1 &
nohup bash scripts/in_slice.sh --mem 8G "${EVOLVE:-general/build/evolve}" --out "$D" --hours "$H" "$@" >> "$D/out.txt" 2>&1 &
