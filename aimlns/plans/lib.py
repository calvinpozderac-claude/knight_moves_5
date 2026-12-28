# Python side of libplan.so (planlib.cpp: the dance; judging, changing and pricing plans) and libmerge.so (mergelib.cpp: the
# beam over all merges to a board). Also the basic facts of the lattice.
import ctypes
import os
import re

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
LEVEL = [int(x) for x in ('0 2 4 3 5 6 2 4  1 2 0 1 2 5 7 6  0 3 1 4 2 7 10 7  2 6 4 2 5 9 8 11 '
                          '4 10 7 9 6 8 7 9  4 7 5 8 8 6 13 10  7 9 11 9 10 12 14 12  9 8 10 12 11 8 10 17').split()]


def jump_type(p, q):
    """1: single step (2 levels), 2: two squares (1 level), 3: knight move (same level), 0: no jump"""
    d = sorted((abs(p % 8 - q % 8), abs(p // 8 - q // 8)))
    return {(0, 1): 1, (0, 2): 2, (1, 2): 3}.get(tuple(d), 0)


JUMP = [[jump_type(p, q) for q in range(64)] for p in range(64)]
NEXT = [[q for q in range(64) if JUMP[p][q]] for p in range(64)]


def name(q): return chr(97 + q % 8) + str(q // 8 + 1)
def square(s): return (int(s[1]) - 1) * 8 + ord(s[0]) - 97


def _load(file):
    so = os.path.join(HERE, '..', 'build', file)
    if not os.path.exists(so): raise SystemExit(f'build/{file} is missing: run `make plans` in the aimlns folder first')
    return ctypes.CDLL(so)


_L, _M = _load('libplan.so'), _load('libmerge.so')
_B, _I, _U, _F = (ctypes.POINTER(t) for t in (ctypes.c_byte, ctypes.c_int, ctypes.c_ulonglong, ctypes.c_float))
_i, _f, _u, _s = ctypes.c_int, ctypes.c_float, ctypes.c_uint64, ctypes.c_char_p
_L.family_named.argtypes = [_s, _s]
_L.family_breaks.argtypes = [_u, _i, _i]
_L.family_passes.argtypes = [_i, _B, _i]
_L.dance_table.argtypes = [_i, _i, _B, _B, _i, _I, _i, _I]
_L.dance_finish.argtypes = [_i, _i, _s, _s, _i]
_L.plan_judge.argtypes = [_u, _i, _i, _B, _I]
_L.plan_judge.restype = _u
_L.plan_trim.argtypes = [_u, _i, _i, _B]
_L.plan_changes.argtypes = [_u, _i, _i, _B, _i, _i, ctypes.c_longlong, _u, _i, _B, _I, _I, _I, _U]
_L.plan_lines.argtypes = [_u, _i, _i, _B, _I, _F, _F, _F, _i, _f, _i, _i, _B, _U, _I, _I, _F, _B, _I, _F, _i, _F, _I]
_M.merge_beam.argtypes = [_u, _s, _I, _i, _i, _F, _F, _F, _f, _f, _f, _i, _i, _f, _f, _u, _B, _U, _I, _I, _F, _s, _i, _i]
_L.ready()
_M.merge_ready()
def _p(a, t): return a.ctypes.data_as(t)
def _floats(*x): return [_p(np.ascontiguousarray(a, np.float32), _F) for a in x]


# ---- the dance
def family_named(squares, last): return _L.family_named(squares.encode(), last.encode())
def family_info(f): return dict(zip(('lastUp', 'low', 'need', 'via'), (_L.family_info(f, k) for k in range(4))))
def add_breaks(squares, last, breaks): _L.family_breaks(squares, last, breaks)


def family_ways(f):
    """for every way over the breaks: [(square, 1 if it must start the dance in the upper group)]"""
    o = np.zeros((64, 8), np.int8)
    n = _L.family_passes(f, _p(o, _B), 64)
    return [[(int(o[i, k]), int(o[i, k + 4])) for k in range(4) if o[i, k] >= 0] for i in range(n)]


def dance_table(f, up, left, cases, way=-1):
    """minutes of the dance from every first square, in several cases (see planlib.cpp)"""
    u, v, c, o = np.array(up, np.int8), np.array(left, np.int8), np.array(cases, np.int32), np.zeros((len(cases), 64), np.int32)
    _L.dance_table(f, way, _p(u, _B), _p(v, _B), len(cases), _p(c, _I), 0, _p(o, _I))
    return o


def finish(f, moves, way=-1):
    """plays [(levels, square)] up to the first square of the dance and then the best dance: (minutes, tour)"""
    b = ctypes.create_string_buffer(8000)
    v = _L.dance_finish(f, way, ', '.join(f'({d}, {name(q)})' for d, q in moves).encode(), b, 8000)
    return v, b.value.decode()


# ---- plans. A wait is (square, levels, kept); kept is False, True, or ('level of', q) for a wait on a dance square
def _pack(waits, H):
    w = np.zeros((len(waits), 4), np.int8)
    for t, (q, d, k) in enumerate(waits): w[t] = (q, d, 2 if q in H else 1 if k else 0, k[1] if type(k) is tuple else 0)
    return w


def _unpack(w): return [(int(a), int(b), ('level of', int(d)) if c == 2 else bool(c)) for a, b, c, d in w]


def trim(waits, fam):
    """the plan without waits at its end that belong to the walk; it covers the same tours and more"""
    return waits[:_L.plan_trim(fam.squares, fam.last, len(waits), _p(_pack(waits, fam.H), _B))]


def judge(waits, fam):
    """(hash, fixed part of the value, fewest jumps), or None if the plan does not work"""
    o = np.zeros(4, np.int32)
    h = _L.plan_judge(fam.squares, fam.last, len(waits), _p(_pack(waits, fam.H), _B), _p(o, _I))
    return None if o[0] else (int(h), int(o[1]), int(o[2]))


def changes(waits, fam, fixed=0, steps=2, tries=100000, seed=1, most=4000):
    """other plans near this one: [(hash, waits, fixed part, fewest jumps)]"""
    p, K, v, j, h = (np.zeros((most, *s), t) for s, t in (((64, 4), np.int8), ((), np.int32), ((), np.int32), ((), np.int32), ((), np.uint64)))
    n = _L.plan_changes(fam.squares, fam.last, len(waits), _p(_pack(waits, fam.H), _B), fixed, steps, tries, seed, most, _p(p, _B), _p(K, _I), _p(v, _I), _p(j, _I), _p(h, _U))
    return [(int(h[i]), _unpack(p[i][:K[i]]), int(v[i]), int(j[i])) for i in range(n)]


# ---- lines: ways through a plan. A pool of lines is a dict of arrays: visits (of all squares), lower (dance squares in the
# lower group of the board, as bits), gain (levels gained by opposites), end (last square), cost, line (how to play it)
class Packed:
    """many plans for the same dance"""
    def __init__(self, fam, plans=(), w=None, K=None):
        self.fam = fam
        if w is None:
            w, K = np.zeros((len(plans), 64, 4), np.int8), np.zeros(len(plans), np.int32)
            for i, p in enumerate(plans): w[i, :len(p)], K[i] = _pack(p, fam.H), len(p)
        self.w, self.K = w, K

    def some(self, ids): return Packed(self.fam, w=self.w[ids], K=self.K[ids])
    def plan(self, i): return _unpack(self.w[i][:self.K[i]])


def _arrays(m): return np.zeros((m, 64), np.int8), np.zeros(m, np.uint64), np.zeros(m, np.int32), np.zeros(m, np.int32), np.zeros(m, np.float32)


def lines(packed, price, label, entry, each=1, limit=1e9, rounds=120, nodes=0, memory=None, place=None):
    """The cheapest lines of each of these plans, at most `each`, if they cost no more than `limit`: price of a visit, cost of a
    dance square in the upper / lower group, cost of the last square. `line`: the number of the plan, `way`: its squares, + 64
    where the knight waits, `bound`: for every plan, no line is cheaper (1e9: there is none). With `nodes` (100 to 400) it takes
    three times as long, but few plans are left undecided. memory: an array of 1782 multipliers for each plan, row place[i] for plan i;
    it makes the next call faster"""
    n = len(packed.K)
    m = max(1, n * each)
    v, lo, g, e, c = _arrays(m)
    w, f, b = np.zeros((m, 128), np.int8), np.zeros(m, np.int32), np.full(n, 1e9, np.float32)
    n = _L.plan_lines(packed.fam.squares, packed.fam.last, n, _p(packed.w, _B), _p(packed.K, _I), *_floats(price, label, entry), each, limit, rounds, nodes,
                      _p(v, _B), _p(lo, _U), _p(g, _I), _p(e, _I), _p(c, _F), _p(w, _B), _p(f, _I), _p(b, _F), m, None if memory is None else _p(memory, _F), None if memory is None else _p(np.ascontiguousarray(place, np.int32), _I))
    return dict(visits=v[:n], lower=lo[:n], gain=g[:n], end=e[:n], cost=c[:n], line=f[:n], way=w[:n], bound=b)


SIZE = 1400                                  # of the text of a line


def beam(squares, starts, ends, low, up, price, label, entry, guess=(4., 3., 0.), width=10000, jumps=34, limit=1e9, noise=0., seed=1, most=6000):
    """the cheapest lines to a board over all merges, from the given climbs on. `line`: its moves as text"""
    v, lo, g, e, c = _arrays(most)
    text = ctypes.create_string_buffer(SIZE * most)
    n = _M.merge_beam(squares, '\n'.join(starts).encode(), _p(np.array(ends, np.int32), _I), low, up, *_floats(price, label, entry), *guess, width, jumps, limit, noise, seed,
                      _p(v, _B), _p(lo, _U), _p(g, _I), _p(e, _I), _p(c, _F), text, SIZE, most)
    line = np.empty(n, dtype=object)
    raw = text.raw
    for i in range(n): line[i] = raw[SIZE * i:raw.index(b'\0', SIZE * i)].decode()
    return dict(visits=v[:n], lower=lo[:n], gain=g[:n], end=e[:n], cost=c[:n], line=line)


def options(mend=1e9, taken=None, same=4, open=0):
    """for the next calls of `beam`: the cost of a dance square on its way to the wrong group that can still be lifted; visits that are not there"""
    _M.merge_options.argtypes = [ctypes.c_float, ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    a = None if taken is None else np.ascontiguousarray(taken, np.int32)
    _M.merge_options(float(mend), None if a is None else a.ctypes.data, int(same), int(open))


def levels_of(text):
    """moves (levels, square) of a line of the beam, and the levels of its last wait"""
    a, last = text.rsplit(' +', 1)
    z, p, res = list(LEVEL), 0, []
    for t, q in moves_of(a):
        g = [i for i in range(64) if z[i] == z[p] and i != 63 - p]
        d, same = t // len(g), z[63 - p] == z[p]
        for i in g: z[i] -= d
        if not same: z[63 - p] += d
        res.append((d, q))
        p = q
    return res, int(last)


def levels_of_way(way, waits):
    """the same for a way through a plan"""
    res, t, d = [], 0, 0
    for k, x in enumerate(way):
        if x < 0: break
        if k: res.append((d, int(x) & 63))
        d = 0
        if x & 64: d, t = waits[t][1], t + 1
    return res, d


# plans as text, for files
def to_text(waits): return [(name(q), d, name(k[1]) if type(k) is tuple else bool(k)) for q, d, k in waits]
def from_text(l): return [(square(q), d, ('level of', square(k)) if isinstance(k, str) else k) for q, d, k in l]
def moves_of(text): return [(int(t), square(q)) for t, q in re.findall(r'\((\d+), (\w\d)\)', text)]
