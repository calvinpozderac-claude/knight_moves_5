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

## The step to 10,430: what is missing (night of 2026-12-28)

All tours since 10,372 have the same number of waits in the walk ("class 0"). One more wait of each group ("class 1") makes a tour of about 10,430 minutes, two more 10,500. The
linear programs allow both, but no such tour has been found. To see how far away they are, the fast search may now **buy visits**: with `WALK_GIFT=30` a fourth visit of a
square off the dance costs 30 minutes instead of being impossible (`walk2.h`, `playBought` in `boardvalue2.h`). That gives a smooth way from legal tours to longer ones.

| Tour | Visits that are missing |
|---|---|
| 10,382 (legal) | none, and two are left over |
| 10,429 to 10,434 | **1** (on e1, g6, f2, g4 or f5, while e4 and h7 have a visit left) |
| 10,447, ending over g8 | 2 |
| 10,498 to 10,500 | 3 |
| 10,565 | 5 |

So every class costs two visits, and class 1 lacks a single one. 59 such tours are known, all from the board `ULLUUULULLLLLLL`. None could be made legal so far: not by other
ways between the same waits, not by other merges for the walks of 21 of them, and not by 9,000 plans near them (`runs/plans/around.py`): 95 % of those cannot have such a tour by their linear
bound alone or are not possible, 360 were solved as integer programs without one, 6 ran out of time.

**Two weak points found on the way.** (1) The beam over merges inside the exact search (`plans/mergelib.cpp`) never made a wait whose length only a later jump explains, and it gave
up on dance squares that were on their way to the wrong group although a later wait would have mended that. For the walks of eight known tours it found none of the merges; now it finds
six, and all of the 24 merges of tours that lack one visit. Before a branch of the tree is given up, it is now asked again. The results "no more tours" of the table above came
from the weak beam. With the new one, 27 searches of class 0
(all boards with a bound above the record) and 24 of 37 of class 1 were made again, with the same result. How far to trust them: three boards with known tours were searched as if the tours were not
known, for an hour each. With only the second question added, the search found 10,382 both times and 10,367 once in two runs, and it wrongly ruled out the board of a 10,372 tour. With the new beam
as well it ran out of time on the 10,367 and the 10,372 before it found them. So all this is evidence, not proof.

(2) The network that guides the walk search had been trained on other walks. Trained again on the boards of the present frontier (`src/walklab2.cpp`, ten
minutes), it is better with a beam of 25 than the old one with 2,000. `scripts/selfloop.sh` alternates search and training. **Correction:** that was measured on walks that may buy
visits. On legal walks the network trained this way is worse than the old one, see the next section.

## The blind spot of the walk network, and wider beams (afternoon of 2026-12-28)

The general search had a tour of 10,288 minutes over other dance squares (c3 and d3 instead of f6 and e6), and the boards program made only 10,159 of the same board. The reason was
the walk network that I had trained in the night: it had learned to count on visits that are not there, and it knew only the usual dance. All searches of the morning over other dances
and hops had used it. Measured on boards that no network had seen (how many minutes a search of width 300 stays below the best known walk, and how often it finds that walk):

| Walk network | usual dance | other dances | dances with hops |
|---|---|---|---|
| before the night | 28 min, 84 % | 70 min, 75 % | 29 min, 78 % |
| trained with bought visits | 148 min, 61 % | | 112 min, 60 % |
| **trained on 76,117 boards of 281 dances** (now `aimlns/data/walknet2.bin`) | **13 min, 93 %** | **58 min, 82 %** | **10 min, 94 %** |

The new one was trained on legal walks only, each time with the best walk that any of four networks found (`walklab2 rank --teachers`), in three rounds.

What the better network says:
- **All 151,682 stored boards judged again** (`lab/rejudge2.cpp`): none has a tour above 10,382.
- **New searches from nothing** find 10,372 within minutes on most islands and stop there; the other dances end at the values of before (10,370, 10,306, 10,289, 10,283).

| Idea of the afternoon | Result |
|---|---|
| h8 in the other group, so that the last wait can be on g8: 89 waits instead of 88 | A search that pretends h8 moves for free (`BOARD_FLIPH8=1`) ends at 10,374. Closed. |
| The general search finishes the legal beginnings of tours that lack a visit (`probe prefix`, 15,000 runs) | 10,382 again, if it may change everything after the 28th jump; 10,305 after the 40th |
| Hops over three squares, as in the tour of 10,288 minutes | They do not raise any bound for the record's squares. For its own squares the bounds are 10,367, and 10,430 with one more wait. |
| One pair of the dance played early, in the middle of the walk (`plans/anypiece.py`) | It costs both groups one level (62 minutes) and saves one wait. With two more waits the bound is 10,438. Two of four exchanges are closed. |
| All dances with hops in one integer program (`plans/anyhop.py`), one more wait | No tour that ends over g8; endings on f8 are open |

**The exact search missed lines.** (More than I knew when I wrote this; see the next section.) Its beam over the ways to gather had 8,000 to 24,000 positions. With 250,000 it finds better ones, and the bound for one more wait rises from 10,439.6 to 10,443.5. So
the trees that ended "without a tour" may have ended too early. They are being made again with a pool of lines from the wide beams (`plans/makepool.py`) and with one more look by a beam of 200,000
before a branch is given up (`DEEP=200000`).

## A wrong rule in the exact search, and learned beams for both halves of a tour (evening of 2026-12-28)

**Correction.** The beam over the ways to gather (`plans/mergelib.cpp`) dropped every position in which the knight could not reach a group that still has to sink. It looked only at the present
levels and forgot that the knight's own group may sink first, and that group often consists of dance squares and h8 alone: it does after every climb to f8. A fifth of the known ways were
invisible to **all** exact searches so far, however wide the beam. So every "closed" and "no tour" of the exact search in the sections above is weaker evidence than it says there.

**A learned order for this beam** (`plans/linebeam.h`). Instead of three guesses, a small network ranks the positions: it sees the height of every square above the board to come, the visits
left, the group in which each square must end, and the squares where the knight is and must arrive. How often the beam finds a way to the board of a known tour with just the visits that the tour
used, for ways it had not been trained on:

| Beam | 300 positions | 1,000 | 5,000 |
|---|---|---|---|
| guesses, with the wrong rule | 16 % | 37 % | 44 % |
| learned, with the wrong rule | | 81 % | |
| **learned, without it** | **97.6 %** | **98.4 %** | **98.8 %** |

**All climbs.** The programs knew 1,950 climbs of the usual kind. `lab/climbways.cpp` (all paths between the waits) and `lab/climbwaits.cpp` (all optional waits on the way), one after the
other until nothing new came, give 11,520. The paths were complete before; the waits were not.

With both, the question of the night could be asked again: do the tours that lack a single visit have another, legal beginning? For 16,726 later parts of 6,845 such tours (up to six visits too
many) the answer is no. On legal tours the same test finds a beginning wherever one is known. And renewing the two halves in turn (`plans/pingpong.cpp`) never got below one visit too many.

**Both halves in one linear program** (`plans/twosides.cpp`). A tour through a given board is a way to the board and a walk from it (with its dance) that together visit no square more than
three times. The linear program mixes whole ways and whole walks and says what a visit of each square is worth. For these prices one learned beam looks for a better way and another for a better
walk. Best way + best walk + three times all prices is a bound for all tours through the board, as far as the beams find the best ones. Where the bound stays above the record, the search
branches on how the visits of one square are split. The older program (`plans/merges.py`) mixed the single moves of the walk instead; there a visit costs almost nothing at the start and the
bounds are far too high. For the board of the record it said 10,391, this one says 10,382.7, and finds the 10,382 itself in 14 seconds.

Both networks learn from the program's own work (`plans/train_sides.py`): for the prices that came up, the best way and the best walk known at the end, next to what a narrow beam would have kept.

## All boards of a pattern at once (night of 2026-12-29)

A board fixes the groups of all 64 points. Boards that differ only in the groups of the 30 dance squares, or in the square where way and walk meet, are different boards for `twosides.cpp`, and there are
far too many of them. `plans/patterns.cpp` leaves both open: a **pattern** says only in which group the 33 points off the dance stand, and the linear program makes way and walk agree on the rest.

- Those points can only be split by their **starting level**: points of the same level stay together, because nobody waits opposite them before the walk (that would be a dance square). Only b1, g8 and
  c1 are exceptions. So there are 2^15 x 8 patterns in all.
- Every tour that has gathered its points by then passes the levels -7/-8, so those levels are enough.
- In the walk, a wait lifts the opposite point from the lower group to the upper one. So the first group of a dance square follows from whether, and before or after the exchange, the walk waits opposite it. The
  walk beam keeps that open and pays or gets the price of the group when it decides.
- Branches: how the visits of a square are split, the group of a dance square, the meeting square. The branch is taken that costs both sides most, by the columns known at the time.

**The best pattern** (`ULLUUULULLLLLLL LLU`, all known tours from 10,373 to 10,382 belong to it): in the morning of 2026-12-29 its tree was finished after 1,445 nodes, with the record, **10,382, found from nothing,
as the longest tour of this pattern**. The trees of 43 other patterns followed in the afternoon, with the same result. **These closings came too early**, see the next section.

**Other dance squares.** 101 sets of 30 squares leave some climb its squares and can be danced over without a hop, 785 more with one hop (`lab/setlist.cpp`). A quick look at all of them with the best pattern: only nine come
near the record, first of all `3f3f3f1f07030300` (e5 instead of d4, best known tour 10,370) and `3f3f3f071f030300` (e4 instead of d5, 10,306).

| Asked of the linear programs on the best boards | Answer |
|---|---|
| 672 dances with hops | hardly ever better than the plain ones, no bound rises |
| walks with three exchanges instead of one | 37 to 235 minutes behind at the same prices |
| one point left behind for good (400 boards) | all below the record at the first linear program |

## Hidden limits, and a sharper linear program (afternoon and night of 2026-12-29)

After 44 patterns had been closed, I looked for cut-offs in my own programs that have no reason in the rules, and measured how close the best known tours come to them.

- **Levels late in the gathering.** The beam over the ways to a board dropped every position with more than 15 - 0.45 x jumps levels that still have to sink, a guess from its first version. Most of the best known ways stand
  exactly on this limit, and 25 known tours above 10,360 lie beyond it. No exact search could find them. Three more levels are allowed now (`LINE_LEVELS`).
- **Dances with hops** were not in the pattern program. In its mixtures almost half of the walks use them (`HOPS=1` or `2`).
- **Weak networks close too much.** The network of the first tree of the best pattern kept its bounds about 30 minutes too low. With better ones the same tree had ten times as many open branches at the same size and was
  nowhere near its end after 2,000 nodes. A closing is worth only as much as the networks that found nothing better, so all trees are made again.

**A sharper linear program.** So far it said: a square's visits in the way and in the walk are at most three *on average*. Now there is one row for each k: ways with more than k visits of the square and walks with more than
2 - k visits are together at most one. Both beams get a price for every number of the visit.

**What closings are worth: nothing yet.** Without hops all 44 living patterns seemed to close after 1,398 nodes (longest tour 10,382). Then two tests that should have come first:

1. A tree of the best pattern that does not know the known tours (`CHECK=1`) gave up two branches with tours of 10,381 and 10,382 within 97 nodes.
2. A fixed set of 60 questions (prices and restrictions) from such trees (`BENCH`), asked with beams of 100 to 5,000 positions. Minutes behind the best answer:

| | width 100 | 300 | 1,000 | 5,000 |
|---|---|---|---|---|
| ways | 49 | 28 | 16 | 7 |
| walks | 61 | 56 | 41 | 9 |

With one price per square, as in all trees before that evening, it is hardly better. So every bound of these linear programs, the "closed" patterns of the morning included, rests on answers that are 40 to 100 minutes too low. **They are no
evidence that 10,382 is the maximum**, and the numbers for whole patterns in the sections above should be read that way.

The networks had learned from what narrow beams of their own had found. And their test was no test: positions of one walk are alike, and some of them were in the training. A network trained on 6,400 walks from wide beams reached
98 % in its own test and was no better on the 60 questions.

What else was built for it: branches are chosen by solving the linear program for the 16 best candidates; one walk search serves all endings of the dance; the checks before a branch is given up stop at the first improvement;
single boards (`b:`), single meeting squares (`m:`) and patterns with h8 in the upper group (`h8`) can be asked for by name; dives that round a mixture to a tour (`DIVE=1`).

| Asked in between | Answer |
|---|---|
| Boards of the 102 best near misses (up to 10,434 minutes with one or two visits too many), with the new networks and without the old limit | 40 of them finished after 1 to 10 nodes each, none above the record; the run was stopped then, the rest is still open |
| 89 waits in the dance, the last one on g8, with h8 in the other group | hardly any pattern can bring h8 there; best bound 10,119 |
| The same with two exchanges of the groups | the fast search ends at 10,301 |
| Conditions on groups of squares (for every group: ways above a threshold and walks above the rest are together at most one), added where the mixture violates them, with prices in both beams (`CUTS=1`, `src/toll.h`) | worth 17 minutes at the root with 60 of them and 33 with 160, but only beams ten times as wide still find the good halves; not used. As a rule for branches they are rarely the best choice |

## Wide beams for the walks (night of 2026-12-30)

If the walk search is that weak under prices, how good is it with the visits that are really there? 570 stored boards of the boards program, judged again with beams of 20,000 positions instead of 25 to 300: **91 of them (16 %) are more
than 30 minutes better than the search had rated them, up to 240 minutes**, for example 10,101 to 10,231. Boards that a narrow beam rates too low are not kept at all, so far more must have been lost that way. The judgement of all
stored boards on 2026-12-28 did not see this, because it began with beams of 60.

Then all 62,277 stored boards from 10,100 minutes on were judged with beams of 3,000 positions and the best 8,000 of them with 30,000 (`lab/rejudge2.cpp`). Some gain up to 240 minutes, but **none of them has a tour above 10,382**. The
walk network did not get better from 800,000 lessons of such wide beams, nor did a network of twice the size (`lab/widewalks.cpp`, `plans/train_plain.py`; at width 25 all three stay 41 to 93 minutes behind the best walk, at 300 about 7). So the
judgement of a board is not what is missing any more, it only has to be made with 300 positions instead of 25.

An upper bound for walks with a price for every condition (Lagrange, `src/walkbound.h`) is right, but 170 minutes too high on average. As a guide for the beam it is much worse than the network.

## The exact search knew only its own kind of ways (morning of 2026-12-30)

The beam over ways (climb and gathering) had passed its test in the linear programs: there it was 28 minutes behind the best answer with 300 positions. For boards of tours that nearly fit it found *no way at all*, although the tour itself
is one. Of the 8,150 boards that `twosides.cpp` had closed on 2026-12-29, 2,609 were closed for that reason. A test with **known ways of every kind** (184,919 stored boards, 100,000 whole tours made from them, 10,000 tours, 6,500 near misses;
prices and conditions of every kind; one board in 20 kept apart; `plans/waylab.cpp`) showed how blind it was:

| Way network, width 1,000 | no way found | minutes behind the best answer |
|---|---|---|
| the ones used so far (S2, E3) | 80 to 97 % | 160 to 190 |
| first round of lessons from all known ways | 42 % | 92 |
| second round, with the mistakes of the first network | 21 % | 52 |
| third | 7.5 % | 16 |
| **seventh** | **1.3 %** | **4** (legal tours: always found, 0.6) |

A round takes five minutes: lessons with the newest network, training, test. What makes the difference is that every network learns from its *own* mistakes. The same for walks with open groups (`WALKLAB` in `plans/patterns.cpp`): nothing found
at width 60 for 10 % of the questions before, 3 % after one round; at width 600 now 5 minutes behind instead of 25.

Three faults came to light on the way:
- **A full list.** The beam kept only the first few thousand ways that reached a board and dropped all later ones. For a board with given groups the list was full of ways to other boards before the right one came. Now the most expensive ones go.
- **The wrong climbs.** It began with the 800 cheapest climbs and some others by chance. But the 14,129 known climbs leave only 643 different positions, and a board may need a certain one. Now the two cheapest of every position are in.
- **Hopeless positions** in which a dance square can no longer get into the group it must stand in are given up at once.

**The catch:** networks that are good on everything are worse on the questions of the linear programs, where all known answers are worth nearly the same (60 fixed questions, minutes behind the best answer known by now, ways / walks at width
1,000: E3 13 / 53, trained on everything 44 / 57, trained on both 15 / 47). So several networks work together, and known ways and walks come into the linear program first, before any beam is asked.

What the bounds say now, for tours with one more wait of each group ("class 1", 10,418 minutes and more):
- **Boards of near misses**: the first 157 of 541 have been looked at again, those with the longest tours first. The linear program reaches 10,433 at most, and every one of them is closed after 1 to 5 nodes. The twelve best ones with hops: 10,435 (one 10,460), closed as well.
- **The best pattern**: the linear program at the root is 10,478 (10,446 to 10,473 from nothing, depending on the networks). Three trees of up to 300 nodes (10,437 to 10,442 is the highest open node) would need about 15,000 nodes, ten hours. Stopped, because the search of the next section answers more in less time.

And for anything longer than 10,382: the boards of **all** legal tours from 10,250 minutes on (about 425) and 30 neighbours are closed; the highest linear program among them was 10,427.

## Whole tours from two halves (morning of 2026-12-30)

The linear programs mix halves that stand on different boards: of 20,000 good ways to 11,449 boards and 20,000 good walks from 5,140 boards only 83 boards had both. So the opposite approach: **whole tours only.** (`plans/fitter.h`, modes `COMPLETE`, `FIT` and `SCAN` of `plans/patterns.cpp`.)

1. `COMPLETE`: every good half gets the best other half that its visits allow. 34,000 halves take two minutes. 2,641 whole tours up to 10,382; of 13,977 walks of class 1 **not one** has a legal way. (Test: halves of known tours are completed in 101 of 102 cases.)
2. `FIT`: visits too many are allowed at a price. A pair is a way and a walk on the same board. For the way at hand walks are looked for that avoid the squares it has used up, for the walk at hand ways likewise, with a few groups of dance squares left open, so that the board moves too;
   every new half gets the other half that fits it best, and is held against all halves found before for the same board. The pairs with the fewest visits too many go on.
3. `SCAN`: the same for many patterns side by side; most of the time goes to the best ones, and good ones bring in their neighbours (one level in the other group, another set of dance squares).

| Test | Result |
|---|---|
| from tours of 10,290 to 10,319 minutes | 10,382 in one minute |
| **from nothing**, best pattern | 10,367 after one minute of the processor, **10,382 after 17 to 28** (three minutes with 22 threads) |
| 40 known patterns from nothing, one minute each | 10 as long as anything known before or longer, by up to 136 minutes |
| best pattern, only tours of 10,383 to 10,404 | 20 boards with **one** visit too many, none without |
| best pattern, only tours of 10,405 and more | 17 boards with one visit too many (10,428 to 10,434), none without |

## A bar that does not move, and networks that learned the right questions (afternoon of 2026-12-30)

**The scan of all patterns** (`SCAN`, 14 hours of the processor): 2,765 patterns, among them every known one, all sets of dance squares and their neighbours. For all 541 patterns with a known tour the
scan found one at least as long, from nothing, and a longer one for 51. None is above 10,382.

**What a tour of a pattern is worth.** For given groups the length is `421 + 64 F + R - Psi`. With the same number of waits everything is fixed but two numbers: how many squares off the dance stand in the other
group than their dance square when the dance begins (2 minutes each; 19 of 30 for the best pattern), and R, the levels that opposite points rise before the dance (80 for the record). So one more level of rise, or a pattern
with better groups, would be enough. That also says why the lengths come in classes 62 minutes apart.

**The bar.** Until then a pattern was searched for tours at most 40 minutes shorter than its own longest one, so that weak patterns were judged by weak tours. Now the bar stands at 10,383 from the beginning
(`CUTFROM`, `runs/plans/pt/bar.sh`), and what counts is the *smallest number of visits too many*. The best pattern shows tours with one visit too many after seconds instead of an hour.

**The walk network was the weak part.** `FITLAB` asks the questions of this search (one half given, what is the best other half?) about near misses that no lesson has seen:

| Questions, width of the beam | networks of the morning | after two hours of rounds |
|---|---|---|
| walk for a given way, 60 positions | 8 %, 54 minutes behind | 71 %, 7 |
| walk with some groups open, 60 positions | 8 %, 65 minutes | 58 %, 12 |
| the same, 250 positions | 14 %, 53 minutes | 93 %, 2.5 |
| way for a given walk, 15 positions, best pattern | 98 % | 98 % |
| way for a given walk, 15 positions, other promising patterns | 43 %, nothing found for 39 % | 82 %, nothing for 4 % |

(Share of answers as good as the best one known.) Every round takes ten minutes: near misses of the last scan, lessons where the narrow beam loses the best answer that wide ones find, training, test. `selfscan.sh` repeats scan, lessons and training.

**How complete is it?** Two runs from nothing find the same near misses. In the best pattern there are about 400 boards with one or two visits too many at 10,428 minutes and more; a run of 12 minutes of the processor finds two thirds of
them, and six runs together have seen nearly all. About 30 boards need only one visit too many, **none fits**. Between 10,386 and 10,427 minutes nothing comes nearer than two.

**The general search with bought visits** (`KM5_GIFT=40`, `general/src/rules.h`): a square without visits left may be entered for 40 minutes, but not for a long wait there. The search still knows nothing but the
rules, and the way to long tours becomes smooth: from an empty board, islands reach 10,382 within a minute and 10,435 with one bought visit within seven, where nearly all of them end. (Without bought visits it never got beyond 10,373 from an empty
board.) A legal tour of more than 10,395 minutes would have been better than that end. At a price of 55 minutes they end at 10,382.
The tour of 10,435 minutes does something that the walk search has no name for: a wait on e6 leaves d3 one level above the upper group, the exchange (two levels, on h3) lifts a6 to the same height, and one wait on d3 brings both back.

## The same questions again, with better answers (evening of 2026-12-30)

**The loop.** `selfscan.sh` repeats scan, lessons and training. After four rounds the search needs half a minute for what took it an hour in the morning, and every pattern has settled at a number of visits too many that later rounds do not
lower any more. For tours of 10,383 minutes and more, over about 4,000 patterns:

| Visits too many | Patterns |
|---|---|
| 0 | none |
| 1 | the best one, `ULLUUULULLLLULL LLU` (10,391 minutes), and `ULLUUULULLLUULL LUU` with h8 in the upper group (10,387), which was thought to be hopeless |
| 2 | about ten, among them four with other dance squares |
| 3 | about twenty |

240 groupings picked by chance do not have a single pair of halves with 10,200 minutes, however many visits too many are allowed.

**Two independent deep runs** (`deep.sh`, 15 minutes of the processor for each of the 13 closest patterns, twice): 70 to 100 % of the boards with one or two visits too many are found by both. Over 31 runs, the best pattern has shown
46 boards that lack a single visit; new ones still turn up, but only one in fifteen of those that a run finds is new.

**Blind spots found on the way**
- *Climbs.* The way search began with the two cheapest climbs of every kind. Climbs of one kind leave the same heights but use other squares, so for one board in ten the best way was missing, always by exactly one visit. With 40 of every kind it
  is there in 98 of 100 cases, with all of them in 99.5.
- *Exchanges.* Only the cheapest way to the square of the exchange was tried. Now three.
- *Two squares left behind on one level* (see above) are now part of the walk search (`LEAVE` and `extra` in `walk2.h`).
- *Longer ways between two waits* (four jumps) and prices for squares that are scarce in the whole pattern (`SCARCE`) change nothing.
- `FITGAPS=1` and `FITFOLLOW=1` print every question for which a wide beam misses a known answer, and why. That finds such faults at once; before, they looked like properties of the puzzle.

**The general search says the same.** One beam of 300,000 positions from the first jump, with visits for 40 minutes: 10,395 (that is 10,435 with one bought visit) in every run, from an empty board. With visits for 55 minutes: 10,382. If the beam finds the best
that there is, no legal tour can be longer than 10,382, because a legal tour costs nothing extra in that game. That is an argument, not a proof: a beam can miss things, and its network has learned from known tours.

## What comes next

1. The general search from a random network and without any known tour, first in the real game and then with bought visits. Does it end at the same tours?
2. Dances with hops with the new networks.
3. The loop goes on with new patterns; `FITGAPS` for the walks.

Closed since the morning: climbs without a dance visit or with one of the other colour (none with up to 28 jumps, the usual one has 23).

What did not help so far: finishing 138,000 known openings again with the general search (none above 10,373); beams ten times wider with the same network;
searching from any jump after the 52nd of the record.
