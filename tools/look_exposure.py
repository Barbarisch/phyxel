#!/usr/bin/env python3
"""look_exposure.py - meter scenes for the metered-exposure calibration (docs/LookQualityPlan.md P1).

`meter`: for each time of day and each pose, read what the engine's exposure meter sees with the
exposure HELD at the authored value (factor limits pinned to 1), so the reading is the scene's own
brightness and not a feedback of the setting being fitted. One JSON row per (time, pose).

  python tools/look_exposure.py meter --base http://127.0.0.1:8470 --poses poses.json \
      --times 8,12,14,18,22,2 --out readings.json --provenance "hand-placed rig: tools/look_lab.py"

`stills`: one still per pose per candidate setting "name:key:min:max" (or "off"), at one time of day,
with the exposure the engine settled at recorded beside each.

  python tools/look_exposure.py stills --base ... --poses poses.json --time 22 --out DIR \
      --candidate off --candidate fit:0.2:1:2 --provenance "..."

Both restore the quality overrides and the limits they changed.
"""
import argparse
import json
import shutil
import sys
import time
from pathlib import Path

import perf_harness as ph

TONEMAP = '/api/debug/tonemap'


def auto(on):
    ph.call('POST', '/api/quality', {'overrides': {'exposure.auto': bool(on)}})


def settle_exposure(timeout=15.0):
    """Wait until the exposure stops moving; return the route's auto_exposure block and the exposure."""
    last, same, t0 = None, 0, time.time()
    while time.time() - t0 < timeout:
        r = ph.call('POST', TONEMAP, {})
        e = r.get('exposure')
        same = same + 1 if (last is not None and abs(e - last) < 1e-3 * max(1.0, e)) else 0
        last = e
        if same >= 4 and r.get('auto_exposure', {}).get('metered'):
            return r
        time.sleep(0.25)
    return ph.call('POST', TONEMAP, {})


def set_time(h):
    ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': h})
    time.sleep(12.0)   # shadows and the probe field are mid-change for a few seconds after a jump


def place(pose):
    ph.set_pose(pose)
    ph.wait_settled(log=lambda s: None)
    ok, cam = ph.set_pose(pose)
    time.sleep(1.0)
    return ok, cam


def cmd_meter(a):
    poses = json.load(open(a.poses))
    rows = [{'meta': ph.meta(a.provenance), 'mode': 'meter'}]
    auto(True)
    ph.call('POST', TONEMAP, {'autoMin': 1.0, 'autoMax': 1.0})
    try:
        for h in [float(x) for x in a.times.split(',')]:
            set_time(h)
            for name, pose in poses.items():
                ok, cam = place(pose)
                r = settle_exposure()
                ae = r.get('auto_exposure', {})
                row = {'time': h, 'pose': name, 'pose_ok': ok, 'exposure': r.get('exposure'),
                       'authored': r.get('authoredExposure'), 'luminance': ae.get('luminance'),
                       'brightness': ae.get('brightness'), 'metered': ae.get('metered')}
                rows.append(row)
                print(f"{h:5.1f} {name:24s} brightness {row['brightness']:.4f} (exposure {row['exposure']:.2f})",
                      flush=True)
    finally:
        ph.call('POST', TONEMAP, {'autoMin': a.restore_min, 'autoMax': a.restore_max})
        auto(False)
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    json.dump(rows, open(a.out, 'w'), indent=1)


def cmd_stills(a):
    poses = json.load(open(a.poses))
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    rows = [{'meta': ph.meta(a.provenance), 'mode': 'stills', 'time': a.time}]
    set_time(a.time)
    try:
        for cand in a.candidate:
            if cand == 'off':
                cname = 'off'
                auto(False)
            else:
                cname, key, mn, mx = cand.split(':')
                ph.call('POST', TONEMAP, {'autoKey': float(key), 'autoMin': float(mn), 'autoMax': float(mx)})
                auto(True)
            for name, pose in poses.items():
                ok, cam = place(pose)
                r = settle_exposure() if cand != 'off' else ph.call('POST', TONEMAP, {})
                time.sleep(0.5)
                res = ph.call('GET', '/api/screenshot')
                src = res.get('path') or res.get('file') or res.get('filename')
                dst = out / f'{a.tag}_{cname}_{name}.png'
                if src:
                    shutil.copyfile(src, dst)
                rows.append({'candidate': cand, 'pose': name, 'pose_ok': ok, 'exposure': r.get('exposure'),
                             'auto_exposure': r.get('auto_exposure'), 'file': dst.name if src else None})
                print(f"{cname:10s} {name:24s} exposure {r.get('exposure'):.2f}", flush=True)
    finally:
        ph.call('POST', TONEMAP, {'autoKey': a.restore_key, 'autoMin': a.restore_min, 'autoMax': a.restore_max})
        auto(False)
    json.dump(rows, open(out / f'{a.tag}_stills.json', 'w'), indent=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    for name in ('meter', 'stills'):
        p = sub.add_parser(name)
        p.add_argument('--base', default=ph.BASE)
        p.add_argument('--poses', required=True)
        p.add_argument('--out', required=True)
        p.add_argument('--provenance', required=True)
        p.add_argument('--restore-key', dest='restore_key', type=float, default=0.12)
        p.add_argument('--restore-min', dest='restore_min', type=float, default=1.0)
        p.add_argument('--restore-max', dest='restore_max', type=float, default=1.5)
    sub.choices['meter'].add_argument('--times', required=True)
    sub.choices['stills'].add_argument('--time', type=float, required=True)
    sub.choices['stills'].add_argument('--tag', required=True)
    sub.choices['stills'].add_argument('--candidate', action='append', required=True)
    a = ap.parse_args()
    ph.BASE = a.base.rstrip('/')
    (cmd_meter if a.cmd == 'meter' else cmd_stills)(a)
    return 0


if __name__ == '__main__':
    sys.exit(main())
