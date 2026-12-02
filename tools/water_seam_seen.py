"""WaterCore 58.15: what a seam LOOKS like - where simulated water meets recorded water (or awake water meets frozen water inside a
patch), the difference SEEN across it: brightness, colour and ripple detail on the captured frames, against a CONTROL - the same
measure across a line inside one kind of water, no seam, at a similar distance. (58.12 measured only the drawn height in mm; the owner
saw seams the mm said were gone: 58.13.)

The seams (the setups of tools/water_edge_blend_clips.py, the same benches and poses unless --pose):
  --seam patch  WaterBench_RiverCarve (8113): three wood blocks on the generated lake beside the dug hole (58.4 / 58.12)
  --seam reach  WaterBench_RiverFallOn (8115, window "WaterBench_RiverCarve"): a simulated river reach, the record flowing in
  --seam band   WaterBench_Coast (8109): the shore band's side edges

Where the seam is: water_edge_probe along the setup's lines (1/9 m samples). A crossing is a sample pair where the DRAWER changes (a
volume <-> the record) or the drawn surface jumps more than --jump-mm (a step inside one volume: the partial wake's awake / frozen
boundary, 58.12). Each crossing's two sides: the samples 0.2-1.1 m before and after it. Its control: the same window 2-4 m further along
the same line, inside one drawer with no jump (both halves one kind of water). Every sample point (x, drawn y, z) is projected to the
frame (the engine's camera: yaw / pitch, fov y 45 deg, the frame's aspect) and read there over --frames frames:
  brightness = mean luma (0-255); colour = mean RGB; detail = the mean local std of luma (7 x 7 px) - the ripple / sparkle texture.
A seam is SEEN when its difference in any of the three is > 2 x its control's AND above an absolute floor (3 luma levels / 4 RGB / 2
detail). Writes <tag>.json and <tag>_marks.png (the sample points drawn on a frame: red / blue the two sides, green the control).

    python tools/water_seam_seen.py --seam patch|reach|band [--tag w58_seen_patch] [--blend on|off|keep] [--frames 8]
"""
import argparse, json, math, pathlib, shutil, subprocess, sys, tempfile, time
import numpy as np
from PIL import Image, ImageDraw
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set, camera_get
import water_edge_blend_clips as ebc

EV = pathlib.Path(__file__).resolve().parent.parent / "docs" / "evidence" / "water_core_m4"
FOV_Y = 45.0
FLOORS = {"brightness": 3.0, "colour": 4.0, "detail": 2.0, "line": 3.0}   # line: the seam's own pixels against its two sides (a drawn wall face reads dark)


def grab(ff, window, path):
    subprocess.run([ff, "-y", "-loglevel", "error", "-f", "gdigrab", "-i", f"title={window}", "-frames:v", "1", str(path)], check=True)
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float32)


VIEW = [242, 43, 955, 629]   # the editor's 3D viewport inside the captured 1600 x 900 window (x, y, w, h): the scene is drawn there


def project(cam, p, w, h):
    x0, y0, w, h = VIEW
    yaw, pitch = math.radians(cam["yaw"]), math.radians(cam["pitch"])
    f = np.array([math.cos(yaw) * math.cos(pitch), math.sin(pitch), math.sin(yaw) * math.cos(pitch)])
    r = np.cross(f, [0.0, 1.0, 0.0]); r /= np.linalg.norm(r)
    u = np.cross(r, f)
    d = np.array(p, dtype=float) - np.array([cam["x"], cam["y"], cam["z"]])
    zc = d @ f
    if zc <= 0.05: return None
    t = math.tan(math.radians(FOV_Y) / 2.0)
    nx, ny = (d @ r) / (zc * t * (w / h)), (d @ u) / (zc * t)
    px, py = (nx + 1.0) * 0.5 * w, (1.0 - ny) * 0.5 * h
    return (x0 + px, y0 + py) if 3 <= px < w - 4 and 3 <= py < h - 4 else None


def luma(img): return 0.2126 * img[..., 0] + 0.7152 * img[..., 1] + 0.0722 * img[..., 2]


def read_side(frames, cam, pts):
    """pts: world points. Per frame: the mean luma / RGB of a 3 x 3 px block at each projected point and the 7 x 7 luma std there."""
    out = []
    for img in frames:
        h, w = img.shape[:2]; L = luma(img)
        ls, cs, ds = [], [], []
        for p in pts:
            q = project(cam, p, w, h)
            if q is None: continue
            x, y = int(q[0]), int(q[1])
            ls.append(float(L[y - 1:y + 2, x - 1:x + 2].mean())); cs.append(img[y - 1:y + 2, x - 1:x + 2].reshape(-1, 3).mean(axis=0))
            ds.append(float(L[max(0, y - 3):y + 4, max(0, x - 3):x + 4].std()))
        if ls: out.append((float(np.mean(ls)), np.mean(cs, axis=0), float(np.mean(ds))))
    if not out: return None
    return {"brightness": float(np.mean([o[0] for o in out])), "colour": np.mean([o[1] for o in out], axis=0).tolist(),
            "detail": float(np.mean([o[2] for o in out]))}


def differ(a, b):
    return {"brightness": abs(a["brightness"] - b["brightness"]), "colour": float(np.linalg.norm(np.subtract(a["colour"], b["colour"]))),
            "detail": abs(a["detail"] - b["detail"])}


def find_crossings(rows, jump_m):
    """indices i where samples i and i+1 are drawn by different things, or the same thing with a jump > jump_m"""
    out = []
    for i in range(len(rows) - 1):
        a, b = rows[i], rows[i + 1]
        if a.get("drawn") is None or b.get("drawn") is None: continue
        if a.get("volume_id") != b.get("volume_id"): out.append((i, "drawer"))
        elif abs(a["drawn"] - b["drawn"]) > jump_m: out.append((i, "step"))
    return out


def pts_of(rows, idx):
    return [[rows[k]["x"], rows[k]["drawn"], rows[k]["z"]] for k in idx if 0 <= k < len(rows) and rows[k].get("drawn") is not None]


def setup_corner(api):
    """58.17: the shore corner the owner called a slab (Coast; the band clip's pose): the band OFF (its release rewrites the beach's
    record), lines across the waterline and the beach's record every 2 m along x, from the sand out to 7 m of sea."""
    api.post("/api/debug/water_av_shore_follow", {"on": False})
    api.debug("water_av_realtime", {"on": True})
    cam = {"x": 146.0, "y": 19.0, "z": 690.0, "yaw": 55.0, "pitch": -28.0}
    camera_set(api, cam); time.sleep(8.0)
    lines = {f"z@x{xx:.1f}": ebc.line([xx, 692.0], [xx, 704.0]) for xx in (142.5, 144.5, 146.5, 148.5, 150.5)}
    return cam, lines, {"band": "off"}, 8, "the shore corner of the band clip (58.16) - the record's beach and the waterline, the band off"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seam", required=True, choices=["patch", "reach", "band", "corner"])
    ap.add_argument("--shore-ramp", choices=["on", "off", "keep"], default="keep", help="58.17 TEST: the drawn swell's waterline ramp (off = the red); rebuilds the record tiles")
    ap.add_argument("--tag")
    ap.add_argument("--blend", default="keep", choices=["on", "off", "keep"])
    ap.add_argument("--frames", type=int, default=8)
    ap.add_argument("--gap", type=float, default=0.35)
    ap.add_argument("--jump-mm", type=float, default=4.0)
    ap.add_argument("--pose", help="x,y,z,yaw,pitch - measure from this pose instead of the setup's")
    ap.add_argument("--settle", type=float, default=0.0, help="seconds to wait after the setup before measuring")
    ap.add_argument("--clip", type=float, default=0.0, help="then record this many seconds of the viewport, captioned (<tag>.mp4)")
    ap.add_argument("--label", default="", help="the caption's first line (the configuration)")
    ap.add_argument("--level-wake-mm", type=float, help="water_av_partial_wake level_wake_mm before the setup (0 = the rule off)")
    ap.add_argument("--reach-back", type=float, default=6.0); ap.add_argument("--reach-up", type=float, default=24.0)
    ap.add_argument("--reach-pitch", type=float, default=-62.0)
    ap.add_argument("--window-edge", action="store_true", help="reach only: the seam is the river RIPPLE LAYER's window edge (58.16)")
    ap.add_argument("--far", choices=["on", "off", "keep"], default="keep", help="water_ripples far ripple before measuring")
    ap.add_argument("--viewport", default="242,43,955,629", help="the scene's rectangle in the captured window: x,y,w,h")
    a = ap.parse_args()
    VIEW[:] = [int(v) for v in a.viewport.split(",")]
    window, port = ebc.BENCH["band" if a.seam == "corner" else a.seam]
    tag = a.tag or f"w58_seen_{a.seam}"
    ff = shutil.which("ffmpeg")
    api = Api(f"http://127.0.0.1:{port}"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    if a.level_wake_mm is not None: print("level rule:", api.debug("water_av_partial_wake", {"level_wake_mm": a.level_wake_mm}).get("level_wake_mm"))
    setup = {"patch": ebc.setup_patch, "reach": ebc.setup_reach, "band": ebc.setup_band, "corner": setup_corner}[a.seam]
    cam, lines, info, _, what = setup(api)
    if a.blend != "keep": ebc.blend(api, a.blend == "on")
    if a.shore_ramp != "keep":   # 58.17: the ramp switch, then the record tiles rebuilt so their corners take it
        print("shore ramp:", api.debug("water_sea_draw", {"shore_ramp": a.shore_ramp == "on"}).get("shore_ramp"))
        api.debug("water_av_record_draw", {"on": False}); time.sleep(1.0); api.debug("water_av_record_draw", {"on": True}); time.sleep(4.0)
    if a.settle > 0: time.sleep(a.settle)
    if a.pose:
        p = [float(v) for v in a.pose.split(",")]; cam = {"x": p[0], "y": p[1], "z": p[2], "yaw": p[3], "pitch": p[4]}
    elif a.seam == "reach":   # the setup's pose sits in the bank's trees: aim at the inflow crossing (as the 58.12 clips did)
        inflow = []
        for name, pts in lines.items():
            if not name.startswith("inflow"): continue
            rows = ebc.probe(api, pts)
            inflow += [(rows[i]["x"], rows[i]["z"]) for i, k in find_crossings(rows, 1e9) if k == "drawer"]
        if inflow:
            d = info["dir"]; at = inflow[len(inflow) // 2]
            cam = {"x": at[0] - d[0] * a.reach_back, "y": info["level"] + a.reach_up, "z": at[1] - d[1] * a.reach_back, "yaw": cam["yaw"], "pitch": a.reach_pitch}
            res_pose = {"inflow_at": at}
    if a.far != "keep": print("far ripple:", api.debug("water_ripples", {"far": {"on": a.far == "on"}, "shape": False}).get("far", {}).get("on"))
    camera_set(api, cam); time.sleep(1.5)
    cam = {**cam, **{k: v for k, v in camera_get(api).items() if v is not None}}
    edge_at = {}
    if a.window_edge:   # lines along the river across the river layer's window edge; the crossing is where each leaves the window
        time.sleep(3.0)   # the window follows the viewer: let it settle at this pose
        lay = [L for L in api.debug("water_ripples", {"shape": False})["far"]["layers"] if L and L.get("river")]
        if not lay: raise SystemExit("no river ripple layer")
        (ox, oz), (sx, sz) = lay[0]["origin_m"], lay[0]["size_m"]
        H = 1.0 / 9.0
        # where the river crosses the window's boundary: each side sampled every 0.5 m; wet points (drawn water) in front of the camera
        sides = [((ox, oz), (1, 0), (0, -1), sx), ((ox, oz + sz), (1, 0), (0, 1), sx), ((ox, oz), (0, 1), (-1, 0), sz), ((ox + sx, oz), (0, 1), (1, 0), sz)]
        fwd = (math.cos(math.radians(cam["yaw"])), math.sin(math.radians(cam["yaw"])))
        cands = []
        for (bx, bz), (tx, tz), (nx_, nz_), L in sides:
            pts = [[bx + tx * u, bz + tz * u] for u in [k * 0.5 for k in range(int(L / 0.5) + 1)]]
            for q, r in zip(pts, ebc.probe(api, pts)):
                if r.get("drawn") is None: continue
                ahead = (q[0] - cam["x"]) * fwd[0] + (q[1] - cam["z"]) * fwd[1]
                if ahead > 5.0: cands.append((ahead, q, (nx_, nz_)))
        cands.sort(key=lambda c: c[0])
        lines = {}
        for ahead, q, (nx_, nz_) in cands[:6]:   # the nearest wet crossings ahead: inward 8 m, outward 4 m along the side's normal
            pts = [[q[0] + nx_ * k * H, q[1] + nz_ * k * H] for k in range(-72, 37)]
            name = f"window@{q[0]:.1f},{q[1]:.1f}"; lines[name] = pts; edge_at[name] = 72
        res_window = {"origin_m": [ox, oz], "size_m": [sx, sz]}
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="seam_"))
    frames, rowsets = [], []
    for k in range(a.frames):   # the frame and the probe as close together as the API allows (the surface moves)
        rowsets.append({name: ebc.probe(api, pts) for name, pts in lines.items()})
        frames.append(grab(ff, window, tmp / f"f{k}.png"))
        time.sleep(a.gap)
    res = {"seam": a.seam, "what": what, "camera": cam, "info": info, "blend": api.debug("water_ripples", {"shape": False}).get("edge_blend"),
           "frames": a.frames, "crossings": []}
    j = a.jump_mm / 1000.0
    rows0 = rowsets[0]
    marks = []
    for name, rows in rows0.items():
        cr = [(edge_at[name], "window")] if a.window_edge else find_crossings(rows, j)
        cidx = [c[0] for c in cr]
        for i, kind in cr:
            A = list(range(i - 9, i - 1)); B = list(range(i + 3, i + 11))   # ~0.2-1.0 m each side
            if kind == "window":   # inside past the 2 m fade ramp (3-2 m in) against just outside (0.5-1.5 m out)
                A = list(range(i - 27, i - 18)); B = list(range(i + 4, i + 13))
            # the control: the nearest 18-sample window 2-4 m along the line with no crossing in or near it
            ctrl = None
            if kind == "window":   # both inside: 7-6 m in against 5-4 m in (an 18-sample window split 8 | 10)
                ctrl = list(range(i - 63, i - 45)) if i - 63 >= 0 else None
            for off in ((18, 27, 36, -18, -27, -36) if kind != "window" else ()):
                s0 = i + off - 9 if off > 0 else i + off - 9
                win = list(range(s0, s0 + 18))
                if win[0] < 0 or win[-1] >= len(rows): continue
                if any(win[0] - 3 <= c <= win[-1] + 3 for c in cidx): continue
                if any(rows[k].get("drawn") is None for k in win): continue
                ctrl = win; break
            pa, pb = pts_of(rows, A), pts_of(rows, B)
            if len(pa) < 4 or len(pb) < 4: continue
            sa, sb = read_side(frames, cam, pa), read_side(frames, cam, pb)
            sc = read_side(frames, cam, pts_of(rows, range(i - 1, i + 3) if kind != "window" else range(i - 18, i + 1)))
            if not sa or not sb or not sc: continue
            entry = {"line": name, "kind": kind, "at": [round(rows[i]["x"], 2), round(rows[i]["z"], 2)],
                     "drawn_step_mm": round(abs(rows[i + 1]["drawn"] - rows[i]["drawn"]) * 1000.0, 2),
                     "sides": [sa, sb], "seam": {**differ(sa, sb), "line": abs(sc["brightness"] - 0.5 * (sa["brightness"] + sb["brightness"]))}}
            if ctrl:
                ca, cb = read_side(frames, cam, pts_of(rows, ctrl[:8])), read_side(frames, cam, pts_of(rows, ctrl[10:]))
                cc = read_side(frames, cam, pts_of(rows, ctrl[7:11]))
                if ca and cb and cc:
                    entry["control"] = {**differ(ca, cb), "line": abs(cc["brightness"] - 0.5 * (ca["brightness"] + cb["brightness"]))}
                    entry["control_at"] = [round(rows[ctrl[9]]["x"], 2), round(rows[ctrl[9]]["z"], 2)]
                    marks.append(("g", pts_of(rows, ctrl)))
            c = entry.get("control")
            entry["seen"] = {q: bool(entry["seam"][q] > FLOORS[q] and (c is None or entry["seam"][q] > 2.0 * c[q])) for q in FLOORS}
            entry["seen_any"] = any(entry["seen"].values())
            res["crossings"].append(entry)
            marks += [("r", pa), ("b", pb)]
    cs = res["crossings"]
    def med(key, part):
        v = sorted(c[part][key] for c in cs if part in c)
        return round(v[len(v) // 2], 2) if v else None
    res["summary"] = {"crossings": len(cs), "seen": sum(c["seen_any"] for c in cs),
                      **{f"seam_{q}_median": med(q, "seam") for q in FLOORS}, **{f"control_{q}_median": med(q, "control") for q in FLOORS},
                      "by_kind": {k: sum(1 for c in cs if c["kind"] == k) for k in ("drawer", "step", "window")}}
    img = Image.fromarray(frames[0].astype(np.uint8)); dr = ImageDraw.Draw(img); h, w = frames[0].shape[:2]
    col = {"r": (255, 40, 40), "b": (40, 120, 255), "g": (40, 255, 40)}
    for c, pts in marks:
        for p in pts:
            q = project(cam, p, w, h)
            if q: dr.ellipse([q[0] - 1.5, q[1] - 1.5, q[0] + 1.5, q[1] + 1.5], fill=col[c])
    img.save(EV / f"{tag}_marks.png")
    (EV / f"{tag}.json").write_text(json.dumps(res, indent=1))
    print(json.dumps(res["summary"]), flush=True)
    print("wrote", EV / f"{tag}.json", EV / f"{tag}_marks.png")
    if a.clip > 0:
        from water_sweep_clip import write_srt, record, caption
        sm = res["summary"]
        label = (f"{a.label}\n" if a.label else "") + (f"seen across the seam: {sm['seen']} of {sm['crossings']} crossings | brightness {sm['seam_brightness_median']}"
                 f" (control {sm['control_brightness_median']}), ripple detail {sm['seam_detail_median']} (control {sm['control_detail_median']}), line {sm['seam_line_median']} (control {sm['control_line_median']})")
        raw = EV / f"{tag}_raw.mp4"
        rec = record(ff, window, a.clip, raw); rec.wait()
        srt = EV / f"{tag}.srt"; write_srt(srt, [(0.0, label)], a.clip)
        x, y, w, h = VIEW
        caption(ff, raw, srt, EV / f"{tag}.mp4", f"{w - w % 2}:{h - h % 2}:{x}:{y}")
        raw.unlink(missing_ok=True)
        print("wrote", EV / f"{tag}.mp4")
    if a.seam == "band":
        api.post("/api/debug/water_av_shore_follow", {"on": False}); api.debug("water_locality", {"clear_test_viewer": True})
    if a.seam == "patch": api.debug("clear_dynamics")
    if a.shore_ramp == "off": api.debug("water_sea_draw", {"shore_ramp": True})   # the shipped rule back
    if a.seam == "reach":
        fb = (info or {}).get("follow_before") or {}
        if "on" in fb: api.debug("water_av_river_follow", {"on": bool(fb["on"])})
        for v in ebc.volumes(api):
            if v.get("is_reach"): api.debug("water_av_river_reach", {"release": v["id"]})


if __name__ == "__main__":
    main()
