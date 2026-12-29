#!/usr/bin/env bash
# build_plans.sh NAME.. : builds aimlns/plans/NAME.cpp into aimlns/build/NAME, with the general walk solver
cd "$(dirname "$0")/../aimlns" || exit 1
for n in "$@"; do
  g++ -O2 -march=native -mprefer-vector-width=512 -ftree-vectorize -fno-tree-slp-vectorize -ffast-math -Wno-stringop-overflow -std=c++17 -pthread -DGENERAL -o build/$n plans/$n.cpp 2>&1 | grep -E "error|undefined" | head -12
done
