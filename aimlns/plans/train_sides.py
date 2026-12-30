"""Trains the two networks that know prices, on the graphics card: that of the ways to a board (linebeam.h) and that of the walks (walk2.h, walknet2.h).

    python plans/train_sides.py ways|walks --net OLD --out NEW [--epochs 6] [--batch 1024] [--rate 2e-3] [--most 1500000] LESSONS..

A lesson (written by twosides with LESSONS=NAME in the environment) is a good position and up to 24 others that a narrow beam had next to it, all after equally many jumps or waits, with
the prices of all visits. The network should put the good one first. Every square has one row of numbers per knot of the price scale; the two next to its price are mixed."""
import argparse, math, struct, time
import numpy as np
import torch
import torch.nn.functional as F

KNOT = [0., 8., 18., 30., 45., 62.]
OPEN = [-25., 0., 12., 25., 42., 65.]            # for walks with open groups, where a wait can bring something of its own (kind 4 of the lessons)
K = len(KNOT)


class Ways:
    kind, R, unit, sign = 1, 66, 1., 1.          # a low sum is good
    STEPS = 6                                    # classes of what it costs to arrive on a square
    per, BASE, PLACES = 25 * 8, 64 * 25 * 8, 64 + 65 + 64 * 6
    MAGIC = 0x4C494E45
    def read(self, fn):
        f = open(fn, 'rb')
        magic, D1, D2, rows = struct.unpack('<4i', f.read(16))
        assert magic == self.MAGIC
        a = np.fromfile(f, np.float32, rows * D1).reshape(rows, D1)
        sq, pl = a[:K * self.BASE].reshape(self.BASE, K, D1).transpose(1, 0, 2).copy(), a[K * self.BASE:]
        if len(pl) == 129:                       # knew only fixed groups and arrival squares
            pl = np.concatenate([pl, np.zeros((64 * self.STEPS, D1), np.float32)])
            s = sq.reshape(K, 64 * 25, 8, D1)
            for k in range(3, 7): s[:, :, k] = s[:, :, 0 if k & 1 else 1]
        b1, w2, b2, w3, b3 = [np.fromfile(f, np.float32, n) for n in (D1, D1 * D2, D2, D2, 1)]
        return sq.copy(), pl.copy(), b1, w2.reshape(D2, D1), b2, w3, b3
    def write(self, fn, sq, pl, b1, w2, b2, w3, b3):
        D1, D2 = len(b1), len(b2)
        with open(fn, 'wb') as f:
            f.write(struct.pack('<4i', self.MAGIC, D1, D2, K * self.BASE + self.PLACES))
            for x in (sq.transpose(1, 0, 2), pl, b1, w2, b2, w3, b3): f.write(np.ascontiguousarray(x, np.float32).tobytes())


class Walks:
    knot = KNOT
    def open(self, sq):
        """the first guess for walks with open groups: other knots, and a square where a wait would settle something is like one where nothing more is needed"""
        new = np.zeros_like(sq)
        for k, x in enumerate(OPEN):
            j = max(0, min(K - 2, int(np.searchsorted(self.knot, x, 'right')) - 1))
            a = min(1., max(0., (x - self.knot[j]) / (self.knot[j + 1] - self.knot[j])))
            new[k] = (1 - a) * sq[j] + a * sq[j + 1]
        s = new.reshape(K, 64, 2, 7, 16, -1)     # square, group, type, exchanges to come and visits
        s[:, :, :, 4], s[:, :, :, 5] = s[:, :, :, 1], s[:, :, :, 3]
        self.knot = OPEN
        return new
    kind, R, unit, sign = 2, 44, 1., -1.         # a high sum is good
    T, per, BASE = 14, 14 * 16, 64 * 14 * 16
    PLACES = 64 * 32 + 128
    FREE, PRICED, MAGIC = BASE + PLACES, 64 * 14 * 8, 0x574E4732
    def index(self):
        """rows of the file for the priced rows: [knot, base row], -1 where `more` is 2 or 3"""
        r = np.arange(self.BASE)
        v, more, qt = r % 4, r // 4 % 4, r // 16
        one = np.where(more < 2, (qt * 2 + (more & 1)) * 4 + v, -1)
        return np.where(one[None] < 0, -1, self.FREE + np.arange(K)[:, None] * self.PRICED + one[None])
    def read(self, fn):
        f = open(fn, 'rb')
        magic, n, scale = struct.unpack('<2if', f.read(12))
        assert magic in (self.MAGIC, self.MAGIC + 1, self.MAGIC + 2)
        D1, D2 = struct.unpack('<2i', f.read(8)) if magic > self.MAGIC else (64, 16)
        self.knot = list(struct.unpack('<6f', f.read(24))) if magic == self.MAGIC + 2 else KNOT
        ids = np.fromfile(f, np.uint16, n).astype(int)
        rest = f.read()
        a = np.zeros((self.FREE + K * self.PRICED, D1), np.float32)
        a[ids] = np.frombuffer(rest, np.int16, n * D1).reshape(n, D1) * scale
        b = np.frombuffer(rest, np.float32, D1 + D1 * D2 + 2 * D2 + 1, n * D1 * 2)
        i = self.index()
        if ids.max(initial=0) >= self.FREE: sq = np.where((i >= 0)[..., None], a[np.maximum(i, 0)], 0)
        else: sq = np.repeat(a[:self.BASE][None], K, 0)                                   # without prices
        b1, w2, b2, w3, b3 = np.split(b, np.cumsum([D1, D1 * D2, D2, D2]))
        self.plain = a[:self.BASE].copy()
        return sq.astype(np.float32).copy(), a[self.BASE:self.FREE].copy(), b1.copy(), w2.reshape(D2, D1).copy(), b2.copy(), w3.copy(), b3.copy()
    def write(self, fn, sq, pl, b1, w2, b2, w3, b3):
        a = np.zeros((self.FREE + K * self.PRICED, sq.shape[2]), np.float32)
        a[:self.BASE], a[self.BASE:self.FREE] = self.plain, pl
        i = self.index()
        a[i[i >= 0]] = sq[i >= 0]
        ids = np.nonzero(np.abs(a).max(1) > 0)[0]
        scale = max(1e-9, float(np.abs(a).max())) / 32000
        with open(fn, 'wb') as f:
            usual, own = (len(b1), len(b2)) == (64, 16), list(self.knot) != KNOT
            f.write(struct.pack('<2if', self.MAGIC + (2 if own else 0 if usual else 1), len(ids), scale))
            if own or not usual: f.write(struct.pack('<2i', len(b1), len(b2)))
            if own: f.write(struct.pack('<6f', *self.knot))
            f.write(ids.astype(np.uint16).tobytes()), f.write(np.rint(a[ids] / scale).astype(np.int16).tobytes())
            for x in (b1, w2, b2, w3, b3): f.write(np.ascontiguousarray(x, np.float32).tobytes())


def lessons(files, m, most):
    item = np.dtype([('row', np.uint16, m.R), ('known', np.float32), ('weight', np.float32)])
    out = []
    for fn in files:
        d, at, starts, n, kinds = np.fromfile(fn, np.uint8), 0, [], [], []
        head = d.data
        while at + 264 <= len(d):
            a, kind = struct.unpack_from('<2i', head, at)
            assert kind == m.kind or (kind, m.kind) in ((3, 1), (4, 2), (5, 1), (6, 2)), fn
            # ways have the classes of the arrival squares too, walks with open groups the prices of a visit with such a wait; 5 and 6: a price for every number of visits left
            top = {3: 328, 4: 520, 5: 1096, 6: 1288}.get(kind, 264)
            if at + top + a * item.itemsize > len(d): break
            starts.append(at + top - 264), n.append(a), kinds.append(kind)
            at += top + a * item.itemsize
        starts, n = np.array(starts), np.array(n)
        out.append((d, starts, n, np.array(kinds)))
    N = sum(len(x[1]) for x in out)
    keep = min(1., most / N)
    rng = np.random.default_rng(1)
    rows, known, weight, price, entry = [], [], [], [], []
    for d, starts, n, kinds in out:
        pick = rng.random(len(starts)) < keep if keep < 1 else np.ones(len(starts), bool)
        starts, n, kinds = starts[pick], n[pick], kinds[pick]
        W = 25
        r, k, w = np.full((len(n), W, m.R), 65535, np.uint16), np.zeros((len(n), W), np.float32), np.zeros((len(n), W), np.float32)
        p = np.zeros((len(starts), 64, 4), np.float16)
        e = np.full((len(starts), 64), -1, np.int8)
        g = np.zeros((len(starts), 64 if m.kind == 2 else 0), np.float32)
        for i, (s, k0) in enumerate(zip(starts, kinds)):
            s0 = s - {3: 64, 4: 256, 5: 832, 6: 1024}.get(k0, 0)    # where the lesson begins
            if k0 < 5: p[i] = np.frombuffer(d.data[s0 + 8:s0 + 264].tobytes(), np.float32)[:, None]
            else: p[i] = np.frombuffer(d.data[s0 + 8:s0 + 1032].tobytes(), np.float32).reshape(64, 4)
            if k0 == 3: e[i] = np.frombuffer(d.data[s0 + 264:s0 + 328].tobytes(), np.int8)
            if k0 == 5: e[i] = np.frombuffer(d.data[s0 + 1032:s0 + 1096].tobytes(), np.int8)
            if k0 == 4: g[i] = np.frombuffer(d.data[s0 + 264:s0 + 520].tobytes(), np.float32) - p[i, :, 0]      # what the wait alone costs
            if k0 == 6: g[i] = np.frombuffer(d.data[s0 + 1032:s0 + 1288].tobytes(), np.float32)
        for size in np.unique(n):
            i = np.nonzero(n == size)[0]
            s = min(size, W)
            for part in np.array_split(i, max(1, len(i) // 20000)):
                a = d[starts[part][:, None] + 264 + np.arange(s * item.itemsize)[None]].reshape(-1).view(item).reshape(len(part), s)
                r[part, :s], k[part, :s], w[part, :s] = a['row'], a['known'], a['weight']
        if m.kind == 1:
            old = (kinds != 3) & (kinds != 5)      # a single arrival square: the last number of each row says which
            at2 = r[old, 0, 65].astype(int) - m.BASE - 64
            f = np.full((old.sum(), 64), 5, np.int8)
            f[np.arange(len(f))[at2 < 64], at2[at2 < 64]] = 0
            f[:, [0, 63]] = -1
            # dance squares have no price and no class; which ones they are, those lessons do not say: take the first known set without any price
            sets = np.array([[int(s, 16) >> q & 1 for q in range(64)] for s in ('3f3f3f0f0f030300', '3f3f3f1f07030300', '3f3f3f071f030300', '3f3f1f0f0f070300', '3f3f3f3f03030300', '3f3f3f1717030300')], bool)
            fits = np.stack([((p[old][:, :, 0] == 0) | ~s).all(1) for s in sets], 1)
            f[sets[fits.argmax(1)]] = -1
            f[~fits.any(1)] = -1
            e[old] = f
        fine = np.isfinite(p).all((1, 2)) & (np.abs(p) < 150).all((1, 2)) & np.isfinite(k).all(1)      # a linear program without a solution has prices of thousands
        if not fine.all(): print(f'{(~fine).sum()} of {len(fine)} lessons with impossible prices are left out', flush=True); r, k, w, p, e, g = (x[fine] for x in (r, k, w, p, e, g))
        rows.append(r), known.append(k), weight.append(w), price.append(p), entry.append(e if m.kind == 1 else g)
    return [np.concatenate(x) for x in (rows, known, weight, price, entry)]


def bag(index, table, weight):
    """embedding_bag that leaves out what has no weight: more than half of all places"""
    on = weight != 0
    count = on.sum(1)
    return F.embedding_bag(index[on], table, torch.cat([count.new_zeros(1), count.cumsum(0)[:-1]]), per_sample_weights=weight[on], mode='sum')


class Net(torch.nn.Module):
    def __init__(self, m, parts, later=None):
        super().__init__()
        sq, pl, b1, w2, b2, w3, b3 = map(torch.tensor, parts)
        self.m, D1 = m, len(b1)
        self.few = m.BASE if m.kind == 1 else m.PRICED           # rows of one class for the second and the third visit still left (LineNet::later, WalkNet2::later)
        self.later = torch.nn.Parameter(torch.cat([torch.tensor(later).reshape(-1, D1) if later is not None else torch.zeros(2 * K * self.few, D1), torch.zeros(1, D1)]))
        self.table = torch.nn.Parameter(torch.cat([sq.reshape(-1, D1), pl, torch.zeros(1, D1)]))          # the last row stays 0: for places that are not used
        self.b1, self.w2, self.b2, self.w3, self.b3 = (torch.nn.Parameter(x) for x in (b1, w2, b2, w3, b3))
        self.register_buffer('knot', torch.tensor(getattr(m, 'knot', KNOT)))
    def forward(self, row, price, entry=None):
        """row: [B, n, R] numbers among the rows of one set of prices (65535: none), price: [B, 64, 4] for the next visit, by the visits that are left"""
        m, (B, n, R) = self.m, row.shape
        none, place = row == 65535, (row >= m.BASE) & (row != 65535)
        q = torch.where(none | place, 0, row // m.per)
        p = price.reshape(B, 1, 256).expand(B, n, 256).gather(2, 4 * q + torch.where(none | place, 0, row % 4)).float()
        if m.kind == 2 and entry is not None:       # a wait there would settle an open group: that comes on top
            t7 = row // 16 % 7
            p = torch.where((t7 == 4) | (t7 == 5), p + entry[:, None, :].expand(B, n, 64).gather(2, q), p)
        k = torch.clamp(torch.bucketize(p, self.knot[1:-1], right=True), max=K - 2)
        a = torch.clamp((p - self.knot[k]) / (self.knot[k + 1] - self.knot[k]), 0, 1)
        last = self.table.shape[0] - 1
        i0 = torch.where(none, last, torch.where(place, K * m.BASE + row - m.BASE, k * m.BASE + row))
        i1 = torch.where(none | place, last, (k + 1) * m.BASE + row)
        a = torch.where(none | place, torch.zeros_like(a), a)
        s = bag(torch.cat([i0, i1], 2).reshape(B * n, 2 * R), self.table, torch.cat([torch.where(none, torch.zeros_like(a), 1 - a), a], 2).reshape(B * n, 2 * R))
        v = torch.where(none | place, 0, row % 4)
        idx = row if m.kind == 1 else (row // 16 * 2 + (row // 4 % 2)) * 4 + v
        zero, I, A = self.later.shape[0] - 1, [], []
        for nth in range(2):
            on = v >= nth + 2
            p2 = price.reshape(B, 1, 256).expand(B, n, 256).gather(2, 4 * q + torch.clamp(v - 1 - nth, min=0)).float()
            k2 = torch.clamp(torch.bucketize(p2, self.knot[1:-1], right=True), max=K - 2)
            a2 = torch.clamp((p2 - self.knot[k2]) / (self.knot[k2 + 1] - self.knot[k2]), 0, 1)
            j0 = (nth * K + k2) * self.few + idx
            I += [torch.where(on, j0, zero), torch.where(on, j0 + self.few, zero)]
            A += [torch.where(on, 1 - a2, torch.zeros_like(a2)), torch.where(on, a2, torch.zeros_like(a2))]
        s = s + bag(torch.cat(I, 2).reshape(B * n, 4 * R), self.later, torch.cat(A, 2).reshape(B * n, 4 * R))
        if m.kind == 1 and entry is not None:      # the same for all positions of a lesson
            e = torch.arange(64, device=row.device)[None] * m.STEPS + entry.long()
            e = torch.where(entry < 0, last, K * m.BASE + 129 + e)
            s = s + F.embedding_bag(e, self.table, mode='sum')[:, None].expand(B, n, -1).reshape(B * n, -1)
        h = F.relu(s + self.b1)
        h = F.relu(h @ self.w2.T + self.b2)
        return (h @ self.w3 + self.b3).reshape(B, n)
    def parts(self):
        t, D1 = self.table.detach().cpu().numpy(), len(self.b1)
        return (t[:K * self.m.BASE].reshape(K, self.m.BASE, D1), t[K * self.m.BASE:-1], *(x.detach().cpu().numpy() for x in (self.b1, self.w2, self.b2, self.w3, self.b3)))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('kind', choices=['ways', 'walks'])
    p.add_argument('files', nargs='+')
    p.add_argument('--net', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--epochs', type=float, default=6)
    p.add_argument('--batch', type=int, default=1024)
    p.add_argument('--rate', type=float, default=2e-3)
    p.add_argument('--most', type=float, default=1.5e6)
    p.add_argument('--size', default='')                     # 128,32: a new network of this size (the search programs are built for one size, see WALKNET_D1 and LINENET_D1)
    p.add_argument('--open', action='store_true')           # walks: make a network for fixed groups one for open groups
    p.add_argument('--soft', type=float, default=.1)
    p.add_argument('--enough', type=float, default=5)
    a = p.parse_args()
    t0 = time.time()
    m = Ways() if a.kind == 'ways' else Walks()
    dev = 'cuda'
    row, known, weight, price, entry = lessons(a.files, m, a.most)
    N = len(row)
    order = np.random.default_rng(3).permutation(N)
    row, known, weight, price, entry = (torch.from_numpy(x[order]) for x in (row, known, weight, price, entry))
    known, weight, price, entry = known.to(dev), weight.to(dev), price.to(dev), entry.to(dev)
    hold = min(15000, N // 15)
    parts = m.read(a.net)
    if a.open: parts = m.open(parts[0]), *parts[1:]
    if a.size:
        D1, D2 = map(int, a.size.split(','))
        g = np.random.default_rng(5)
        n = lambda s, *d: (s * g.standard_normal(d)).astype(np.float32)
        parts = n(.02, K, m.BASE, D1), n(.02, m.PLACES, D1), np.full(D1, .1, np.float32), n(1.5 / D1 ** .5, D2, D1), np.full(D2, .1, np.float32), n(1.2 / D2 ** .5, D2), np.zeros(1, np.float32)
        if m.kind == 2: m.plain = np.zeros((m.BASE, D1), np.float32)
    later = None
    try:
        with open(a.net + '.more', 'rb') as f:
            head = struct.unpack('<4i', f.read(16)); later = np.fromfile(f, np.float32)
            if head[1] != len(parts[2]): later = None      # a network of another size begins without
    except FileNotFoundError: pass
    net = Net(m, parts, later).to(dev)
    get = lambda i: row[i.cpu()].to(dev, non_blocking=True).to(torch.int64)
    def score(i): return (known[i] + net(get(i), price[i], entry[i])) * m.sign             # low is good
    @torch.no_grad()
    def test():
        rank, up = [], []
        for i in torch.arange(N - hold, N, device=dev).split(4096):
            s = score(i)
            k = 1 + ((s[:, 1:] < s[:, :1]) * weight[i][:, 1:]).sum(1)
            rank.append(k.log()), up.append((k <= (100 if m.kind == 1 else 25)).float())
        return math.exp(torch.cat(rank).mean().item()), 100 * torch.cat(up).mean().item()
    print(f'{N} lessons read in {time.time() - t0:.0f} s; before: rank {test()[0]:.2f}, {test()[1]:.1f}% among the first', flush=True)
    opt = torch.optim.AdamW(net.parameters(), lr=a.rate, weight_decay=.01, betas=(.9, .99), fused=True)
    steps = int(a.epochs * (N - hold) / a.batch)
    done, total, t1 = 0, 0., time.time()
    while done < steps:
        for i in torch.randperm(N - hold, device=dev).split(a.batch):
            x = done / steps
            for g in opt.param_groups: g['lr'] = a.rate * min(1, (done + 1) / 100) * (.02 + .98 * .5 * (1 + math.cos(math.pi * x)))
            s = score(i)
            bad = (weight[i][:, 1:] * torch.sigmoid((s[:, :1] - s[:, 1:]) / a.soft)).sum(1)
            loss = torch.log1p(bad / a.enough).mean()
            opt.zero_grad(set_to_none=True)
            loss.backward()
            net.table.grad[-1] = 0; net.later.grad[-1] = 0
            opt.step()
            total += loss.item() if done % 20 == 0 else 0
            done += 1
            if done % max(1, steps // 6) == 0: r = test(); print(f'step {done} of {steps}: loss {loss.item():.4f}, new lessons: rank {r[0]:.2f}, {r[1]:.1f}% among the first, {time.time() - t1:.0f} s', flush=True)
            if done >= steps: break
    m.write(a.out, *net.parts())
    with open(a.out + '.more', 'wb') as f:
        f.write(struct.pack('<4i', 0x4D4F5245, len(parts[2]), net.few, K)), f.write(net.later.detach()[:-1].cpu().numpy().astype(np.float32).tobytes())


main()
