# How the tours were found, and what comes next

Every method that has been used on this puzzle, in the order of time, with what it takes for granted and how far it got. Minutes are for the
rule in force at the time: strict tours up to 9,390, the rule **gt** since then (every wait has a longer length that breaks the tour).

| Method | What it assumes about a good tour | Best tour | State |
|---|---|---|---|
| Hand-tuned beam search (`experiments/py`) | a hand-made score | 6,303 | replaced |
| AlphaZero self-play, network + tree search (`src/az.cpp`) | nothing, but it starts from known tours | 7,066 | replaced |
| NRPA: playouts that adapt a policy, nested (`src/nrpa.cpp`) | nothing; needs a good start line | 7,911 | replaced |
| A* guided by a value network (`nnastar/`) | nothing | 8,123 | replaced |
| AlphaZero tree with max backup, one shared tree (`nnastar/az*.py`, `src/mz*.cpp`) | nothing | 8,595 | replaced |
| Local search on whole tours, families of tours (`subagents/`, `tools/famsearch.py`) | the longest tour is near a known one | 9,390 | replaced |
| The same with the rule gt, tree search and NRPA with learned policies (`src/rulelns.cpp`, `src/mz3.cpp`, `src/snrpa.cpp`) | the same | 9,499 | replaced |
| Corridor-pruned climbs and floor-first search (Gemini, `src/c8d8_hunter.cpp`) | a certain start of the dance | 9,580 | replaced |
| Beam search with a learned value (`src/vbeam.cpp`) | an analytic estimate of the dance | 10,011 | replaced |
| Exact search for the merge and the dance, evolution of gathering paths (`src/mitm2.cpp`, `tools/gwin_loop.py`) | gathering, then two groups, then a dance over one square of each pair | 10,096 | replaced |
| **Boards and walks** (`aimlns/`, begun by the cloud session): a learned beam up to the moment when all points stand on two levels, then a fast solver for the walk and tables for the dance | all points on two levels by about jump 55; the dance is a path of single steps with at most a few breaks | 10,283, later 10,372 | done: every variant ends at 10,372 or below |
| **Plans** (`aimlns/plans/`, cloud session, 2026-12-27): one integer program for a whole plan of waits, branch and price over all plans that lead to a board | the same, and one exchange of the groups | **10,382** | running, now also with hops and the ending over g8 |
| **General search** (`general/`, 2026-12-27) | **only the rules** (see below) | **10,373** | running |

What carried over from one method to the next:
- **Learn from what the search does wrong.** A network trained to keep the positions of good tours among the best few hundred of a beam is worth far more
  than one that predicts minutes. This came with the boards program and is the heart of the general search.
- **Small network, many positions.** All designs of the network predict about equally well; speed decides.
- **A search that confirms itself stands still.** Every learned search ended at a value that its own network kept calling the best. What helped each time was
  something that pushes it elsewhere: blended scores, penalties on squares, bans on known ways, fresh starts.

## The general search

`general/` knows the rules and the condition gt, and nothing about climbs, boards, walks or dances.

- **Position** (`src/rules.h`): height of all 64 points above the knight, visits left, the knight's square, minutes, and the points of a wait that no later
  jump has fixed yet. A move is (levels to wait, square to jump to). All legal moves are allowed.
- **One beam for the whole tour** (`src/beam.h`): all positions after k jumps compete, from the first jump to the last. Every way to h8 is a tour.
- **One network** (`src/net.h`): every square with its height and visits, every pair of opposite squares together, the knight's square. Score = minutes so
  far + what the network expects. About 6 million positions per second on one core.
- **Learning** (`train.py`, on the graphics card, while the search runs): from *outcomes* (positions of all beams with the longest tour that came out of them,
  weighted towards the good ones) and from *lessons* (where a beam that follows a good tour would have lost it, and to what).
- **Evolution** (`src/evolve.cpp`): each thread has an island, a population of tours that began from the empty board. A try cuts a tour at some jump and lets a
  beam run from there to h8, or starts from nothing. Which cuts, widths and tricks get the time is decided by what has paid so far.
- **The start**: before the first tour of 2,500 minutes there is nothing to learn from. The beams then use a plain score (minutes, distance to the height of h8, how
  far h8 has sunk), and every island works for itself. Without the credit for lowering h8, tours that wait near the bottom crowd out all others; no tour gets
  long unless h8 comes down, and it only sinks while the knight waits level with it.
- **Exploration**: runs with random likes and dislikes of squares; runs that must keep off all known ways for some jumps; islands that live with such a handicap
  from birth to end.

What it does:
- **From nothing** (random network, no tours): 7,000 minutes after 5 minutes on 22 threads, 8,750 after about 40 (while the program was still being improved). On
  its own it finds the climb, the gathering into two groups, the one-level waits that lose no point, and the dance in which both groups sink four levels at a time.
- **With the known tours as lessons**: after three minutes of training, islands that begin from the empty board reach 10,372. After twenty minutes, one beam
  of 3,000 positions finds 10,373 from the empty board in 3 seconds on one core.
- **The record**: 10,373 starts its dance on d6 and d7 and crosses to d4 over e4 without waiting there, with a visit that would have been left over. The boards
  program and the integer program have no such dance.

What it still leaves out, and why that should not matter: waits are whole numbers of levels (after a fraction of a level the group can only jump inside itself
until other fractions add up to a whole one, and the opposite points of these waits are lost), and a wait before a jump inside the group is at most 12 levels.

## What was tested around 10,373, and 10,382 (evening of 2026-12-27)

The question was whether 10,373 can be beaten by something that all programs leave out. Every idea got its own test. The last one in the table did it: 10,382.

| Test | Result |
|---|---|
| An easier game in which every square is one jump away (`evolve` built with `-DANYWHERE`) | It repairs every long wait at once: wait 4 levels, step up, step up to the opposite point, wait 2. Three jumps for 130 minutes and no point lost. On the real board only d4/e5 and d5/e4 are close enough for that. |
| More visits late in the tour (`KM5_START`: the search begins in the middle, with visits given back) | From jump 120 on, three more visits on all 24 squares outside the dance bring 18 minutes, from jump 99 on about 125. So these visits are used where they are worth most: before the dance. |
| A climb that comes later (`--below 8 --until 28`) | 10,115 |
| All walks close to the best one of 6,232 known boards, each with the best dance by the real rules (`aimlns/lab/kbest.cpp`) | 10,373 |
| Dances with hops, now counted fairly (see below) | 10,372, with the best choice of the dance 10,373 |
| A last wait of 4 levels, then over g8 to h8 | 10,318, from 10,301 |
| Hops over three squares | 10,289 for the dance of the 10,283 tour, 10,372 for the record's |
| Dances in any order, with free hops (`lab/freedance.cpp`, a bound) | no known board above the record's |
| Exact search over all merges (`plans/merges.py`) | 1,220 boards found, the 98 most promising ones bounded, 37 tree searches on the 28 that could still have a longer tour: 36 finished without one, one ran out of time after four hours and is running again. |
| **Exact search with the ending over g8** (`plans/variants.py`, then `plans/merges.py`) | **10,382**, one hour after the start |

**Hops.** Between two dance squares of the same colour the knight can pass over a square that the dance leaves out. The boards program has known this since the
cloud session, but it kept only the first 2 to 12 paths of its enumeration for every pattern of flipped squares, and those had their hops late in the dance, when
no square is left to pass over. It also had no such dances at all in searches that began from nothing. Both are repaired (`families.h`). The record's own dance
was one of those it had never seen.

**The record: 10,382.** The general search had found the ending over g8 for a shorter tour (10,318): the last wait has 4 levels instead of 3, then the knight passes over g8 and steps
up to h8. `lab/tricks.cpp` showed that the other programs did not know it. The fast search got no further than 10,317 with it, because the record needs g8 earlier. The exact search
found another gathering that leaves g8 alone after the climb. **The lesson:** a trick from the general search, put into the exact search, is worth more than either alone.

**How the tricks were found:** `lab/tricks.cpp` takes tours of the general search and asks the boards program for its best tour from the same board with the same
dance squares. Where the general search is ahead, it does something that the model does not know.

## What comes next

1. **Exact search on hops together with the ending over g8** (running): 31 boards, each with up to 40 patterns of flipped squares and two last squares, 1,149 programs.
2. **The one board whose exact search ran out of time** (running): its bound is 10,434.
3. **The general search from the new record** (running), with random likes for kinds of moves (`--style`) and places in the beam for plans that pay later (`--strata`).
4. **Half levels** in the general search, to test the one thing it still leaves out.

What did not help so far: finishing 138,000 known openings again with the general search (none above 10,373); beams ten times wider with the same network;
searching from any jump after the 52nd of the record.
