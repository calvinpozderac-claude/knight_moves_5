#!/usr/bin/env python3
"""Wait until data/tours holds a rules_<T>.txt above the current best, or MINUTES pass; then print the news and the tail of a log.
usage: wait_record.py MINUTES [LOG]"""
import glob, os, re, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rec = lambda: max(int(re.search(r'rules_(\d+)', f).group(1)) for f in glob.glob(f'{ROOT}/data/tours/rules_*.txt'))
r0, t0 = rec(), time.time()
while time.time() - t0 < float(sys.argv[1]) * 60 and rec() == r0: time.sleep(10)
print(f'record {r0} -> {rec()} after {(time.time() - t0) / 60:.0f} min')
if len(sys.argv) > 2: print(''.join(open(sys.argv[2]).readlines()[-9:]))
