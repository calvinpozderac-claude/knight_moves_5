#!/usr/bin/env bash
# Expert iteration for a rule-valid tour above 9,498 (2026-12-20): NRPA (src/snrpa.cpp) is the expert, a bootstrapped
# ensemble of 8 policy priors trained by advantage-weighted regression on the GPU (tools/nrpa_awr.py) is the apprentice.
# Every restart draws one ensemble member as its prior (Thompson sampling) and logs its result tour, good or bad.
# Whole machine (user 2026-12-20: "remove the limitations"): 31 search threads over all 32 hardware threads, both CCDs;
# scripts/thermal_gov.py lowers the scope's CPUQuota evenly for all threads if Tctl nears 90 C
# (target 86; live: echo '{"target": 84}' > $R/gov.json). MemoryMax is only an OOM guard for the desktop.
#   climb  16 threads, anchors 5-50 of any seed, --dvis 1 (found 9,498)
#   wide   15 threads, anchors 10-80, no --dvis
# Usage: bash scripts/nnrpa_awr_run.sh HOURS [TARGET_C]   (inputs: runs/rule1/families_ceil.txt and runs/nnrpa_hunt_*/ pools from earlier runs)
set -euo pipefail
cd "$(dirname "$0")/.."
H=${1:-12}; TGT=${2:-86}
R=runs/nnrpa_awr_$(date +%m%d_%H%M); mkdir -p "$R"
PY=.venv/bin/python
make build/snrpa >/dev/null
grep -h "^[0-9]" runs/rule1/families_ceil.txt > "$R/families.txt"
cat data/tours/rules_9*.txt data/tours/record_9[23]*.txt "$R/families.txt" > "$R/seeds.txt"
DT=data/tours/rules_9498.txt:96   # dance squares: the 31 sitters of the 9,497/9,498 dance
DON=(); for f in data/tours/rules_9*.txt data/tours/record_9[23]*.txt; do DON+=(--donor "$f:40:1"); done
DON+=(--donor "$R/families.txt:40:1" --donor-all)
COMMON=(--rules --level 3 --iters 100 --stab 4 --time $((H * 3600)) --no-init --seed-adapt 0 --tm-window 30 --max-tries 12
        --tm-dedupe --policy hybrid --nn-hidden 128 --prior-file "$R/prior.bin" --prior-k 8 --seed-tours "$R/seeds.txt"
        --dance-tour "$DT" --pool-min 0)
EXTRA=(--extra "$R/seeds.txt")
for f in runs/nnrpa_hunt_*/pool_*.txt; do EXTRA+=(--extra "$f"); done
cat > "$R/run.sh" <<EOF
#!/usr/bin/env bash
cd "$PWD"
$PY tools/nrpa_awr.py --seed-tours $R/seeds.txt --dance-tour $DT --rules ${EXTRA[*]} \\
    --pool $R/pool_climb.txt --pool $R/pool_wide.txt --out $R/prior.bin --k 8 --hidden 128 --vhidden 512 \\
    --batch 4096 --max-epochs 50 --min-new 150 --max-wait 600 > $R/trainer.log 2>&1 &
TR=\$!
taskset -c 0-3,8-11,16-19,24-27 build/snrpa ${COMMON[*]} --threads 16 ${DON[*]} --anchor-min 5 --anchor-max 50 \\
    --gbest-p 0.4 --dvis 1 --dvis-until 90 --rng 201 --pool $R/pool_climb.txt --out $R/best_climb.txt > $R/climb.log 2>&1 &
P1=\$!
taskset -c 4-7,12-15,20-23,28-31 build/snrpa ${COMMON[*]} --threads 15 ${DON[*]} --anchor-min 10 --anchor-max 80 \\
    --gbest-p 0.5 --rng 202 --pool $R/pool_wide.txt --out $R/best_wide.txt > $R/wide.log 2>&1 &
P2=\$!
wait \$P1 \$P2
kill \$TR 2>/dev/null || true
grep -h "NEW BEST" $R/*.log | sort -k3 -n | tail -5 > $R/summary.txt
EOF
systemctl --user reset-failed nnawr.scope 2>/dev/null || true
nohup systemd-run --user --scope --unit=nnawr -p MemoryMax=26G -p MemorySwapMax=0 -p CPUQuota=3200% \
    nice -n 5 bash "$R/run.sh" > "$R/stdout.txt" 2>&1 &
sleep 3
echo "{\"target\": $TGT, \"max\": 3200, \"min\": 600}" > "$R/gov.json"
nohup $PY scripts/thermal_gov.py --unit nnawr.scope --target "$TGT" --min 600 --max 3200 --step 200 --period 10 \
    --control "$R/gov.json" --log "$R/gov.log" > /dev/null 2>&1 &
echo "$R"
