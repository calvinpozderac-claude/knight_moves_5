#!/usr/bin/env python3
"""Compares designs of the network on stored lessons and outcomes: arch.py DATA_DIR SECONDS DESIGN..   (a design is a comma list such as d256,edges,near,square)"""
import glob, math, os, sys, time
import numpy as np, torch, torch.nn.functional as F
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from train import LESSON, OUTCOME, FAR, NEAR, HEIGHTS, ROLES, SETS, OUT, unpack, loss_of, outcome_loss
dev = torch.device('cuda')
XY = [(i % 8, i // 8) for i in range(64)]
EDGES = [(i, j) for i in range(64) for j in range(64) if i < j and abs(XY[i][0] - XY[j][0]) + abs(XY[i][1] - XY[j][1]) == 1]
JUMPS = [(a, b) for a in range(-2, 3) for b in range(-2, 3) if sorted((abs(a), abs(b))) in ([1, 2], [0, 1], [0, 2])]


class Net(torch.nn.Module):
    def __init__(self, opts):
        super().__init__()
        P = torch.nn.Parameter
        self.D = D = next((int(o[1:]) for o in opts if o[0] == 'd'), 128)
        self.H = H = next((int(o[1:]) for o in opts if o[0] == 'h'), 32)
        self.o = opts; s = .02
        self.a = P(s * torch.randn(64, HEIGHTS * 4, D)); self.a0 = P(s * torch.randn(HEIGHTS * 4, D))
        self.b = P(torch.zeros(32, ROLES * ROLES, D)); self.b0 = P(s * torch.randn(ROLES * ROLES, D))
        self.k = P(s * torch.randn(64, D)); self.bias = P(torch.zeros(D) + .1)
        if 'edges' in opts:
            self.e = P(torch.zeros(len(EDGES), ROLES * ROLES, D)); self.e0 = P(s * torch.randn(ROLES * ROLES, D))
            self.register_buffer('ea', torch.tensor([a for a, _ in EDGES])); self.register_buffer('eb', torch.tensor([b for _, b in EDGES]))
        if 'near' in opts:
            self.n = P(s * torch.randn(len(JUMPS), ROLES + 1, D))
            t = torch.full((64, len(JUMPS)), 64)
            for i, (x, y) in enumerate(XY):
                for k, (a, b) in enumerate(JUMPS):
                    if 0 <= x + a < 8 and 0 <= y + b < 8: t[i, k] = (y + b) * 8 + x + a
            self.register_buffer('nb', t)
        X = D * (2 if 'square' in opts else 1)
        self.w1 = P(torch.randn(1, X, H) / math.sqrt(X) + torch.zeros(SETS, 1, 1)); self.c1 = P(torch.zeros(SETS, H) + .1)
        self.w2 = P(torch.randn(1, H, 32) / math.sqrt(H) + torch.zeros(SETS, 1, 1)); self.c2 = P(torch.zeros(SETS, 32) + .1)
        self.w3 = P(torch.randn(1, 32) * .3 / math.sqrt(32) + torch.zeros(SETS, 1)); self.c3 = P(torch.zeros(SETS))
        i = torch.arange(64); self.register_buffer('mirror', (i % 8) * 8 + i // 8)

    def forward(self, h, v, q, n, reflect=False):
        shape = h.shape[:-1]; D = self.D
        if reflect: h, v, q = h[..., self.mirror], v[..., self.mirror], self.mirror[q]
        h, v, q = h.reshape(-1, 64), v.reshape(-1, 64), q.flatten()
        fine = (h.clamp(-FAR, FAR) + FAR) * 4 + v
        rough = (h.clamp(-NEAR, NEAR) + NEAR) * 4 + v
        o = lambda n, k: torch.arange(n, device=h.device) * k
        x = F.embedding_bag(fine + o(64, HEIGHTS * 4), (self.a + self.a0).view(-1, D), mode='sum') + self.k[q] + self.bias
        x = x + F.embedding_bag(rough[:, :32] * ROLES + rough[:, 32:].flip(-1) + o(32, ROLES * ROLES), (self.b + self.b0).view(-1, D), mode='sum')
        if 'edges' in self.o: x = x + F.embedding_bag(rough[:, self.ea] * ROLES + rough[:, self.eb] + o(len(EDGES), ROLES * ROLES), (self.e + self.e0).view(-1, D), mode='sum')
        if 'near' in self.o:
            r = torch.cat([rough, torch.full_like(rough[:, :1], ROLES)], 1).gather(1, self.nb[q])
            x = x + F.embedding_bag(r + o(len(JUMPS), ROLES + 1), self.n.view(-1, D), mode='sum')
        x = F.relu(x)
        if 'square' in self.o: x = torch.cat([x, x.clamp(max=4) ** 2 * .5], 1)
        s = (n.flatten() // 8).clamp(max=SETS - 1).long()
        x = F.relu(torch.bmm(x[:, None], self.w1[s])[:, 0] + self.c1[s])
        x = F.relu(torch.bmm(x[:, None], self.w2[s])[:, 0] + self.c2[s])
        return OUT * ((x * self.w3[s]).sum(-1) + self.c3[s]).view(shape)


def main():
    d, secs, designs = sys.argv[1], float(sys.argv[2]), sys.argv[3:]
    def read(kind, dt):
        f = sorted(glob.glob(f'{d}/*.{kind}'), key=os.path.getmtime)
        cut = max(1, int(len(f) * .85))
        return [[t.to(dev) for t in unpack(np.concatenate([np.fromfile(x, dtype=dt) for x in part]))] for part in (f[:cut], f[cut:])]
    L, Lt = read('lessons', LESSON); O, Ot = read('outcomes', OUTCOME)
    print(len(L[0]), 'lessons and', len(O[0]), 'outcomes to learn from;', len(Lt[0]), 'and', len(Ot[0]), 'to test', flush=True)
    for design in designs:
        torch.manual_seed(1); opts = design.split(',')
        net = Net(opts).to(dev)
        big = [p for p in net.parameters() if p.numel() > 100000 or p.dim() == 3 and p.shape[0] == 16]; ids = {id(p) for p in big}
        opt = torch.optim.AdamW([{'params': big, 'weight_decay': 1e-2}, {'params': [p for p in net.parameters() if id(p) not in ids], 'weight_decay': 1e-3}], lr=1e-3, betas=(.9, .99), fused=True)
        t, step = time.time(), 0
        def test():
            with torch.no_grad():
                l = torch.stack([torch.stack(loss_of(net, [x[i:i + 2048] for x in Lt], False, .3)[:1]) for i in range(0, len(Lt[0]) - 2047, 2048)]).mean(0)
                o = torch.stack([outcome_loss(net, [x[i:i + 65536] for x in Ot], False, .8)[1] for i in range(0, len(Ot[0]) - 65535, 65536)]).mean()
            return f'lessons {l[0]:.3f}, minutes off {o * 100:.0f}'
        marks = [secs * k / 4 for k in (1, 2, 3, 4)]
        out = []
        while marks:
            for g in opt.param_groups: g['lr'] = 1e-3 * min(1, (step + 1) / 500) * (1 if time.time() - t < secs * .7 else .3)
            i, j = torch.randint(0, len(L[0]), (1024,), device=dev), torch.randint(0, len(O[0]), (16384,), device=dev)
            l, m, _ = loss_of(net, [x[i] for x in L], bool(step & 1), .3)
            v, _ = outcome_loss(net, [x[j] for x in O], bool(step & 2), .8)
            opt.zero_grad(set_to_none=True); (l + .2 * (v + .2 * m)).backward(); torch.nn.utils.clip_grad_norm_(net.parameters(), 1.); opt.step(); step += 1
            if time.time() - t > marks[0]: marks.pop(0); out.append(f'[{step}: {test()}]')
        print(f'{design:24}', ' '.join(out), flush=True)
main()
