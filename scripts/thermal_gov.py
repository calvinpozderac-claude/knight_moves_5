#!/usr/bin/env python3
"""Hold a systemd scope's CPU use at a CPU temperature target by changing its CPUQuota live.

Tctl (k10temp temp1) is read every --period seconds. Above target + 1 the quota drops (faster the hotter it is);
below target - 2 it rises by one step, up to --max. It starts at --min (or --start) and ramps up, because a
many-threaded launch at full quota spikes Tctl by several degrees before the smoothed reading catches up. The target and limits can be changed while it runs by
writing JSON to --control, e.g. {"target": 80, "max": 1600}. Every change is logged with the Tccd readings.
The quota only rises while the jobs really use it, and it follows them down when they use much less: otherwise it would stand at the maximum when the next
job starts, and a few threads at full turbo then heat one chiplet to 95 C within two seconds (seen at every start of a new run on 2026-12-27).
The quota is given out in slices of 10 ms (CPUQuotaPeriodSec), so that the jobs do not run in bursts of heat every 100 ms.
A new value of "kick" in the control file drops the quota at once to "kick_to" (default --min) (a job launcher kicks
before a launch).

  python3 scripts/thermal_gov.py --unit nnrpa.scope --target 74 --min 200 --max 1600 --control runs/x/gov.json
"""
import argparse
import glob
import json
import os
import subprocess
import time


def k10():
    for d in glob.glob('/sys/class/hwmon/hwmon*'):
        try:
            if open(d + '/name').read().strip() == 'k10temp':
                return d
        except OSError:
            pass
    raise SystemExit('no k10temp sensor')


def temps(d):
    out = {}
    for i in (1, 3, 4):
        try:
            out[i] = int(open(f'{d}/temp{i}_input').read()) / 1000
        except OSError:
            pass
    return out


def used(unit, last={}):
    """CPU use of the unit since the last call, in percent of one CPU; None the first time"""
    try:
        if 'path' not in last:
            last['path'] = '/sys/fs/cgroup' + subprocess.run(['systemctl', '--user', 'show', unit, '-p', 'ControlGroup', '--value'], capture_output=True, text=True).stdout.strip() + '/cpu.stat'
        now, n = time.time(), int(open(last['path']).readline().split()[1])
    except (OSError, ValueError, IndexError):
        return None
    before, last['t'], last['n'] = (last.get('t'), last.get('n')), now, n
    return None if before[0] is None or now - before[0] < .5 else (n - before[1]) / (now - before[0]) / 1e4


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--unit', required=True)
    ap.add_argument('--target', type=float, default=74)
    ap.add_argument('--min', type=int, default=200, help='lowest quota in percent of one CPU')
    ap.add_argument('--max', type=int, default=1600)
    ap.add_argument('--step', type=int, default=100)
    ap.add_argument('--start', type=int, default=0, help='first quota (default --min: ramp up, so a launch cannot spike)')
    ap.add_argument('--period', type=float, default=15)
    ap.add_argument('--control', default='')
    ap.add_argument('--log', default='')
    a = ap.parse_args()
    d = k10()
    quota = a.start if a.start > 0 else a.min
    def setq(q, T):
        subprocess.run(['systemctl', '--user', 'set-property', '--runtime', a.unit, f'CPUQuota={q}%'], check=False)
        line = f'{time.strftime("%m-%d %H:%M:%S")} Tctl {T.get(1, 0):.1f} Tccd {T.get(3, 0):.1f}/{T.get(4, 0):.1f} target {a.target:.0f} -> CPUQuota {q}%'
        print(line, flush=True)
        if a.log:
            with open(a.log, 'a') as f:
                f.write(line + '\n')
    subprocess.run(['systemctl', '--user', 'set-property', '--runtime', a.unit, 'CPUQuotaPeriodSec=10ms'], check=False)
    setq(quota, temps(d))
    kick, changed, use = None, time.time(), []
    while True:
        time.sleep(min(a.period, 2))       # a few threads at full turbo on one chiplet can add 15 degrees within seconds
        if subprocess.run(['systemctl', '--user', 'is-active', '--quiet', a.unit]).returncode != 0:
            print('unit gone; exiting', flush=True)
            return
        if a.control and os.path.exists(a.control):
            try:
                c = json.load(open(a.control))
                a.target = float(c.get('target', a.target)); a.max = int(c.get('max', a.max)); a.min = int(c.get('min', a.min))
                if kick is None:
                    kick = c.get('kick')
                elif c.get('kick') != kick:
                    kick = c.get('kick')
                    quota = max(a.min, min(a.max, int(c.get('kick_to', a.min))))
                    setq(quota, temps(d))
                    continue
            except (OSError, ValueError):
                pass
        T = temps(d); t = max(T.get(1, 0), T.get(3, 0) - 4, T.get(4, 0) - 4)  # a chiplet can be hotter than the smoothed Tctl
        u = used(a.unit)
        use = (use + [u])[-3:] if u is not None else use
        most = max(use) if len(use) == 3 else quota     # the highest use of the last three looks, about 6 seconds
        q = quota
        waited = time.time() - changed
        if t > a.target + 9: q = quota // 2
        elif t > a.target + 1 and (waited >= a.period or t > a.target + 4): q = quota - a.step * (1 + int((t - a.target - 1) // 2))
        elif most < quota * .7 and quota > most + 300: q = int(most) // 50 * 50 + 250
        elif t < a.target - 2 and waited >= a.period and most > quota * .8: q = quota + a.step
        q = max(a.min, min(a.max, q))
        if q != quota:
            quota, changed = q, time.time()
            setq(quota, T)


if __name__ == '__main__':
    main()
