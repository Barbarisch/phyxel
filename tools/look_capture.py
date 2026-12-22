#!/usr/bin/env python3
"""look_capture.py - stills at fixed poses for the look-quality work (docs/LookQualityPlan.md).

One still per pose, taken under perf_harness.py's rules: the world must be SETTLED and the camera
pose is read back and must match before the frame is kept. Timings are perf_harness.py's job
(`sample`); this writes the images and a JSON row per pose (requested pose, camera read back, the
time of day in effect, the engine's screenshot response, git hash, build config, provenance).

  python tools/look_capture.py --base http://127.0.0.1:8470 --poses poses.json --tag baseline \
      --out docs/evidence/look/p0/looklab --provenance "hand-placed rig: tools/look_lab.py" [--time-of-day 12]

poses.json: {"name": [x, y, z, yaw, pitch], ...}   (the perf_harness.py format)

--time-of-day H enables and PAUSES the day/night cycle at hour H first, so two runs see the same
sun. Without it the cycle is left alone and whatever it reports is recorded.
"""
import argparse
import json
import sys
import time
from pathlib import Path

import perf_harness as ph


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--base', default=ph.BASE)
    ap.add_argument('--poses', required=True)
    ap.add_argument('--tag', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--provenance', required=True)
    ap.add_argument('--time-of-day', dest='tod', type=float)
    ap.add_argument('--hold-s', dest='hold_s', type=float, default=1.0,
                    help='seconds to hold the settled pose before the screenshot')
    args = ap.parse_args()
    ph.BASE = args.base.rstrip('/')

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    poses = json.load(open(args.poses))
    if args.tod is not None:
        ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': args.tod})
        # A jump in the time of day leaves shadows and the probe field mid-change for a few seconds;
        # a still taken at once is of that change (measured 2026-12-22: 46% of pixels off by > 3 steps).
        time.sleep(12.0)
    try:
        daynight = ph.call('GET', '/api/daynight')
    except Exception as e:  # the route name differs between hosts; record the failure, do not guess
        daynight = {'error': str(e)}
    rows = [{'meta': ph.meta(args.provenance), 'tag': args.tag, 'daynight': daynight}]
    bad = 0
    for name, pose in poses.items():
        ok, cam = ph.set_pose(pose)
        waited = ph.wait_settled(log=lambda s: print(s, flush=True))
        ok2, cam = ph.set_pose(pose)   # streaming can move a camera that follows terrain; re-assert
        time.sleep(args.hold_s)
        res = ph.call('GET', '/api/screenshot')
        src = res.get('path') or res.get('file') or res.get('filename')
        dst = out / f'{args.tag}_{name}.png'
        kept = bool(ok and ok2 and src and Path(src).exists())
        if kept:
            dst.write_bytes(Path(src).read_bytes())
        else:
            bad += 1
        rows.append({'pose': name, 'requested': pose, 'pose_ok': bool(ok and ok2), 'camera': cam,
                     'settle_wait_s': waited, 'image': dst.name if kept else None, 'screenshot': res})
        print(f"  {name:<22} {'-> ' + str(dst) if kept else '!! REFUSED ' + json.dumps(rows[-1])[:300]}", flush=True)
    (out / f'{args.tag}_stills.json').write_text(json.dumps(rows, indent=2), encoding='utf-8')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
