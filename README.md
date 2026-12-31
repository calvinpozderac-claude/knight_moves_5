# Knight Moves 5: an AlphaZero agent for the swamp-knight puzzle

Code for Jane Street's "Knight Moves 5" puzzle, aimed at the longest possible tour. It has an
exact tour checker, the search programs that found the record tours, and an AlphaZero-style
agent: C++ tree search plus a small neural network trained by self-play.

## The puzzle

- **Board:** an 8x8 lattice of altitudes. The knight starts on a1 at minute 0 and must reach h8.
- **Jumps:** each jump changes the coordinates by a permutation of (0, ±1, ±2). That is a
  knight move on level ground, one step with a ±2 altitude change, or two steps in a line with
  a ±1 altitude change.
- **Sinking:** while the knight waits on a point, every point at that altitude sinks together,
  at 1 unit per n minutes for a group of n points. The diametrically opposite point rises at the
  same rate, unless it is in the group.
- **Constraints:**
  - Every wait must be necessary.
  - Points other than h8 can be visited at most 3 times (the start counts).
  - The tour ends on the first arrival at h8.
- **Goal:** maximize the total time.

## Upper bound

See `proofs/UPPER_BOUND.md`. Everything below is machine-checked in Lean 4 (`lean/`, no `sorry`),
except the exhaustive search of Theorem 4, which prunes only by Lean-proved lemmas.
- **The rules as worded** (a wait is free, and forbidden, only if no t′ makes a move illegal): there is
  no longest tour (`KM5.no_longest_tour`). Every length above 574 minutes is achieved exactly, for
  example 100,288 minutes (`KM5.every_length_above_574`, `proofs/verify_unbounded.py`).
- **Strict tours** (every wait pinned by its own jump, like all the records): T ≤ 15,606⅚ minutes
  (`KM5.strict_bound3`), and T ≤ 67·M + 2,943⅚ for a tour of M moves. The proof charges every
  knocked-out opposite point either for the depth it never reaches or for the climb that rescues it.
  The earlier bound, 24,329, is `KM5.strict_bound`. The best known strict tour has 9,559 minutes
  (`data/tours/record_9559.txt`); the longest one certified in Lean is 9,390 (`KM5.Cert.R9390.valid`, `lean/KnightMoves5/Certs/R9390.lean`: `Valid tour`, `time tour = 9390`), and its
  last 21 moves are optimal (`subagents/exact/sweep9390_nobound.log`). The exact optimum is open.
- **Theorem 4 (computer-assisted): strict tours last at most 15,114 minutes.** Theorem 3 holds
  from any partial tour (`KM5.strict_prefix_bound`), and a prefix that ends in a pit cannot be
  finished (`KM5.pit_dead`). An exhaustive search over strict prefixes that prunes only by these
  two lemmas finishes in 84 s (`tools/prove_bound.cpp`, cross-checked by `tools/prefix_bound.py`).
- **The records' last 21 moves are optimal:** an exhaustive search over every strict completion of
  the first 160 moves of the 9,330 tour (and of the first 164 of the 9,329 tour) finds nothing longer
  (`subagents/exact/sweep9330_nobound.log`, `sweep9329_nobound.log`).
- **The formal rules match the puzzle:** its own 4×4 worked example is valid under them
  (`KM5.Example4.valid`), and they agree with `tools/sim.py` on 200 test tours. Any tour can be
  certified with `lean/tools/certify.py`.

## Results so far

| Tour | Minutes | How it was found |
|---|---|---|
| `data/tours/record_9559.txt` | **9,559** | A second Claude session in the cloud (2026-12-24, `aimlns improve --strict 1`, half an hour on two slow cores): the improvement loop of the `aimlns/` package with free sinks forbidden. 175 moves, F = 185, R = 361, Ψ = 3,063. Checked here with `tools/rule_check.py`, `tools/check_tour.py` and `aimlns/tools/check.py` |
| `data/tours/record_9390.txt` | 9,390 | Prefix-search polisher on a family search run (2026-12-01, `tools/pfx_polish.py` watching `runs/fam4`): a new 9,283 tour from family search v4 got 12 minutes of the prefix search, scored against both its own dance and the 9,330 dance. It found a new climb and merge (prefix 1,075 vs 1,050) that joins the 9,330 dance, whose last 86 moves are unchanged |
| `data/tours/record_9330.txt` | 9,330 | Plain strict LNS (`subagents/families/bin/lns.cpp`, `--free 0`) from the 9,329 tour, destroy-and-repair focused on moves 60–130, donors the eight best tours. It took 29 minutes (132,000 iterations, seed 2102). The tour has 181 moves and differs from 9,329 from move 4 on. It is strict, `tools/check_tour.py` accepts it, and Lean checks it (`lean/KnightMoves5/Certs/R9330.lean`: `Valid tour`, `time tour = 9330`) |
| `data/tours/record_9330b.txt` | 9,330 | A second 9,330 tour (183 moves, departs from the record at move 92): NRPA level 4 with fresh weights after the record's first 91 moves |
| `data/tours/record_9330c.txt` | 9,330 | Prefix search with an exact dance oracle (2026-12-01): LNS changes only the climb and merge, and every prefix is scored by replaying a record's dance move by move from where the merge ends (extra back-and-forth sits where visits allow, skipped ones where they don't), so each score is a real tour. Started from a 181-move tour that tied 9,329; the merge gained one unit of rise and the 9,329 dance is unchanged |
| `data/tours/record_9329.txt` | 9,329 | Family search v3 (strict tours only), about 2h20m into the run: a visit trial on the 9,328 tour (heavy penalty on visits to d5, f7, f8 and g8 before move 89). No tour avoided them all, but the penalised search itself found this 185-move tour |
| `data/tours/record_9328.txt` | 9,328 | Family search v3 (strict tours only: no free waits), 33 min into the run: a flip trial (penalty on the a2 and b3 sits) on a 9,165 tour; raw 8,368, then LNS reached 9,328 in 9 min in a new merge class (merge sits e5 e6 f3 f7, groups up to 35) with 1 pair flip vs 8,830. A visit-penalty trial (no prefix visits to d5, g8) independently reached the same family at 9,321 |
| `data/tours/record_9282.txt` | 9,282 | Family search v2, about 9h30m into the run: a transplant trial on a 9,272 tour (penalty on its c6 and e7 sits toward a 2-flip family's sitters); the run kept no tour free of the penalised sits, so plain LNS started from the penalised best (raw 8,720) and reached 9,282 in 9 min, back in the leading merge (f3/f7, g6/h3; groups up to 36) with a new dance order (0 pair flips, family distance 8 from 9,275 and 10 from 9,279) |
| `data/tours/record_9279.txt` | 9,279 | Family search v2 (merge-aware families), about 6h50m into the run: a dance graft (donor 8,919 prefix-resynced into a 9,236 tour) started a family in the second merge class (early sits d3/g6 and f7/h3 instead of f3/f7 and g6/h3) at 9,181; an order trial raised it to 9,213, a flip trial (a8, b7, b8) to 9,274 and a plain LNS seed to 9,279 (0 pair flips vs 9,275, family distance 18, groups up to 36 points) |
| `data/tours/record_9275.txt` | 9,275 | Family search, about 5h into the run: an order trial (f3/f7 merge block later) on a 9,197 tour of the new-merge line; plain LNS from raw 9,176 reached 9,275 in a variant that sweeps the a/b files first in the dance (distance 16 from 9,271, same sitters, groups up to 37 points) |
| `data/tours/record_9271.txt` | 9,271 | Family search, about 4h05m into the run: a plain LNS seed on the new-merge line (f3/h3/g6 early sits, groups up to 37 points) with the dance's a/b corner first; family distance 14 from 9,268, same sitters |
| `data/tours/record_9268.txt` | 9,268 | Family search, about 2h20m into the run: a plain LNS seed on an 8,851 tour (a family from an order trial) found a **new merge**: early sits on f3, h3 and g6 gather bigger same-altitude groups (up to 36 points, 8,830 and 9,080 peak at 31), with the same dance sitters as 8,830 and a d3/d4-first order (9,245 in that run); an order trial (e7/e8 later) then reached 9,268 |
| `data/tours/record_9080.txt` | 9,080 | Family search, **a fourth new family** about 1h35m into the run: from an 8,960 tour of the 8,900 line, a penalty on its b6/c6/d4/d5 sits (raw 8,432) made plain LNS move four sitters across the board (b6, c6, d5, d6 to g3, f3, e4, e3; f7 also sits now), 5 pair flips and family distance 55 from 8,830; that one LNS reached 9,056 in 8 min, and seeds on the new family took it to 9,080 |
| `data/tours/record_8946.txt` | 8,946 | Family search, about 65 min into the run: from the 8,900 tour, a penalty on its b6/b7/c8 sits (raw 8,191) made plain LNS rebuild the dance's top-left part in another order (c6/c7 c8/d8 b7/b8 a7/a8 b6/d6 late in the dance); 8,903-8,933 from other trials on the 8,900 family on the way |
| `data/tours/record_8900.txt` | 8,900 | Family search, **a third new family** 48 min into the run: from the 8,842 family (d3/d4 block first), a penalty on six top-left sitters (a5-a8, b5, c4) wrecked the tour to 7,227; plain LNS on it alone rebuilt the dance in a new order (d3/d4, the c-file and bottom-left first, the top-left a/b corner late) and reached 8,900 |
| `data/tours/record_8887.txt` | 8,887 | Family search, **a new tour family** 30 min into the run: a penalty on the 8,830 tour's c6/c7/c8 dance sits made LNS move those three sits to the opposite squares f3/f2/f1 (raw 8,491); the dance now sweeps the a/b files first and has a new merge (h3/h5). Plain LNS on that tour alone took it to 8,887 in 7 min (8,850 and 8,853 from other runs on the 8,842 family on the way) |
| `data/tours/record_8842.txt` | 8,842 | Family search on the merged results (automated search over tour families): a penalty on the 8,830 tour's c3/c4/d3 dance sits made LNS rebuild the tour with the d3/d4 block at the start of the dance and a new merge (h3/h4 instead of f7/h3), raw 8,246; plain LNS on that tour alone gave 8,832 in 9 min, then a further LNS seed 8,842, 18 min into the run (8,831 and 8,832 from LNS seeds on the 8,830 family on the way) |
| `data/tours/record_8830.txt` | 8,830 | Branch `claude/subagents`, round 8 (`subagents/f5push/`): LNS focused on moves 1-150 of the 8,812 family, one fresh seed found 8,829 in about 40k iterations, then 8,830 from 8,829. Exhaustive search proves its last 23 moves optimal for its prefix |
| `data/tours/record_8829.txt` | 8,829 | Same round-8 LNS run as 8,830 (seed 501, from 8,812) |
| `data/tours/record_8812.txt` | 8,812 | Branch `claude/subagents`, round 7 (`subagents/families/`): **a new tour family (F5)**. LNS with a penalty on the 8,609 tour's e-file sits rebuilt the dance on the d-file (8,421), then plain LNS on the new tour alone took it to 8,812 in about 40 min (strict 8,810 in `strict_8810.txt`) |
| `data/tours/record_8609.txt` | 8,609 | Branch `claude/subagents`, round 6 (`subagents/lns84/`): polish + LNS on the self-play tours 8,537-8,553 |
| `data/tours/record_8605.txt` | 8,605 | Branch `claude/subagents`, round 5: LNS + polisher loop on the 8,484 basin (8,596 and 8,600 on the way: `record_8596.txt`, `record_8600.txt`) |
| `data/tours/record_8595.txt` | 8,595 | Self-play-style search with the same frozen network, all games sharing one search tree from a1 (2048 simulations per move, games that end restart from the best queued alternative move or from a1, least recently visited nodes pruned when memory fills): 2 h 35 min in, as a finish found inside the tree (8,579 at 2 h 32 min) |
| `data/tours/record_8563.txt` | 8,563 | Same frozen-network A* run as 8,559, 11 min in |
| `data/tours/record_8559.txt` | 8,559 | Best-first (A*) search from a1 guided by the frozen value network of a 2048-simulation self-play run (no training; open list capped at 128M positions, the lowest predictions dropped): 10 min in (8,555 at 8 min) |
| `data/tours/record_8553.txt` | 8,553 | Same 1024-simulation run as 8,537, 6 h 28 min in, as a finish found inside a search tree |
| `data/tours/record_8549.txt` | 8,549 | Same 1024-simulation run as 8,537, 5 h 07 min in, as a finish found inside a search tree |
| `data/tours/record_8545.txt` | 8,545 | Same 1024-simulation run as 8,537, 3 h 07 min in, as a played self-play game |
| `data/tours/record_8537.txt` | 8,537 | Continuation of the 8,484 run's final network with 1024 simulations per move (8x more) and a fresh replay buffer: 2 h 12 min in |
| `data/tours/record_8484.txt` | 8,484 | Same AlphaZero-style run as 8,337, 3 h 23 min in |
| `data/tours/record_8348.txt` | 8,348 | Branch `claude/subagents`, rounds 1-4 (`subagents/SUMMARY.md`): LNS of the 8,123 climb and merge, a free-wait search and learned-prior search; records 8,130-8,338 on the way (`record_8130.txt` ... `record_8338.txt`) |
| `data/tours/record_8337.txt` | 8,337 | AlphaZero-style self-play (MCTS with max backup; policy target from the search's values only, with no factor from the network's prior), seeded only with heuristic-search tours, never the records: 3 h into a run, as a finish found inside a search tree |
| `data/tours/record_8123.txt` | 8,123 | NN-guided A* (`nnastar/`), full run: 25 min generation, 31 min training (early-stopped), then found within 2 minutes of searching from a1 |
| `data/tours/record_8002.txt` | 8,002 | NN-guided A* (`nnastar/`, see below) from a1: found about 4 minutes into the first (smoke-test) search, after 1.5 minutes of data generation and 2 minutes of training |
| `data/tours/record_7911.txt` | 7,911 | NRPA level 4 re-searching everything after move 35 of the 7,512 tour, from fresh weights: 68 minutes on 1 thread |
| `data/tours/record_7200.txt` | 7,200 | NRPA (`build/nrpa`), warm-started from the 7,066 tour: 6 minutes on 2 threads |
| `data/tours/record_7066.txt` | 7,066 | AlphaZero self-play seeded from the 6,303 tour, alternated with beam search guided by its network, over three rounds |
| `data/tours/tour_6303.txt` | 6,303 | Beam search (`experiments/py/beam*.py`) |
| `data/tours/from_scratch_2952.txt` | 2,952 | AlphaZero from scratch, starting after the 23-move opening |

Between 7,200 and 7,911 (all NRPA, see below): re-searching the end of the 7,200 tour gave 7,254;
re-searching its opening gave 7,512; fresh level-3 searches after move 34–41 gave 7,729; one fresh
level-4 search after move 35 gave 7,911.

**8,002.** The NN-guided A* search kept the 7,911 tour's first 34 moves (the climb) but reached the dance
with 4 zero-wait repositioning hops (b6, d5, f4, h5) instead of 8 (c5, b7, d6, f6, d6, f6, h7, h5). That
saved visits, which became extra sits: a better merge, as predicted below.

**Where the record stood at 7,911.** The 7,911 tour's dance uses every sit its opening leaves available: 79 sits
from move 49, which is also the bound you get by giving each pair of opposite points the remaining visits
of one member and alternating the two groups. So more minutes need a different opening or merge, not a
better dance. Eight fresh level-4 searches (about an hour each on one core) gave 7,911, 7,882, 7,818,
7,775, 7,765, 7,715, 7,627 and 7,621, and a warm level-4 polish of 7,911 found nothing better. Openings rated higher by the
idealised-dance estimate did not do better in practice. Every good tour found so far shares the same
climb (raise e8, e7 and d8, then walk up to d8 and sink it together with h8). That climb lands on both
points of four opposite pairs, which costs roughly 5–8 sits. A search started from a1 with no seed
gets within one unit of h8's height but never finds that raise trick. The most promising next step is
many more level-4 searches (see below); a 32-thread machine can run about 30 an hour.

Check them all exactly (fractions, every rule) with `python3 tools/verify_tours.py`.

## Tours with no unlimited waits (rules of 2026-12-14)

As worded, the necessity rule allows a wait that can be lengthened without limit
(`data/tours/unbounded_demo_32moves.txt`: its move-27 wait can be any positive length except 28 and
56). Besides strict tours, we search for the longest tours under two rules:

1. **gt:** for every wait t there is a longer wait t′ > t that makes the tour illegal.
2. **ceil:** no wait can be lengthened without limit.

A wait before a jump to a level point (a "free sink") is allowed when a later move pins it: lengthen it
and some later jump no longer has the exact altitude difference it needs. Strict tours pass both rules.
`tools/rule_check.py` checks both exactly, in fractions (`-v` lists every sink as pinned, capped or free).
Since 2026-12-24 only **gt** is required; every record below passes both anyway.

| Tour | Minutes | How it was found |
|---|---|---|
| `data/tours/rules_10382.txt` | **10,382** | The exact search over all merges (`aimlns/plans/merges.py`, 2026-12-27) after it had learned a longer ending: the last wait has 4 levels, then the knight passes over g8 and steps up to h8. 187 moves, 147 waits, 15 free sinks. Its gathering is a new one: waits of 152 and 111 minutes on f5 and g4, and g8 is left alone after the climb. |
| `data/tours/rules_10373.txt` | 10,373 | The general search (`general/`, 2026-12-27), which knows only the rules and gt, 90 seconds after it was told to keep off known ways for a while. 188 moves, 147 waits, 11 free sinks. Its dance crosses from d6 to d4 over e4 without a wait, which the earlier programs did not allow; see "General search" and `METHODS.md` |
| `data/tours/rules_10372.txt` | 10,372 | The same run two minutes later, by re-routing a line of 10,242. 188 moves, 148 waits. Found again from nothing by a million-wide beam and by most islands of later runs, see "The general walk solver" |
| `data/tours/rules_10367.txt` | 10,367 | Cloud session (2026-12-27): the plan of the 10,366 tour solved exactly by an integer program (`aimlns/plans/solve.py`), 8 seconds here. The same program had found `rules_10285.txt` and `rules_10290.txt` the day before |
| `data/tours/rules_10366.txt` | 10,366 | The same search with a more general walk: the square that a group swap leaves behind may be fetched later, after useful waits (2026-12-26, 2 minutes; see "Fetching the stranded square later"). 186 moves, 147 waits, 9 free sinks |
| `data/tours/rules_10306.txt` | 10,306 | First tour with a late fetch, on a board that the old walk search had rated at 10,172. 187 moves, 10 free sinks |
| `data/tours/rules_10295.txt` | 10,295 | `aimlns boards` with re-routing, only for the dance family with the highest ceiling (2026-12-26, 21 minutes; see "Many short experiments around 10,283"): F = 196, R = 380, Ψ = 3,050; 182 moves, 145 waits, 11 free sinks. Dances on f6 and e6 instead of c3 and d3 |
| `data/tours/rules_10283.txt` | 10,283 | A second Claude session in the cloud (2026-12-25, `aimlns boards`, two slow cores; see "Boards and walks"): F = 196, R = 364, Ψ = 3,046; 186 moves, 13 free sinks. Same 30 dance squares as 10,096, but the dance starts in the a2 corner |
| `data/tours/rules_10096.txt` | 10,096 | Evolution of gathering paths with exact scoring (2026-12-25/26, see "Exact merge and dance search"): F = 193, R = 355, Ψ = 3,032; 184 moves |
| `data/tours/rules_10085.txt`, `rules_10086.txt` | 10,085, 10,086 | Exact dance solver (`src/dance.cpp`) on merges the beams had finished 4 minutes shorter; then the same dance square may swap the groups twice |
| `data/tours/rules_10076.txt`, `rules_10077.txt`, `rules_10081.txt` | 10,076 – 10,081 | Learned-value beams trained on the c3/d3 dance set, then a wide exact merge search (`src/mitm2.cpp`) |
| `data/tours/rules_10031.txt`, `rules_10032.txt` | 10,031, 10,032 | First tours that dance on c3 and d3 instead of f6 and e6 |
| `data/tours/rules_10011.txt` | 10,011 | Learned-value beam search (2026-12-24, see that section): the first tour above 10,000. A new 25-move climb (one move shorter than 9,902's), F = 192, R = 353, Ψ = 3,051 |
| `data/tours/rules_10002.txt`, `rules_9774.txt` ... `rules_9962.txt` | 9,774 – 10,002 | The cloud session's older improvement loop (2026-12-23/24, `aimlns improve`): 9,774, 9,855, 9,874, 9,935, 9,936, 9,962, 10,002 |
| `data/tours/rules_9966.txt` ... `rules_9998.txt` | 9,966 – 9,998 | Same search, 23-move climb (2026-12-24): 9,966, 9,974, 9,993, 9,997, 9,998 |
| `data/tours/rules_9902.txt` | 9,902 | Given by the user on 2026-12-24. Its merge sits one unit at a time on two groups 1–2 apart, and every knocked-out opposite point rejoins the other group, so nothing is stranded: 183 of 190 visits used, F = 189 |
| `data/tours/rules_9580.txt` | 9,580 | Found by Gemini (pushed as commit `d5e04d6`, 2026-12-22): a corridor-pruned beam search over climbs (`src/c8d8_hunter.cpp`) aiming at a dance start where c8 is in group B and d8 in group A, so the top row is a checkerboard. That removes two of the three two-square jumps that each cost a floor unit: F = 184, R = 384, Ψ = 3,001. Checked here with `tools/rule_check.py` (gt and ceil OK). Also 9,511, 9,513 and 9,578 from the same search |
| `data/tours/rules_9499.txt` | 9,499 | Expert iteration (2026-12-20, `scripts/nnrpa_awr_run.sh`): `build/snrpa --policy hybrid --prior-k 8 --dvis 1`, with a restart following one member of a bootstrapped ensemble of priors that `tools/nrpa_awr.py` trains on the GPU by advantage-weighted regression. Found 5 minutes into the run. Same dance as 9,497; new climb (moves 18–95). Free sinks at moves 18, 57, 59, 66, 67, 72 and 86 |
| `data/tours/rules_9498.txt` | 9,498 | NN-NRPA hunt (2026-12-20, `runs/nnrpa_hunt_launch.sh`): hybrid NRPA with a GPU-trained prior, the `--dvis` dance-square prior and the `--tm-window` oracle window. Found after 2 h 20 min. Same dance as 9,497; new climb (moves 18–95) |
| `data/tours/rules_9497.txt` | 9,497 | Rule-aware AlphaZero tree (`src/mz3.cpp` + `nnastar/azrule.py`, 2026-12-15): 24 strict actions plus 32 free sinks of 1–4 units, every finish checked exactly against both rules. Found inside the tree in its second phase, after one round of deep-search pushes and training. Free sinks at moves 18, 55, 62, 68 and 78, each pinned by a later move |
| `data/tours/rules_9464.txt` | 9,464 | Rule search driver (`tools/rule_search.py`): whole-tour LNS job (`src/rulelns.cpp`, `--rule gt`) |
| `data/tours/rules_9463.txt` | 9,463 | Prefix LNS with an exact template-dance oracle that rejects free sinks failing the rules (`src/rplns.cpp`, `--prefix`) from the 9,398 tour: new moves 46–95, same last 87 moves |
| `data/tours/rules_9399.txt` | 9,399 | Rule search driver, whole-tour LNS job (`--rule ceil`) |
| `data/tours/rules_9398.txt` | 9,398 | Rule search driver, whole-tour LNS job (`--rule gt`) |
| `data/tours/rules_9393.txt` | 9,393 | Prefix LNS from family 39 (strict 9,328): a new opening joined to the 9,392 dance |
| `data/tours/rules_9392.txt` | 9,392 | Whole-tour LNS from the strict 9,390 record, 26 minutes in: two 1-unit free sinks (moves 18 and 75) |

**Where it stands (2026-12-19).** None of the searches below found anything longer than 9,497. On 2026-12-20 the
neural-prior NRPA runs found 9,498 and 9,499 (see "Hunt options and expert iteration"):
- **Driver jobs:** prefix and whole-tour LNS jobs from 187 tour families.
- **Max-sink pass:** every free sink lengthened as far as the rules allow (`tools/maxsink.py`).
- **Blind run:** an AlphaZero tree started from scratch, which stalled at 7,970.
- **Fractional heights:** a build with altitudes in 1/720720 units (`-DHS=720720`), where any whole-minute wait is legal. The best tour it found was 9,433.
- **Stabilized GNRPA (`build/snrpa --rules`, 2026-12-19/20):** four runs for 2.5 h each, about 1.05 billion rollouts in all. The settings varied: anchors from move 10 to 100, Gibbs temperature and bias, stabilization 2–8, free sinks up to 6 units, and seeding from every rules and strict record tour. Each finish replays a donor dance (2,711 templates from the rules and strict records) and passes the exact ceil check. All four runs reached 9,497 and found three distinct 179/181-move variants, but nothing longer.
- **Repairing free-wait tours (`build/snrpa --repair`, 25 min × 4):** the free-wait tours of 9,520–9,947 fail the rules only from move 134–153 on, where waits near the end have no later move to pin them. Keeping their openings and searching for a rule-valid ending gave at most 8,847. Those tours win by sinking the floor deeper (F = 197 for 9,947 vs 182) and pay for it with the unpinned final waits, so they are a different family, not a near miss. (`freewait_9286` and `freewait_9290` already pass both rules.)

Nine different tours now reach exactly 9,497. Eight of them share 9,497's last 88 moves and differ only in the climb.
`tools/tour_anatomy.py` splits a tour as T = 421 + 64F + R − Ψ:
- **F (floor descent):** 182 units for 9,497.
- **R (rise of opposite points):** 375.
- **Ψ (height stranded above the final floor):** 2,947.

The dance (moves 92–179) is two interleaved groups two units apart. Each sit sinks the knight's group by 4. Each new sitting point strands its opposite point, so the groups shrink from 62 points to 33. That puts the dance close to its limit of about 8,700 minutes.

The largest remaining loss is the climb: it visits dance points (a2, d5, f7 twice, f8, g8 twice) while bringing h8 down from 17. Those 7 visits are dance sits lost, worth roughly 500–600 minutes. The driver's visit-trial jobs penalise exactly those visits.

## Highest finish (`highfinish/`)

How high can h8 be when a tour of at least 180 minutes ends? Best: **24** (`highfinish/tours/high_24.txt`, 668 minutes, 128 moves; before: 19). It is not proven
to be the limit. Method, results and how to continue on a bigger machine: `highfinish/HANDOFF.md`.

## Layout

`METHODS.md` tells how all the tours were found, what each method takes for granted, and what comes next.

```
general/                   the general search (found 10,373): one learned beam over raw positions for the whole tour, no assumptions but the rules
src/eng.h, src/az.cpp      game engine and tree search (self-play, eval, beam, improve)
src/opening_search.cpp     finds varied openings that can still finish
src/nrpa.cpp               Nested Rollout Policy Adaptation search
tools/nrpa_awr.py          expert-iteration trainer: bootstrapped AWR ensemble of snrpa priors on a GPU
scripts/thermal_gov.py     holds a systemd scope's CPUQuota at a Tctl target
tools/portfolio.py         restart portfolio: short fresh snrpa/AWR episodes in parallel lanes, records verified on the fly
src/snrpa.cpp              stabilized GNRPA with a dance-splicing oracle; --rules (gt+ceil), --repair, and
                           --policy nn|hybrid (neural move policy; tools/nrpa_prior.py trains its prior on a GPU)
src/nnastar.cpp, nnastar/  NN-guided A* search: data generation, value network, search (found 8,002)
tools/dance_cpsat.py       experimental exact (CP-SAT) planner for the dance phase; not competitive yet
tools/reroute_zero_wait.py keeps a tour's sitting moves but re-routes its zero-wait stretches to free visits
tools/rule_check.py        exact check of the two no-unlimited-wait rules (gt, ceil)
tools/rule_search.py       driver for rule-aware LNS jobs (src/rulelns.cpp, src/rplns.cpp) with a thermal governor
tools/tour_anatomy.py      T = 421 + 64F + R - Psi breakdown, dance size and lost dance sits
tools/floor_scan.py        best tour at each floor depth F over all saved tours
tools/floor_search.py      floor-bonus / prefix LNS driver (rulelns --fbonus, rplns templates), records checked exactly
src/vbeam.cpp, src/rule.h  beam search with a learned value (found 9,966 to 10,011 and 10,031, 10,076); exact gt check in C++
src/mitm2.cpp              exact merge search: gathered board -> best merges (meet in the middle), and with --real the best finished tour
src/dance.h, src/dance.cpp best dance for a finished merge (used by mitm2 --real; build/dance finishes a file of merges)
src/gwin.cpp, tools/gwin_loop.py    evolution of gathering paths, scored by the exact search (found 10,096); gwin_islands.py
                           evolves every trunk on its own; data/dance_sets/*.txt hold the settings of the dance sets (--type file:..)
tools/cluster_scan.py      scores libraries of gathered boards in clusters, also by height split (--strat, --only)
tools/gather_loop.py, gather_loop2.py    learning loops for the gathering phase (beams, exact scores as labels)
aimlns/                    the cloud session's program (found 10,283 and the strict 9,559): boards.cpp = learned beam for the first 50 moves,
                           walk.h = fast solver for the one-unit sits, families.h = all dance paths; see aimlns/HANDOFF.md
src/climb.cpp              search for cheap climbs with a price per visit; src/dance_prices.cpp, dance_pairs.cpp price visits for the dance
tools/vtrain2.py           GPU trainer of vbeam: a residual teacher and the small network used inside the beams (tools/vtrain.py)
tools/vb_sched.py          runs it on one climb family after another; tools/vb_record.py verifies and saves records
scripts/vb_run.sh          starts beams + trainer; scripts/in_slice.sh puts every job under one thermal limit
scripts/azrule_run.sh      rule-aware AZ tree cycle (nnastar.azrule) on the whole machine under the thermal governor
tools/maxsink.py           lengthens free sinks as far as both rules allow
src/mz*.cpp, nnastar/az*.py AlphaZero tree search (shared tree; mz3/azrule.py are rule-aware and found 9,497)
train/az_train.py          training loop (NumPy; or PyTorch with --backend torch)
train/torch_backend.py     GPU trainer: same network, same Adam, same weight file
tools/                     exact checker, tour verifier, tour harvester and selector, PyTorch parity check
data/                      the 23-move opening, the best tours, and the curriculum tour sets
scripts/                   Ubuntu setup; generating more curriculum tours
weights/                   trained networks (from_scratch_net.bin, seeded_record_net.bin)
results/logs/              training logs from the session
viz/                       2D and 3D view of the tours (open the .html in a browser)
experiments/               every other search program from the session, as-is
```

## Setup

### Ubuntu with an NVIDIA GPU (for example a Ryzen 9 9950X with an RTX 5070 Ti)

1. **Install the NVIDIA driver (once).** RTX 50-series cards need NVIDIA's open kernel
   modules, version 570 or newer. The PyTorch build that pip installs uses CUDA 13, which
   needs driver 580 or newer.
   ```
   nvidia-smi                     # if this already lists the card with driver 580 or newer, skip to step 2
   sudo ubuntu-drivers install    # installs Ubuntu's recommended open driver, replacing any other NVIDIA driver
   sudo systemctl reboot -i       # or restart from the desktop; a plain `sudo reboot` can be blocked by a logged-in desktop
   nvidia-smi                     # should list the card and "CUDA Version: 13.x" or higher
   ```
   Before the reboot, `nvidia-smi` reports "Driver/library version mismatch". That only means
   the new driver isn't loaded yet.
2. **Get the tools and code, and set up Python.**
   ```
   sudo apt install -y build-essential git python3-venv python3-dev tmux
   git clone https://github.com/calvinpozderac-claude/knight_moves_5 && cd knight_moves_5
   bash scripts/setup_ubuntu.sh
   ```
   The script:
   - builds `build/az`
   - creates `.venv` with NumPy and PyTorch
   - checks that PyTorch can use the GPU
   - checks the GPU trainer against the NumPy one
3. **Train inside tmux,** so training continues if you close the terminal. Detach with
   Ctrl-b d, and come back with `tmux attach -t knight`.
   ```
   tmux new -s knight
   source .venv/bin/activate
   python3 train/az_train.py --run runs/a1_dist1 --start a1 --dist-k 1 --backend torch --device cuda
   ```
   Watch progress with `tail -f runs/a1_dist1/log.txt`. After a reboot, run the same command
   with `--resume` added.

### Other platforms

You need a C++17 compiler, Python 3.9+, and NumPy. On other Linux distributions, macOS, or
WSL2 (recommended on Windows), run `make` to build `build/az`, then `pip install numpy`.

**Windows without WSL:** use CMake with Visual Studio 2022, then run the trainer with `python`
instead of `python3`. It finds `build/Release/az.exe` on its own. This route hasn't been
tested; WSL2 is the safer bet.
```
cmake -B build
cmake --build build --config Release
```

**GPU (optional):** install a CUDA build of PyTorch, then check that its trainer matches the
NumPy one:
```
pip install torch          # on Linux this is a CUDA 13 build, which supports RTX 50-series cards
python3 tools/parity_check.py
```

## NN-guided A* search (`nnastar/`)

A best-first (A*) search from a1, ordered by a value network's prediction of the best final score
reachable from each position. The network keeps learning from the positions the search visits while the
search runs. It found 8,002.

**Pipeline** (one command; every phase can also run on its own):
1. **gen** (CPU, about 25 minutes). Worker threads take a known tour, cut it at a random move and finish it
   with an NRPA search of random strength: one random rollout (20%), 100 rollouts (40%), 10,000 (39%) or
   1,000,000 (1%). Each position on the path is labelled with the best final score known to be reachable
   from it: the most of the path's own score (if it finishes), the seed tour's score (for the kept prefix),
   and a few random probe rollouts from positions along the path. A label of 0 means no finish was found.
   About 60% of the generated paths finish; the cut-off seed tours count too, so about 75% of labelled
   positions can finish.
2. **train** (GPU, about 25 minutes). A ResNet (128 channels × 12 blocks, global-pooling layers, about 5M
   parameters) reads 52 feature planes: altitudes relative to the knight (one-hot), group sizes, the
   opposite point's altitude, visits, the knight, and global counts. It has two heads: whether a finish is
   reachable, and the future minutes. Every label is a maximum: a position's label is T plus the
   most future minutes known to be reachable from it. A best-future table, keyed by the position alone,
   collects that maximum from every path any worker or the search has finished. Every training batch looks
   up the current maximum, so a copy stored before a better path was found never trains on an old label.
   Even a single path through a position sets its label. Every position of the known tours and of the
   search's tours of at least 7,500 minutes stays in an elite buffer, which supplies 5% of each batch.
   The search value is `p_finish^0.5 × (T + future)` (`--gamma`).
3. **search** (CPU + GPU, `--hours`, default 8). During the search the only new training data comes from
   the search itself; there are no rollouts:
   - Every finished path raises each position on it to max(its best, the new score).
   - Every expanded position is sampled 60 s after expansion. Its label is the best finished score through
     it, or 0 if none so far. A later finish raises it through the best-future table.
   - Every dead end (no legal move) gets label 0.
   - Finishing positions carry 50% of the finish-loss weight in every batch (`--pos-share`). Generated
     rollout data stays out of training (`--base-frac 0`). When a tree restarts, 2M of its positions are
     sampled with their final labels first. Each position's priority f is the network's value plus
   random exploration noise (`--noise`, 60 minutes), minus a **novelty penalty**. That penalty is
   `--novelty-w` (10) minutes for each doubling of the expansions already made under the node's ancestors
   8 and 32 moves up, so crowded subtrees lose priority and the search spreads out. Further rules: The open list is a max-heap capped at 40M entries; when
   full, the worst are dropped. A node is 12 bytes (parent + move); its state is rebuilt by replaying the
   path. Duplicate states are skipped unless they arrive with more minutes. Each round expands 4,096
   nodes on 8 threads while the GPU scores the previous round's children. Meanwhile:
   - 22 low-priority worker threads label positions the search expanded, using NRPA level 1 (level 2 before
     move 36). They also keep finishing seed tours; new bests become seed tours too.
   - The network trains on those labels for about 30% of the GPU time. Every 10 minutes the search adopts
     the new weights and re-scores the best 2M open nodes.
   - After 60 minutes without a new best, the tree restarts from scratch. The network keeps what it
     learned.

All finished tours of at least 7,500 minutes go to `pool.txt`. A new best is checked with the exact
checker (`tools/check_tour.py`) before it goes to `best.txt`, and a new record also goes to
`NEW_RECORD_<minutes>.txt`.

```
make build/libnnastar.so
.venv/bin/python -m nnastar.run all                  # gen + train + search into runs/nnastar (about 9 hours)
.venv/bin/python -m nnastar.run search --hours 12    # more search with the trained network (resumes its data)
.venv/bin/python -m nnastar.run tune                 # fine-tune the run's network on generated + search data, then search
.venv/bin/python -m nnastar.run search --anchor-tour data/tours/record_8002.txt --anchor-len 35   # search after move 35
tail -f runs/nnastar/log.txt
```

Ctrl-C stops any phase cleanly: it saves the network, the data shards and the best tour. The run folder
holds `log.txt`, `model.pt`, `data/` (generated and search samples, 204 bytes each; reused by later
runs), `best.txt` and `pool.txt`.

**Resources** (defaults sized for a Ryzen 9 9950X + RTX 5070 Ti with 32 GB):
- **CPU:** generation uses 28 threads; the search uses 22 worker threads and 8 expansion threads. Worker
  threads run at nice 10, so the desktop stays responsive.
- **GPU:** about 156k positions/s inference (`torch.compile`, bf16 trunk, fp32 head). Training runs eagerly,
  because compiled training produced NaN gradients. The replay buffers stay on the GPU (about 5 GB).
- **RAM:** at most about 8 GB for the search tree (`--max-nodes`, `--max-open`, `--dedup-log2`).

**Useful knobs:**
- `--depth-bonus M`: adds M minutes per move to f, so the search dives deeper.
- `--gamma`: sets how much an uncertain finish is penalised.
- `--train-frac`, `--sync-minutes`, `--rescore`: control online learning.
- `--p-label`, `--label-level`: control how many positions get labels, and how strong those labels are.
- `--restart-stale-minutes`: sets how long the tree runs without a new best before it restarts.
- `--tours FILE[:weight] ...`: sets the seed tours.

The full list is in `python -m nnastar.run -h`.

## Bound-guided AlphaZero (`UB=1`)

With `UB=1`, `build/az selfplay` carries Theorem 3's state along every path of its search and uses
the Lean-proved prefix bound ubF (`KM5.strict_prefix_bound`):
- **Value relative to the bound:** the value head predicts the fraction of ubF the tour will reach,
  so a leaf is worth clamp(v, 0, 1) × ubF minutes. The bound is loose early (15,607 at a1) and
  within about 10% of real tours in the last few dozen moves.
- **Exploration that shrinks with room:** the exploration term is multiplied by
  ((ubF − `UB_PRUNE`) / (room at a1))^`UB_K`.
- **Sound pruning:** moves into a pit, or to a position with ubF ≤ `UB_PRUNE`, are never added to
  the tree.
- **Targets:** value targets are stored as the final minutes divided by ubF.

`train/az_train.py` works unchanged; set `UB=1 UB_PRUNE=9000 UB_K=0.5` in its environment.

**Experiment (CPU only, 4 cores).** Two runs with identical settings: 32 games of 512 simulations
per round, and a reverse curriculum that starts 10 moves before the end of the 9 tours of 9,000
minutes or more and moves one move back per round. The control (`UB=0`) starts from
`weights/seeded_record_net.bin`. The `UB=1` run starts from the same network with its value head
reset to 0.6. The round-80 networks then played greedily from 20, 40, 60 and 80 moves before the
end of the 16 tours of 8,800 minutes or more:

| Start | Control: mean / best | Bound-guided: mean / best | Bound-guided ahead / behind |
|---|---|---|---|
| 20 moves before the end | 9,055 / 9,330 | 9,087 / 9,330 | 4 / 1 |
| 40 moves before the end | 8,524 / 9,330 | 8,849 / 9,328 | 8 / 5 |
| 60 moves before the end | 8,112 / 9,256 | 7,799 / 9,227 | 8 / 8 |
| 80 moves before the end | 6,669 / 9,213 | 6,985 / 9,136 | 6 / 10 |

Overall the bound-guided agent was ahead on 26 positions and behind on 24.
- It helps where the bound is tight, within about 40 moves of the end.
- Further back it does not help: through the middle of the dance the bound stays near 10,150
  whatever the knight does.
- Neither run found a tour above 9,330.

## Searching for longer tours with NRPA

AlphaZero is built for two-player games. It learns a reusable policy over millions of positions.
This puzzle asks for one excellent sequence, in a one-player game with no chance. Nested Rollout
Policy Adaptation (NRPA, Rosin 2011) is a standard method for that kind of problem; it holds
records on single-player puzzles such as Morpion Solitaire. It needs no network, and it uses
every CPU core.

- **Rollouts:** each plays the rest of a tour, choosing moves by learned weights.
- **Nesting:** at every level it runs `--iters` searches one level down, then shifts the weights
  toward the best sequence so far. Each level is 100 times the work of the one below.
- **Puzzle-specific details:**
  - A rollout that passes a chance to finish keeps it: its tour ends at the last point where h8
    was reachable.
  - Unfinished rollouts rank below all finished ones, by minutes × exp(−distance to h8).

**What the good tours look like.** After an opening of about 35 moves, the board is two big
groups two units apart (the "dance"). Each move the knight sits in the upper group, which sinks
by 4 (4 × its size in minutes), then jumps onto an orthogonal neighbour in the other group, which
is now the upper one. Two things limit the dance:
- every point takes at most 3 visits, so visits spent in the opening or on repositioning are
  sits lost (each sit is worth about 80–130 minutes);
- the point opposite the knight leaves the dance whenever the knight sits, so each pair of opposite
  points supplies at most one sitting point.

**Anchors.** `--anchor-min A --anchor-max B` keeps the first k moves of a seed tour (k drawn from
A..B for every restart) and searches only the rest. That focuses the whole search on the dance, or
with small anchors on the opening.

**Warm or fresh.** By default a restart starts from its seed: the weights are shifted toward it
(`--seed-adapt`, 10 times) and the search begins with the seed as its best, so it can only improve on
it. That is a local search, and it stalls quickly. `--seed-adapt 0 --no-warm` keeps only the anchor
and searches from fresh weights; it finds different dances, and found every record above 7,512.

Run from the repo root (`make` builds `build/nrpa`):
```
mkdir -p runs
# the method that found 7,911: fresh level-4 searches after move 35 of the record (one restart per thread;
# each takes about an hour on one core here, probably half that on a 9950X). Every finished result of at
# least 7,500 minutes is appended to runs/pool.txt.
build/nrpa --level 4 --threads 30 --time 14400 --seed-tours data/tours/record_7911.txt --anchor-min 35 --anchor-max 35 \
    --seed-adapt 0 --no-warm --pool runs/pool.txt --pool-min 7500 --out runs/l4.txt
# quicker: fresh level-3 searches (about 30 s each) from points early in the dance
build/nrpa --level 3 --threads 30 --time 3600 --seed-tours data/tours/record_7911.txt --anchor-min 36 --anchor-max 46 \
    --seed-adapt 0 --no-warm --pool runs/pool.txt --pool-min 7500 --out runs/l3.txt
# re-search the opening around the record (warm, so it only reports improvements)
build/nrpa --level 3 --threads 30 --time 3600 --seed-tours data/tours/record_7911.txt --seed-best 1 --anchor-min 0 \
    --anchor-max 40 --seed-adapt 3 --out runs/opening.txt
```
- **Output:** every improvement is written to `--out` (line 1 minutes, line 2 the tour). Check it
  with `python3 tools/check_tour.py "$(sed -n 2p runs/l4.txt)"`.
- **Speed:** about 25,000 rollouts per second per thread here (a 2.8 GHz Xeon core).
- **Sharing:** with `--watch`, a run re-reads `--seed-tours` whenever it changes and adopts a better
  tour from it, so several runs can share one file.
- **Other options:** `--iters` (100) and `--alpha` (1) are NRPA's usual settings. `--seed-best P`
  seeds that share of restarts from the best tour so far instead of `--seed-tours`. `--seed-top K`
  uses only the K best tours of the seed file (for example a pool). `--seed-alpha` sets the
  learning rate of the seed shifts. `--bias B` adds B × (minutes waited) / 100 to every move's weight.
- **Openings:** `--objective opening` searches openings instead of tours. A rollout is scored by the
  best "dance start" it passes (two groups two apart, h8 in them, the knight on top): the minutes so
  far plus an idealised dance from there (sits alternate between the groups, points whose partner is
  gone sit first; adjacency is ignored). That estimate stays constant along a good dance, and it
  ranks the known openings in the right order, but it is optimistic: an opening it rated 8,725 only
  reached 7,621 with a level-4 search. Before a rollout reaches a dance start it is scored by its
  progress: first how close the knight gets to h8's height, then how big the groups around h8 grow.
  `--prefix-file FILE` then searches the rest of the tour from a fixed, unfinished prefix (fresh
  weights).
- **Without seeds** it doesn't find h8 from a1. That's what `build/opening_search` and the
  curriculum tour set are for.

## NRPA with a neural policy (`snrpa --policy nn|hybrid`)

Plain NRPA keeps one weight per move pattern: (square, which jump, wait, visits to the target). That table can't
see the board, so "wait 2 on f6 and hop to h7" gets one weight whether that wait strands a big group or not.
`build/snrpa` can replace or back the table with a small network that does see it:

- **The network** scores one move at a time: 24 features of the move (jump type, wait and minutes, group size,
  visits, altitude gap to h8, size of the group it lands in, dance squares, ...) through one hidden layer of ReLU
  units, plus learned embeddings of the knight's square, the target square and the wait. Output: one logit.
- **`--policy nn`:** the NRPA policy *is* the network. Each adapt step is NRPA's usual log-likelihood gradient,
  taken by backpropagation: (1/τ) Σ_t [∇f(s_t, chosen) − Σ_m p_t(m) ∇f(s_t, m)]. It is averaged over the tour's
  moves and clipped, because a network shares its weights across positions and the plain sum overshoots
  (`--nn-lr 4 --nn-clip 0.5`; with those it learns a fixed tour about as fast as the table by 100 steps).
  `--carry` keeps each thread's network from one restart to the next.
- **`--policy hybrid`:** logit = w[key]/τ + `--nn-w` · g(s, m). The table adapts exactly as in plain NRPA, and g
  is a prior frozen during a restart. Between restarts g is trained by cross-entropy on the moves of the best
  tours found so far (an elite buffer), so what one restart learns reaches the next. g is trained either in
  process on the CPU (default), or by `tools/nrpa_prior.py` on a GPU (`--prior-file`, reloaded whenever it changes).
- **Speed:** network outputs are cached by (state, move) while the weights are unchanged. Per thread: table
  about 40,000 rollouts/s, hybrid about 10,000 (83% cache hits), pure network about 4,500.

**Benchmark (2026-12-20, one core per policy, 50 minutes each).** Every restart kept the first 20–60 moves of the
9,497 tour and rebuilt the rest with no warm start, so the scores measure how well each policy searches:

| Policy | Restarts | Mean per restart | Deep anchors (20–32 moves kept): best / median / ≥ 9,000 |
|---|---|---|---|
| table (plain snrpa) | 139 | 7,830 | 6,679 / 5,344 / 0 of 47 (8 never finished) |
| nn | 23 | 9,112 | 7,812 / 7,332 / 0 of 4 |
| nn --carry | 24 | 8,954 | 7,754 / 7,408 / 0 of 6 |
| hybrid (CPU-trained prior, 32 units) | 75 | 9,262 | **9,235 / 9,232 / 17 of 25** |

- From anchors at move 33 or later, every policy gets back to 9,464–9,497.
- From deep anchors the hybrid is far ahead, and its mean rose from 9,128 in its first half of restarts to 9,393
  in the second: the prior learns the climbs that earlier restarts found and carries them over.
- That is also its limit: those climbs are the 9,497 family's, so it rebuilds known tours faster rather than
  finding new ones. The pure network learns more per playout than the table but runs about 9× fewer.
- Nothing above 9,497 in any run.

**Running it on a 9950X + 5070 Ti** (after `scripts/setup_ubuntu.sh`, inside tmux):
```
bash scripts/nnrpa_run.sh bench 60   # the same comparison at 6 threads per policy, plus hybrid_gpu: a 128-unit prior
                                     # trained on the GPU from that run's own tours; prints the table above at the end
bash scripts/nnrpa_run.sh prod 8     # 8 h hunt for a tour above 9,497: hybrid NRPA on 30 threads, GPU prior trained on
                                     # every tour of 9,300+ it finds; FRESH=1 rebuilds from anchors instead of polishing
```
- **Output:** each run writes to `runs/nnrpa_<mode>_<date>/`. `trainer.log` shows each training round with its
  loss and a C++ vs PyTorch check, which must match. In `prod`, anything above 9,497 is in `best.txt` and is
  flagged "ABOVE SEED" in `search.log`. Check it with `python3 tools/rule_check.py`.
- **Other knobs:** `THREADS`, `POLICY`, `ANCHOR_MIN`/`ANCHOR_MAX` and `THREADS_PER` (bench) are environment
  variables. `tools/nnrpa_score.py` scores any set of logs.

### Hunt options and expert iteration (2026-12-20; found 9,498 and 9,499)

New `snrpa` options (all off by default, so the runs above behave as before):
- **`--dvis B [--dvis-until M]`:** a GNRPA prior of −B on every policy move before move M (default 90) that lands on a
  dance square (`--dance-tour FILE[:K]`: squares sat on from move K on). Each such landing spends a visit the dance needs.
- **`--tm-window W`:** the oracle tries only templates that started within W moves of the rollout's current move number
  in their donor. Before this, a rollout spent its few tries mostly on dances that could not fit.
- **`--tm-dedupe`, `--donor-all`, `--gbest-p P`:**
  - `--tm-dedupe` keeps identical templates once;
  - `--donor-all` takes templates from every tour in a donor file, not only the first;
  - `--gbest-p P` sets how often a restart anchors on the best tour so far (previously fixed at 0.7).
- **`--prior-k K`:** an ensemble prior, files `FILE.0` to `FILE.K-1`. Every restart draws one member at random, which is
  Thompson sampling over plausible priors. **`--export-v2`** adds each position's full state to the exported rows.

An A/B on deep anchors (moves 20–40 of 9,497 kept, the rest rebuilt; 2 threads each, 12–14 min, two rounds) gave a
mean restart of 7,764–7,864 for plain hybrid and 8,314–8,767 with each new option (`runs/nnrpa_ab`).

**Expert iteration (`scripts/nnrpa_awr_run.sh`):**
- **Expert:** NRPA on all 32 hardware threads, split over both CCDs.
- **Apprentice (`tools/nrpa_awr.py`):** trained on the GPU from every finished restart, good or bad.
  - It is an ensemble of 8 policy priors with snrpa's architecture, plus value networks that exist only on the GPU.
  - Policy target: advantage-weighted regression. A move is imitated in proportion to exp((R − V(s)) / β), where R is
    the minutes of the tour through position s and V is the value network's estimate. Moves that beat the position's
    expected outcome count most, so easy late anchors that always rebuild the record no longer dominate the data.
- **Regularization without a fixed holdout:**
  - each member sees each tour Poisson(1) times (online bagging) and stops early on its out-of-bag loss;
  - AdamW weight decay, an entropy bonus, and a KL trust region to its previous version;
  - each round first scores the ensemble on the tours that arrived since the last round, which it has never trained on.
- **Parity:** a check compares snrpa's loss for the prior with PyTorch's, as before.
- **Temperature:** `scripts/thermal_gov.py` lowers the scope's CPU quota evenly for all threads when Tctl nears its
  target, so every core slows equally.

The run found 9,499 five minutes in and then nothing better in 8.5 hours.

### Milking 9,499 and the restart portfolio (2026-12-20/21; nothing above 9,499)

Every method so far made its progress right after a fresh start and then plateaued, so the next step was to exhaust
the new record and then run many short fresh starts.

**Milking.** The runs above left 141 distinct 9,499 tours, 50 of 9,498 and 181 of 9,497. None of these went above 9,499:
- the free-sink maximizer on all 372 tours (47 of the 9,498s became 9,499);
- 16 whole-tour and prefix LNS jobs of 20 minutes;
- a warm NRPA polish with the trained ensemble;
- a dance rebuild (anchors 90–150).

**Restart portfolio (`tools/portfolio.py`, `scripts/portfolio_run.sh`).** Two lanes of 16 threads each ran fresh
40-minute episodes. Each episode drew one idea, got a fresh AWR ensemble where the idea used one, and was seeded with
the current frontier (every distinct tour within 3 minutes of the record). The orchestrator verified any record at once.
62 episodes ran over 21 hours and produced 61,679 pool tours. None went above 9,499:

| Ideas | Episodes | Best |
|---|---|---|
| Frontier seeds, varied anchors, oracle window, free-sink cap, table/nn/hybrid policies | 22 | 9,499 |
| Near-record tours whose last 60 moves differ from the record's (no record tours or record-dance templates) | 17 | 9,499 |
| Family bests only (179 rule1 families that kept their own dance) | 22 | 9,497 |
| Fresh rule-aware AZ tree as one lane | 1 | stopped after 12 min (thermal, below) |

The record's ending is the wall. Every 9,499 shares at least its last 40 moves with `rules_9499.txt`: the ending found
on 2026-11-18 plus most of the dance the AZ tree found on 2026-12-15. Tours whose last 17 moves differ reach at most
9,436.

**Thermal lessons on the 9950X** (1-second traces of Tctl and the busiest processes):
- **Spikes come from load steps.** Steady load at 2,800–3,200% over 32 threads holds Tctl at 82–85 °C. The 88–95 °C
  spikes came from sharp quota cuts and from single-threaded helpers running outside the governed slice. Change load
  smoothly and keep helpers inside the slice.
- **Split jobs by SMT sibling.** CPU N and N+16 share a core, so split jobs as 0–15 and 16–31. With even/odd splits each
  job held 8 whole cores; when one job stopped, the other 8 cores boosted hard.
- **The rule-aware AZ tree runs badly beside a busy lane.** It ran at 7–30k evaluations/s and swung Tctl between 83 and
  91 °C.

### Rule-aware AZ tree alone (azr4, 2026-12-21; nothing above 9,499)

`scripts/azrule_run.sh RUN_DIR HOURS TARGET_C` runs `nnastar.azrule` on the whole machine. It used the azr1 settings
that found 9,497, plus the per-round exploration ramp, and started from the azr3 network. Its imports were:
- the 186 family bests;
- 300 distinct climbs of 9,499;
- 423 tours of at least 9,000 whose last 30 moves differ from the record's (best 9,493).

Each cycle grew a fresh tree for 20 minutes, ran 12 minutes of rmix LNS from its best tours, then retrained the
network. The run lasted 6 hours (11 cycles) and found nothing above 9,499:
- **Speed:** 357–419k evaluations/s, 2.6× azr1.
- **Finishing:** 54–80% of games finished; the best game in a tree was 9,498 (cycle 3).
- **LNS rounds:** each round's pool of about 166 tours was topped by 9,499.
- **Other endings:** of 1,485 distinct tours, those whose last 17 moves differ from the record's reached at most 9,456.

Tctl peaked at 90.1 °C. The LNS rounds are the hot part: 12 processes held 89–90 °C even at the governor's minimum
quota, so the run dropped to 8. Memory stayed at 15.5 GB.

### Where 9,500 would have to come from

`tools/floor_scan.py` gives the best tour at each floor depth F over all 93,580 distinct tours saved by the rule-aware
runs (`runs/**/pool*.txt`, `best*.txt`, imports and `data/tours/rules_*.txt`):

| Floor F | Best T | Rise R | Stranded Ψ |
|---|---|---|---|
| 178 | 9,341 | 370 | 2,842 |
| 179 | 9,401 | 372 | 2,848 |
| 180 | 9,436 | 373 | 2,878 |
| 181 | 9,465 | 373 | 2,913 |
| 182 | **9,499** | 377 | 2,947 |

- **Each floor unit nets about 30–35 minutes.** A unit is worth 64, but it strands about 33 more height above the floor.
- **Within a floor the best tour only creeps up.** 9,497 → 9,499 was 2 more units of rise, with F and Ψ unchanged.
- **No saved tour reaches F = 183.** If the trend held, it would be worth about 9,530. The old free-wait tours reach
  F = 185–197, but they break the rules.

So 9,500 needs either one more unit of rise at F = 182, which every recent search has tried, or a first tour at
F = 183. Every search so far ranks tours by T alone. A floor-first search, ranking by F before T or adding a bonus per
floor unit, would look for that tour directly. It has not been tried.

### Floor-first search and the 9,580 record (2026-12-21/22)

**Floor bonus (our attempt).** `src/rulelns.cpp --fbonus B` scores tours by T + B·F; with the bonus off it reproduces the
old binary move for move. `--fdump FILE FMIN` keeps every accepted tour with F ≥ FMIN. `tools/floor_search.py` (launched by
`scripts/floor_run.sh`) runs these jobs and checks any new record exactly. Each job is pinned to its own CPU, alternating
CCDs; slots count every LNS process, and `RUN/STOP` ends a run cleanly. 37 jobs with B = 40–250 found **no tour at F = 183**.
Penalising the climb's visits to f7, f8 and g8 (`--vpen`) never freed one: every square next to h8 already has 3
arrivals. The climb lifts f7, f8 and g8 to h8's height through their opposites (c2, c1, b1) and sits on them to drag h8
down from 17.

**9,580 (Gemini).** The floor unit was lost elsewhere: in the 9,499 dance the jumps b8 → d8, c8 → e8 and f8 → h8 are
two-square jumps, each needing a 3-unit sit (floor −1 instead of −2). Gemini's climb leaves c8 in group B and d8 in group A, so
the dance steps b8 → c8 → d8 → e8 one square at a time, and only the final f8 → h8 sit is short: F = 184.

**Polishing 9,580 (nothing higher).** `runs/gem1`, 12.5 h: 366 jobs, half prefix LNS (`build/rplns`) against the new dance
as a template, half whole-tour LNS, seeded from 9,511–9,580 plus every tour within 5 of the record. `tools/maxsink.py` found
no gain either. What remains:
- The dance has 87 sits; every pair of squares gets its full 6 sits except (d6, d5), which gets 5. The one hop (e4) is not
  a dance square.
- A single checkerboard over the whole left side (no parity shift between rows 6 and 7) would give at most about +20, and
  only if the climb also skipped d5.
- The corner around h8 is saturated (g7, h7, h6 and g6 3 visits each; f7, f8 and g8 spent on lowering h8). Each corner
  visit freed would be worth about +68, but no rerouting was found.

### Learned-value beam search: 9,902 to 10,011 (2026-12-24)

`src/vbeam.cpp` is a beam search with one layer per move, so all states in a layer have spent the same number of visits.
Each layer keeps its best states per bucket (points stranded above the two groups; in the merge also the number of useful
merge sits left).

**Value of a state** = an analytic estimate + a network's correction:
- **Analytic:** minutes so far, height still to come off, an ideal two-group dance on the visits left (limited by a
  matching between neighbouring dance squares), and the visits left on the opposite squares. A 1-unit merge sit moves the
  opposite square to the other group, so a dance square in the wrong group needs an odd number of such sits. All of it is
  bitboard arithmetic.
- **Network:** per-square and opposite-pair embeddings, one small network evaluated on the CPU (about 1 µs per state in all).
  `tools/vtrain2.py` trains it on the GPU while the beams run. Targets are the beams' own results, backed up through each
  beam's tree. A residual network that also sees the board turned by 180° learns them first and teaches the small one.

**What mattered:**
- **Blending the two values.** Ranked by the network alone, every family of tours stopped at a value the network kept
  confirming to itself: it expected little from the merge, started the dance early, and learned that the merge gives little.
  Beams 30 times wider changed nothing. Ranking the merge by analytic + β × network, with β drawn from 0 to 1 for every
  beam, took one family from 9,629 to 9,998 and another from 9,630 to 10,011.
- **New climbs.** 9,902 looks optimal for its own climb: beams from any of its moves from the 10th on return 9,902. A
  generator (`--climb-gen`) lists climbs by the price of the visits they spend; the records use climbs of 25 and 23 moves
  instead of 26.
- **One family at a time.** `tools/vb_sched.py` gives each climb family its own run and goes back to those that improve.

```
TRAINER=tools/vtrain2.py bash scripts/vb_run.sh runs/x 15 "--pool data/tours/rules_10011.txt --W 150 --Wtot 9000 \
    --k0 26 110 --noise 20 --distc 30 --dmax 12"          # 15 beam workers + the trainer; stop: touch runs/x/STOP
printf 'beta 0\nbetaw 1.2\njit 1\n' > runs/x/ctl.txt       # live settings: a random blend for every beam
python3 tools/vb_record.py runs/x                         # exact check, saves a new record to data/tours/
```

### Exact merge and dance search: 10,011 to 10,096 (2026-12-25/26)

A record tour has four phases: the **climb** (24 moves, up to height 17 beside h8), the **gathering** (to about move 48, until all
live squares stand on two levels), the **merge** (to about move 95: one-unit sits that sort the squares into a checkerboard) and
the **dance** (four-unit sits on 30 squares). The last two are now solved almost exactly, so a gathered board can be judged by its
best finished tour in 5 to 20 seconds on one thread.

- **Merge** (`src/mitm2.cpp`): a board is a 64-bit group mask, two bits of visits per square, the knight's square and the distance
  of the two levels. Layers of up to 40 million states run forward from the gathered board and backward from the finished
  checkerboards and are joined where they agree. Every joined merge is replayed with the real rules.
- **Dance** (`src/dance.h`): a beam over walks on the dance squares, ranked by minutes so far plus the ideal rest. It finds in
  0.1 s what the learned beams missed by 4 to 16 minutes.
- **Clusters** (`--clusters`): boards with the same groups and the same used dance visits share one search, so about 30 boards
  cost as much as one. Larger clusters lose the best results.

**What brought records**
1. *Another dance set.* Of each opposite pair one square dances. Six central pairs are open; 17 of the 64 choices have a perfect
   route through all 30 squares that ends beside h8. Dancing on c3 and d3 instead of f6 and e6 led from 10,011 to 10,081.
2. *Colour balance.* The dance alternates between light and dark squares, so surplus visits on one colour are lost. f8 (dark) is
   needed for the climb, which the early group swaps on light squares have to make up for.
3. *The exact dance solver*: 10,085; *repeated swaps on one square*: 10,086.
4. *Evolution of gathering paths* (`tools/gwin_loop.py`): change a window of a good path, or cross two paths, follow the old
   squares afterwards with adjusted waits, score the new boards exactly, repeat. The beams before could only regrow everything
   after a cut. This gave 10,096.
5. *Trunks as islands* (`tools/gwin_islands.py`): all records from 10,076 on shared nearly the same squares for moves 25-38, simply because
   only that line had been optimised. Left to evolve on their own, other lines rose from 9,850 - 9,960 to 10,019 - 10,096 in a few
   rounds. Two independent lines end at exactly 10,096.

**What the exact scores say**
- *Prices.* On the record boards no extra visit on any ordinary square is worth anything; only f8 is (+120 to +136 minutes).
  Losing one costs 0 to 5 minutes on about half of the ordinary squares (60 to 130 on others), 0 to 24 on e8, d7, c8 and f7,
  and 136 or more on the dark dance squares.
- *Climbs.* `src/climb.cpp` finds no climb that avoids f8 and uses no dance square except e8, f7, d7 and c8 (up to 36 moves,
  1.5 million states per move). The cheapest climbs have 23 moves, the records use 24.
- *Height splits.* In all good boards the two groups are a split by starting height: 10, 7, 6 and 5 (and 12) in one group, the rest
  in the other. More than 95 % of all generated boards use three such splits. Beams aimed at 250 other splits gave at best 9,881
  (8/9/11/13); most are 300 minutes behind, but they had far less search time than the known ones.
- *Dance sets.* After the same treatment: c3 d3 (set 3) 10,096; c3 e6 (set 1) 10,092; f6 e6 (set 0, the older records) 10,024;
  c3 e6 e5 (set 5) 9,888. Set 4 and the others only had a first scan.
- *The ceiling at 10,096 was one of the search, not of the puzzle.* Two dance sets and several openings stopped at almost the same
  value, and it looked like a maximum. The 10,283 tour uses the same 30 dance squares. Two limits built into the merge search hid it:
  the dance could only start on c3, d3 or d4 (10,283 starts on a2), and the two groups could only swap roles while the knight sits
  on a dance square (10,283 swaps on f3 and then fetches the stranded c6). The next section has the search that found it.

```
for x in "merge mitm2" "gwin gwin" "dance dance" "climb climb"; do set -- $x; g++ -O3 -march=native -std=c++17 -pthread -o build/$1 src/$2.cpp; done
python3 tools/seed_set.py data/dance_sets/D.txt runs/s 300 '--swaps "c3 d3 d4 d5" --xrep "c3 d3 d4 d5" --xcap 2 --ends "c3 d3 d4"' data/boards_D.npz
python3 tools/gwin_islands.py runs/i 3 --resume runs/s/data.npz              # every trunk on its own
python3 tools/gwin_loop.py runs/x 3 --resume runs/i/data.npz                 # then across trunks; stop: touch DIR/STOP
build/dance MERGES.txt OUT.txt --W 2000                                      # finish a file of merges
```

### Boards and walks: 10,283 (cloud session, 2026-12-25)

A second Claude session, on two slow cores in the cloud, found 10,283 with a different program (`aimlns/`, its own notes are in
`aimlns/HANDOFF.md`). It searches only the first 50 moves. Everything after that is judged by a fast solver:

- **Walk** (`aimlns/src/walk.h`): the one-unit sits between the gathered board and the dance are a path on a fixed graph, because the
  knight never stops on a dance square there. A beam over sits with a small network finds a good walk in 1 to 20 milliseconds. The exact merge
  search above needs 5 to 20 seconds for the same board.
- **Families** (`aimlns/src/families.h`): all 406,372 paths of single steps through one square of every opposite pair, grouped into 22,612
  families, instead of the six hand-made dance sets used above. The dance may start anywhere.
- **Merge** (`aimlns/src/mergebeam.h`): many small beams (width 60 to 300) ranked by two networks that learn during the run which
  position of a good line they should have kept. Main pool, islands and an archive of tour kinds keep the search varied.

On the 9950X (24 threads, one minute) it makes 8,200 tries and 360,000 walk searches, and goes from the 10,002 tour to 10,283 in about
15 seconds.

**The lesson:** a solver a thousand times faster, applied to every dance instead of a few, was worth more than exact scores for a narrow set.

```
cd aimlns && make all && ./build/aimlns selftest
./build/boards --out ../runs/x --threads 24 --hours 10 --archive-share 0.6 --main-share 0.3 --learn 0.08 --kinds 1500 --breaks 14 \
    data/boards.tsv                                        # stop: touch ../runs/x/STOP
```

### Many short experiments around 10,283, and 10,295 (2026-12-26)

After the 10,283 tour the question was what else could beat it. Each idea got 1 to 15 minutes of the 9950X. The tools are in
`aimlns/lab/`; new options of `boards` are `--floor`, `--reroute`, `--knight-ends`, `--only-last`, `--least-minutes` and `--most-minutes`.

**The ceiling told where to look, and that gave 10,295.** The second family of the table was at 10,237 and even a million-wide beam from
its 322 best climbs stopped there. `boards --only 3f3f3f0f0f030300:f8 --archive-share 0.92 --new 0.45 --reroute 10050` found 10,295 after 21
minutes, from a line of 10,056 that was cut after the climb.

**Around 10,295** (`lab/middle.cpp`): with the same levels and depths of all waits after move 30 and no extra moves there are 351,714 boards
in 9,410 groupings, all of them checked: none beats 10,295. A million-wide beam from its climb (2.9 million boards) ends there too. If b6 and
c7 stood in the lower group the tour would gain 63 minutes. Such groupings exist (worth 10,504 with one more visit on every square,
10,295 itself 10,441), but the visits that are left give 10,035 at best so far.

**In the family of 10,283 several ways lead to that tour and none goes further:** the many small beams of `boards` (from any start), one beam of a million positions
from the very first move (`lab/bigbeam.cpp`, 4.5 million boards judged in 5 minutes), and whole-tour neighbourhood search from a
10,247 tour (`build/rulelns_x`, 8 minutes). The last phase is optimal for its start (`build/dance`), and no free wait can be longer.

**Measure the ceiling first** (`lab/ideal.cpp`, `lab/caps.cpp`): keep the minutes and visits of a board, let every square stand in either
group, and anneal. This tells in a minute whether a kind of tour can beat the record at all.

| Kind of tour | Best found | Ceiling | |
|---|---|---|---|
| Record family, 3f3f0f0f0f0f0300 | 10,283 | 10,309 | nearly exhausted: moving one or two squares to the other group, or up to three more visits, change nothing |
| Family 3f3f3f0f0f030300 (dances on f6 and e6) | **10,295** | 10,375 | most room, so it got a search of its own. The new record's board is two squares (b6, c7) from 10,358 |
| Family 3f3f1f0f0f070300 (dances on c3 and e6) | 10,224 | 10,364 | boards of 881 minutes at jump 48, 10 to 20 squares away |
| Dances with one or two breaks | 10,226 | 10,310 | |
| Climb to d8 instead of f8 (21 to 23 moves) | 10,010 | 10,040 | |
| Climbs to g5 and g6 (new) | 9,345, 9,425 | 9,400, 9,570 | cost too many useful visits |
| Dance of 31 squares that ends on g8, f8 climb | 9,745 | 10,260 | the walk needs g8 |
| Dance that ends a knight move from h8 (f7, g6) | 10,049 | about 10,180 | |

**Other checks without a gain:** boards with a deeper floor (10,121 after 12 minutes), single waits of up to 15 levels, all 65,536 splits of
the starting heights (9,972: the few squares that leave their level matter), 150 families for each of 8,700 boards, and a walk search that
keeps more ways (1,195 best boards). `lab/climbs.cpp`, which keeps room for every plan, finds no climb below level -5 that is worth its moves.

**Other ways between the same waits** (`src/reroute.h`, `lab/reroute.cpp`, option `--reroute`): the heights of a board depend only on the
waits. Between two waits the knight can often take other squares, which leaves other visits for later. The beams keep at most 30 such
variants per position. Trying all of them raised 286 of 522 efficient lines, often by 131 minutes (10,032 to 10,163), but the lines that were
already best (10,220 and more) hardly gained: 4 of 50, the most 23 minutes. `lab/profile.cpp` also changes one to three of the waiting squares: no gain for
the 40 best lines.

### Fetching the stranded square later: 10,306 and 10,366 (2026-12-26)

The search had stopped at 10,295 because every search judged boards by the same walk, and that walk was too narrow. Once per walk the
two groups swap roles, and the knight's opposite square is left behind one level too high. The walk search fetched it at once, over two or
more squares without a wait. It can also wait: after one useful wait of each group the square stands two levels above the upper group and its
partner two below, so a wait of two levels there still brings both back (`LATER` in `aimlns/src/walk.h`).

- 766 of the 2,400 best boards became better, one of them from 10,172 to **10,306**.
- The network that ranks positions of the walk had never seen this: only 11 % of the best walks survived a narrow search. After one round of
  tuning (`walklab rank` + `tune`, 6 minutes) the next search found **10,366** within two minutes and **10,372** after four.
- How it was found: a list of everything the walk search does not allow, each point tested on its own. Without a gain: three swaps instead of
  one (no complete walk at all on the record board, `src/mitm3.cpp`), swaps and dance starts with the groups 2 apart (11 of 2,400
  boards), passing over dance squares that are used late.

### The general walk solver (2026-12-26/27, `aimlns/src/walk2.h`)

One step further: a walk search without the limit of one group swap, with every moment at which a stranded square can be fetched, and with a network
that sees each square relative to the present (`walknet2.h`), so that one network serves any number of swaps. `boards` uses it when built with `-DGENERAL`
(network `data/walknet2.bin`, trained by `src/walklab2.cpp`, first on walks of the old solver, then on its own).

- **Better walks:** after training it beats the old solver on 57 % of random boards and loses on 2 %, by 40 minutes on average.
- **One setting was worth more than the training.** Both solvers kept only 2 to 5 positions with the same groups, "for variety". With 8 + width/60 a
  search of width 300 misses the best known walk by 13 minutes instead of 31, and width 3,000 by 2.5 instead of 17 (`lab/walkvar.cpp`, 240 boards that no
  network had picked). Measure such limits on unselected boards: on boards from the archive every network looks best to itself.
- **Time counters** showed that 75 % of a run went into re-routing. With less of it and smaller tries (`--fast 1`) a run makes 4,000 tries a minute
  instead of 600. Islands that start from nothing now reach 10,372 within two to nine minutes.
- **So 10,372 looks like the top of this model** for the family 3f3f3f0f0f030300. All other families stop at 10,295 to 10,297 (`--without`).

Extensions that were built and tested, and did not help:

| Idea | Result |
|---|---|
| Two or three swaps | about 400 minutes behind on average, with trained scores |
| Walk begins before all points are gathered (some 1 or 2 levels above) | better for 2 of 600 lines, none near the top |
| Walk begins with up to 12 points still below the groups | 9,300 to 9,500: it runs out of useful waits |
| Any real move, up to four jumps, from every position of the record's walk (`lab/gap.cpp`) | nothing better |
| Climbs that dig below level -5, now also with waits inside the sinking group | the only one reaches -6 after 34 jumps instead of 23 |
| `--relax`: climb on a mix of length and what the groups would be worth with more visits | groups worth up to 10,584, but none that plays better |

### How tight 10,372 is (night of 2026-12-27)

What limits each part of the record, as far as possible by exact search:

- **The climb cannot be shorter.** h8 stands at 17 and only sinks together with another square at 17, so squares have to be raised to that height, and a
  square rises only while the knight waits on its opposite. `lab/ladders.cpp` lists all minimal combinations of raised squares (98 + 2 pairs; one square is
  never enough). `lab/shortclimb.cpp` searches the climbs of a combination exhaustively. For the record's dance only b1 + c1 works, it takes at least 23
  jumps, and f8 is the only dance square that can pay for it. No climb goes below level -5 within 27 jumps. All 2,748 climbs of up to 26 jumps were used as
  starting points (earlier runs knew 380 of them): 10,372 again.
- **The dance has the largest possible number of waits.** Its waits alternate between the two square colours, and the climb takes one visit from the colour
  of f8. That leaves 44 + 44 = 88 waits and one spare visit of the other colour, which pays for the group swap on e6.
- **The walk uses everything its board allows.** From the visits left and the groups one can count how many useful waits are possible: 29. The record makes
  all 29. Boards that allow 30 to 37 exist, but there the knight cannot connect them (best 10,319 predicted, against 10,389 for the record's board).
- **General moves around the record:** from every seventh position a beam with all legal moves goes on for ten jumps, through finished boards
  (`lab/bigbeam.cpp --through 1`): the best continuation is always the record itself.

- **Nothing is hidden among the boards the search meets:** a beam of 300,000 met 988,000 boards; a sixth of them, from all ranks, got a walk search of
  width 300 (`lab/bigbeam.cpp --census 3000`). None was predicted above the record's board, and the next best kinds end at 10,320.

New kinds of tours, each with its own training and breeding:

| Idea | Best | Why |
|---|---|---|
| Three swaps | 10,282 | every further swap that fetches the stranded square costs about six jumps and one dance visit |
| Five or seven swaps | below 10,250 | the same |
| 31 dance squares (with g8) and two swaps | 10,247 | as many long waits as the record, but the walk is worth less; ten islands ended exactly here |
| All families except the record's | 10,301 | family 3f3f3f071f030300 |
| Dance on 29 squares: the central pair d5/e4 stays free and can swap the groups in three jumps without a dance visit (`FAMILY_LEAST=29`) | 10,160 | the walk gets better than the record's (30 waits, two swaps, 1,051 minutes), but the dance has three waits less |
| The record's family with h8 in the upper group and two swaps | 10,101 | not trained further |
| Smaller groups, more points between or above them on a board (`BOARD_GROUP`, `BOARD_MIDS`, `BOARD_ABOVE`), four jumps between waits (`WALK_JUMPS`) | 10,372 | every one of 14 islands |
| Pieces of the dance in the middle of the walk (a2 a3 a2 a3, then on), a final dance that starts further along the path | 10,372 | costs almost nothing, but opens nothing either |
| Dance or swap from groups two apart | 10,372 | one more level for one wait; rarely possible |
| Waits of up to 8 levels before a jump inside the sinking group | 10,372 | other ways to the same boards, up to 10,367 |

The solver keeps all of these moves (`walk2.h`; `WALK_ONLY=3,5` sets the numbers of swaps, `WALK_PIECES=0` and `WALK_NOCHAINS=1` switch the new ones off).

Two flaws came to light on the way, and with them repaired the search is much stronger:

- **Weak keys.** Visit masks were mixed by multiplication only, so on the top row "one visit left" and "two visits left" could get the same key: on g8 for
  half of all patterns. Boards were skipped as known, and the cache of dance losses gave wrong answers. Families that dance on g8 gained 200 to 300 minutes.
- **Unfair lessons.** The network that judges boards learned from walk searches of width 25, which are 100 to 250 minutes too low for unusual boards. With
  `--fair 0.2` it learns only from boards played with width 300, a part of them picked at random: error 84 minutes instead of 168, and 97 % instead of 71 %
  of the best boards come out on top. From nothing the search now needs ten seconds to 10,372, and most islands stand there after five minutes.

**Independent lineages.** The islands above still use networks that were trained on lines leading to the record, so they share its memory: of 20 short
islands 17 ended at exactly 10,372. A lineage with random networks that learns only from its own finds (`lab/freshnets.cpp`) went 10,230, 10,298, 10,301,
10,307, 10,308 in its first half hour. Those are the same values at which other islands had stopped before, so the landscape does not depend on the memory.
More lineages are running (`runs/cb/lineages.sh`).

### General search: 10,373 (2026-12-27, `general/`)

All programs since December 24 split a tour into parts and search each part with its own model. `general/` has no parts: one beam over raw positions from
the first jump to the last, one network that sees heights and visits, and an evolution of whole tours that begins with nothing. `METHODS.md` describes it.

```
cd general && make && cd ..
bash general/run.sh runs/ge/x 2 --threads 20 --wild 0.4 --whim 0.2                            # from nothing, 2 hours; stop: touch runs/ge/x/STOP
bash general/run.sh runs/ge/y 2 --threads 20 --start TOURS.txt --main 0.3 --slope 60 --pool 200 --wide 80   # with known tours, one per line
general/build/probe wide runs/ge/y/net.bin data/tours/rules_10373.txt --width 3000 --runs 6 --whim .1       # single beams from the empty board
python3 general/trace.py data/tours/rules_10373.txt                                            # a tour jump by jump
```

- **From nothing** it reached 7,000 minutes in 5 minutes and 8,750 in about 40, and found the climb, the two groups, the one-level waits and the dance by itself.
- **With 2,884 known tours** (9,800 minutes and more) as lessons, its islands reached 10,372 from the empty board within three minutes. A new tour of 10,373 came
  one and a half minutes after two changes: runs that must keep off all known ways for some jumps, and a population that keeps every kind of tour.
- **What the new tour does:** the dance begins with six waits on d7 and d6. Then the group sinks four levels before a jump inside the group (d6 to e4), and the
  knight steps up to d4 without waiting on e4. Later it crosses from c3 over d5 to c5 in the same way. Both ways use visits that the walk does not need.
- **The integer program of the cloud session** (`plans/solve.py`) shows that the gathering of the 10,372 tour has no longer tour in its model, for every cut
  from 30 to 47 waits. It has no path like the dance of 10,373, so that tour was out of its reach.

### Dances with hops, the longer ending, and what visits are worth (2026-12-27, evening)

`METHODS.md` has the table of all tests of that evening. How to run them (from the repo folder, after `make hops` in `aimlns/`):

```
cd aimlns; export DATA=../runs/cb/data5 WALK_EXCHANGES=1     # networks; one exchange of the groups
./build/hops ../data/tours/rules_10373.txt 3f3f3f0f0f030300:f8 2 300 4 53 60      # the record's boards against all its dances with up to two hops
./build/kbest OUT.txt --boards 7000 --least 10240 --keep 10335 LINES.tsv          # all walks close to the best, played by the real rules
./build/tricks OUT.txt --least 10100 TOURS.txt                                    # tours that beat the model from the same board
./build/freedance OUT.tsv --hop 12 LINES.tsv                                     # what a board would be worth with free hops
FAMILY_LONGHOPS=1 ./build/boards2 --out DIR --breaks 24 --neighbours 1 ...        # the search with hops over one or three squares
```

- **Hops were judged unfairly before.** `findBreaks` in `families.h` kept the first few paths of its enumeration for every pattern of flipped squares. Now it lists all paths and
  keeps those that lose least when the last square and any other one miss a visit. Then the dance with d4 and c4 flipped, the record's, reaches 10,372 too.
- **10,382 came from the exact search, not from the fast one.** `plans/merges.py` got the same ending (`plan.py`, `planlib.cpp`; dances that end on f6 or e7) and all 98 boards that it had
  bounded before (`plans/variants.py`). For the board ULLUUULULLLLLLL -5/-7 the bound was 10,387, and after 57 nodes it had 10,382 and the proof that this program holds nothing longer for the
  board. The fast search had stopped at 10,317 for this ending.
- **The longer ending:** the last wait has 4 levels instead of 3 if the knight then passes over g8 (a knight move inside its group) and steps up to h8. It costs a visit of g8, which the
  record needs earlier. Paths may now have leaves: f8 and one more square with two visits left hang on the path, the knight goes there and back.
- **Late visits are worth little.** The general search can begin in the middle of a tour with visits given back:
  `KM5_START=FILE general/build/evolve ..`, FILE: a tour, the jump, and lines like `h5=3 g4=3`. From nothing it finds the best end of a tour within a minute.

## Training

Run from the repo root. Each run directory gets `log.txt`, `log.csv`, `best_overall.txt` (the
best finished tour), the current weights `w_cur.bin`, a snapshot every 10 rounds, and its
settings. Add `--resume` to continue a run; other options given with `--resume` override the saved
settings (except the network size).

**Current approach: a reverse curriculum from known tours.** `data/tours/curriculum.txt` holds
1,272 complete tours with 654 different openings. Every one is checked exactly with
`tools/harvest_tours.py`.
- **Range:** 10 to 7,066 minutes and 15 to 135 jumps.
- **Harvested (114 tours):** found in the logs, searches, and training runs from the session.
- **Network-generated (518 tours):** the trained networks branching off those tours at random
  points, and playing from the opening with randomness. Mostly long tours, which all use the
  record's opening.
- **Opening search (640 tours, also in `data/tours/openings.txt`):** `build/opening_search`
  plays random 12–30-move openings from a1, then searches for a finish. It walks without
  waiting, sits to bring a square next to h8 to the right height, and repeats up to three
  times. About 1 random opening in 2,000 can still finish. These tours are short (10–148
  minutes), and nearly every one has its own opening.

Each game starts K moves into a tour picked at random. Every `--curriculum-every` rounds, K drops
by 1, until games start at a1:
```
python3 train/az_train.py --run runs/curriculum --start-tours data/tours/curriculum.txt \
    --curriculum-start 20 --curriculum-every 10 --backend torch --device cuda
```
- **Picking.** By default every tour is equally likely, which puts about 44% of games on the
  record's opening (where the long tours are) and the rest across 653 other openings. Lower
  `--curriculum-balance` toward 0 to weight openings more evenly instead.
- **End mode.** `--curriculum-mode end --curriculum-start 1` starts each game 1 move before
  that tour's finish, and moves the start back 1 move per step. This is the classic reverse
  curriculum: finishes come early, and it takes longer to reach a1.
- **Pacing.** `--curriculum-min-finish 0.5` steps back only once at least half the games
  finish.
- **Reading the log.** Each log line ends with where games started, e.g. `start start12` or
  `start a1`. Until it says `a1`, a "best" tour shares its first K moves with a known tour.

To add more tours, run `bash scripts/generate_tours.sh [games_per_job] [parallel_jobs]`. It
generates new tours with the networks, verifies them, and merges them into the set.

**A distance-weighted target.** Every game starts at a1, T=0, with no opening and no restarts
from the best tour. It uses the original exploration settings (C = 1.5;
τ = 1 for the first 25 moves, then greedy).
- A finished tour scores its minutes, as in the puzzle.
- A stuck tour scores minutes × exp(−d). Here d is the straight-line 3D distance (x, y,
  altitude) from the knight to h8, scaled so d = 1 at the start.

So a long tour counts more the closer it ends to h8:
```
python3 train/az_train.py --run runs/a1_dist1 --start a1 --dist-k 1
```
A first try with exp(−5d) (`--dist-k 5`) was too steep. A stuck tour at the start keeps 0.7%,
and the agent's games ended around d = 2.5, keeping about 0.0004%. That amounted to "stuck = 0"
again, and over 110 rounds the knight kept drifting away from h8.
`<run>/best_target.txt` holds the tour with the highest target so far, finished or not.

**Before that: flat partial credit, which never finished.** Two runs let stuck tours keep 50%
of their minutes (`--credit 0.5`, plus `--cpuct 4.5` or `--tau1 2 --tau2 1`). They ran 684 and
892 rounds, about 22,000 and 28,500 games, and neither reached h8. The agents learned to sink
their own group for minutes and ended a median 30–48 units below h8. Logs: `results/logs/06_*`.

For comparison, with the opening and restarts (`05_*`), all three higher-exploration settings
reached h8 in their first round. The original settings took 14 rounds.

The main options (`--help` lists them all):

| Option | Default | Meaning |
|---|---|---|
| `--workers` | half your logical CPUs | parallel self-play processes |
| `--games`, `--sims` | 32, 1600 | games per round; tree-search simulations per move |
| `--steps`, `--batch` | 150, 256 | training steps per round, and their batch size |
| `--start` | `a1` | `a1`, or `opening` (start after the fixed 23-move opening) |
| `--cpuct` | 1.5 | exploration constant C (move values are rescaled to 0–1 in the tree) |
| `--tau1`, `--tau2`, `--temp-moves` | 1, 0, 25 | move temperature for the first 25 moves, then for the rest (0 = always the most-visited move) |
| `--dir-alpha`, `--dir-eps` | 0.3, 0.25 | Dirichlet noise on the root move probabilities |
| `--credit`, `--credit-ramp` | 0, 60 | partial credit for stuck tours (0 = the puzzle's rules) |
| `--dist-k` | 0 | if > 0, a stuck tour keeps exp(−k·d) of its minutes instead (d = scaled 3D distance to h8) |
| `--start-tours` | none | tour file for the curriculum (one tour per line) |
| `--curriculum-mode`, `--curriculum-start`, `--curriculum-every` | start, 20, 10 | where games start (K moves in, or K before the finish) and how often K steps |
| `--curriculum-min-finish`, `--curriculum-balance` | 0, 1 | finish rate needed to step; how evenly openings are picked |
| `--restart-prob`, `--seed-tour` | 0, none | Go-Explore restarts from a random point on the best tour |
| `--self-imitation` | 0 | copies of the best tour added to the training data each round |
| `--backend`, `--device` | numpy, cuda | train in NumPy on the CPU, or in PyTorch |
| `--gpu-selfplay`, `--infer-leaves` | off, 8 | evaluate self-play positions in batches in the trainer (GPU with torch) |
| `--hidden`, `--layers` | 256, 2 | network width and number of hidden layers |
| `--classic`, `--q-max-weight` | off, 0.5 | classic AlphaZero averaging; weight of the best result in node values |
| `--reuse` | off | training steps per round = reuse × new positions / batch (about how many times each position is trained on); guards against overfitting |
| `--no-follow-exact` | off | single-player: don't make near-greedy moves follow the best proven line |
| `--est-weight` | 0.5 | share of the search's own estimate (when above the achieved result) in value targets; 0 = achieved results only |
| `--val-frac`, `--val-size` | 0.05, 20000 | games held out for the validation loss (`vlp`, `vlv` in the log) |

### On a Ryzen 9 9950X with an RTX 5070 Ti

- **Self-play is most of the time, and it runs on the CPU.** The tree search evaluates the
  network inside `az`, one position at a time, so it scales with `--workers`. Try 16 (one per
  physical core) and 32, and keep whichever finishes rounds faster. In the session, 2 cloud
  cores took 10–40 seconds per round.
- **With more cores, consider more games per round.** For example, `--games 64 --steps 300`
  keeps the same ratio of training to fresh data.
- **Put the network on the GPU for self-play too:** `--gpu-selfplay --backend torch --device cuda`.
  - Each worker plays all its games at once and sends its leaf positions to the trainer
    process, which evaluates them in large batches on the GPU with the same network it trains.
    The workers keep only the tree search on the CPU.
  - Give it many games per round (`--games 512` gives each of 16 workers 32 at once).
  - `--infer-leaves` (default 8) sets how many positions each game sends per batch. Raise it
    for bigger batches.
- **Bigger networks:** `--hidden` (width, default 256) and `--layers` (hidden layers,
  default 2). Without `--gpu-selfplay`, a bigger network slows the CPU self-play.
  - A run's network size is fixed when the run starts, so use a new `--run` directory to
    change it.
  - The included weights are 256 × 2.

A run that uses both cards fully:
```
python3 train/az_train.py --run runs/gpu_curriculum --start-tours data/tours/curriculum.txt \
    --curriculum-mode end --curriculum-start 1 --curriculum-every 10 --curriculum-min-finish 0.5 \
    --hidden 512 --layers 4 --games 512 --steps 600 --batch 1024 --buffer 500000 \
    --gpu-selfplay --backend torch --device cuda
```

### Reproducing the earlier runs

- **The original from-scratch run (2,952):**
  `--start opening --restart-prob 0.5 --workers 2 --games 32 --rounds 127`.
  In that run, restarts began before the first finish, from an early stuck tour; here they wait
  for a finished tour.
- **The exploration test:** the same command, plus `--cpuct 4.5`, or `--tau1 2 --tau2 1`, or
  both. Logs: `results/logs/05_*`.
- **The record (7,066):**
  1. Seed self-play from the best tour and keep it in the training data:
     ```
     python3 train/az_train.py --run runs/seeded --start opening --init-weights weights/from_scratch_net.bin \
         --seed-tour data/tours/tour_6303.txt --restart-prob 0.9 --self-imitation 4 --rounds 100
     ```
  2. Run a beam search guided by the trained network:
     ```
     build/az beam runs/seeded/w_cur.bin 100000 0.3 beam.txt 1
     ```
  3. Start a new run seeded with whichever tour is better, and repeat.

### Other modes of `az`

Run these from the repo root, or set `OPENING_FILE`. They start after the opening; for `eval`,
set `OPENING=0` to start at a1 instead.

- `build/az eval <weights> <sims> <seed> <out.txt>`: one greedy game with a large search.
- `build/az beam <weights> <width> <lambda> <out.txt> 1`: beam search ranked by
  minutes + λ × 10000 × the network's value. The trailing 1 keeps only positions from which h8
  can still be entered, which assumes the opening start.
- `build/az improve <weights> <tour.txt> <sims> <stride> <beta> <out.txt>`: replays a tour and
  lets the search take over from points along it.

## Checking a tour

```
python3 tools/check_tour.py "(0, b1), (0, d1), (8, d2), ..."
python3 tools/verify_tours.py
```

`check_tour.py` reports whether the tour is legal, its total minutes, the most visits to any
point, and any unnecessary sinks. `verify_tours.py` checks every tour in `data/tours/`, plus the
four question tours (high finish, no repeats, all points equal, short waits).

## How the agent works

- **Moves:** 24 jump types. The wait before each jump is implied by the jump, so every wait is
  necessary by construction.
- **Network input** (1,418 features):
  - each point's altitude relative to the knight (clipped to ±8)
  - each point's visit count
  - the knight's square
  - 10 summary features
- **Network:** by default two hidden layers of 256 units, about 435,000 parameters (set with
  `--hidden` and `--layers`). It outputs 24 move logits and a value: the expected minutes
  still to come.
- **Search:** PUCT, with values rescaled to 0–1.
  - Each wait earns its minutes / 10,000.
  - Reaching h8 ends the game.
  - Getting stuck forfeits every minute so far, or all but the `--credit` fraction.
- **Single-player search (default; `--classic` turns it off).** This is a one-player
  deterministic game, so it doesn't average the way two-player AlphaZero does:
  - **Node values** blend the average and the best result found (`--q-max-weight`, default
    0.5). A move is never rated below a line proven to reach a real end, since that line can
    always be replayed exactly.
  - **Solved subtrees:** once every move under a node has been searched to the end, its exact
    best value is final. The search stops visiting it, and passes "solved" upward. A solved
    root means the best move is known, and it gets played.
  - **Tree reuse:** the subtree under the chosen move becomes the next root.
  - **Caches** (per worker, keyed on the full position including the clock): network outputs
    are never recomputed, and solved values are reused across moves and games.
  - **Tours found inside the search:** every h8 the search reaches is a real tour. The best one
    per game is reported (`found` in the log) and saved, even if the moves played went
    elsewhere.
- **Value target:**
  - **Single-player:** the best result actually achieved from the position is a floor. That's
    what was played, plus any exact line that this search or a later one found, passed back
    along the game. The search's estimate can only raise the target, by half the difference.
  - **Classic:** half the actual remaining minutes, half the search's average at the root.
- **Policy target:** the share of search visits each move got, or the proven best move when the
  root is solved.
