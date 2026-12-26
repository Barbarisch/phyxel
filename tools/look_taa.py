#!/usr/bin/env python3
"""look_taa.py - measurements for the temporal resolve (docs/LookQualityPlan.md P2).

Three numbers per pose, each taken with the resolve OFF, ON, OFF again and ON again (the repeats are
the controls: off-vs-off and on-vs-on say how much of a difference is the scene and the capture).

  crawl    Edge crawl under a slow move. The camera steps sideways in fractions of a pixel's worth
           of travel and one still is taken per step after it settles. Without anti-aliasing an edge
           pixel flips between two values as the edge crosses it; with it, the value slides. Reported:
           the share of viewport pixels that change by more than HARD steps (of 255) between
           consecutive stills, averaged over the steps, and the share of all changed pixels that
           changed hard.
  flicker  A still camera with the scene's own motion running (wind, fauna). Share of pixels that
           change by more than SOFT steps between stills taken a moment apart.
  sharp    Mean gradient magnitude of the still (luma, viewport crop). The gate says the resolve must
           not soften a still image: read it on a pose that is texture, not silhouette.

  python tools/look_taa.py --base http://127.0.0.1:8470 --poses poses.json --out DIR \
      --provenance "hand-placed rig: tools/look_lab.py" [--time-of-day 14] [--only posts_oblique,grass_low]

poses.json: {"name": [x, y, z, yaw, pitch], ...}.  Effect time is frozen for crawl and sharp and
running for flicker.
"""
import argparse
import json
import math
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image

import perf_harness as ph

CROP = (245, 45, 1195, 670)     # the editor's 3D viewport at 1600x900
HARD, SOFT = 24, 8
OFF = {'clear_overrides': True}
ON = {'clear_overrides': True, 'overrides': {'taa.enabled': True}}


def shot(crop=CROP):
    res = ph.call('GET', '/api/screenshot')
    im = Image.open(res['path']).convert('RGB')
    return np.asarray(im.crop(crop) if crop else im).astype(np.int16), res['path']


def luma(a):
    return a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114


def settle(seconds):
    time.sleep(seconds)


def crawl(pose, steps, step_m, settle_s):
    x, y, z, yaw, pitch = pose
    # Step at right angles to the view direction, in the ground plane. Free-cam yaw 0 looks along +X.
    rx, rz = -math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    frames = []
    for i in range(steps):
        ph.set_pose([x + rx * step_m * i, y, z + rz * step_m * i, yaw, pitch])
        settle(settle_s)
        frames.append(shot()[0])
    hard, anyc = [], []
    for a, b in zip(frames, frames[1:]):
        d = np.abs(b - a).max(2)
        hard.append(float((d > HARD).mean()))
        anyc.append(float((d > 2).mean()))
    return {'hard_change_pct': round(100 * float(np.mean(hard)), 4),
            'any_change_pct': round(100 * float(np.mean(anyc)), 4),
            'hard_share_of_changed': round(float(np.sum(hard) / max(np.sum(anyc), 1e-9)), 4)}


def flicker(pose, n, gap_s):
    ph.set_pose(pose)
    settle(2.0)
    frames = []
    for _ in range(n):
        frames.append(shot()[0])
        time.sleep(gap_s)
    soft = [float((np.abs(b - a).max(2) > SOFT).mean()) for a, b in zip(frames, frames[1:])]
    return {'soft_change_pct': round(100 * float(np.mean(soft)), 4)}


def sharp(pose, settle_s, save=None):
    ph.set_pose(pose)
    settle(settle_s)
    a, path = shot()
    if save:
        Image.open(path).save(save)
    l = luma(a.astype(np.float32))
    gx, gy = np.abs(np.diff(l, axis=1)), np.abs(np.diff(l, axis=0))
    return {'mean_gradient': round(float((gx.mean() + gy.mean()) / 2), 4)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--base', default=ph.BASE)
    ap.add_argument('--poses', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--provenance', required=True)
    ap.add_argument('--time-of-day', dest='tod', type=float)
    ap.add_argument('--only')
    ap.add_argument('--point-sample', dest='point', action='store_true',
                    help='debug variant: current colour taken at the pixel texel, no unjitter resample')
    ap.add_argument('--taa-debug', dest='taa_debug', type=int, default=0,
                    help='resolve debug bits for the whole run (2 = bilinear current, the reference; see taa.frag)')
    ap.add_argument('--tag', default='', help='suffix for the output file names')
    ap.add_argument('--steps', type=int, default=12)
    ap.add_argument('--step-m', dest='step_m', type=float, default=0.004)
    ap.add_argument('--settle-s', dest='settle_s', type=float, default=1.2)
    a = ap.parse_args()
    ph.BASE = a.base.rstrip('/')
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    poses = json.load(open(a.poses))
    if a.only:
        poses = {k: poses[k] for k in a.only.split(',')}
    if a.tod is not None:
        ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': a.tod})
        time.sleep(12.0)
    ph.call('POST', '/api/debug/tonemap', {'taaPointSample': bool(a.point), 'taaDebug': a.taa_debug})
    rows = {'meta': ph.meta(a.provenance), 'point_sample': bool(a.point), 'params': {'steps': a.steps, 'step_m': a.step_m, 'settle_s': a.settle_s,
                                                       'hard': HARD, 'soft': SOFT, 'crop': CROP}, 'poses': {}}
    try:
        for name, pose in poses.items():
            ph.set_pose(pose)
            ph.wait_settled(log=lambda s: None)
            row = {}
            for tag, body in (('off', OFF), ('on', ON), ('off2', OFF), ('on2', ON)):
                ph.call('POST', '/api/quality', body)
                state = ph.call('POST', '/api/debug/tonemap', {}).get('taa')
                ph.call('POST', '/api/debug/effect_time', {'frozen': True})
                time.sleep(1.0)
                r = {'taa_state': state}
                r.update(sharp(pose, a.settle_s, save=str(out / f"taa{'_point' if a.point else ''}{a.tag}_{name}_{tag}.png")))
                r['taa_state_after'] = ph.call('POST', '/api/debug/tonemap', {}).get('taa')
                r.update(crawl(pose, a.steps, a.step_m, a.settle_s))
                ph.call('POST', '/api/debug/effect_time', {'frozen': False})
                r.update(flicker(pose, 8, 0.25))
                row[tag] = r
                print(f"{name:20s} {tag:4s} sharp {r['mean_gradient']:7.3f}  crawl hard {r['hard_change_pct']:7.4f}%"
                      f" (of changed {r['hard_share_of_changed']:.3f})  flicker {r['soft_change_pct']:7.4f}%", flush=True)
            rows['poses'][name] = row
    finally:
        ph.call('POST', '/api/quality', OFF)
        ph.call('POST', '/api/debug/effect_time', {'frozen': False})
    ph.call('POST', '/api/debug/tonemap', {'taaPointSample': False})
    json.dump(rows, open(out / (('taa_measure_point' if a.point else 'taa_measure') + a.tag + '.json'), 'w'), indent=1)
    return 0


if __name__ == '__main__':
    sys.exit(main())
