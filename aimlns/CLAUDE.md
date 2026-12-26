# aimlns: search for long Knight Moves 5 tours

Read `HANDOFF.md` first. It has the goal, the results so far, the next steps and the traps.

- Build and test: `make test`. After changing `src/dance.h`, `src/groups.h`, the compiler or its flags, run `./build/aimlns selftest`.
- Long run: `./build/boards --out DIR --threads 24 data/boards.tsv` (24 threads are the limit on the 9950X; start it through `../scripts/in_slice.sh`, which also holds the temperature). Stop it with `touch DIR/STOP`. The same command resumes it.
- A tour counts only when `tools/check.py` and `tools/rule_check.py` of the knight_moves_5 repo both pass it.
- Measured on the 9950X with 24 threads (2026-12-26): 8,200 tries and 360,000 walk searches a minute, 10,002 to 10,283 in 15 seconds. The speed estimates in `HANDOFF.md` were made before that.
