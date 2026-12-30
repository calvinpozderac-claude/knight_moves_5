# Scripts of the pattern search

Copies of the scripts in `runs/plans/pt` and `runs/plans/wl` (folders that are not part of the repository, because they hold networks, lessons and results). They expect to lie there.

| Script | What it does |
|---|---|
| `solve2.sh` | starts `build/patterns` with a set of networks inside the shared limits of the machine |
| `scan.sh`, `master.sh` | tours for many patterns side by side (`SCAN` in `patterns.cpp`) |
| `bar.sh` | the same with a bar that does not move: how many visits too many does each pattern need for a tour of so many minutes? |
| `twice.sh`, `deep.sh`, `deepcount.py`, `overlap.py` | two independent runs, and what they have in common: how complete are the near misses? |
| `fitlab.sh` | tests the networks on the questions of the search, or makes lessons from them (`FITLAB`) |
| `rounds_q.sh`, `rounds_w.sh`, `train.sh` | rounds of lessons, training and test for the walk network and the way network |
| `selfscan.sh` | scan, lessons and training in turn |
| `fitbench.sh`, `fitcount.py` | a short benchmark on the best pattern |
| `near2tours.py`, `tours2rows.py` | near misses as whole tours for the general search, and back |
