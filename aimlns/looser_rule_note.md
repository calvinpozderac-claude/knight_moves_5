# Knight Moves 5: a looser rule that still blocks infinite tours

## The rule

Keep the puzzle's own clause for every wait (some shorter t' < t breaks the tour). Add one condition:

> **New-low rule.** If a wait takes the knight's point below every altitude that any point has had so far, some longer wait t' > t must also break the tour.

Every other wait is left alone. This is looser than both rules in the knight_moves_5 repo:

- **ceil** (every long enough wait breaks the tour) is stricter than needed.
- **gt** (some longer wait breaks the tour, checked on every wait) already keeps tours finite, so `ceil` can be dropped.
- **New-low** is `gt` checked only on the waits that reach a new lowest level.

Example of the difference between `gt` and `ceil`: take the demo tour's move 27 with a wait of 27, 29 or 55 minutes. It passes `gt` and fails `ceil`. A wait of 57 or 1,000 minutes fails both.

## Why it keeps tours finite

**Lemma.** Let a wait take the knight's group below r, the lowest altitude seen before that wait. If the knight never gets back up to altitude r or higher, every longer wait is also legal.

*Proof.* Every point outside the sunk group G is at altitude r or higher at that moment. Points only sink as part of the knight's own group, so a point outside G could only come lower if the knight reached altitude r or higher. It never does, so the knight stays on points of G for the rest of the tour, and its groups consist only of points of G. Waiting longer lowers all of G by the same extra amount. Relative heights inside G do not change, so every later jump and every group size stays the same. ∎

So under the new-low rule, after each new-low wait the knight must later climb back to the old lowest level r.

**Bound.**

1. Let F be the total distance by which the lowest level drops below 0. Each new-low wait adds its own altitude interval to F, and these intervals do not overlap. The knight has to climb through each of them.
2. Only jumps raise the knight, by at most 2 each. With three visits per point and one visit to h8 there are at most 189 jumps. So F ≤ 378.
3. Each minute lowers the sum of all altitudes by 1, apart from the opposite point's rise. So T = 421 − (sum of final altitudes) + R, where R is the total rise of opposite points.
4. No final altitude is below −F. R is at most the knight's total descent, which is at most F + 378.
5. T ≤ 421 + 64·378 + 378 + 378 = **25,369 minutes**.

With whole-minute waits there are finitely many tours, so a longest one exists. With fractional waits the bound still holds, but the best value might only be approached and never reached.

## Can it be looser still?

Not with a rule of this type. For the waits it covers, once the longest breaking length is passed, all longer waits are equally legal. Any rule based only on which waits break the tour then has no natural stopping point, and it would need an explicit cap in minutes.

Your free-wait tours show this. In the 9,947 tour, all ten free waits (moves 146, 147, 149, 154, 155, 156, 158, 160, 161 and 162) are new-low waits, so it fails even the loosest version.

## Checks

- 20,000 random tests of the lemma: no violations.
- The time identity in step 3 and the climb-back property hold on the 9,269, 9,390, 9,580, 9,590, 9,936 and 10,002 tours.
- The 10,002 tour passes `gt`, `ceil` and the new-low rule alike. Its own next jump fixes 127 of its 135 waits. A later jump fixes the other 8, the free sinks at moves 31, 34, 43, 49, 65, 67, 81 and 88. (An earlier version of this note said that the next jump fixes all of them. That was wrong.)

## In the code

In `tools/rule_check.py`, run the existing `gt` test only on waits after which the knight's point is lower than every altitude seen before.
