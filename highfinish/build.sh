#!/bin/bash
# build.sh: programs and Python packages for the search for the highest finish
cd "$(dirname "$0")"; grep -q avx512_vbmi /proc/cpuinfo || { echo "This CPU has no AVX-512 VBMI (needed by hf.cpp and plan.cpp; Zen 4/5, Ice Lake or newer have it). Without it, port Eval::leg to legSlow and route to routeSlow (both are in the files)."; exit 1; }
O="-O3 -march=native -std=c++17 -pthread"; g++ $O -o hf hf.cpp & g++ $O -o plan plan.cpp & g++ $O -o lds lds.cpp & g++ $O -o hfl hfl.cpp & wait
python3 -c "import ortools" 2>/dev/null || pip install ortools
ls -la hf plan lds hfl; for f in tours/high_*.txt; do python3 check.py $f | head -1; done 2>/dev/null
