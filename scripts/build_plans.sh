#!/usr/bin/env bash
# build_plans.sh NAME.. : builds aimlns/plans/NAME.cpp into aimlns/build/NAME, with the general walk solver
# The compiler runs in the slice of all other jobs: at full turbo on a chiplet that is busy already it brought that chiplet to 95 C (2026-12-29).
cd "$(dirname "$0")/.." || exit 1
for n in "$@"; do
  KM5_THREADS=2 bash scripts/in_slice.sh --mem 4G bash -c "cd aimlns && g++ -O2 -march=native -mprefer-vector-width=512 -ftree-vectorize -fno-tree-slp-vectorize -ffast-math -Wno-stringop-overflow -std=c++17 -pthread -DGENERAL -o build/$n plans/$n.cpp" 2>&1 | grep -E "error|undefined" | head -12
done
