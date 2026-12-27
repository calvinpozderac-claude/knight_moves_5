#!/usr/bin/env python3
"""The longest tour with the same plan as a given tour or line, found exactly. Start it from the aimlns folder:

    python3 plans/solve.py data/tours/rules_10366.txt                    # is there a longer tour with this plan?
    python3 plans/solve.py data/tours/rules_10366.txt --below 0          # find this tour again, or one as long
    python3 plans/solve.py data/boards.tsv --rows 0-9 --cut 10340        # lines of boards.tsv or archive.tsv
"""
import argparse
import re
import sys
import time

import lib
import plan


def dance_of(moves):
    """the dance squares and the last one: the tour ends with single steps over one square of each pair"""
    squares, i = set(), len(moves) - 2           # the last move goes to h8
    last = moves[i][1]
    while i >= 0 and 63 - moves[i][1] not in squares:
        squares.add(moves[i][1])
        if i == 0 or lib.JUMP[moves[i - 1][1]][moves[i][1]] != 1: break
        i -= 1
    return plan.Family(sum(1 << q for q in squares), last)


def plans_of(moves):
    """every point of the tour at which all points stand in two groups gives a plan; the first one leaves the most open"""
    fam = dance_of(moves)
    waits = plan.waits_of(moves, fam.H)
    for k in range(15, min(len(waits), 50)):
        p = plan.Plan(waits[:k], fam)
        if p.ok and p.model(): yield p


def main():
    A = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    A.add_argument('file')
    A.add_argument('--rows', default='0', help='which lines of a .tsv file, such as 3 or 0-9')
    A.add_argument('--cut', type=int, help='look for tours of at least so many minutes')
    A.add_argument('--below', type=int, default=-1, help='or of at most so many minutes less than the given tour; -1: one more')
    A.add_argument('--seconds', type=float, default=300, help='for each number of upper waits')
    a = A.parse_args()
    text = [l for l in open(a.file) if l.strip() and l[0] != '#']
    if a.file.endswith('.tsv'):
        r = [int(x) for x in re.findall(r'\d+', a.rows)]
        jobs = [(f'line {i}', int(text[i].split('\t')[0]), [plan.of_line(text[i])]) for i in range(r[0], r[-1] + 1)]
    else:
        moves = lib.moves_of(text[0])
        jobs = [(a.file, sum(t for t, _ in moves), plans_of(moves))]
    for what, minutes, plans in jobs:
        cut = a.cut or minutes - a.below
        for p in plans:
            if not p: print(what, 'has breaks in its dance path; the model does not cover that'); continue
            t = time.time()
            b = p.bound()
            print(f'{what}: {minutes} minutes, plan with {p.K} waits, dance {p.fam}, {"impossible" if b is None else f"bound {b:.0f} with {p.waits:.2f} upper waits"}; looking for {cut} or more', flush=True)
            if b is None: continue
            status, best, found = p.best(cut, a.seconds, lambda s: print(s, flush=True))
            if found:
                real, tour = p.play(found)
                print(f'  {real} minutes ({status}), {time.time() - t:.0f} s\n{tour}')
                if real != best: sys.exit(f'the program expected {best} minutes')
                break
            print(f'  no such tour with this plan ({status}), {time.time() - t:.0f} s', flush=True)


if __name__ == '__main__': main()
