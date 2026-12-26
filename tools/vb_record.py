#!/usr/bin/env python3
"""Verify the best tours of vbeam runs with the exact checker and save a new record as data/tours/rules_<T>.txt.
usage: vb_record.py RUN...   (reads RUN/RECORDS.txt and RUN/pool_*.txt)"""
import glob, os, re, subprocess, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, ROOT + '/tools')
from tour_anatomy import anatomy
P = re.compile(r'\((\d+), ([a-h][1-8])\)')
rec = max(int(re.search(r'rules_(\d+)\.txt', f).group(1)) for f in glob.glob(f'{ROOT}/data/tours/rules_*.txt')); best = {}
for run in sys.argv[1:]:
    for fn in [f'{run}/RECORDS.txt'] + glob.glob(f'{run}/pool_*.txt'):
        if not os.path.exists(fn): continue
        for l in open(fn):
            if l.count('(') > 100: m = P.findall(l); best[', '.join(f'({a}, {b})' for a, b in m)] = (sum(int(a) for a, b in m), run)
top = sorted(((T, k, r) for k, (T, r) in best.items()), reverse=True)
print('record', rec, '| best found', top[0][0], '| tours at the top', sum(t[0] == top[0][0] for t in top))
for T, k, run in top[:50]:
    if T <= rec: break
    r = subprocess.run([sys.executable, f'{ROOT}/tools/rule_check.py', '-v', '/dev/stdin'], input=k + '\n', capture_output=True, text=True).stdout.strip()
    m = re.search(r'T=(\d+) .*gt=(\w+) ceil=(\w+)', r)
    if not m or int(m[1]) != T or m[2] != 'OK': print('FAILS the exact check:', T, r); continue
    a = anatomy(k); fn = f'{ROOT}/data/tours/rules_{T}.txt'
    with open(fn, 'w') as f:
        f.write(f'# {T:,}: valid under the user rule of 2026-12-24 (gt: every sink has a longer length that breaks the tour); ceil {m[3]}. Checked by tools/rule_check.py.\n'
                f'# Found {time.strftime("%Y-%m-%d %H:%M")} by the learned-value beam search (src/vbeam.cpp + tools/vtrain2.py, {run}); T = 421 + 64*{a["F"]} + {a["R"]} - {a["psi"]}, {a["moves"]} moves.\n{k}\n')
    print('*** NEW RECORD', T, 'F', a['F'], 'R', a['R'], 'Psi', a['psi'], '->', fn); break
