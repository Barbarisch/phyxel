#!/usr/bin/env python3
"""look_ab.py - measure WHERE a setting changes the frame, against a control (docs/LookQualityPlan.md).

For each pose: settle, then take frames in the order  off, on, off, on  by posting two request
bodies to one route. The scene animates (grass in wind, wildlife, water), so a difference between
"off" and "on" means nothing until it is compared with the difference between the two "off" frames
taken the same way. Reported per pose, for the effect (on - off) and for the control (off2 - off):

  changed_pct    share of viewport pixels whose largest channel moved by more than --step
  mean, max      of that per-pixel difference, in 8-bit display steps
  blobs          connected regions of changed pixels, and how many are SMALL (area <= --small-px):
                 a small bright region that the control does not have is a "spot"
  top3_share     share of the summed difference that sits in the three 1/192 cells holding the most
  flicker_pct    share of pixels that differ between the two ON frames (bloom that shimmers)

Each pose also gets <tag>_<pose>_ab.png: off | on | difference x --gain, for the eye.

Screenshots pass through exposure and the tone map. That is deliberate here: the question is what
a viewer sees. To read linear values instead, pass --linear (posts {"curve":0} first, restores after).

  python tools/look_ab.py --base http://127.0.0.1:8470 --poses poses.json --only lamp_glow night_sky \
      --route api/debug/tonemap --off '{"bloom":0}' --on '{"bloom":0.5}' --time-of-day 23 \
      --tag bloom_old --out docs/evidence/look/p1/looklab --provenance "..."
"""
import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

import perf_harness as ph

VIEWPORT = (245, 45, 1195, 670)   # the editor's viewport inside the 1600x900 window


def grab(crop):
    res = ph.call('GET', '/api/screenshot')
    src = res.get('path')
    if not src or not Path(src).exists():
        raise RuntimeError(f'screenshot refused: {res}')
    im = Image.open(src).convert('RGB')
    if crop:
        im = im.crop(crop)
    return im


def stats(a, b, step, small_px):
    d = np.abs(np.asarray(b).astype(np.int32) - np.asarray(a).astype(np.int32)).max(axis=2)
    mask = d > step
    # Blobs are counted on a 9 px box mean of the difference, so a glow falling off across a
    # textured wall is one region and not hundreds of texture-shaped fragments.
    lab, n = ndimage.label(ndimage.uniform_filter(d.astype(np.float32), size=9) > step)
    areas = ndimage.sum(mask, lab, index=range(1, n + 1)) if n else np.array([])
    h, w = d.shape
    gy, gx = 12, 16                                   # 192 cells
    cells = d[:h // gy * gy, :w // gx * gx].reshape(gy, h // gy, gx, w // gx).sum(axis=(1, 3)).ravel()
    tot = float(cells.sum())
    return {
        'changed_pct': round(float(mask.mean()) * 100.0, 4),
        'mean': round(float(d.mean()), 4),
        'max': int(d.max()),
        'blobs': int(n),
        'small_blobs': int((areas <= small_px).sum()) if n else 0,
        'largest_blob_px': int(areas.max()) if n else 0,
        'top3_share': round(float(np.sort(cells)[-3:].sum()) / tot, 4) if tot > 0 else 0.0,
        'cells_changed': int((cells > 0).sum()),
    }, d


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--base', default=ph.BASE)
    ap.add_argument('--poses', required=True)
    ap.add_argument('--only', nargs='+')
    ap.add_argument('--route', required=True)
    ap.add_argument('--off', required=True, help='JSON body that turns the effect off')
    ap.add_argument('--on', required=True, help='JSON body that turns it on')
    ap.add_argument('--tag', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--provenance', required=True)
    ap.add_argument('--time-of-day', dest='tod', type=float)
    ap.add_argument('--step', type=int, default=3, help='display steps a pixel must move to count')
    ap.add_argument('--small-px', dest='small_px', type=int, default=400)
    ap.add_argument('--gain', type=float, default=8.0)
    ap.add_argument('--hold-s', dest='hold_s', type=float, default=0.6)
    ap.add_argument('--linear', action='store_true')
    ap.add_argument('--freeze', action='store_true', help='hold effect time (wind, sky) for the run')
    ap.add_argument('--no-crop', dest='crop', action='store_false')
    args = ap.parse_args()
    ph.BASE = args.base.rstrip('/')
    off, on = json.loads(args.off), json.loads(args.on)
    # Git Bash rewrites an argument that starts with '/' into a Windows path; accept it without.
    args.route = '/' + args.route.lstrip('/')
    crop = VIEWPORT if args.crop else None

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    poses = json.load(open(args.poses))
    if args.only:
        poses = {k: poses[k] for k in args.only}
    if args.tod is not None:
        ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': args.tod})
        # A jump in the time of day leaves shadows and the probe field mid-change for a few seconds;
        # a still taken at once is of that change (measured 2026-12-22: 46% of pixels off by > 3 steps).
        time.sleep(12.0)
    if args.linear:
        ph.call('POST', '/api/debug/tonemap', {'curve': 0})
    if args.freeze:
        ph.call('POST', '/api/debug/effect_time', {'frozen': True})
    rows = [{'meta': ph.meta(args.provenance), 'tag': args.tag, 'route': args.route, 'off': off, 'on': on,
             'time_of_day': args.tod, 'frozen': args.freeze, 'step': args.step, 'small_px': args.small_px, 'linear': args.linear}]
    try:
        for name, pose in poses.items():
            ok, cam = ph.set_pose(pose)
            ph.wait_settled(log=lambda s: None)
            ok2, cam = ph.set_pose(pose)
            frames, echoes = [], []
            for body in (off, on, off, on):
                echoes.append(ph.call('POST', args.route, body))
                time.sleep(args.hold_s)
                frames.append(grab(crop))
            eff, d = stats(frames[0], frames[1], args.step, args.small_px)
            ctl, _ = stats(frames[0], frames[2], args.step, args.small_px)
            flick, _ = stats(frames[1], frames[3], args.step, args.small_px)
            w, h = frames[0].size
            sheet = Image.new('RGB', (w * 3, h))
            sheet.paste(frames[0], (0, 0))
            sheet.paste(frames[1], (w, 0))
            amp = np.clip(d * args.gain, 0, 255).astype(np.uint8)
            sheet.paste(Image.fromarray(np.stack([amp] * 3, axis=2)), (w * 2, 0))
            img = out / f'{args.tag}_{name}_ab.png'
            sheet.save(img)
            rows.append({'pose': name, 'requested': pose, 'pose_ok': bool(ok and ok2), 'camera': cam,
                         'effect': eff, 'control': ctl, 'on_vs_on': flick, 'image': img.name,
                         'on_echo': echoes[1]})
            print(f"  {name:<16} effect: {eff['changed_pct']:6.2f}% px, mean {eff['mean']:.2f}, max {eff['max']:3d}, "
                  f"blobs {eff['blobs']:4d} (small {eff['small_blobs']:4d}), top3 {eff['top3_share']:.2f}"
                  f" | control: {ctl['changed_pct']:6.2f}% px, blobs {ctl['blobs']:4d} (small {ctl['small_blobs']:4d})"
                  f" | on-vs-on: {flick['changed_pct']:6.2f}% px", flush=True)
    finally:
        ph.call('POST', args.route, off)
        if args.linear:
            ph.call('POST', '/api/debug/tonemap', {'curve': 1})
        if args.freeze:
            ph.call('POST', '/api/debug/effect_time', {'frozen': False})
    (out / f'{args.tag}_ab.json').write_text(json.dumps(rows, indent=2), encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
