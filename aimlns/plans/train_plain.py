"""Trains the network of the walks without prices (src/walknet2.h) on the graphics card, from the lessons of lab/widewalks.cpp.

    python plans/train_plain.py LESSONS.. --net OLD --out NEW [--epochs 8] [--batch 1024] [--rate 2e-3] [--size 128,32]

A lesson: a good position and up to 24 rivals after equally many waits. The network should put the good one first. The boards of the test are not in the training: positions of one walk are so much
alike that a test with some of them says nothing (that mistake made a useless network look perfect on 2026-12-30)."""
import argparse, math, struct, time
import numpy as np, torch, torch.nn.functional as F
FREE, W, R = 16512, 25, 44
item = np.dtype([('row', np.uint16, R), ('known', np.float32), ('weight', np.float32)])
rec = np.dtype([('board', np.int32), ('n', np.int32), ('item', item, W)])


def read(fn):
    f = open(fn, 'rb'); magic, n, scale = struct.unpack('<2if', f.read(12)); assert magic in (0x574E4732, 0x574E4733)
    D1, D2 = struct.unpack('<2i', f.read(8)) if magic == 0x574E4733 else (64, 16)
    ids = np.fromfile(f, np.uint16, n).astype(int); rest = f.read(); a = np.zeros((FREE, D1), np.float32); v = np.frombuffer(rest, np.int16, n * D1).reshape(n, D1) * scale
    a[ids[ids < FREE]] = v[ids < FREE]; b = np.frombuffer(rest, np.float32, D1 + D1 * D2 + 2 * D2 + 1, n * D1 * 2)
    b1, w2, b2, w3, b3 = np.split(b, np.cumsum([D1, D1 * D2, D2, D2])); return a, b1.copy(), w2.reshape(D2, D1).copy(), b2.copy(), w3.copy(), b3.copy()


def write(fn, a, b1, w2, b2, w3, b3):
    ids = np.nonzero(np.abs(a).max(1) > 0)[0]; scale = max(1e-9, float(np.abs(a).max())) / 32000; D1, D2 = len(b1), len(b2)
    with open(fn, 'wb') as f:
        f.write(struct.pack('<2if', 0x574E4732 if (D1, D2) == (64, 16) else 0x574E4733, len(ids), scale))
        if (D1, D2) != (64, 16): f.write(struct.pack('<2i', D1, D2))
        f.write(ids.astype(np.uint16).tobytes()), f.write(np.rint(a[ids] / scale).astype(np.int16).tobytes())
        for x in (b1, w2, b2, w3, b3): f.write(np.ascontiguousarray(x, np.float32).tobytes())


p = argparse.ArgumentParser(); p.add_argument('files', nargs='+'); p.add_argument('--net', required=True); p.add_argument('--out', required=True); p.add_argument('--epochs', type=float, default=8)
p.add_argument('--batch', type=int, default=1024); p.add_argument('--rate', type=float, default=2e-3); p.add_argument('--size', default=''); p.add_argument('--soft', type=float, default=.1); p.add_argument('--enough', type=float, default=5); p.add_argument('--most', type=float, default=4e6)
a = p.parse_args(); t0 = time.time(); dev = 'cuda'
x = [np.fromfile(f, rec) for f in a.files]
board = np.concatenate([y['board'].astype(np.int64) + 10**7 * i for i, y in enumerate(x)]); x = np.concatenate(x)
test = np.random.default_rng(1).permutation(int(board.max()) + 1)[board] % 25 == 0 if board.max() < 5e7 else (board * 2654435761 % 2**32) % 25 == 0
if len(x) > a.most: keep = np.random.default_rng(2).random(len(x)) < a.most / len(x); x, board, test = x[keep], board[keep], test[keep]
row, known, weight = torch.from_numpy(x['item']['row'].copy()), torch.from_numpy(x['item']['known'].copy()).to(dev), torch.from_numpy(x['item']['weight'].copy()).to(dev)
tr, te = torch.from_numpy(np.nonzero(~test)[0]).to(dev), torch.from_numpy(np.nonzero(test)[0]).to(dev); te = te[torch.randperm(len(te), device=dev)[:20000]]
print(f'{len(x)} lessons from {len(np.unique(board))} walks, {len(te)} of other walks for the test, {time.time() - t0:.0f} s', flush=True); del x
parts = read(a.net)
if a.size:
    D1, D2 = map(int, a.size.split(',')); g = np.random.default_rng(5); n = lambda s, *d: (s * g.standard_normal(d)).astype(np.float32)
    parts = n(.02, FREE, D1), np.full(D1, .1, np.float32), n(1.5 / D1 ** .5, D2, D1), np.full(D2, .1, np.float32), n(1.2 / D2 ** .5, D2), np.zeros(1, np.float32)
table = torch.nn.Parameter(torch.cat([torch.tensor(parts[0]), torch.zeros(1, parts[0].shape[1])]).to(dev)); b1, w2, b2, w3, b3 = (torch.nn.Parameter(torch.tensor(y).to(dev)) for y in parts[1:])
pin = row.pin_memory()
def score(i):
    r = pin[i.cpu()].to(dev, non_blocking=True).long(); B = len(r); r = torch.where(r == 65535, FREE, r).reshape(B * W, R)
    h = F.relu(F.embedding_bag(r, table, mode='sum') + b1); h = F.relu(h @ w2.T + b2); return -(known[i] + (h @ w3 + b3).reshape(B, W)) + torch.where(weight[i] > 0, 0., 1e3) * (torch.arange(W, device=dev) > 0)
@torch.no_grad()
def check():
    k = torch.cat([1 + ((s := score(i))[:, 1:] < s[:, :1]).mul(weight[i][:, 1:]).sum(1) for i in te.split(4096)]); return math.exp(k.log().mean().item()), 100 * (k <= 25).float().mean().item(), 100 * (k <= 100).float().mean().item()
print('before: rank %.2f; %.1f%% among the first 25, %.1f%% among the first 100' % check(), flush=True)
P = [table, b1, w2, b2, w3, b3]; opt = torch.optim.AdamW(P, lr=a.rate, weight_decay=.01, betas=(.9, .99), fused=True); steps = int(a.epochs * len(tr) / a.batch); done, t1 = 0, time.time()
while done < steps:
    for i in tr[torch.randperm(len(tr), device=dev)].split(a.batch):
        for g in opt.param_groups: g['lr'] = a.rate * min(1, (done + 1) / 200) * (.02 + .98 * .5 * (1 + math.cos(math.pi * done / steps)))
        s = score(i); loss = torch.log1p((weight[i][:, 1:] * torch.sigmoid((s[:, :1] - s[:, 1:]) / a.soft)).sum(1) / a.enough).mean()
        opt.zero_grad(set_to_none=True); loss.backward(); table.grad[-1] = 0; opt.step(); done += 1
        if done % max(1, steps // 8) == 0: print(f'step {done} of {steps}: loss {loss.item():.4f}; other walks: rank %.2f; %.1f%% among the first 25, %.1f%% among the first 100; {time.time() - t1:.0f} s' % check(), flush=True)
        if done >= steps: break
write(a.out, table.detach()[:-1].cpu().numpy(), *(y.detach().cpu().numpy() for y in (b1, w2, b2, w3, b3)))
