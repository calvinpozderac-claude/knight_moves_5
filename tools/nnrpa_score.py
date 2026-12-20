#!/usr/bin/env python3
"""Score snrpa logs (one per policy) from scripts/nnrpa_run.sh bench: what each restart returned.

  python3 tools/nnrpa_score.py runs/nnrpa_bench_*/{table,nn,nn_carry,hybrid,hybrid_gpu}.log

Columns: restarts finished, rollouts (all threads), best and mean minutes per restart, the share of restarts that
reached 9,400 and 9,497, the mean by anchor third (a deep anchor leaves more of the climb to rebuild), and the mean
over the first and second half of the restarts (a policy that learns across restarts should rise).
"""
import re
import statistics as st
import sys

PAT = re.compile(r'\[\s*(\d+)s\] t\d+ r\d+ anchor (\d+): (finished|unfinished) (-?\d+) \(best (\d+); (\d+) rollouts')


def load(fn):
    rows = []
    for line in open(fn):
        m = PAT.search(line)
        if m:
            t, k, fin, mins, _, roll = m.groups()
            rows.append(dict(t=int(t), k=int(k), m=int(mins) if fin == 'finished' else 0, roll=int(roll)))
    return rows


def main(files):
    allk = [r['k'] for fn in files for r in load(fn)]
    if not allk:
        sys.exit('no finished restarts in these logs yet')
    lo, hi = min(allk), max(allk)
    cuts = [lo + (hi - lo + 1) * i // 3 for i in range(4)]
    bins = [(cuts[i], cuts[i + 1] - 1 if i < 2 else hi) for i in range(3)]
    head = f'{"policy":<11} {"restarts":>8} {"rollouts":>12} {"best":>6} {"mean":>6} {">=9400":>7} {">=9497":>7}  '
    head += '  '.join(f'{f"anchor {a}-{b}":>15}' for a, b in bins) + '   first half -> second half'
    print(head)
    for fn in files:
        name = fn.rsplit('/', 1)[-1].removesuffix('.log')
        R = load(fn)
        if not R:
            print(f'{name:<11} no finished restarts yet'); continue
        ms = [r['m'] for r in R]
        by = []
        for a, b in bins:
            x = [r['m'] for r in R if a <= r['k'] <= b]
            by.append(f'{st.mean(x):7.0f} (n={len(x):>3})' if x else f'{"-":>15}')
        h = len(ms) // 2
        trend = f'{st.mean(ms[:h]):6.0f} -> {st.mean(ms[h:]):6.0f}' if h else '-'
        print(f'{name:<11} {len(R):>8} {max(r["roll"] for r in R):>12} {max(ms):>6} {st.mean(ms):>6.0f} '
              f'{sum(m >= 9400 for m in ms) / len(ms):>7.0%} {sum(m >= 9497 for m in ms) / len(ms):>7.0%}  ' + '  '.join(by) + '   ' + trend)


if __name__ == '__main__':
    main(sys.argv[1:])
