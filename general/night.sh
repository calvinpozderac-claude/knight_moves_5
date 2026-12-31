#!/usr/bin/env bash
# The general search from a random network and without any tour: first the real game for an hour, then with bought visits (40 minutes each), which makes the way to longer tours smooth.   stop: touch runs/ge/night.STOP
cd /home/calvinpozderac/code/knight_moves_5
export KM5_THREADS=22 EVOLVE=general/build/evolve7
wait_for() { while sleep 5; do [ -e runs/ge/night.STOP ] && touch $1/STOP; grep -q " end: best" $1/log.txt 2>/dev/null && break; done; touch $1/STOP; sleep 20; }
unset KM5_GIFT KM5_GIFTS KM5_GIFTON KM5_GIFTNEAR
bash general/run.sh runs/ge/g11 ${1:-1} --threads 20 --seed 20281231 --strata 0.3 --style 0.2 --whim 0.15 --themes 9500 --stall 2500
wait_for runs/ge/g11
[ -e runs/ge/night.STOP ] && exit
export KM5_GIFT=40 KM5_GIFTS=3 TRAIN="--from runs/ge/g11/net.pt"
bash general/run.sh runs/ge/g12 ${2:-8} --threads 20 --seed 20281232 --strata 0.3 --style 0.2 --whim 0.15 --themes 10200 --stall 2500 --start runs/ge/g11/tours.txt --net runs/ge/g11/net.bin
wait_for runs/ge/g12
