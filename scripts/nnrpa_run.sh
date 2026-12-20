#!/usr/bin/env bash
# NRPA with a neural move policy (src/snrpa.cpp --policy nn|hybrid) on a many-core CPU plus an NVIDIA GPU.
# Written for a Ryzen 9 9950X (16 cores, 32 threads) with an RTX 5070 Ti, after scripts/setup_ubuntu.sh.
# Run it inside tmux (tmux new -s nnrpa); every log and tour lands in runs/nnrpa_<mode>_<date>/.
#
#   bash scripts/nnrpa_run.sh bench [MINUTES]   (default 60)
#     Equal-time comparison of five policies, THREADS_PER (default 6) threads each:
#       table       plain stabilized NRPA, the baseline
#       nn          the NRPA policy is the network; adapt is the same gradient, by backprop
#       nn_carry    nn, keeping each thread's network from one restart to the next
#       hybrid      table + a 32-unit network prior, trained on the CPU between restarts on this run's best tours
#       hybrid_gpu  table + a 128-unit prior trained on the GPU (tools/nrpa_prior.py) on this run's best tours
#     Every restart rebuilds the climb from the first 20-60 moves of the 9,497 tour with no warm start, so the
#     scores measure search power, not the seed. The script prints the table from tools/nnrpa_score.py at the end.
#
#   bash scripts/nnrpa_run.sh prod [HOURS]      (default 8)
#     Long search for a tour above 9,497: POLICY (default hybrid) on THREADS (default 30) threads, warm-started
#     from every rule-valid tour, anchors 15-95. For hybrid, the GPU trainer learns from every tour of 9,300+
#     the run finds (and from the seed tours) and the search reloads the prior every --every-min minutes.
#     Any tour above 9,497 shows up as "ABOVE SEED" in search.log and in best.txt; check it with
#     python3 tools/rule_check.py <file> before trusting it.
#     Knobs (environment): THREADS, POLICY (table|nn|hybrid), ANCHOR_MIN/ANCHOR_MAX (default 15/95), FRESH=1 (no warm
#     start and no seed shifts: every restart rebuilds from its anchor, which explores more than polishing the seed).
set -euo pipefail
cd "$(dirname "$0")/.."
MODE=${1:-bench}
PY=${PY:-.venv/bin/python}
[ -x "$PY" ] || PY=python3
make build/snrpa >/dev/null
RUN=runs/nnrpa_${MODE}_$(date +%m%d_%H%M)
mkdir -p "$RUN"
DON=()
for f in data/tours/rules_9*.txt data/tours/record_9[23]*.txt; do DON+=(--donor "$f:40:1"); done
TRAINER_PID=""
cleanup() { [ -n "$TRAINER_PID" ] && kill "$TRAINER_PID" 2>/dev/null || true; }
trap cleanup EXIT

if [ "$MODE" = bench ]; then
  MIN=${2:-60}; T=${THREADS_PER:-6}; SEED=data/tours/rules_9497.txt
  COMMON=(--rules --seed-tours "$SEED" "${DON[@]}" --anchor-min 20 --anchor-max 60 --level 3 --iters 100 --stab 4
          --no-init --seed-adapt 0 --time $((MIN * 60)) --threads "$T" --pool-min 0)
  echo "bench: 5 policies x $T threads for $MIN min -> $RUN"
  "$PY" tools/nrpa_prior.py --seed-tours "$SEED" --rules --rows-from "$RUN/pool_hybrid_gpu.txt" \
      --out "$RUN/prior_gpu.bin" --hidden 128 --every-min 2 > "$RUN/trainer.log" 2>&1 &
  TRAINER_PID=$!
  PIDS=()
  run() { local name=$1 rng=$2; shift 2
          build/snrpa "${COMMON[@]}" "$@" --rng "$rng" --out "$RUN/best_$name.txt" --pool "$RUN/pool_$name.txt" > "$RUN/$name.log" 2>&1 &
          PIDS+=($!); }
  run table      51 --policy table
  run nn         52 --policy nn
  run nn_carry   53 --policy nn --carry
  run hybrid     54 --policy hybrid --no-elite-seeds
  run hybrid_gpu 55 --policy hybrid --nn-hidden 128 --prior-file "$RUN/prior_gpu.bin"
  wait "${PIDS[@]}"
  python3 tools/nnrpa_score.py "$RUN"/{table,nn,nn_carry,hybrid,hybrid_gpu}.log | tee "$RUN/score.txt"
  grep -h "ABOVE SEED" "$RUN"/*.log || true
elif [ "$MODE" = prod ]; then
  H=${2:-8}; T=${THREADS:-30}; POLICY=${POLICY:-hybrid}; AMIN=${ANCHOR_MIN:-15}; AMAX=${ANCHOR_MAX:-95}
  FR=(); [ "${FRESH:-0}" = 1 ] && FR=(--no-init --seed-adapt 0)
  cat data/tours/rules_9*.txt data/tours/record_9[23]*.txt > "$RUN/seeds.txt"
  EXTRA=()
  if [ "$POLICY" = hybrid ]; then
    "$PY" tools/nrpa_prior.py --seed-tours "$RUN/seeds.txt" --rules --rows-from "$RUN/pool.txt" --rows-from "$RUN/seeds.txt" \
        --out "$RUN/prior.bin" --hidden 128 --every-min 5 --elite-n 400 > "$RUN/trainer.log" 2>&1 &
    TRAINER_PID=$!
    EXTRA=(--nn-hidden 128 --prior-file "$RUN/prior.bin")
  fi
  echo "prod: $POLICY NRPA on $T threads for $H h -> $RUN (tail -f $RUN/search.log)"
  build/snrpa --rules --policy "$POLICY" "${EXTRA[@]}" --threads "$T" --seed-tours "$RUN/seeds.txt" "${DON[@]}" \
      --anchor-min "$AMIN" --anchor-max "$AMAX" "${FR[@]}" --level 3 --iters 100 --stab 4 --time $((H * 3600)) --rng "$RANDOM" \
      --pool "$RUN/pool.txt" --pool-min 9300 --out "$RUN/best.txt" > "$RUN/search.log" 2>&1
  grep -h "NEW BEST\|done:" "$RUN/search.log" | tail -5
else
  echo "usage: bash scripts/nnrpa_run.sh bench [MINUTES] | prod [HOURS]"; exit 1
fi
