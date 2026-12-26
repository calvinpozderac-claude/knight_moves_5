#!/usr/bin/env bash
# Self-improving beam search (2026-12-24): N single-threaded beam workers (build/vbeam) in the governed km5.slice plus the
# GPU trainer (tools/vtrain.py). Stop: touch RUN/STOP.
# Usage: bash scripts/vb_run.sh RUN N_WORKERS "worker options" ["trainer options"]
set -euo pipefail
cd "$(dirname "$0")/.."
R=$1; N=$2; OPT=$3; TOPT=${4:-}
mkdir -p "$R/samples" "$R/logs"
[ -x build/vbeam ] || g++ -O3 -march=native -ffast-math -std=c++17 -pthread -o build/vbeam src/vbeam.cpp
if [ "$TOPT" != "none" ]; then
  nohup nice -n 5 .venv/bin/python ${TRAINER:-tools/vtrain.py} --run "$R" $TOPT > "$R/logs/train.out" 2>&1 &
fi
nohup bash scripts/in_slice.sh --mem 16G bash -c '
  R=$1; N=$2; shift 2
  for i in $(seq 0 $((N - 1))); do build/vbeam --run "$R" --net "$R/net.bin" --id "$i" --seed $((RANDOM * 32768 + RANDOM + i)) "$@" > "$R/logs/w$i.log" 2>&1 & done
  wait' _ "$R" "$N" $OPT > "$R/logs/launch.out" 2>&1 &
echo "$R started"
