#!/usr/bin/env bash
# solve2.sh NAME NETS HOURS : like solve.sh with several networks that judge together, e.g. NETS=D5,D4,P8 (wayD5.net, walkD5.bin, ..), and the halves of all runs in store/
# environment: PATTERNS, SETS, USED, SPREAD, SPREADFROM, ROOT, ROOTTIME, CUT, T, SLACK, TELL, LESSONS
cd /home/calvinpozderac/code/knight_moves_5
N=$1 H=$3 D=../runs/plans/pt W="" K=../runs/cb/broad/net3.bin
for n in ${2//,/ }; do W="$W${W:+,}$D/way$n.net"; K="$K,$D/walk$n.bin"; done
CL=../runs/cb/climbs/waits5.txt,../runs/cb/climbs/open_plus.txt
export DUALS=$D/all.duals STORE=${STORE_DIR:-$D/store}
KM5_THREADS=${T:-11} exec bash scripts/in_slice.sh --mem 14G bash -c "cd aimlns && exec ./build/${BIN:-patterns} $D/$N ${T:-11} $W $K $CL ${CUT:-10383} $H ../runs/plans/pt/none.boards"
