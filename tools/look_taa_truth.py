#!/usr/bin/env python3
"""How much of the temporal resolve's "sharpness loss" is real blur (LookQualityPlan P2a gate).

look_taa.py measures the mean gradient of a still, and the resolve lowers it by 15-30%. Part of that
is aliasing being removed, which is the point of the pass. This tool builds the image an ideal
resolve would converge to and measures against that instead.

Ground truth: the engine is held on each sample of the jitter cycle in turn (`taaPinSample`) with
the resample step off (`taaPointSample`), so each still is one raw frame drawn a fraction of a pixel
off centre. Their mean is the supersampled image (one sample per jitter position, box pixel filter).

Per pose it reports, for off / on (reference) / on (point-sample) / on (sharp: Catmull-Rom current) / truth:
  grad      mean gradient magnitude of the still (luma, viewport crop)
  rmse      RMS difference from the truth, 8-bit steps
and, as controls, off captured twice and pinned sample 1 captured twice (both should differ by ~0).

Limits: stills are 8-bit and tone-mapped, so the truth is a mean of tone-mapped frames, not a
tone-map of the mean. Effect time is frozen and the time of day paused for the whole pose.

  python tools/look_taa_truth.py --base http://127.0.0.1:8470 --poses poses.json --time-of-day 14 \
      --out docs/evidence/look/p2/truth --provenance "..."
"""
import argparse
import json
import time
from pathlib import Path

import numpy as np
from PIL import Image

import perf_harness as ph

CROP = (245, 45, 1195, 670)     # the editor's 3D viewport at 1600x900
OFF = {'clear_overrides': True}
ON = {'clear_overrides': True, 'overrides': {'taa.enabled': True}}


def shot():
    res = ph.call('GET', '/api/screenshot')
    return np.asarray(Image.open(res['path']).convert('RGB').crop(CROP)).astype(np.float32)


def luma(a):
    return a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114


def grad(a):
    l = luma(a)
    return float((np.abs(np.diff(l, axis=1)).mean() + np.abs(np.diff(l, axis=0)).mean()) / 2)


def rmse(a, b):
    return float(np.sqrt(((luma(a) - luma(b)) ** 2).mean()))


def mode(quality, point, pin, settle_s, debug=0):
    ph.call('POST', '/api/quality', quality)
    ph.call('POST', '/api/debug/tonemap', {'taaPointSample': point, 'taaPinSample': pin, 'taaDebug': debug, 'taaReset': True})
    time.sleep(settle_s)
    return ph.call('POST', '/api/debug/tonemap', {}).get('taa', {})


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--base', default=ph.BASE)
    ap.add_argument('--poses', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--provenance', required=True)
    ap.add_argument('--time-of-day', dest='tod', type=float)
    ap.add_argument('--only')
    ap.add_argument('--samples', type=int, default=8, help='jitter cycle length (taa.jitter_count)')
    ap.add_argument('--settle-s', dest='settle_s', type=float, default=1.5)
    a = ap.parse_args()
    ph.BASE = a.base.rstrip('/')
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    poses = json.loads(Path(a.poses).read_text())
    if a.only:
        poses = {k: v for k, v in poses.items() if k in a.only.split(',')}
    if a.tod is not None:
        ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': a.tod})
    result = {'provenance': a.provenance, 'crop': CROP, 'samples': a.samples, 'poses': {}}
    try:
        for name, pose in poses.items():
            ph.set_pose(pose)
            ph.call('POST', '/api/debug/effect_time', {'frozen': True})
            time.sleep(1.0)
            mode(OFF, False, 0, a.settle_s)
            off, off2 = shot(), (time.sleep(0.5), shot())[1]
            mode(ON, False, 0, a.settle_s + 1.5, debug=2)      # debug bit 2 -> shader flag 8: bilinear current
            on_ref = shot()
            mode(ON, True, 0, a.settle_s + 1.5)
            on_point = shot()
            mode(ON, False, 0, a.settle_s + 1.5)               # the shipped resolve: Catmull-Rom current
            on_sharp = shot()
            raws, jitters = [], []
            for k in range(1, a.samples + 1):
                st = mode(ON, True, k, a.settle_s)
                jitters.append(st.get('jitter_clip'))
                raws.append(shot())
            mode(ON, True, 1, a.settle_s)
            pin1_again = shot()
            truth = np.mean(raws, axis=0)
            mode(OFF, False, 0, 0.3)
            ph.call('POST', '/api/debug/effect_time', {'frozen': False})
            r = {
                'grad': {'off': grad(off), 'on_reference': grad(on_ref), 'on_point': grad(on_point), 'on_sharp': grad(on_sharp), 'truth': grad(truth)},
                'rmse_vs_truth': {'off': rmse(off, truth), 'on_reference': rmse(on_ref, truth), 'on_point': rmse(on_point, truth), 'on_sharp': rmse(on_sharp, truth)},
                'controls': {'off_vs_off': rmse(off, off2), 'pin1_vs_pin1': rmse(raws[0], pin1_again),
                             'pin1_vs_pin2': rmse(raws[0], raws[1]), 'distinct_jitters': len({tuple(j) for j in jitters if j})},
            }
            r = json.loads(json.dumps(r, default=float))
            result['poses'][name] = r
            for tag, img in (('off', off), ('on_reference', on_ref), ('on_point', on_point), ('on_sharp', on_sharp), ('truth', truth)):
                Image.fromarray(np.clip(img + 0.5, 0, 255).astype(np.uint8)).save(out / f'truth_{name}_{tag}.png')
            g, e, c = r['grad'], r['rmse_vs_truth'], r['controls']
            print(f"{name:18s} grad off {g['off']:.3f} truth {g['truth']:.3f} ref {g['on_reference']:.3f} point {g['on_point']:.3f} sharp {g['on_sharp']:.3f}"
                  f" | rmse off {e['off']:.2f} ref {e['on_reference']:.2f} point {e['on_point']:.2f} sharp {e['on_sharp']:.2f}"
                  f" | ctl off {c['off_vs_off']:.2f} pin {c['pin1_vs_pin1']:.2f} pin1v2 {c['pin1_vs_pin2']:.2f} jit {c['distinct_jitters']}")
    finally:
        ph.call('POST', '/api/quality', OFF)
        ph.call('POST', '/api/debug/tonemap', {'taaPointSample': False, 'taaPinSample': 0, 'taaDebug': 0})
        ph.call('POST', '/api/debug/effect_time', {'frozen': False})
    (out / 'truth.json').write_text(json.dumps(result, indent=1))


if __name__ == '__main__':
    main()
