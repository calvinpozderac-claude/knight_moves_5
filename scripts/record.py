#!/usr/bin/env python3
"""Looks through the best tours of all runs. One that beats data/tours/rules_*.txt is checked with all three checkers and saved there.

    scripts/record.py          once
    scripts/record.py loop     every 20 seconds, until runs/STOP_RECORD exists; records go to runs/records.log
"""
import glob, os, re, subprocess, sys, time
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WHERE = {'runs/plans/ts/best.txt': 'one linear program over whole ways and whole walks (aimlns/plans/twosides.cpp)', 'runs/ge/*/best.txt': 'the general search (general/evolve)', 'runs/plans/*/best.txt': 'the exact search over merges (aimlns/plans/merges.py)',
         'runs/cb/*/best.txt': 'aimlns boards', 'runs/cb/*/*.best.txt': 'aimlns boards'}
MOVE = r'\((\d+), ([a-h][1-8])\)'


def look():
    top = max(int(re.findall(r'rules_(\d+)', f)[0]) for f in glob.glob('data/tours/rules_*.txt'))
    for pattern, program in WHERE.items():
        for f in glob.glob(pattern):
            try: line = next((l.strip() for l in open(f) if re.match(r'\(\d+, ', l)), '')
            except OSError: continue
            T = sum(int(t) for t, _ in re.findall(MOVE, line))
            if T <= top or not line.endswith('h8)'): continue
            os.makedirs('runs/checked', exist_ok=True)
            tmp = f'runs/checked/{T}.txt'
            with open(tmp, 'w') as o: o.write(line + '\n')
            run = lambda *c: subprocess.run(c, capture_output=True, text=True).stdout
            a, b, c = run('.venv/bin/python', 'tools/rule_check.py', tmp), run('python3', 'aimlns/tools/check.py', tmp), run('.venv/bin/python', 'tools/check_tour.py', line)
            ok = f'T={T} ' in a and 'gt=OK' in a and f'{T} minutes' in b and 'gt OK' in b and 'ok=True' in c and f'T={T} ' in c and 'unnecessary=[]' in c
            with open('runs/records.log', 'a') as o: o.write(f'{time.strftime("%m-%d %H:%M:%S")} {"RECORD" if ok else "REJECTED"} {T} {f} | {a.strip()[-70:]} | {b.strip().splitlines()[0][-90:] if b.strip() else ""} | {c.strip()[:120]}\n')
            if not ok:
                if len(sys.argv) > 1: time.sleep(60)
                continue
            waits = sum(int(t) > 0 for t, _ in re.findall(MOVE, line))
            with open(f'data/tours/rules_{T}.txt', 'w') as o:
                o.write(f'# {T:,} minutes, {line.count("(")} moves, {waits} waits. Valid under the rule gt (every wait has a longer length that breaks the tour).{" ceil OK too." if "ceil=OK" in a else ""}\n'
                        f'# Checked by tools/rule_check.py, tools/check_tour.py and aimlns/tools/check.py. Found {time.strftime("%Y-%m-%d %H:%M")} by {program}, {f}.\n{line}\n')
            top = T


if __name__ == '__main__':
    look()
    while sys.argv[1:] == ['loop'] and not os.path.exists('runs/STOP_RECORD'): time.sleep(20); look()
