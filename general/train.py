#!/usr/bin/env python3
"""Trains the network of the general search while the search runs.

    train.py DIR [--minutes M] [--from NET.pt] [--ring 400000] [--rate 1e-3]

It reads the lessons that `evolve` writes to DIR/lessons (and deletes them), keeps the latest ones on the graphics card, and writes
DIR/net.bin every minute or two. There are two kinds:
  - an outcome is a position that a beam has met, with the longest tour that came out of it. The network learns these minutes.
  - a lesson is a position of a good tour and 31 others that competed with it in a beam. The loss is log(1 + rank / 50), where rank
    counts, smoothly, how many positions the network puts above the good one.
The board can be reflected along the a1-h8 diagonal, which doubles the data.
"""
import argparse, glob, math, os, struct, sys, time
import numpy as np
import torch
import torch.nn.functional as F

D, H1, H2, SETS, FAR, NEAR = 128, 32, 32, 24, 21, 4
HEIGHTS, ROLES = 2 * FAR + 1, (2 * NEAR + 1) * 4
R1, R2 = 64 * HEIGHTS * 4, 32 * ROLES * ROLES
UNIT = 256.
N = 32
ROW = np.dtype([('h', 'i1', 64), ('v0', 'u1', 8), ('v1', 'u1', 8), ('T', '<i4'), ('q', 'u1'), ('n', 'u1'), ('pad', 'u1', 2)])
LESSON = np.dtype([('row', ROW, N), ('weight', '<f4', N), ('left', '<i4'), ('rank', '<i4')])
OUTCOME = np.dtype([('row', ROW), ('final', '<i4'), ('jumps', '<i4')])
assert LESSON.itemsize == 88 * 32 + 136 and OUTCOME.itemsize == 96
OUT = 10.      # the last layer counts in units of 1,000 minutes
dev = torch.device('cuda')


class Net(torch.nn.Module):
    def __init__(self):
        super().__init__()
        P = torch.nn.Parameter
        s = .02
        self.a = P(s * torch.randn(64, HEIGHTS * 4, D))           # every square with height and visits
        self.a0 = P(s * torch.randn(HEIGHTS * 4, D))              # the same for all squares together
        self.b = P(torch.zeros(32, ROLES * ROLES, D))             # pairs of opposite squares
        self.b0 = P(s * torch.randn(ROLES * ROLES, D))
        self.k = P(s * torch.randn(64, D))
        self.bias = P(torch.zeros(D) + .1)
        self.w1 = P(torch.randn(1, D, H1) * (1 / math.sqrt(D)) + torch.zeros(SETS, 1, 1))
        self.c1 = P(torch.zeros(SETS, H1) + .1)
        self.w2 = P(torch.randn(1, H1, H2) * (1 / math.sqrt(H1)) + torch.zeros(SETS, 1, 1))
        self.c2 = P(torch.zeros(SETS, H2) + .1)
        self.w3 = P(torch.randn(1, H2) * (.3 / math.sqrt(H2)) + torch.zeros(SETS, 1))
        self.c3 = P(torch.zeros(SETS))
        i = torch.arange(64)
        self.register_buffer('mirror', (i % 8) * 8 + i // 8)

    def codes(self, h, v, q, reflect):
        """indices of the first layer: squares, pairs, knight"""
        if reflect: h, v, q = h[..., self.mirror], v[..., self.mirror], self.mirror[q]
        fine = (h.clamp(-FAR, FAR) + FAR) * 4 + v
        rough = (h.clamp(-NEAR, NEAR) + NEAR) * 4 + v
        return fine, rough[..., :32] * ROLES + rough[..., 32:].flip(-1), q

    def tables(self):
        return (self.a + self.a0).view(-1, D), (self.b + self.b0).view(-1, D)

    def forward(self, h, v, q, n, reflect=False):
        fine, pair, q = self.codes(h, v, q, reflect)
        A, B = self.tables()
        o1 = torch.arange(64, device=h.device) * HEIGHTS * 4
        o2 = torch.arange(32, device=h.device) * ROLES * ROLES
        x = F.embedding_bag((fine + o1).view(-1, 64), A, mode='sum') + F.embedding_bag((pair + o2).view(-1, 32), B, mode='sum') + self.k[q.flatten()] + self.bias
        x = F.relu(x)
        s = (n.flatten() // 8).clamp(max=SETS - 1).long()
        x = F.relu(torch.bmm(x[:, None], self.w1[s])[:, 0] + self.c1[s])
        x = F.relu(torch.bmm(x[:, None], self.w2[s])[:, 0] + self.c2[s])
        return OUT * ((x * self.w3[s]).sum(-1) + self.c3[s]).view(h.shape[:-1])

    @torch.no_grad()
    def write(self, fn):
        A, B = self.tables()
        rows = torch.cat([A, B, self.k]).mul(UNIT).round().clamp(-32000, 32000).to(torch.int16).cpu().numpy()
        with open(fn + '.new', 'wb') as f:
            f.write(struct.pack('<8i', 0x4E4F5042, D, H1, H2, SETS, len(rows), 0, 0))
            f.write(rows.tobytes())
            for x in (self.bias, self.w1, self.c1, self.w2, self.c2, OUT * self.w3, OUT * self.c3): f.write(x.detach().float().cpu().numpy().tobytes())
        os.replace(fn + '.new', fn)


def unpack(x):
    """a file -> tensors: heights, visits, squares, jumps, minutes, and weights and minutes left (lessons) or the final minutes (outcomes)"""
    r = x['row']
    bits = lambda b: np.unpackbits(np.ascontiguousarray(b), axis=-1, bitorder='little')
    v = bits(r['v0']) + 2 * bits(r['v1'])
    more = (x['weight'], x['left']) if 'weight' in x.dtype.names else (x['final'],)
    return [torch.from_numpy(np.ascontiguousarray(y)) for y in (r['h'], v.astype('i1'), r['q'], r['n'], r['T'], *more)]


class Ring:
    def __init__(self, size, lessons):
        self.size, self.at, self.made = size, 0, 0
        z = lambda *s, t: torch.zeros(size, *s, dtype=t, device=dev)
        n = (N,) if lessons else ()
        self.x = [z(*n, 64, t=torch.int8), z(*n, 64, t=torch.int8), z(*n, t=torch.uint8), z(*n, t=torch.uint8), z(*n, t=torch.int32)] + ([z(N, t=torch.float32)] if lessons else []) + [z(t=torch.int32)]
    def add(self, parts):
        n = len(parts[0])
        if n > self.size: parts = [p[-self.size:] for p in parts]; n = self.size
        i = (torch.arange(n) + self.at) % self.size
        i = i.to(dev)
        for a, b in zip(self.x, parts): a[i] = b.to(dev)
        self.at, self.made = (self.at + n) % self.size, self.made + n
    def __len__(self): return min(self.made, self.size)
    def sample(self, n):
        """half of them from the latest quarter"""
        have = len(self)
        back = torch.cat([torch.randint(0, have, (n // 2,), device=dev), torch.randint(0, max(1, have // 4), (n - n // 2,), device=dev)])
        i = (self.at - 1 - back) % self.size
        return [a[i] for a in self.x]


def loss_of(net, x, reflect, soft):
    """soft: how far the good position should be ahead, in units of 100 minutes. A small number leaves the others in the race."""
    h, v, q, n, T, w, left = x
    y = net(h.int(), v.int(), q.long(), n.int(), reflect)
    s = (T - T[:, :1]).float() * .01 + y
    above = torch.sigmoid((s[:, 1:] - s[:, :1]) / soft)
    rank = (above * w[:, 1:]).sum(-1)
    hard = ((s[:, 1:] > s[:, :1]).float() * w[:, 1:]).sum(-1)
    minutes = F.smooth_l1_loss(y[:, 0], left.float() * .01, beta=.5)
    return torch.log1p(rank / 50).mean(), minutes, hard


def outcome_loss(net, x, reflect, high):
    """high: 0.5 asks for the average outcome, 0.8 for one that a good run reaches"""
    h, v, q, n, T, final = x
    y = net(h.int(), v.int(), q.long(), n.int(), reflect)
    off = y - (final - T).float() * .01
    w = torch.where(off < 0, 2 * high, 2 - 2 * high)
    return (w * F.smooth_l1_loss(off, torch.zeros_like(off), beta=.5, reduction='none')).mean(), off.detach().abs().mean()


def main():
    P = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    P.add_argument('dir'); P.add_argument('--minutes', type=float, default=1e9); P.add_argument('--from', dest='start')
    P.add_argument('--ring', type=int, default=400000); P.add_argument('--rate', type=float, default=1e-3)
    P.add_argument('--batch', type=int, default=1024); P.add_argument('--every', type=float, default=30); P.add_argument('--least', type=int, default=20000)
    P.add_argument('--repeats', type=float, default=10, help='how often a lesson is used on average'); P.add_argument('--keep-files', action='store_true')
    P.add_argument('--steps', type=int, default=10**12); P.add_argument('--soft', type=float, default=.3); P.add_argument('--values', type=float, default=.2); P.add_argument('--high', type=float, default=.8)
    a = P.parse_args()
    torch.manual_seed(int(time.time()))
    net = Net().to(dev)
    big = [p for k, p in net.named_parameters() if k in ('a', 'a0', 'b', 'b0', 'k')]
    small = [p for k, p in net.named_parameters() if k not in ('a', 'a0', 'b', 'b0', 'k')]
    opt = torch.optim.AdamW([{'params': big, 'weight_decay': 1e-2}, {'params': small, 'weight_decay': 1e-3}], lr=a.rate, betas=(.9, .99), fused=True)
    if a.start:
        c = torch.load(a.start, map_location=dev)
        net.load_state_dict(c['net'])
        if 'opt' in c: opt.load_state_dict(c['opt'])
    ring, outs, steps, t0, saved, told, done, log = Ring(a.ring, True), Ring(a.ring * 20, False), 0, time.time(), 0, time.time(), set(), open(f'{a.dir}/train.txt', 'a')
    acc = torch.zeros(5, device=dev)
    while time.time() - t0 < a.minutes * 60 and steps < a.steps and not os.path.exists(f'{a.dir}/STOP'):
        files = [f for f in glob.glob(f'{a.dir}/lessons/*s') if f not in done]      # *.lessons and *.outcomes
        for f in sorted(files, key=os.path.getmtime)[:40]:
            x = np.fromfile(f, dtype=LESSON if f.endswith('.lessons') else OUTCOME)
            if a.keep_files: done.add(f)
            else: os.remove(f)
            if len(x): (ring if f.endswith('.lessons') else outs).add(unpack(x))
        if ring.made < a.least or outs.made < a.least or steps * a.batch > ring.made * a.repeats:
            if not steps and time.time() - told > 30: log.write(f'waiting: {ring.made} lessons, {outs.made} outcomes\n'); log.flush(); told = time.time()
            time.sleep(.2); continue
        for _ in range(20):
            warm = min(1., (steps + 1) / 500)
            for g in opt.param_groups: g['lr'] = a.rate * warm
            l, m, hard = loss_of(net, ring.sample(a.batch), bool(steps & 1), a.soft)
            v, off = outcome_loss(net, outs.sample(a.batch * 16), bool(steps & 2), a.high)
            opt.zero_grad(set_to_none=True)
            (l + a.values * (v + .2 * m)).backward()
            torch.nn.utils.clip_grad_norm_(net.parameters(), 1.)
            opt.step()
            steps += 1
            acc += torch.stack([l.detach(), m.detach(), (hard < 100).float().mean(), off, torch.ones((), device=dev)])
        if time.time() - told > 60:
            v = (acc[:4] / acc[4]).tolist(); acc.zero_()
            log.write(f'{time.strftime("%m-%d %H:%M:%S")} step {steps}, {ring.made} lessons, {outs.made / 1e6:.1f}M outcomes, loss {v[0]:.3f}, in the best 100: {v[2] * 100:.1f}%, minutes off {v[3] * 100:.0f}\n'); log.flush()
            told = time.time()
        if time.time() - saved > a.every:
            net.write(f'{a.dir}/net.bin')
            torch.save({'net': net.state_dict(), 'opt': opt.state_dict()}, f'{a.dir}/net.pt.new'); os.replace(f'{a.dir}/net.pt.new', f'{a.dir}/net.pt')
            saved = time.time()
    net.write(f'{a.dir}/net.bin')
    torch.save({'net': net.state_dict(), 'opt': opt.state_dict()}, f'{a.dir}/net.pt')


if __name__ == '__main__': main()
