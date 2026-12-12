# Jump-free dance on 9,390's dance squares

- `ham.py d3 g8` lists the 47 walks over 9,390's 31 dance squares that use only side-by-side steps
  (`paths.txt`). 9,390's own order has three two-square jumps (a5→a7, d6→d8, c8→e8), each costing
  waits of 3 instead of 4.
- `pg3 TOUR 94 MODE WIN < paths` replays a dance along each walk from 9,390's position after move 94:
  greedy alternation inside each pair, 2,000 randomised variants, and an exhaustive search over the
  last 8 moves into h8. MODE 0 keeps the position as it is (9,390's own order gives 9,390 exactly).
  MODE 1 regroups the dance squares by square colour so that a jump-free walk is legal. MODE 2 also
  clears their opening visits, and env KEEP=f8,g8 adds back the listed ones.
- Results (hypothetical positions, same opening minutes):

  | Position | Best tour |
  |---|---|
  | regrouped, with 9,390's opening visits to f7 ×2, f8, g8 ×2, d5 | 9,397 |
  | regrouped, opening visits f8 + g8 + d5 only | 9,677 |
  | regrouped, opening visits f8 + g8 only (what the cheap h8 sink uses) | **9,689** |
  | regrouped, no opening visits to dance squares | 9,825 |

- `dance_tmpl.txt` is the 9,689 dance as lines "square dz", for
  `TEMPLATE_PAIRS=dance_tmpl.txt TEMPLATE_START=d3 nrpa --objective opening ...` (added to `src/nrpa.cpp`),
  which looks for a real opening that reaches this position.
