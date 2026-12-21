#!/usr/bin/env python3
"""Driver for the rule-aware free-sink LNS (build/rulelns, src/rulelns.cpp), user 2026-12-14:
find the longest tours under each of the two necessity rules,
  gt   = every sink has a LONGER wait that breaks the tour,
  ceil = no sink can be lengthened without limit (ceil-valid tours are gt-valid too).
Keeps SLOTS single-threaded jobs running (half per rule), each a timed LNS from a pool tour of its rule with the
pool's best tours as donors. Every tour a job saves is re-verified EXACTLY (tools/rule_check.py, Fractions) before it
enters a pool; new bests go to RUN/NEW_RECORD_<rule>_<T>.txt. A thermal governor reads Tctl every 10 s: no launches
above --t-hot (82), one job paused (SIGSTOP) per 20 s above --t-stop (86), one resumed per 20 s below --t-ok (80).

usage: rule_search.py --run runs/rule1 [--slots 14] [--tl 1800] [--seeds FILE ...]
"""
import argparse, json, os, random, signal, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rule_check import Tour, moves_of, tours_in
from tour_anatomy import anatomy

ap = argparse.ArgumentParser()
ap.add_argument('--run', required=True)
ap.add_argument('--slots', type=int, default=14)
ap.add_argument('--tl', type=int, default=1800)
ap.add_argument('--bin', default='build/rulelns')
ap.add_argument('--seeds', nargs='*', default=[])
ap.add_argument('--t-hot', type=float, default=82)
ap.add_argument('--t-stop', type=float, default=86)
ap.add_argument('--t-ok', type=float, default=80)
ap.add_argument('--gt-share', type=float, default=0.5)
ap.add_argument('--family', default='', help='file of strict tours, one per family: some jobs start from one of them alone')
ap.add_argument('--family-p', type=float, default=0.0, help='share of jobs that start from a --family tour with no donors')
ap.add_argument('--plns-p', type=float, default=0.0, help='share of jobs that run build/rplns --prefix (template dance oracle)')
ap.add_argument('--plns-bin', default='build/rplns')
ap.add_argument('--pin', type=int, default=1, help='pin each job to its own physical core, balancing the two CCDs (2026-12-19: unpinned, the scheduler put every job on the preferred CCD0 and it ran 84-88 C while CCD1 idled at 43 C)')
ap.add_argument('--visit-p', type=float, default=0.35, help='share of lns jobs run as visit trials (penalise the climb\'s visits to dance sitters, then plain LNS)')
ap.add_argument('--min-slots', type=int, default=0, help='keep at least this many jobs running even above --t-hot (below --t-stop)')
a = ap.parse_args()
os.makedirs(f'{a.run}/jobs', exist_ok=True)
LOG = open(f'{a.run}/log.txt', 'a', buffering=1)
def log(msg):
    LOG.write(time.strftime('%m-%d %H:%M:%S ') + msg + '\n')

def tctl():
    try:
        d = json.loads(subprocess.run(['sensors', '-j'], capture_output=True, text=True, timeout=10).stdout)
        for k, v in d.items():
            if k.startswith('k10temp'): return float(v['Tctl']['temp1_input'])
    except Exception: pass
    return 0.0

# 9950X: CCD0 = cores 0-7 (CPUs 0-7, SMT 16-23), CCD1 = cores 8-15 (CPUs 8-15, SMT 24-31)
def ccd_temps():
    try:
        d = json.loads(subprocess.run(['sensors', '-j'], capture_output=True, text=True, timeout=10).stdout)
        for k, v in d.items():
            if k.startswith('k10temp'): return [float(v['Tccd1']['temp3_input']), float(v['Tccd2']['temp4_input'])]
    except Exception: pass
    return [0.0, 0.0]
def pick_core():
    used = {j['core'] for j in jobs.values() if j.get('core') is not None}
    n = [sum(1 for c in used if c // 8 == g) for g in (0, 1)]
    T = ccd_temps()
    for g in sorted((0, 1), key=lambda g: T[g] + 2 * n[g]):  # cooler CCD first (CCD0 boosts higher and runs ~5 C hotter per job)
        for c in range(8 * g, 8 * g + 8):
            if c not in used: return c
    return None

pools = {'gt': {}, 'ceil': {}}   # rule -> {tour string: T}
def fmt(mv): return ', '.join(f'({t}, {q})' for t, q in mv)
def load_pool(rule):
    p = f'{a.run}/pool_{rule}.txt'
    if os.path.exists(p):
        for l in open(p):
            if '(' in l: T, s = l.split(' ', 1); pools[rule][s.strip()] = int(T)
def save_pool(rule):
    top = sorted(pools[rule].items(), key=lambda x: -x[1])[:60]
    pools[rule] = dict(top)
    with open(f'{a.run}/pool_{rule}.txt.tmp', 'w') as f:
        for s, T in top: f.write(f'{T} {s}\n')
    os.replace(f'{a.run}/pool_{rule}.txt.tmp', f'{a.run}/pool_{rule}.txt')
def best(rule):
    P = dict(pools[rule]);
    if rule == 'gt': P.update(pools['ceil'])
    return max(P.values()) if P else 0

checked = {}
def consider(mv, src):
    s = fmt(mv)
    if s in checked: return checked[s]
    tr = Tour(mv)
    if not tr.ok: checked[s] = None; log(f'ILLEGAL from {src}: {tr.msg}'); return None
    gt, ceil, res = tr.check(); checked[s] = (int(tr.T), gt, ceil)
    T = tr.T
    if T.denominator != 1: log(f'non-integer T {T} from {src} (kept as floor)')
    Ti = int(T)
    nfree = sum(1 for r in res.values() if r[2] != 'pinned')
    for rule, ok in (('gt', gt), ('ceil', ceil)):
        if not ok: continue
        old = best(rule)
        if s not in pools[rule]: pools[rule][s] = Ti; save_pool(rule)
        if Ti > old:
            with open(f'{a.run}/NEW_RECORD_{rule}_{Ti}.txt', 'w') as f:
                f.write(f'# rule {rule}, T = {T}, from {src}, verified exactly by tools/rule_check.py; '
                        f'gt {gt} ceil {ceil}; sinks not pinned by a hair: {nfree}\n{s}\n')
            log(f'NEW BEST {rule} {Ti} (was {old}) from {src}; gt {gt} ceil {ceil}; non-hair-pinned sinks {nfree}')
    if not gt: log(f'REJECTED {Ti} from {src}: fails gt' + ('' if ceil else ' and ceil'))
    elif not ceil and src.split('/')[-2].endswith('ceil'): log(f'REJECTED {Ti} from ceil job {src}: fails ceil')
    return checked[s]

def read_tours(path):
    try: return tours_in(open(path).read())
    except Exception: return []

for rule in pools: load_pool(rule)
FAMS = []   # family start tours; FAMR[rule][k] = current best (tour, T) of family k under that rule (persisted)
if a.family:
    for mv in read_tours(a.family):
        tr = Tour(mv)
        if tr.ok: FAMS.append((fmt(mv), int(tr.T)))
    log(f'{len(FAMS)} family start tours from {a.family}')
FAMR = {}
for rule in ('gt', 'ceil'):
    FAMR[rule] = list(FAMS)
    fp = f'{a.run}/families_{rule}.txt'
    if os.path.exists(fp):
        cur = [l.rstrip('\n').split(' ', 1) for l in open(fp) if '(' in l]
        if 0 < len(cur) <= len(FAMS): FAMR[rule] = [(t, int(T)) for T, t in cur] + FAMS[len(cur):]  # families appended to the file keep the old ones' progress
def save_fams(rule):
    with open(f'{a.run}/families_{rule}.txt.tmp', 'w') as f:
        for t, T in FAMR[rule]: f.write(f'{T} {t}\n')
    os.replace(f'{a.run}/families_{rule}.txt.tmp', f'{a.run}/families_{rule}.txt')
for f in a.seeds:
    for mv in read_tours(f): consider(mv, f)
log(f'start: best gt {best("gt")}, best ceil {best("ceil")}, pools {len(pools["gt"])}/{len(pools["ceil"])}')

jobs = {}   # id -> dict(p, rule, dir, t0, mtime, stopped)
nid = len(os.listdir(f'{a.run}/jobs'))
paused = []
VPENS = [40, 80, 150]  # visit-trial penalties per arrival; live via control.json 'vpens'
FAMBOOST = {}  # family index (str) -> minimum pick weight (the best family has weight 1); live via control.json 'fam_boost'
def launch(rule):
    global nid
    try:  # live overrides: RUN/control.json may set plns_p, family_p, gt_share
        c = json.load(open(f'{a.run}/control.json'))
        for k in ('plns_p', 'family_p', 'gt_share', 'visit_p'):
            if k in c and getattr(a, k) != float(c[k]): log(f'control: {k} {getattr(a, k)} -> {c[k]}'); setattr(a, k, float(c[k]))
        if 'fam_boost' in c and FAMBOOST != c['fam_boost']: log(f'control: fam_boost {FAMBOOST} -> {c["fam_boost"]}'); FAMBOOST.clear(); FAMBOOST.update({str(k): float(v) for k, v in c['fam_boost'].items()})
        if 'vpens' in c and VPENS != list(c['vpens']): log(f'control: vpens {VPENS} -> {c["vpens"]}'); VPENS[:] = [int(v) for v in c['vpens']]
    except FileNotFoundError: pass
    except Exception as e: log(f'control.json ignored: {e!r}')
    nid += 1; jid = f'J{nid:04d}_{rule}'; d = f'{a.run}/jobs/{jid}'; os.makedirs(d)
    P = dict(pools[rule])
    if rule == 'gt': P.update(pools['ceil'])
    top = sorted(P.items(), key=lambda x: -x[1])
    kind = 'plns' if random.random() < a.plns_p else 'lns'
    fam = random.random() < (0.5 if kind == 'plns' else a.family_p) and FAMS
    fidx = None
    if fam:  # 2026-12-19: weight families by their current best (uniform picks spent ~27% of family jobs on blind families
        #   < 8,500 that cannot reach the record); exp((T - Tmax)/300): 9,300 -> 0.52, 9,000 -> 0.19, 8,500 -> 0.04
        Ts = [T for _, T in FAMR[rule]]; Tm = max(Ts)
        fidx = random.choices(range(len(FAMS)), weights=[max(2.718 ** ((T - Tm) / 300), FAMBOOST.get(str(k), 0)) for k, T in enumerate(Ts)])[0]
    if fam: start = FAMR[rule][fidx]
    else:  # 2026-12-19: jobs from the best / top-10 near-copies gained +2 in 71 jobs; most go to ranks 10-80 now
        r = random.random()
        start = top[0] if r < 0.15 else random.choice(top[:10]) if r < 0.4 or len(top) <= 10 else random.choice(top[10:80])
    with open(f'{d}/start.txt', 'w') as f: f.write(f'{start[1]}\n{start[0]}\n')
    donors = []
    for k, (s, T) in enumerate([] if (fam or kind == 'plns') else top[:8]):
        if s == start[0]: continue
        with open(f'{d}/donor{k}.txt', 'w') as f: f.write(f'{T}\n{s}\n')
        donors.append(f'{d}/donor{k}.txt')
    t0 = random.choice([15, 30, 45, 60, 100]); free = random.choice([2, 3, 4, 6, 8, 12, 20]); seed = random.randrange(1 << 30)
    # 2026-12-19 18:30: families converged onto the record's dance (8 different openings + the same last 88 moves = exactly
    #   9,497), so the dance must change: lns jobs now aim mostly at the second half of the tour
    foc = random.choice([(1, 190, 0.0), (1, 95, 0.8), (40, 130, 0.8), (60, 190, 0.8), (90, 190, 0.8), (90, 190, 0.8),
                         (120, 190, 0.8), (120, 190, 0.8), (140, 190, 0.8)])
    cmd = [a.bin, '--rule', rule, '--tours', f'{d}/start.txt', *donors, '--start', f'{d}/start.txt',
           '--xover', '0', '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8',
           '--skel', '0.5', '--reroute', '0.05', '--t0', str(t0), '--free', str(free), '--fsp', '1', '--seed', str(seed),
           '--time', str(a.tl), '--focus', str(foc[0]), str(foc[1]), str(foc[2]), '--out', f'{d}/best.txt']
    if kind == 'plns':  # prefix LNS scored by the best tour's / the start's own dance as templates (tools/pfx_polish.py)
        # 2026-12-19 18:30: the second template used to be the pool best (= the record's dance for everyone, which pulled
        #   the families onto it); now it is mostly ANOTHER family's dance (cross-dance, weighted by score), and a share of
        #   jobs use a sliding cut on the start (the prefix search then re-plans the early dance too)
        r = random.random()
        if r < (0.6 if fidx is not None and str(fidx) in FAMBOOST else 0.2) or not FAMS: tpl, tsrc = top[0], 'best'
        else:
            Ts = [T for _, T in FAMR[rule]]; Tm = max(Ts)
            k2 = random.choices(range(len(FAMS)), weights=[0 if k == fidx else 2.718 ** ((T - Tm) / 300) for k, T in enumerate(Ts)])[0]
            tpl, tsrc = FAMR[rule][k2], f'fam{k2}'
        with open(f'{d}/tpl_best.txt', 'w') as f: f.write(f'{tpl[1]}\n{tpl[0]}\n')
        nmv = start[0].count('(')
        cut = random.randrange(60, max(61, nmv - 15)) if random.random() < 0.35 else -1
        free = random.choice([0, 2, 4, 6, 8])
        foc = (f'tpl {tsrc} cut {cut}',)
        cmd = [a.plns_bin, '--rule', rule, '--prefix', '--minalive', '60', '--template', f'{d}/start.txt', str(cut),
               '--template', f'{d}/tpl_best.txt', '-1', '--tours', f'{d}/start.txt', '--xover', '0', '--seed', str(seed),
               '--t0', '40', '--budget', '400000', '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8',
               '--skel', '0.5', '--reroute', '0.05', '--free', str(free), '--time', str(a.tl), '--out', f'{d}/best.txt']
    core = pick_core() if a.pin else None
    vroll = random.random()
    if kind == 'lns': log(f'visit roll {vroll:.2f} vs visit_p {a.visit_p}')
    if kind == 'lns' and vroll < a.visit_p:
        # 2026-12-19 visit trial (the README's lever: the climb spends visits on dance sitters, ~5-8 lost dance sits of
        #   ~70-150 min each; the 9,329 record came from such a trial under strict rules): stage 1 penalises arrivals at
        #   1-5 of the start's prefix-visited dance sitters before the dance, stage 2 = plain LNS from stage 1's best
        try: an = anatomy(start[0]); vs = sorted(an['prefix_visits_on_sitters']); ds = an['dance_start']
        except Exception as e: vs = []; ds = 0; log(f'visit trial skipped: anatomy failed {e!r}')
        if not (vs and ds > 20): log(f'visit trial skipped: prefix-visited sitters {vs}, dance start {ds}')
        if vs and ds > 20:
            vs = random.sample(vs, random.randint(1, len(vs))); V = random.choice(VPENS)
            c1 = [x if x != f'{d}/best.txt' else f'{d}/best.txt' for x in cmd]
            i = c1.index('--time'); c1[i + 1] = str(a.tl // 2)
            i = c1.index('--focus'); c1[i + 1:i + 4] = ['1', str(ds), '0.8']  # windows mostly in the climb
            c1 += ['--vpen', str(V), '--vsq', ','.join(vs) + ',', '--vrange', '1', str(ds - 1)]
            c2 = [a.bin, '--rule', rule, '--tours', f'{d}/best.txt.adj', '--start', f'{d}/best.txt.adj', '--xover', '0', '--budget', '400000',
                  '--dmax', '8', '--pdmax', '4', '--rmax', '8', '--wide', '8', '--skel', '0.5', '--reroute', '0.05', '--t0', str(t0),
                  '--free', str(free), '--fsp', '1', '--seed', str(seed + 1), '--time', str(a.tl // 2), '--focus', '1', '190', '0.0',
                  '--out', f'{d}/best.txt.full.txt']
            q = lambda c: ' '.join(f"'{x}'" for x in c)
            cmd = ['bash', '-c', f'{q(c1)}; [ -f {d}/best.txt.adj ] && {q(c2)}']  # stage 1 writes its penalised best to best.txt.adj
            kind = 'visit'; foc = (f'vpen {V} on {",".join(vs)} before move {ds}',)
    p = subprocess.Popen(cmd, stdout=open(f'{d}/log.txt', 'w'), stderr=subprocess.STDOUT, start_new_session=True,
                         preexec_fn=(lambda: os.sched_setaffinity(0, {core})) if core is not None else None)
    jobs[jid] = dict(p=p, rule=rule, dir=d, t=time.time(), mtime=0, mtime2=0, start=start[1], fam=fidx, kind=kind, core=core)
    log(f'launch {jid} {kind} pid {p.pid} core {core} from {f"family {fidx} " if fam else ""}{start[1]} t0 {t0} free {free} focus {foc}')

def harvest(jid, final=False):
    j = jobs[jid]; f = f'{j["dir"]}/best.txt'
    for g, key in ((f, 'mtime'), (f + '.full.txt', 'mtime2')):
      if os.path.exists(g) and os.path.getmtime(g) > j[key]:
        j[key] = os.path.getmtime(g)
        for mv in read_tours(g):
            r = consider(mv, f); k = j.get('fam')
            if r is None or k is None: continue
            for rule, ok in (('gt', r[1]), ('ceil', r[2])):
                if ok and r[0] > FAMR[rule][k][1]:
                    log(f'FAMILY {k} {rule}: {FAMR[rule][k][1]} -> {r[0]} ({jid})'); FAMR[rule][k] = (fmt(mv), r[0]); save_fams(rule)
    if final:
        for mv in read_tours(f + '.elite')[:8]: consider(mv, f + '.elite')

def status(temp):
    with open(f'{a.run}/status.json.tmp', 'w') as f:
        json.dump(dict(time=time.strftime('%m-%d %H:%M:%S'), best_gt=best('gt'), best_ceil=best('ceil'), tctl=temp,
                       running=len(jobs) - len(paused), paused=len(paused), launched=nid), f)
    os.replace(f'{a.run}/status.json.tmp', f'{a.run}/status.json')

stop = False
def on_term(sig, frm):
    global stop; stop = True
signal.signal(signal.SIGTERM, on_term); signal.signal(signal.SIGINT, on_term)
hot = cool = 0
ctl_m = 0
while not stop:
    temp = tctl()
    try:  # live: RUN/control.json may also set slots, min_slots, t_hot, t_stop, t_ok
        m = os.path.getmtime(f'{a.run}/control.json')
        if m != ctl_m:
            ctl_m = m; c = json.load(open(f'{a.run}/control.json'))
            for k in ('slots', 'min_slots', 't_hot', 't_stop', 't_ok'):
                if k in c and getattr(a, k) != c[k]: log(f'control: {k} {getattr(a, k)} -> {c[k]}'); setattr(a, k, type(getattr(a, k))(c[k]))
    except FileNotFoundError: pass
    except Exception as e: log(f'control.json ignored: {e!r}')
    if os.path.isdir(f'{a.run}/inbox'):  # tours from other runs (e.g. runs/azr1 bests): verified, then into the pools
        for fn in sorted(os.listdir(f'{a.run}/inbox')):
            p = f'{a.run}/inbox/{fn}'
            if not os.path.isfile(p): continue
            for mv in read_tours(p): consider(mv, p)
            os.makedirs(f'{a.run}/inbox/done', exist_ok=True); os.replace(p, f'{a.run}/inbox/done/{fn}')
    for jid in list(jobs):
        harvest(jid)
        if jobs[jid]['p'].poll() is not None:
            harvest(jid, final=True)
            tail = open(f'{jobs[jid]["dir"]}/log.txt').read().strip().split('\n')
            log(f'end {jid}: ' + (tail[-2] if len(tail) > 1 else tail[-1])[:160])
            if jid in paused: paused.remove(jid)
            del jobs[jid]
    if temp > a.t_stop:
        hot += 1
        if hot >= 2:
            live = [k for k in jobs if k not in paused]
            if live:
                T = ccd_temps(); hg = 0 if T[0] >= T[1] else 1
                onhot = [k for k in live if jobs[k].get('core') is not None and jobs[k]['core'] // 8 == hg] or live
                k = max(onhot, key=lambda k: jobs[k]['t']); os.killpg(jobs[k]['p'].pid, signal.SIGSTOP); paused.append(k)
                log(f'Tctl {temp:.1f} > {a.t_stop}: paused {k} ({len(paused)} paused)')
            hot = 0
    else: hot = 0
    cool = cool + 1 if temp < a.t_ok else 0
    if paused and cool >= 2:
        k = paused.pop(); os.killpg(jobs[k]['p'].pid, signal.SIGCONT); log(f'Tctl {temp:.1f}: resumed {k}'); cool = 0
    if not paused and len(jobs) < a.slots and (temp < a.t_hot or (len(jobs) < a.min_slots and temp < a.t_stop)):
        ng = sum(1 for j in jobs.values() if j['rule'] == 'gt')
        launch('gt' if ng < (len(jobs) + 1) * a.gt_share else 'ceil')  # keep the running mix at gt_share
        time.sleep(10); status(temp); continue
    status(temp)
    time.sleep(10)
log('stopping: terminating jobs')
for jid, j in jobs.items():
    try: os.killpg(j['p'].pid, signal.SIGCONT); os.killpg(j['p'].pid, signal.SIGTERM)
    except Exception: pass
for jid in list(jobs):
    try: jobs[jid]['p'].wait(timeout=30)
    except Exception: pass
    harvest(jid, final=True)
log('stopped')
