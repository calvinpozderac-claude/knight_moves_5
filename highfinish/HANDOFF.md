# Handoff: how high can h8 be when the tour ends?

For a Claude Code session with more cores. State of 2026-12-31. Everything below is in this repository, branch `ccr-bef7656f-rd078u`, folder `highfinish/`.

**Goal: a legal tour that ends with h8 at 25 or higher.** Best so far: **24** (`tours/high_24.txt`, 668 minutes, 128 moves, 27 waits). The puzzle's authors had seen
19 and asked whether 25 is possible. Nothing here proves a limit: 24 is what the search reached on 4 cores in one day.

## Start

```bash
git clone https://github.com/calvinpozderac-claude/knight_moves_5 && cd knight_moves_5
git checkout ccr-bef7656f-rd078u && cd highfinish
./build.sh                 # g++, Python 3, installs ortools; checks the CPU and re-checks the saved tours (10 s)
./launch.sh 8 4            # 8 hours, 4 threads per island, as many islands as the cores allow; returns at once
./status.sh                # state of every island; found/NEW_MAXIMUM.log appears with the first new maximum
```

- **CPU:** AVX-512 VBMI is required (Ryzen 7000/9000, EPYC Genoa or newer, Intel Ice Lake or newer server chips). No GPU is used.
- **Python:** tested with 3.13 and ortools 9.15.6755. **Memory:** two islands with 2 threads each used about 0.5 GB while annealing; the exact sweeps need more (not measured).
- **Tested** from a fresh clone on 4 cores: build, launch, status, a clean stop at the end, and the alarm for a new maximum (with all 24s hidden, an island
  found one again from the saved near-solutions in its first round).
- **Not tested:** more than 3 islands at once.

## What counts

- At least **180 minutes**, at most **3 visits** per square (the start counts for a1), and the tour ends on the first arrival at h8.
- Every wait must be necessary in the strict sense: for a wait t there is a **longer** t' that makes the tour illegal.
- A wait on p sinks all squares level with p (the group is fixed when the wait starts), 1 level per n minutes for n squares. The opposite square 63-p rises by the same
  amount, unless it is level with p. So h8 rises **only while the knight waits on a1**.
- Check every candidate with both checkers. They use exact fractions and do not share the search code:
  `python3 check.py FILE` and `python3 ../tools/rule_check.py FILE` (wanted: legal True, `([], [])`, gt=OK, ceil=OK).
- **The user wants every new maximum posted in chat with its full tour.** Also save it as `tours/high_N.txt`; the islands read their target from those names.

## What is known

| Height | Committed (UTC, 4 cores) | By |
|---|---|---|
| 21 | 07:33 | beam search with a ramp cost, learned guide |
| 23 | 08:45 | annealing of plans |
| 24 | 14:30 | a new design from the ladder, then exact routing of its walks |
| 25 | not found by 18:30 | |

**The seeds.** `seeds/tours.txt.gz`: 1,353 tours at 21 to 24, all replayed exactly (legal, at least 180 minutes, right height). `seeds/near.txt.gz`: 6,000 near-solutions at 24 and 25.

**All 33 tours at 24 are one family.** They share the core g7-2, d7-1, g2-1, b2-7, b1-7, a1-7, h3-1, f2-2, f3-2, f4-2, ..., a2-10, b3-5, b2-1, ... (square-levels).
It gathers **32 of the 64 squares on level -12**, so that single waits sink many squares at once (hence 668 minutes; other designs take about 200), and then climbs without a wait:

```
f2 e4 f6 d7 b6 a8 (-12)  a7 -10  a6 -8  a4 -7  b4 -5  d4 -4  d5 -2  c5 0  c6 2  c7 4  b7 6  b8 8  c8 10  d8 12  f7 12  e7 14  e8 16  g8 17  g6 18  g7 20  h7 22  h8 24
```

**How each new height came about.** Not by polishing the best tour, but by a new design found one or two levels lower ("ladder"). Around the known 24s the exact solver found
sideways moves almost only back to the same tours.

**Tried with the exact solver, without success; at 25 unless noted** ("impossible" is a proof only within the stated window):

| Start | Freedom | Result |
|---|---|---|
| 12 tours at 24 and 80 near-solutions | every depth +-3 | 92 of 92 impossible (*) |
| 12 tours at 24 and 20 near-solutions | every depth +-6 | 30 impossible, 2 undecided (*) |
| the 12 tours at 24 | up to 40 extra waits, or depths +-8 | 48 impossible, 3 undecided |
| at 24: 631 near-solutions in 219 designs that start with a wait on a1 (the lead below) | up to 8 extra waits, or depths +-3 | 180 of 180 sampled solves impossible |
| 1,011 near-solutions in 188 designs | up to 16 extra waits, or depths +-5 | 624 of 624 impossible |

(*) Until 17:30 a bug rejected every plan whose first wait is on a1 before any move. It is fixed. Older sweeps, also one over 926 designs at 24, say nothing about such plans.

**The most promising lead.** A second family of large groups, with nearly the right shape at 25 and at 24 (level faults only, no visit problems):

```
25: a1-1 g7-2 c7-4 d7-2 b6-1 b2-7 b1-7 e1-1 g2-2 f2-2 f3-2 f4-2 e4-2 c1-4 b3-6 a1-7 e5-1 a2-11 b4-1 b2-2 c1-3       f7->f8 and g8->g6 one level off
24: a1-1 g7-2 c7-4 d7-3 h4-1 g2-1 b2-7 b1-7 h3-1 f2-2 f3-2 b3-5 f4-2 e4-2 a1-6 c1-4 e5-1 g5-1 a2-10 b2-1 h4-1 c1-2   only f8->g8 one level off
```

At 25 its end is f8 g8 g6 g7 h7 h8 and needs f8 16, g8 18, g6 19, g7 21, h7 23. g8 is one level short (one more level of waiting on b1) and f8 one or two (c1).
It has no finished 24 yet. That missing rung is the first thing to go for, but a short exact check (table above) found
no 24 close to the plans in the pool, so it needs new variants from the annealer, not only finishing.

## Programs

| File | What it does |
|---|---|
| `plan.cpp` | main search. A plan is a list of waits; the walks between them are cheapest paths on which wrong jumps and extra visits cost something; annealing drives the cost to 0. Has narrow beams and a systematic repair (up to 3 changes) built in |
| `exactdepth.py` | CP-SAT: order and squares of the waits fixed, **all depths and walks free together**. 0.3 to 2 s per plan, up to 15 s for wide windows. The strongest tool here, and the newest |
| `exactroute.py`, `router.py` | CP-SAT: waits fixed, only the walks free; removes extra visits. `router.py` watches a pool and does this all the time. This is what completed the first 24 |
| `sweep.py`, `plateau.py`, `moves.py` | exact solves over a whole pool; sideways walk through finished tours; optional extra waits and destroy moves |
| `island.sh`, `launch.sh`, `status.sh` | many independent searches, each with its own pools in `islands/NAME/runs`; finished tours are shared through `found/` |
| `hf.cpp`, `hfl.cpp`, `lds.cpp`, `hybrid.py`, `width.py`, ... | earlier or single-purpose tools; `hf.cpp` is included by `plan.cpp` |

The islands come in three kinds, in turn: `new` looks for different tours at 24, `up fresh` for 25 from an empty pool, `up saved` for 25 from the saved near-solutions.
A near-solution's price: 0.4 + 1.2 per level for each wrong jump, 0.6 for each extra visit. 1.6 is one jump one level off; a multiple of 0.6 means only visits are wrong, and then exact routing often finishes it.

## What paid off, with numbers

- **Narrow beams, many restarts:** at height 23, width 60 finished 111 times per 1,000 s, width 240 47 times, width 1,000 20 times, width 4,000 2.6 times.
- **Cool, short annealing** with a price that grows faster than the fault: over 10 times more wins per plan than the first settings (measured at 22).
- **Even draws over designs** (a design is the first four waits), and few places per design in the pool. Without that the pool shrinks to a few designs.
- **Then, for one promising design, the opposite:** a pool of only that design with a high cap (`FMAX=300`). That gave the 24.
- A price per minute short of 900 (`TBS`, on by default) favours designs with large groups.

## What to try, in this order

1. **Run the islands for hours.** Independence is what 4 cores could not give: each fresh pool finds other designs. Watch the number of *openings* at 24 in `status.sh` and look for a 24
   outside the known family (`python3 fam.py 24 islands/*/runs/plans.txt`).
2. **The second family at 24, then 25.** Put its near-solutions alone into `islands/NAME/runs/elite.txt` (format: height, price, number of waits, square and levels for each wait, 64 route prices;
   squares are numbered 0 = a1, 1 = b1, ..., 63 = h8) and start `FMAX=300 ./island.sh NAME THREADS SECONDS up`.
3. **A soft version of `exactdepth.py`:** allow faults at a price and minimize them, instead of only yes or no. That would make it a local search of its own and show how far a design is from 25.
4. **Let the exact solver choose squares and order too**, for a few waits at a time. Now those only change by random moves.
5. **Gather first, then climb:** the longest tours of this repository also collect the board on few levels (`METHODS.md`). Their openings could be starts for high finishes. Untested.
6. **A bound.** There is none beyond the search. Any proof that some height is impossible would be new.

## Working rules from the user

- Commit and push to your own working branch. No pull request unless asked, no force-push.
- janestreet.com is off limits: the user declined access to it. Everything needed is in this repository.
- Do not start subagents unless asked. Keep the user's personal details out of files and outside services.
- Say plainly what is proven, what is only searched, and what was not run.

## The other open questions (best known, for orientation)

| Question | Best | Where |
|---|---|---|
| Longest tour | 10,382 minutes | `data/tours/rules_10382.txt`, `METHODS.md` |
| All squares end at the same altitude | 464 minutes (all at 0) | posted by the user, checked here |
| Smallest longest wait | 481/240 minutes, tour of 14681/80 minutes | posted by the user, checked here |
| Longest tour without a repeated square | 208 minutes, 41 moves | posted by the user, checked here |
