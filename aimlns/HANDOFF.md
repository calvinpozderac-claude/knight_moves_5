# Knight Moves 5: handoff for a Claude Code session on the 9950X

**The job:** find a tour longer than **10,283 minutes** that passes the gt rule. Build the new search program `boards`, start it on all threads (step 1), and work on the other steps while it runs. It replaces `aimlns improve` as the main search.

A new record counts when both checkers accept it:

```bash
python3 tools/check.py TOUR.txt                 # this folder: legal, gt OK, puzzle clause OK
.venv/bin/python tools/rule_check.py TOUR.txt   # the knight_moves_5 repo: gt=OK ceil=OK
```

## Where things stand: 10,283 minutes, not proven optimal

| Tour | Minutes | Status |
|---|---|---|
| `data/tours/rules_10283.txt` | **10,283** | best under gt; also passes ceil; 186 jumps, 144 waits, 13 free sinks |
| `data/tours/rules_10002.txt` | 10,002 | best of the older program `aimlns improve` |
| `data/tours/record_9559.txt` | **9,559** | best strict tour: no free sinks, every wait fixed by its own next jump |
| repo: `rules_9580.txt` | 9,580 | gt record before this work |
| repo: `record_9390.txt` | 9,390 | strict record before this work |

- Nothing here is proven optimal. The 10,283 tour has stood since 25 December, 14:29 ET, and every fresh search ends at it again. Tours of other kinds were still getting longer when this was written.
- The proven ceilings are far away: 15,114 minutes for strict tours (repo, Theorem 4) and 25,369 for gt tours (`looser_rule_note.md`).

**The gt rule:** for every wait t there is a longer wait t′ > t that makes the tour illegal. The puzzle's own clause asks the same for some shorter wait t′ < t. `tools/check.py` tests both for every wait, in exact fractions.

**The parts of a tour:**

- **Climb** (jumps 1 to 24): the knight gets level with h8, which starts at 17.
- **Merge** (to about jump 45 or 50): all points are collected on two levels, 1 or 2 apart. I call the result a **board**.
- **Walk** (about 40 jumps): waits of one level that lose nothing. Each one also moves one point to the other group. At the end every dance square must stand in the right group.
- **Dance** (about 90 jumps): the knight goes back and forth between the two groups, and each sit sinks its group 4 levels.

## Set up with two commands

Needs g++ 9 or newer, make and Python 3. No other packages. The programs use AVX-512, which the 9950X has. Put this folder inside the knight_moves_5 repo as `aimlns/`.

```bash
cd aimlns
make test     # build, self-test, exact check of the best tour, a short search
make bench    # one minute of the new search on all threads
```

`make bench` starts from the 10,002 tour. On the two cores used so far (Xeon, 2.1 GHz) it gave about 830 tries and 40,000 walk searches, and it reached 10,283 within that minute. I expect 25 to 40 times that on the 9950X. This is an estimate, so write down the real number first. Memory is no issue: the search used about 400 MB here with two threads, so I expect less than 2 GB with 32.

Then add the tours to the repo and check them with its own tool:

```bash
cd ..
cp aimlns/data/tours/*.txt data/tours/
for f in aimlns/data/tours/*.txt; do .venv/bin/python tools/rule_check.py "$f"; done
```

## How the new search works: only the first 50 jumps are searched

The idea that made the difference: once all points stand on two levels, the rest of the tour is almost a solved problem. So a board can be judged by the length of the best complete tour that starts with it, in a few thousandths of a second.

- **The walk is a path on a fixed graph.** Its waits alternate between the two groups, and a wait on a square moves the opposite point to the upper group. That tells for each square whether it needs a wait before the groups swap roles, after it, both, or not at all. `src/walk.h` solves this with a beam over waits. An exact solver (integer program) agreed with it on the boards I compared. A family of 30 squares leaves out one pair: the knight can use both of its squares, and a wait on one changes the group of the other.
- **The dance follows a path of single steps** through one square of each opposite pair. There are 406,372 such paths. Those with the same squares and the same last square form one of 22,612 families, and all paths of a family ask the same of the walk. `src/families.h` knows what every path loses when visits are missing.
- **A path may have one or two breaks.** Between two squares of the same colour the knight passes over a square that the dance does not use, with a single step and a knight move. That costs a visit and no minutes. The squares before one break, or between two, then stand in the other group than their colour says, so the walk gets a different task. For the 8 best sets of dance squares and their neighbours this gives several thousand more families. In the files they look like `3f3f0f0f0f0f0300/4040000` (one break) or `...+c00000000` (two breaks), with the flipped squares second.
- **The groups swap roles once during the walk**, by a wait of 3 levels. Four kinds of this exchange are allowed (`REPAIR`, `REVERSE`, `SIT`, `LONE` in `src/walk.h`).
- **Prediction and play agree.** For boards where every dance square can be put right, the predicted length is right to about 5 minutes, and `playExact` then plays the tour with the real rules in under 0.1 ms.

Each try of `boards`:

1. takes a good line, cuts it at a random jump and runs a small beam from there, aimed at the dance of its family or of a similar one. Two small networks rank the candidates (`src/mergebeam.h`). They see the heights and visits of all squares and 48 summary numbers. The second one also sees the look ahead (`src/lookahead.h`): what the board would be worth if every level that is left could still go to either final group,
2. lets another network pick 15 to 90 of the boards the beam meets, for six or so families each. The network is trained during the run on the search's own results. The look ahead uses it too,
3. solves the walk for those, first with a narrow beam, then again with wider ones for the best fifth. These beams rank positions with a network of their own (`data/walknet.bin`), trained beforehand with `build/walklab`,
4. plays the good ones to the end. Only that length counts.

A position that is a board already leaves the beam, because the walk search does the rest.

**The networks of the beam learn while the search runs.** A part of the time (`--learn`) goes into lessons: a beam follows a good line, and the networks are told which position they should have kept (`src/mergetrain.h`). The run folder keeps them as `merge1.bin` and `merge2.bin`, and the next start goes on with those. They have learned the climb as well: beams that start at the very first jump, without any opening or tour, find 10,283 within minutes.

**Three pools of lines.** A single pool soon keeps to one opening and one family.

- **The main pool** (`--main-share` of what the archive leaves): the best lines of all kinds, in niches of lines with the same first 32 jumps.
- **Islands** (the rest): one per thread, begun from 10 to 80 similar openings and nothing else. An island ends after `--stall` tries without a longer tour and hands its best lines to the main pool.
- **The archive** (`--archive-share` of all tries): the best lines for every kind of board. A kind is a climb, a dance family and a range of minutes. The archive works on 8 families at a time (`--focus`), then on others, and every fourth time on all. `archive.txt` in the run folder shows the best tour of every kind, and which families have the focus.

**A third of the beams must find something new** (`--new`). They may not pass through heights of the points that a good line is known to go through. Without this, most beams end at boards that are known already.

| File | What it holds |
|---|---|
| `src/board.h` | rules, positions, hashing, reading and writing tours |
| `src/groups.h`, `src/dance.h` | the two main groups of a position; dance orders of the older program |
| `src/mergebeam.h`, `src/mergescore.h` | **the beam for the merge** and the two networks that steer it |
| `src/mergetrain.h` | trains these networks during the search |
| `src/mergelab.cpp` | makes training data for these networks, trains and tests them outside a run |
| `src/beam.h` | the older beam with its hand-made score (3% of the tries, for variety) |
| `src/families.h` | all dance paths, also those with breaks, and what a dance along them is worth |
| `src/walk.h` | the best walk from a board to the dance |
| `src/boardvalue.h` | value of a board, and playing it to the end |
| `src/valuenet.h` | the network that guesses the value of a board, and its trainer |
| `src/lookahead.h` | the look ahead for positions in the merge |
| `src/walknet.h`, `src/walklab.cpp` | the network for the walk, and the program that trains and tests it |
| `src/simd.h` | the inner loops of the networks |
| `src/boards.cpp` | **the new search** |
| `src/main.cpp` | the older improvement loop `aimlns improve`, and `finish`, `trace`, `selftest` |
| `src/openings.cpp` | finds openings that get level with h8 in few jumps |
| `tools/check.py` | independent exact checker |
| `data/boards.tsv` | 1,500 lines up to a board, the starting point of `boards` |
| `data/walknet.bin` | the trained network for the walk |
| `data/merge1.bin`, `data/merge2.bin` | the trained networks for the merge |
| `data/openings.txt` | 1,298 openings with 19 kinds of climbs |
| `data/pool.txt`, `data/pool_strict.txt` | starting lines of the older program, the second one for `--strict 1` |
| `data/tours/` | my tours, each checked with both checkers |

## What was tried, and what each approach reached

| Approach | Best tour |
|---|---|
| Hand-tuned beam search | 8,219 |
| Simulated annealing on whole tours | 8,549 |
| Beam search with a small neural network as score | 9,013 |
| The same, with loss-free waits before the dance and better openings | 9,207 |
| Network retrained on many more tours | 9,269 |
| *From here on using the repo's tours:* beam aimed at the dance of `rules_9580` | 9,590 |
| Improvement loop with niches | 9,774 |
| Exact replay of the dance in the score | 9,855 |
| Part of the dance done early (split dance) | 9,902 |
| New openings, level with h8 after 24 or 25 jumps instead of 31 | 9,935 |
| Score term for spare visits that still fit the plan | 10,002 |
| Walk solved exactly for each board (integer program) | 10,021 |
| The new search `boards`: fast walk solver, all dance families, own network | 10,058 |
| The same with a trained network in the walk search | 10,083 |
| The same with the look ahead in the merge | 10,092 |
| Fresh searches from the openings only, 10 to 20 minutes each on one slow core | 10,093 |
| All starting lines, with a faster walk search that misses less | 10,154 |
| The same with a learned score for the merge | 10,247 |
| The same with the walk network trained in the same way | **10,283** |
| The archive, and a walk network trained on its boards: best tour of the second-best family | 10,224 |
| Dances with one or two breaks: best tour so far | 10,224 |

Numbers worth knowing:

- The older loop had stopped at 10,002: about 30,000 more tries here found nothing, and two hours of it on the 9950X gave 10,011. The present search goes from the 10,002 tour to 10,283 in less than a minute on two slow cores.
- All my tours from 10,001 to 10,021 had used the same 30 dance squares. That was a habit of the search, not a property of good tours: with another family, many boards are worth hundreds of minutes more.
- **Training on ranks helped the walk search as much.** The walk network used to learn how many minutes a position will still bring. Now it learns to keep the positions of the best walk ahead of their rivals in a narrow search. On good boards, width 25 (1 ms) then finds the best known walk 78% of the time instead of 54%, and width 120 (5 ms) 90% instead of 72%. That doubled the number of good lines per minute, and both of my three-minute runs from lines worth 10,058 or less ended at 10,283.
- A missed walk usually costs 130 or 260 minutes, because one dance square stays in the wrong group. So a low value can also mean that the walk was not found.
- Better walk searches pay off directly: when the network halved the average miss, the number of new boards worth 10,000 or more doubled in the same time. When it could also take 4 or 5 jumps between two waits, but only to squares that still need a wait, the best tour went from 10,092 to 10,154 within five minutes.
- **The learned score for the merge was the biggest step so far.** I took 200 good lines from groups that were not used for training and asked how often a beam keeps such a line. The older beam (width 4,000) kept 3% of them, or 12 per 100 seconds of computing. The first version of the new one kept 8% at width 300 and 4% at width 100, which is 190 and 250 per 100 seconds. Small beams with many repeats are the most efficient.
- **Seeing all squares helped again.** On a newer set of 400 held-out lines, networks with 48 summary numbers kept 7% at width 100 and 10% at width 300. With all squares it is 10 to 11% and 19%. In the search this gave another 1.6 times as many good lines.
- **10,283 comes back every time.** Runs from the 10,002 tour, islands that begin with nothing but openings, and beams from the very first jump all end there. That makes a longer tour with the same dance family and climb unlikely. It says less about other kinds of tours, because the networks have learned from these.
- In the search itself, the same three minutes on two slow cores gave 5 times as many different lines above 10,000, and 10 times as many above 10,080. Two of four such runs went from lines worth 10,058 or less to 10,247.
- **A top that every run reaches can still be the limit of the method.** With the older beam, three of twelve short runs ended at 10,153 or 10,154 and none went further. I took that for the top of the region. It was not.
- After 24 jumps, the opening search finds the same best openings at every beam width up to 1.5 million. I found 19 kinds of climbs. The best one (waits c2 1, c1 4, b1 5, c1 5, e1 1 levels) leads to 10,283. The next two reach 9,958 (c2 1, c1 7, b1 7, e1 1) and 9,940 (d1 4, d2 3, e1 5) after long searches of their own (`--avoid-climb`).
- **On the best board, visits are not what limits the walk.** Up to 16 extra visits on random squares bring nothing. What counts is which points stand in the lower group, because every wait needs an opposite point there.
- **Focus helps.** With equal shares for all families, most of them stood still near 10,160. With 8 families at a time, four of them rose to 10,218 or more within 20 minutes each.
- **The good boards seem to be found.** About 240 different boards lead to 10,140 or more, 42 of them to 10,210 or more and one to 10,283. In the last three hours of search only 4 of the 42 were new.
- **The same few merges serve many families.** One line up to a board, found only after the walk network was tuned, gives 10,218 to 10,224 with four different families. The 10,283 tour uses another one.
- **There is room if the dance squares could stand in any group.** Without that condition the walk alone would allow at least 10,478. Breaks in the dance path use a small part of this.
- **The walk network needs boards like those of the search.** On the boards of the archive the old one found the best known walk at width 100 in 59% of the cases, after two rounds of tuning it was 70%. The second-best family went from 10,159 to 10,222 within ten minutes after that.

### What did not help

- **Wider beams** in the older loop: 12 times wider around the best tours gave nothing in 355 tries.
- **A value network for the middle of the merge, trained from nothing** while it steers the beam: it learned to leave points behind and never reached a board in ten minutes. The look ahead does this job now, without training of its own.
- **Linear programs as a bound for the walk:** often more than 100 minutes too high, so they do not sort boards well.
- **Three phases instead of two in the walk**, with the first sit of the dance as the second exchange: the exact solver found it worse on all 14 good boards I tried, by 50 to 250 minutes. So `boards` only does one exchange.
- **A larger board network** (128 or 256 instead of 64 in the first layer): its error on boards from other runs was only 1 to 3% lower.
- **A board network trained to rank good boards**, with poor ones weighted down: it ranked them much better (correlation 0.73 instead of 0.61) and still brought fewer good lines. It is too optimistic about poor boards, and the look ahead falls for that.
- **The repo's `rulelns` and `rplns`** with `--rule gt`, 25 minutes each from the 10,002 tour: no gain.
- **More exchanges in the walk.** With three exchanges instead of one, the exact solver stays 300 to 450 minutes below the usual walk on all three good boards I tried.
- **Walk waits in the middle of the dance.** Even if the way there and back cost nothing, the exact solver gains at most 8 minutes on three boards.
- **Digging deeper at the start.** Every level that the lowest points sink further would be worth about 60 minutes later. But no climb went below level −5 and still reached the top within 33 jumps, even with a high reward for depth.
- **Complete boards much later than jump 57,** with a part of the dance already done: many minutes early (1,364 at jump 59), but the best tour had 9,996.
- **Three or four breaks in the dance path:** 9,860 at best.
- **A larger walk network** (128 instead of 64 in the first layer), or a second one that also sees how the squares are connected: no better in the same time.
- **The loophole tour of 1,000,694 minutes** fails gt. Ignore it.

## What to do next, in this order

### 1. Run `boards` at scale

```bash
# from the repo folder; adapted from scripts/portfolio_run.sh
# (not run by me: my machine had no systemd session or temperature sensor)
R=runs/boards_a; mkdir -p $R
echo '{"target": 84, "max": 3200}' > $R/gov.json
nohup .venv/bin/python scripts/thermal_gov.py --unit km.slice --target 84 --min 400 --max 3200 --step 200 \
    --period 10 --control $R/gov.json --log $R/gov.log > /dev/null 2>&1 &
sleep 2
cd aimlns
nohup systemd-run --user --scope --slice=km.slice --unit=km-boards-a -p MemorySwapMax=0 nice -n 5 \
    ./build/boards --out ../$R --threads 32 --hours 10 data/boards.tsv > ../$R/stdout.txt 2>&1 &
```

- **Options for 32 threads** that I would start with: `--archive-share 0.6 --main-share 0.3 --learn 0.08 --kinds 1500 --breaks 14`. The lessons for the networks are worth less when 30 other threads already use them.
- **Add your own tours:** any file with tours can be given after `data/boards.tsv`, for example `../runs/*/best.txt`. The program takes the first board of each tour.
- **Watch** `log.txt` in the run folder: best tour, tries, walks, the values of the best niches, and where the islands stand. Every island that ends leaves a line with its length, dance squares and opening. If one kind of opening or family keeps ending higher than the others, look there.
- **Stop** with `touch runs/boards_a/STOP`. The same command resumes from `niches.tsv`, `archive.tsv` and the networks in the folder.
- **If the main pool stalls**, give it less: `--main-share 0.1`. `--stall` sets how long an island may go without a gain, `--main-share 1` switches the islands off, `--archive-share 0` the archive.
- **To look only at dances with breaks:** `--only-breaks 1 --archive-share 0.95`. `--breaks N` sets for how many sets of dance squares they are allowed (8), `--breaks 0` switches them off.
- **Look at `archive.txt`** every hour or so. A family or climb whose numbers still rise deserves a run of its own.

### 2. Tune the network for the walk again and again

The walk search judges every board, so a better network for it pays off at once. It needs boards like those the search meets now, and it is quick: 8 minutes of material and a few seconds of training per round on my two cores.

```bash
B=../runs/boards_a/samples2.bin      # written every 15 minutes and at the end of a run
./build/walklab test $B --net data/walknet.bin --min 1.2 --boards 300
./build/walklab rank $B /tmp/k1.bin --seconds 300 --net data/walknet.bin --width 1500    # about 4 KB per position
./build/walklab tune /tmp/k1.bin --net data/walknet.bin --out /tmp/w1.bin
./build/walklab test $B --net /tmp/w1.bin --min 1.2 --boards 300
```

- `rank` finds the best walk of a board with a wide search. Then it follows that walk through a narrow one and stores how its positions compare with their rivals. `tune` starts from the network it is given.
- **Take the new network only if it wins in the test** at widths 30 to 300. Then copy it to `data/walknet.bin` and restart the search. Repeat with the new network and train on the last two or three files together.

### 3. The networks that steer the merge

They now learn by themselves during every run, so nothing has to be done. To compare two versions, for example those of a long run with those in `data/`:

```bash
L="../runs/*/archive.tsv"; N=../runs/boards_a/net.bin
./build/mergelab test $L --net $N --width 100
./build/mergelab test $L --net $N --width 100 --first ../runs/boards_a/merge1.bin --second ../runs/boards_a/merge2.bin
```

- If the ones of the run keep more lines, copy them to `data/` so that new runs begin with them.
- `mergelab gen` and `mergelab train` still make networks from nothing (see the head of `src/mergelab.cpp`).

### 4. Allow more kinds of tours

Every new kind of tour that I allowed made some families longer. What `boards` still leaves out:

- dances with breaks over squares that the dance uses itself (that costs one of its visits),
- dances with a two-square jump in the path. It needs no extra visit but costs about 60 minutes,
- sets of dance squares that no path covers without two breaks (only the 8 best sets and their neighbours are tried),
- waits on a1 to move h8 to the other group (the code allows it, but I have not checked whether it ever helped).

### 5. The strict record

`aimlns improve --strict 1 --best 9559` has run for only 30 minutes here, so more should be possible. `boards` does not know the strict rule yet. The walk would need to forbid waits before jumps inside the sinking group.

## Traps I fell into

- **The search finds every mistake in an estimate.** A prediction that is too optimistic in one rare case fills the niches with boards that cannot be played. That is why a line that was not played counts at most 9,860. Keep `playExact` as the only judge.
- **One missing visit costs two.** The knight goes back and forth on the dance path, so an odd number of missing visits loses one more. I overlooked this at first, and predictions were off by up to 200 minutes.
- **A point out of play costs about 6 minutes for every step** its pair stands from the start of the dance path. So one family can have many good first squares on one board and only one on another.
- **"A slightly longer wait breaks the tour" does not mean "strict".** A later jump may be the one that breaks. `tools/check.py` counts free sinks.
- **Compare changes on equal tasks** (same line, cut and seed). The spread between tries is larger than most improvements.
- **Run the self-test after changing the compiler or its flags.** With one set of flags g++ 13 stored half of a 64-bit mask and read all of it back, so the groups came out wrong without any error message. The code now avoids that pattern, and `./build/aimlns selftest` would catch it.

## Files and formats

- **Tour file:** comment lines that start with `#`, then one line `(t, square), (t, square), ...`, the same as in the repo.
- **`niches.tsv`, `archive.tsv` and `data/boards.tsv`:** value, dance squares as a 64-bit number in hex (bit 0 = a1, bit 63 = h8), last dance square, moves up to the board. Tabs in between. A dance with breaks has the flipped squares behind the dance squares, after `/` (one break) or `+` (two).
- **Run folder of `boards`:** `log.txt`, `best.txt`, `tours/` (every tour as long as the best at that time), `niches.tsv` and `archive.tsv` (saved every 2 minutes), `archive.txt` (best tour of every kind), `net.bin`, `merge1.bin`, `merge2.bin`, `samples2.bin` (the latest 300,000 valued boards).
- **Pool file of the older program:** length, tries, fails, moves up to the dance, dance order.
- **Smaller commands:** `./build/aimlns trace TOUR` shows every jump. `./build/openings OUT.txt 1000000 26` makes new openings.

## When you have a new record

1. Check it with `python3 tools/check.py TOUR.txt` in this folder and with `.venv/bin/python tools/rule_check.py TOUR.txt` in the repo. The repo's `tools/check_tour.py` is a third check; it takes the text of the tour, not a file name: `.venv/bin/python tools/check_tour.py "$(cat TOUR.txt)"`.
2. Run `tools/maxsink.py`, `build/rulelns --rule gt` and `build/rplns --rule gt` on it. They gave one extra minute on a few of my shorter tours.
3. Save it in the repo as `data/tours/rules_NNNN.txt`, or as `record_NNNN.txt` if it is strict. Give it a header like the one in `rules_10002.txt`, and add a row to the README table.
4. For a machine-checked certificate use `lean/tools/certify.py`. I have not made one for my tours.

## A looser rule that still rules out infinite tours

It is enough to ask for a breaking longer wait when the wait takes the knight below every altitude seen so far. Tours then last at most 25,369 minutes. The proof is in `looser_rule_note.md`. The 10,283 tour passes that rule too, because it passes gt for every wait. The repo's 9,947 tour fails it.
