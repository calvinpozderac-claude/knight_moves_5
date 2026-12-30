#!/usr/bin/env bash
# train.sh ways|walks OLD NEW EPOCHS LESSONS.. : (paths from the root) with train_sides.py; MOST, RATE, SIZE in the environment
cd /home/calvinpozderac/code/knight_moves_5
K=$1 O=$2 N=$3 E=$4; shift 4
export OMP_NUM_THREADS=2 MKL_NUM_THREADS=2
nice -n 5 .venv/bin/python aimlns/plans/train_sides.py $K "$@" --net $O --out $N --epochs $E --rate ${RATE:-2e-3} --most ${MOST:-1200000} ${SIZE:+--size $SIZE} > runs/plans/wl/train_$(basename $N).log 2>&1
sed -n '1p;$p' runs/plans/wl/train_$(basename $N).log | cut -c1-200
