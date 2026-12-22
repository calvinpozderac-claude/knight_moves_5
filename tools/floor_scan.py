#!/usr/bin/env python3
"""Best tour at each floor depth F over every saved tour (T = 421 + 64 F + R - Psi, see tour_anatomy.py).

Reads every line holding a tour (>= 100 "(wait, square)" pairs) in the given files or globs, dedupes them by their
moves and prints, per F, the best T with its R, Psi, moves and source file. Tours that break the rules are not
filtered: pass rule-valid pools only (runs/azr*/push*/pool.txt, data/tours/rules_*.txt, ...).

  python3 tools/floor_scan.py 'runs/**/pool*.txt' 'data/tours/rules_*.txt' [--min-f 175]
"""
import argparse
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tour_anatomy import anatomy  # noqa: E402

PAIR = re.compile(r'\((\d+),\s*([a-h][1-8])\)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('paths', nargs='+', help='files or globs (quote globs; ** is recursive)')
    ap.add_argument('--min-f', type=int, default=0, help='report floors from this depth on')
    a = ap.parse_args()
    files = sorted({f for p in a.paths for f in glob.glob(p, recursive=True) if os.path.isfile(f)})
    seen, best = set(), {}
    for f in files:
        try:
            text = open(f).read()
        except (OSError, UnicodeDecodeError):
            continue
        for line in text.splitlines():
            pairs = PAIR.findall(line)
            if len(pairs) < 100:
                continue
            key = tuple(pairs)
            if key in seen:
                continue
            seen.add(key)
            t = anatomy(line)
            F = t['F']
            if F >= a.min_f and (F not in best or t['T'] > best[F]['T']):
                best[F] = dict(t, file=f)
    print(f'{len(seen)} distinct tours in {len(files)} files')
    print(f'{"F":>4} {"best T":>7} {"R":>4} {"Psi":>5} {"moves":>5}  file')
    for F in sorted(best):
        b = best[F]
        print(f'{F:>4} {b["T"]:>7} {b["R"]:>4} {b["psi"]:>5} {b["moves"]:>5}  {b["file"]}')


if __name__ == '__main__':
    main()
