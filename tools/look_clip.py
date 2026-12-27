#!/usr/bin/env python3
"""look_clip.py - real-time video of a scripted camera path, and side-by-side joins, for the
before / after packs of docs/LookQualityPlan.md (guardrail G9).

  record   play a camera path (POST /api/camera/path) and record the engine WINDOW with ffmpeg while
           it plays. Real time on purpose: trails and shimmer only exist in motion at the real frame
           rate. Capture is ffmpeg ddagrab (desktop duplication) cropped to the window: a GDI
           window grab (gdigrab) returns a FROZEN image of a Vulkan window (measured 2026-12-22:
           zero frame-to-frame change over a moving path). So the window must be visible and
           uncovered, on the monitor given by --monitor, for the whole clip. Each row records the
           fraction of consecutive frames that differ, so a frozen capture cannot pass unseen.
  join     put a "before" and an "after" clip (or still) side by side with labels.

  python tools/look_clip.py record --base http://127.0.0.1:8470 --window LookLab \
      --paths docs/evidence/look/p0/looklab/paths.json --tag baseline --out docs/evidence/look/p0/looklab
  python tools/look_clip.py join before.mp4 after.mp4 --out pair.mp4 [--labels "before" "after"]

paths.json: {"name": {"speed": u_per_s, "waypoints": [[x, y, z, yaw, pitch], ...],
                      "at_start": [[METHOD, PATH, BODY], ...], "at_end": [...]}, ...}
             at_start requests are sent as the path starts (open a door), at_end after it.

A row per clip is written to <tag>_clips.json: the path, its arc length, the seconds recorded, the
frame rate ffmpeg achieved, the engine's median GPU and CPU frame time during the clip, git hash and
build config. The capture itself costs frame time, so these timings are NOT the perf baseline
(tools/perf_harness.py is); they are there so two clips can be compared like for like.
"""
import argparse
import ctypes
import json
import subprocess
import sys
import time
from pathlib import Path

import perf_harness as ph

FPS = 60


def find_window(prefix):
    """(title, x, y, w, h) of the first visible top-level window whose title starts with `prefix`:
    its CLIENT area in physical screen pixels. The window is restored and brought to the front."""
    from ctypes import wintypes
    user32 = ctypes.windll.user32
    user32.SetProcessDPIAware()
    found = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def cb(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            n = user32.GetWindowTextLengthW(hwnd)
            if n:
                buf = ctypes.create_unicode_buffer(n + 1)
                user32.GetWindowTextW(hwnd, buf, n + 1)
                if buf.value.startswith(prefix):
                    found.append((hwnd, buf.value))
        return True
    # More than one window can carry the title (a terminal tab or a folder window named after the
    # project recorded as "the game" twice, 2026-12-27). Keep the ones owned by an engine process.
    def is_engine(hwnd):
        pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(ctypes.c_void_p(hwnd), ctypes.byref(pid))
        h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid.value)   # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return False
        buf = ctypes.create_unicode_buffer(1024); n = wintypes.DWORD(1024)
        ok = ctypes.windll.kernel32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n))
        ctypes.windll.kernel32.CloseHandle(h)
        exe = buf.value.replace('\\', '/').lower() if ok else ''
        return exe.endswith('/phyxel.exe') or '/dist/' in exe

    user32.EnumWindows(cb, 0)
    if not found:
        raise SystemExit(f'no visible window whose title starts with "{prefix}"')
    all_titles = [t for _, t in found]
    found = [f for f in found if is_engine(f[0])]
    if not found:
        raise SystemExit(f'no ENGINE window whose title starts with "{prefix}" (windows with that title: {all_titles})')
    hwnd, title = found[0]
    user32.ShowWindow(hwnd, 9)          # SW_RESTORE
    user32.SetWindowPos(ctypes.c_void_p(hwnd), ctypes.c_void_p(-1), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0040)   # topmost, keep size and place
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.5)
    rc = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rc))
    pt = wintypes.POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    return title, pt.x, pt.y, rc.right - rc.left, rc.bottom - rc.top


def moving_fraction(path):
    """Fraction of consecutive frame pairs that differ at all. A frozen capture gives ~0."""
    import cv2
    import numpy as np
    cap = cv2.VideoCapture(str(path))
    prev, n, moved = None, 0, 0
    while True:
        ok, f = cap.read()
        if not ok:
            break
        g = cv2.cvtColor(f, cv2.COLOR_BGR2GRAY).astype(np.int16)
        if prev is not None:
            n += 1
            moved += int(np.abs(g - prev).mean() > 0.05)
        prev = g
    return round(moved / n, 3) if n else 0.0


def record(args):
    ph.BASE = args.base.rstrip('/')
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    paths = json.load(open(args.paths))
    if args.only:
        paths = {k: v for k, v in paths.items() if k in args.only}
    if args.tod is not None:
        ph.call('POST', '/api/daynight/set', {'enabled': True, 'paused': True, 'timeOfDay': args.tod})
        # A jump in the time of day leaves shadows and the probe field mid-change for a few seconds;
        # a still taken at once is of that change (measured 2026-12-22: 46% of pixels off by > 3 steps).
        time.sleep(12.0)
    title, wx, wy, ww, wh = find_window(args.window)
    # The part of the window to keep, as x:y:w:h inside its client area (default: the editor viewport
    # at the 1600x900 layout; 0:0:0:0 keeps the whole client area).
    cx, cy, cw, ch = (int(v) for v in args.crop.split(':'))
    if cw == 0 or ch == 0:
        cx, cy, cw, ch = 0, 0, ww, wh
    cw -= cw % 2
    ch -= ch % 2
    grab = (f'ddagrab=output_idx={args.monitor}:framerate={FPS}:draw_mouse=0:offset_x={wx + cx}:offset_y={wy + cy}'
            f':video_size={cw}x{ch},hwdownload,format=bgra')
    rows = [{'meta': ph.meta(args.provenance), 'tag': args.tag, 'window': title,
             'window_client_rect': [wx, wy, ww, wh], 'crop': [cx, cy, cw, ch], 'fps_requested': FPS}]
    bad = 0
    for name, spec in paths.items():
        wps = [{'x': w[0], 'y': w[1], 'z': w[2], 'yaw': w[3], 'pitch': w[4]} for w in spec['waypoints']]
        ok, cam = ph.set_pose(spec['waypoints'][0])
        waited = ph.wait_settled(log=lambda s: print(s, flush=True))
        dst = out / f'{args.tag}_{name}.mp4'
        ff = subprocess.Popen(
            ['ffmpeg', '-y', '-loglevel', 'error', '-stats', '-f', 'lavfi', '-i', grab, '-c:v', 'libx264',
             '-preset', 'ultrafast', '-crf', '14', '-pix_fmt', 'yuv420p', str(dst)],
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        time.sleep(2.0)                 # ffmpeg start-up, then a still start frame
        for method, path, body in spec.get('at_start', []):
            ph.call(method, path, body)
        t0 = time.time()
        start = ph.call('POST', '/api/camera/path',
                        {'waypoints': wps, 'speed_u_per_s': spec['speed'], 'loop': False,
                         'stream_follow': spec.get('stream_follow', False)})
        status = start
        while time.time() - t0 < args.max_s:
            time.sleep(0.2)
            status = ph.call('GET', '/api/camera/path')
            if status.get('finished') or not status.get('playing', False):
                break
        played = time.time() - t0
        g = ph.call('GET', '/api/debug/gpu_timing?frames=240')
        et = ph.call('GET', '/api/debug/engine_timing')
        time.sleep(1.0)                 # a second of the still end frame
        try:
            _, err = ff.communicate('q', timeout=30)
        except subprocess.TimeoutExpired:
            ff.kill()
            _, err = ff.communicate()
        # The capture is encoded fast and large so it never starves the engine; re-encode it smaller now.
        if dst.exists() and dst.stat().st_size > 10000:
            small = dst.with_suffix('.tmp.mp4')
            if subprocess.call(['ffmpeg', '-y', '-loglevel', 'error', '-i', str(dst), '-c:v', 'libx264',
                                '-preset', 'slow', '-crf', '20', '-pix_fmt', 'yuv420p', str(small)]) == 0:
                small.replace(dst)
        ph.call('POST', '/api/camera/path', {'stop': True})
        for method, path, body in spec.get('at_end', []):
            ph.call(method, path, body)
        moving = moving_fraction(dst) if dst.exists() else 0.0
        kept = dst.exists() and bool(status.get('finished')) and moving > 0.5
        bad += 0 if kept else 1
        rows.append({'path': name, 'spec': spec, 'start_pose_ok': ok, 'settle_wait_s': waited,
                     'start_response': start, 'final_status': status, 'played_s': round(played, 2),
                     'gpu_frame_ms_during': g.get('gpu_frame_ms'),
                     'cpu_frame_ms_during': et.get('cpuFrameTime'), 'fps_during': et.get('fps'),
                     'clip': dst.name if kept else None, 'moving_frame_fraction': moving, 'ffmpeg_tail': (err or '')[-300:]})
        print(f"  {name:<20} {played:5.1f}s {'-> ' + str(dst) if kept else '!! NOT KEPT ' + json.dumps(rows[-1])[:400]}",
              flush=True)
    # --only re-records some paths: keep the other paths' rows from the earlier run of this tag.
    log = out / f'{args.tag}_clips.json'
    if args.only and log.exists():
        old_rows = json.loads(log.read_text(encoding='utf-8'))
        redone = {r['path'] for r in rows[1:]}
        rows = [rows[0]] + [r for r in old_rows[1:] if r.get('path') not in redone] + rows[1:]
    log.write_text(json.dumps(rows, indent=2), encoding='utf-8')
    return 1 if bad else 0


def join(args):
    a, b = args.inputs
    la, lb = args.labels

    def label(text):
        t = text.replace(':', r'\:').replace("'", '')
        return (f"drawtext=text='{t}':fontfile='C\\:/Windows/Fonts/arial.ttf':fontsize=28:fontcolor=white:"
                f"box=1:boxcolor=black@0.6:boxborderw=8:x=16:y=16")

    # The shorter input ends the pair; both are scaled to the first one's height.
    pre = f"crop={args.crop}," if args.crop else ""
    flt = (f"[0:v]{pre}null[a];[1:v]{pre}null[b];[b][a]scale2ref=oh*mdar:ih[r0][l0];"
           f"[l0]{label(la)}[l];[r0]{label(lb)}[r];"
           f"[l][r]hstack=inputs=2:shortest=1,crop=trunc(iw/2)*2:trunc(ih/2)*2")
    still = Path(args.out).suffix.lower() in ('.png', '.jpg')
    cmd = ['ffmpeg', '-y', '-loglevel', 'error', '-i', a, '-i', b, '-filter_complex', flt]
    cmd += ['-frames:v', '1'] if still else ['-c:v', 'libx264', '-crf', '16', '-pix_fmt', 'yuv420p']
    cmd.append(args.out)
    rc = subprocess.call(cmd)
    out = Path(args.out)
    if rc != 0 or not out.exists() or out.stat().st_size < 1000:
        if out.exists():
            out.unlink()            # never leave an empty file that looks like a result
        print(f'!! join FAILED for {args.out}', flush=True)
        return 1
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('record')
    r.add_argument('--base', default=ph.BASE)
    r.add_argument('--window', required=True, help='start of the engine window title')
    r.add_argument('--paths', required=True)
    r.add_argument('--tag', required=True)
    r.add_argument('--out', required=True)
    r.add_argument('--provenance', required=True)
    r.add_argument('--time-of-day', dest='tod', type=float)
    r.add_argument('--only', nargs='+', help='record only these paths; other rows of the tag are kept')
    r.add_argument('--max-s', dest='max_s', type=float, default=60.0)
    r.add_argument('--crop', default='245:45:950:624', help='x:y:w:h inside the window client area')
    r.add_argument('--monitor', type=int, default=0, help='index of the monitor the window is on')
    j = sub.add_parser('join')
    j.add_argument('inputs', nargs=2)
    j.add_argument('--out', required=True)
    j.add_argument('--labels', nargs=2, default=['before', 'after'])
    j.add_argument('--crop', help='w:h:x:y applied to both inputs first (a full-window still: 950:625:245:45)')
    args = ap.parse_args()
    return record(args) if args.cmd == 'record' else join(args)


if __name__ == '__main__':
    sys.exit(main())
