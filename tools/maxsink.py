"""Max-sink pass (2026-12-16, user: free waits should be as long as the tour allows, not capped at a few units).

For every in-group move of a tour (a free sink, or a zero-wait hop to a level square of the knight's group),
try every whole-minute wait up to SMAX units of sink (WHOLE, since 2026-12-18; else steps of 1/GRID units). Each later move keeps its square and its height difference,
and every later pinned wait is recomputed (as in subagents/fractional/repin.py). The longest variant that passes
tools/rule_check.py (legal, at most 3 visits, ceil, gt) is kept. The pass then repeats from it until nothing
improves. A tour that already fails the rules is only searched for rule-valid variants of at least --floor
minutes (a repair, e.g. for the old free-wait tours).

usage:  maxsink.py FILE... [--grid 6] [--smax 40] [--floor T] [--outdir DIR]
import: improve(moves, ...) -> dict(T0, T, valid0, moves, steps)
"""
import argparse
import hashlib
import os
import sys
from fractions import Fraction as F

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from sim import MAIN_ROWS, init_alt, parse, apply_wait, legal_jump  # noqa: E402
from rule_check import tours_in, check_text  # noqa: E402

N = 8


def profile(moves):
    """per move: (target, dz after the wait, in-group?, sink in units), and the state (alt, pos) before each move"""
    alt = init_alt(MAIN_ROWS)
    pos = parse('a1')
    prof, states = [], []
    for t, qs in moves:
        states.append((dict(alt), pos))
        q = parse(qs)
        O = (N - 1 - pos[0], N - 1 - pos[1])
        ingroup = alt[q] == alt[pos] and q != O
        n = apply_wait(pos, F(t), alt, N)
        prof.append((qs, alt[q] - alt[pos], ingroup, F(t) / n))
        pos = q
    return prof, states


WHOLE = True  # 2026-12-18 user: waits are whole minutes (heights may become fractional)


def rebuild_from(prof, states, i, s):
    """moves i.. with move i's sink set to s units; later moves keep square and dz. None if a jump breaks
    (or, with WHOLE, if some wait is not a whole number of minutes)."""
    alt, pos = dict(states[i][0]), states[i][1]
    out = []
    for j in range(i, len(prof)):
        qs, dz, ingroup0, sink = prof[j]
        q = parse(qs)
        O = (N - 1 - pos[0], N - 1 - pos[1])
        A = alt[pos]
        n = sum(1 for p in alt if alt[p] == A and p != O)
        ingroup = alt[q] == A and q != O
        if j == i:
            if not ingroup:
                return None
            u = s
        elif ingroup0:  # a free sink or an in-group zero hop: keep its sink if the target is still level
            if not ingroup:
                return None
            u = sink
        else:  # pinned: the sink that keeps this jump's dz
            u = dz - (alt[q] - A)
        if u < 0:
            return None
        t = u * n
        if WHOLE and t.denominator != 1:
            return None
        apply_wait(pos, t, alt, N)
        if not legal_jump(pos, q, alt):
            return None
        out.append((t, qs))
        pos = q
    return out


def fmt(t):
    t = F(t)
    return str(t.numerator) if t.denominator == 1 else f'{t.numerator}/{t.denominator}'


def line_of(moves):
    return ', '.join(f'({fmt(t)}, {q})' for t, q in moves)


def valid(moves):
    try:
        r = check_text([(F(t), q) for t, q in moves])
    except Exception:
        return False, None
    return bool(r.get('legal') and r.get('ceil') and r.get('gt')), r.get('T')


def improve(moves, grid=6, smax=40, floor=None, max_checks=400, max_rounds=12, repair_checks=8):
    """hill-climb over single sink changes; returns dict(T0, T, valid0, moves, steps)"""
    cur = [(F(t), q) for t, q in moves]
    T0 = sum(t for t, _ in cur)
    ok0, _ = valid(cur)
    res = dict(T0=T0, T=T0 if ok0 else None, valid0=ok0, moves=cur if ok0 else None, steps=[])
    need = T0 if ok0 else (F(floor) if floor is not None else None)
    if need is None:
        return res
    for _ in range(max_rounds):
        prof, states = profile(cur)
        head_T = []
        acc = F(0)
        for t, _ in cur:
            head_T.append(acc)
            acc += t
        cands = []
        for i, (qs, dz, ingroup, sink) in enumerate(prof):
            if not ingroup:
                continue
            n_i = sum(1 for p in states[i][0] if states[i][0][p] == states[i][0][states[i][1]]
                      and p != (N - 1 - states[i][1][0], N - 1 - states[i][1][1]))
            grid_i = [F(t, n_i) for t in range(0, min(smax * n_i, 600) + 1)] if WHOLE else [F(k, grid) for k in range(0, smax * grid + 1)]
            for s in grid_i:
                if s == sink:
                    continue
                tail = rebuild_from(prof, states, i, s)
                if tail is None:
                    continue
                T = head_T[i] + sum(t for t, _ in tail)
                if T > need or (T == need and res['moves'] is None):
                    cands.append((T, i, s, sink, tail))
        cands.sort(key=lambda c: (-c[0], c[1], c[2]))
        found = None
        # a tour that fails the rules checks slowly (~1 s): try only its best few variants, once
        for T, i, s, sink, tail in cands[:max_checks if res['valid0'] or res['steps'] else repair_checks]:
            m = cur[:i] + tail
            ok, _ = valid(m)
            if ok:
                found = (T, i, s, sink, m)
                break
        if not found:
            break
        T, i, s, sink, m = found
        res['steps'].append(f'move {i + 1} ({prof[i][0]}): sink {fmt(sink)} -> {fmt(s)} units, {float(need):g} -> {float(T):g}')
        cur, need = m, T
        res.update(T=T, moves=m)
    return res


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('files', nargs='+')
    p.add_argument('--grid', type=int, default=6)
    p.add_argument('--smax', type=int, default=40)
    p.add_argument('--floor', type=float, default=None, help='for tours that fail the rules: least total worth repairing')
    p.add_argument('--outdir', default=None, help='write improved tours here as <T>_<hash>.txt')
    a = p.parse_args()
    for path in a.files:
        for mv in tours_in(open(path).read()):
            r = improve(mv, a.grid, a.smax, a.floor)
            T0, T = float(r['T0']), (float(r['T']) if r['T'] is not None else None)
            gain = '' if not r['steps'] else f' -> {T:g} (+{T - T0:g})'
            print(f'{path}: T {T0:g} {"valid" if r["valid0"] else "FAILS the rules"}{gain}', flush=True)
            for s in r['steps']:
                print('   ', s)
            if r['steps'] and a.outdir:
                os.makedirs(a.outdir, exist_ok=True)
                line = line_of(r['moves'])
                h = hashlib.md5(line.encode()).hexdigest()[:8]
                with open(os.path.join(a.outdir, f'{int(T)}_{h}.txt'), 'w') as f:
                    f.write(f'{T:g}\n{line}\n# maxsink from {path} (T {T0:g}): {"; ".join(r["steps"])}\n')


if __name__ == '__main__':
    main()
