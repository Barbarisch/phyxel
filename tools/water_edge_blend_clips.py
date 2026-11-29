"""WaterCore 58.11 (§58 items 2 + 5): the edge blend, live - where SIMULATED water meets RECORDED water, the drawn step measured in mm
with the blend OFF and ON in the same run, and one side-by-side clip (OFF left, ON right; the same pose, takes back to back).

  --seam patch  WaterBench_RiverCarve (8113): three 1/3 m wood blocks dropped on the generated lake make a patch (58.4); the patch's
                awake water stands 1 cm under its own recorded tiles / the record round it (the dug hole, 58.4) - the step at that
                boundary.
  --seam reach  WaterBench_RiverFallOn (8115, the recipe new worlds get): a simulated reach of the river (water_av_river_reach, 40 x
                40 m); the step where the record's river flows in (the reach's INFLOW edge - 58.5) and where it leaves.
  --seam band   WaterBench_Coast (8109): the shore band at the W6.2b pose (water_av_shore_follow); the steps at its two SIDE edges
                (the surf zone, 58.9: 16 cm), sampled over a few swell periods.

The measurement (`water_edge_probe`, host twins of the vertex stage's rules): lines sampled every 1/9 m across each boundary; at each
crossing (a live volume draws on one side, the record on the other) the step = |drawn one sample inside - drawn one sample outside|.
Also the largest jump between neighbouring samples within 4 m outside it (the blend must not make a step of its own).

    python tools/water_edge_blend_clips.py --seam patch|reach|band [--tag w58_edge_<seam>] [--seconds 9] [--measure-only]

Writes docs/evidence/water_core_m4/<tag>.json, <tag>_off.mp4, <tag>_on.mp4, <tag>_side_by_side.mp4. The blend is left as it was found.
Nothing is dropped from above that could rise (wood floats, released 1.2 m over the lake as in W4's clip).
"""
import argparse, json, math, pathlib, shutil, subprocess, sys, time
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from water_bench import Api, camera_set
from water_sweep_clip import EV, write_srt, record, caption, fps

H = 1.0 / 9.0
# the window titles gdigrab records (RiverFallOn is RiverCarve's game.json - port 8115, its window titled WaterBench_RiverCarve)
BENCH = {"patch": ("WaterBench_RiverCarve", 8113), "reach": ("WaterBench_RiverCarve", 8115), "band": ("WaterBench_Coast", 8109)}


def probe(api, pts):
    rows = []
    for i in range(0, len(pts), 2048):
        rows += api.debug("water_edge_probe", {"points": pts[i:i + 2048]}).get("points", [])
    return rows


def line(p0, p1):
    n = max(2, int(math.dist(p0, p1) / H) + 1)
    return [[p0[0] + (p1[0] - p0[0]) * k / (n - 1), p0[1] + (p1[1] - p0[1]) * k / (n - 1)] for k in range(n)]


def crossings(rows, name):
    """each place along the line where the drawer changes (a volume <-> the record) with water both sides"""
    out = []
    for i in range(len(rows) - 1):
        a, b = rows[i], rows[i + 1]
        if a.get("drawn") is None or b.get("drawn") is None: continue
        va, vb = a.get("volume") is not None, b.get("volume") is not None
        if va == vb: continue
        inside, outside = (a, b) if va else (b, a)
        step = abs(inside["drawn"] - outside["drawn"])
        # the largest neighbour jump in the 4 m outside the boundary (the blend's ramp must not be a step itself)
        rng = range(i + 1, min(len(rows) - 1, i + 37)) if va else range(max(0, i - 36), i)
        jumps = [abs(rows[k + 1]["drawn"] - rows[k]["drawn"]) for k in rng
                 if rows[k].get("drawn") is not None and rows[k + 1].get("drawn") is not None
                 and rows[k].get("volume") is None and rows[k + 1].get("volume") is None]
        out.append({"line": name, "at": [round(outside["x"], 3), round(outside["z"], 3)], "volume_top": inside["drawn"],
                    "record_drawn": outside["drawn"], "record_stored": outside.get("record"), "sea": outside.get("sea"),
                    "lift": outside.get("lift"), "step_mm": round(step * 1000.0, 2),
                    "outside_max_jump_mm": round(max(jumps) * 1000.0, 2) if jumps else None})
    return out


def blend(api, on):
    r = api.debug("water_ripples", {"edge_blend": {"on": on}, "shape": False})
    time.sleep(0.4)   # the next frames publish (or drop) the profiles
    return r.get("edge_blend")


def measure(api, lines, snaps=1, gap=0.5):
    res = {}
    for on in (False, True, "old"):   # "old": ON with a border cell's whole-metre mean (the rule before 2026-11-28 - the red)
        if on == "old": api.debug("water_ripples", {"edge_blend": {"on": True, "test_mean_at_border": True}, "shape": False}); time.sleep(0.4)
        st = blend(api, on is not False) if on != "old" else api.debug("water_ripples", {"shape": False}).get("edge_blend")
        cs = []
        for s in range(snaps):
            for name, pts in lines.items(): cs += crossings(probe(api, pts), name)
            if s + 1 < snaps: time.sleep(gap)
        steps = [c["step_mm"] for c in cs]
        jumps = [c["outside_max_jump_mm"] for c in cs if c["outside_max_jump_mm"] is not None]
        by = {}
        for c in cs:
            k = c["line"].split("@")[0] if "@" in c["line"] else "all"
            by.setdefault(k, []).append(c["step_mm"])
        sides = {k: {"n": len(v), "max": max(v), "median": sorted(v)[len(v) // 2]} for k, v in by.items()}
        key = "on_border_mean" if on == "old" else ("on" if on else "off")
        res[key] = {"edge_blend": st, "sides": sides, "crossings": len(cs), "step_mm_max": max(steps) if steps else None,
                                      "step_mm_median": sorted(steps)[len(steps) // 2] if steps else None,
                                      "outside_jump_mm_max": max(jumps) if jumps else None, "rows": cs}
        if on == "old": api.debug("water_ripples", {"edge_blend": {"test_mean_at_border": False}, "shape": False})
        print(key, {k: res[key][k] for k in ("crossings", "step_mm_max", "step_mm_median", "outside_jump_mm_max", "sides")}, flush=True)
    return res


def volumes(api):
    return api.debug("water_av_list").get("volumes", [])


# ---------------------------------------------------------------- the three seams
def setup_patch(api):
    # the drop beside the dug hole (58.4: the bed lowered 1 m at x -2230..-2222, z -1338..-1340 by an earlier edit; the record still
    # says 86): the patch it wakes fills the hole and its level falls ~1 cm against the record - the seam this clip shows
    LEVEL, X, Z = 90.0, -2219.0, -1339.5
    cam = {"x": X, "y": LEVEL + 3.0, "z": Z, "yaw": 180.0, "pitch": -14.0}
    camera_set(api, cam); time.sleep(10.0)
    api.debug("water_av_realtime", {"on": True})
    for (dx, dz) in [(-2226.5, -1339.5), (-2227.0, -1338.3), (-2225.6, -1340.6)]:
        api.debug("spawn_gpu_particle", {"x": dx, "y": LEVEL + 1.2, "z": dz, "material": "Wood", "scale": 1.0 / 3.0, "lifetime": 120.0, "spin": 0.0})
    t0 = time.time(); box = None
    while time.time() - t0 < 20:
        ps = [v for v in volumes(api) if v.get("is_patch")]
        if ps: box = ps[0]["box"]; break
        time.sleep(0.25)
    if not box: raise SystemExit("no patch woke")
    ps = [v for v in volumes(api) if v.get("is_patch")]
    box = ps[0]["box"] if ps else box
    (x0, _, z0), (x1, _, z1) = box["min"], box["max"]
    zc, xc = 0.5 * (z0 + z1), 0.5 * (x0 + x1)
    # across the box, and through the dug hole (58.4: 10 columns near x -2230..-2222, z -1338..-1340 hold water from 85 where the
    # record's span starts at 86 - the patch fills it and its level falls ~1 cm against the record)
    lines = {f"x@z{zz:.1f}": line([x0 - 5.0, zz], [x1 + 6.0, zz]) for zz in (zc - 6.5, zc + 0.5, zc + 6.5, -1339.5)}
    lines.update({f"z@x{xx:.1f}": line([xx, z0 - 5.0], [xx, z1 + 6.0]) for xx in (xc - 6.5, xc + 0.5, -2226.5)})
    blend(api, False)
    t1 = time.time(); seen = 0.0
    while time.time() - t1 < 40.0:   # wait for the level to fall (it took ~17-29 s in 58.4's clip)
        cs = []
        for name, pts in lines.items(): cs += crossings(probe(api, pts), name)
        seen = max([c["step_mm"] for c in cs] or [0.0])
        print(f"  t+{time.time() - t1:4.1f} s: step max {seen} mm over {len(cs)} crossings", flush=True)
        if seen >= 3.0: break
        time.sleep(2.0)
    return cam, lines, {"patch_box": box, "level": LEVEL, "waited_for_step_s": round(time.time() - t1, 1), "step_seen_mm": seen}, 1,         "a patch woken by 3 wood blocks on the generated lake, its level 1 cm under the record (58.4)"


def setup_reach(api):
    import water_w5_river_current as w51
    site = dict(w51.SITES["river"])
    camera_set(api, site["cam"]); time.sleep(12.0)
    api.debug("water_av_realtime", {"on": True})
    pts = [[site["c"][0] + dx + 0.5, site["c"][1] + dz + 0.5] for dz in range(-12, 13) for dx in range(-12, 13)]
    best = None
    for i in range(0, len(pts), 64):
        for c, p in zip(api.debug("water_av_column", {"points": pts[i:i + 64]}).get("columns", []), pts[i:i + 64]):
            if c.get("surface_y") is None: continue
            d2 = (p[0] - site["c"][0]) ** 2 + (p[1] - site["c"][1]) ** 2
            if best is None or d2 < best[0]: best = (d2, p, c["surface_y"])
    if not best: raise SystemExit("no river water near the site")
    c, level = best[1], best[2]
    info_follow = api.debug("water_av_river_follow", {}); api.debug("water_av_river_follow", {"on": False})   # one reach, made here (restored after)
    for v in volumes(api):
        if v.get("is_reach"): api.debug("water_av_river_reach", {"release": v["id"]})
    r = api.debug("water_av_river_reach", {"x": c[0], "z": c[1], "half_m": 20, "y": level, "edges": True}, timeout=300)
    if not r.get("success"): raise SystemExit(f"reach: {r}")
    q = api.debug("water_query", {"points": [[c[0], level - 0.15, c[1]]]})["points"][0]
    d = (q.get("river") or {}).get("dir") or [1.0, 0.0]
    n = math.hypot(d[0], d[1]) or 1.0; d = [d[0] / n, d[1] / n]; perp = [-d[1], d[0]]
    time.sleep(15.0)   # the reach carries the record's current (54.2)
    mn, mx = r["min"], r["max"]
    # short lines straight across every side of the box, every 2 m (4 m out, 4 m in); each side named by the river's direction:
    # inflow = its outward normal against the current (dot < -0.5), outflow = with it (> 0.5), else a bank side
    def side_name(nx, nz):
        dt = nx * d[0] + nz * d[1]
        return "inflow" if dt < -0.5 else ("outflow" if dt > 0.5 else "bank")
    lines = {}
    x0, x1, z0, z1 = mn[0], mx[0] + 1, mn[2], mx[2] + 1
    for xx in range(int(x0) + 1, int(x1), 2):
        lines[f"{side_name(0, -1)}@zmin x{xx}"] = line([xx + 0.5, z0 - 4.0], [xx + 0.5, z0 + 4.0])
        lines[f"{side_name(0, 1)}@zmax x{xx}"] = line([xx + 0.5, z1 + 4.0], [xx + 0.5, z1 - 4.0])
    for zz in range(int(z0) + 1, int(z1), 2):
        lines[f"{side_name(-1, 0)}@xmin z{zz}"] = line([x0 - 4.0, zz + 0.5], [x0 + 4.0, zz + 0.5])
        lines[f"{side_name(1, 0)}@xmax z{zz}"] = line([x1 + 4.0, zz + 0.5], [x1 - 4.0, zz + 0.5])
    # upstream of the inflow edge, looking downstream across it
    cx, cz = 0.5 * (x0 + x1), 0.5 * (z0 + z1)   # the box centre (the reach is whole tiles round the site)
    inflow = [cx - d[0] * 0.5 * (x1 - x0), cz - d[1] * 0.5 * (z1 - z0)]
    yaw = math.degrees(math.atan2(d[1], d[0]))
    # 16 m over the water (a 5 m camera sat inside the falling-stage world's banks: half the frame black), 10 m upstream, looking down
    cam = {"x": inflow[0] - d[0] * 10.0, "y": level + 16.0, "z": inflow[1] - d[1] * 10.0, "yaw": yaw, "pitch": -42.0}
    camera_set(api, cam); time.sleep(2.0)
    return cam, lines, {"follow_before": info_follow, "reach": {k: r.get(k) for k in ("id", "min", "max", "inflow_columns", "level_only_columns")}, "site": c,
                        "level": level, "dir": d}, 1, "a simulated reach of the river, the record's river flowing in (58.5)"


def setup_band(api):
    V = [160.0, 18.5, 684.0]
    api.debug("water_av_realtime", {"on": True})
    api.debug("water_locality", {"test_viewer": V})
    camera_set(api, {"x": V[0], "y": V[1], "z": V[2], "yaw": 90.0, "pitch": -8.0})
    api.post("/api/debug/water_av_shore_follow", {"on": True})
    t0 = time.time(); st = {}
    while time.time() - t0 < 30:
        st = api.post("/api/debug/water_av_shore_follow", {})
        if st.get("band_id"): break
        time.sleep(0.5)
    if not st.get("band_id"): raise SystemExit(f"no band: {st}")
    time.sleep(6.0)
    st = api.post("/api/debug/water_av_shore_follow", {})
    mn, mx = st["min"], st["max"]
    lines = {}
    for zz in range(int(mn[2]) + 1, int(mx[2]), 2):   # every 2 m across the band's depth (the surf zone included)
        lines[f"west@z{zz}"] = line([mn[0] - 4.0, zz + 0.5], [mn[0] + 4.0, zz + 0.5])
        lines[f"east@z{zz}"] = line([mx[0] - 4.0, zz + 0.5], [mx[0] + 4.0, zz + 0.5])
    # high over the band's west side, looking down across it (the first pose, 24 m up and 7 m inland, showed sand with the band on the horizon)
    cam = {"x": mn[0] + 2.0, "y": 30.0, "z": mn[2] + 2.0, "yaw": 90.0, "pitch": -58.0}
    camera_set(api, cam); time.sleep(2.0)
    return cam, lines, {"band": {k: st.get(k) for k in ("band_id", "min", "max", "swell_columns")}, "viewer": V}, 8, \
        "the shore band near the player, its west side edge in view (55.5 / 58.9)"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seam", required=True, choices=list(BENCH))
    ap.add_argument("--tag")
    ap.add_argument("--seconds", type=float, default=9.0)
    ap.add_argument("--crop", default="954:560:243:60")
    ap.add_argument("--measure-only", action="store_true")
    a = ap.parse_args()
    window, port = BENCH[a.seam]
    tag = a.tag or f"w58_edge_{a.seam}"
    ff = shutil.which("ffmpeg")
    api = Api(f"http://127.0.0.1:{port}"); api.wait_status(900)
    try: api.debug("editor_panels", {"item_equipper": False, "tool_panels": False})
    except Exception as e: print("editor_panels:", e)
    was = api.debug("water_ripples", {"shape": False}).get("edge_blend", {})
    out = {"seam": a.seam, "bench": {"patch": "WaterBench_RiverCarve", "reach": "WaterBench_RiverFallOn", "band": "WaterBench_Coast"}[a.seam],
           "window": window, "blend_before": was}
    try:
        cam, lines, info, snaps, what = {"patch": setup_patch, "reach": setup_reach, "band": setup_band}[a.seam](api)
        out.update({"camera": cam, "info": info, "lines": {k: [v[0], v[-1]] for k, v in lines.items()}})
        out["measure"] = measure(api, lines, snaps)
        if a.seam == "reach":   # aim at the measured inflow crossing: 6 m upstream of it, 24 m up (clear of banks and trees), looking down
            inf = [r for r in out["measure"]["off"]["rows"] if r["line"].startswith("inflow")]
            if inf:
                d = info["dir"]; at = inf[0]["at"]
                cam = {"x": at[0] - d[0] * 6.0, "y": info["level"] + 24.0, "z": at[1] - d[1] * 6.0, "yaw": cam["yaw"], "pitch": -62.0}
                out["camera"] = cam
        if not a.measure_only:
            out["takes"] = []
            for on in (False, True):
                blend(api, on); camera_set(api, cam); time.sleep(0.5)
                raw = EV / f"{tag}_{'on' if on else 'off'}_raw.mp4"
                rec = record(ff, window, a.seconds, raw); t0 = time.time(); fr = []
                while rec.poll() is None: fr.append(fps(api)); time.sleep(0.5)
                live = [v["id"] for v in volumes(api) if v.get("is_patch") or v.get("is_reach") or v.get("is_band") or not v.get("asleep", True)]
                m = out["measure"]["on" if on else "off"]
                label = (f"EDGE BLEND {'ON' if on else 'OFF'} - {what}\n"
                         f"step at the edge: max {m['step_mm_max']} mm, median {m['step_mm_median']} mm over {m['crossings']} crossings"
                         f" | {min([f for f in fr if f] or [0]):.0f}-{max([f for f in fr if f] or [0]):.0f} fps")
                srt = EV / f"{tag}_{'on' if on else 'off'}.srt"
                write_srt(srt, [(0.0, label)], a.seconds)
                caption(ff, raw, srt, EV / f"{tag}_{'on' if on else 'off'}.mp4", a.crop)
                raw.unlink(missing_ok=True)
                out["takes"].append({"on": on, "fps": fr, "live_volumes_after": live})
            subprocess.run([ff, "-y", "-loglevel", "error", "-i", f"{tag}_off.mp4", "-i", f"{tag}_on.mp4", "-filter_complex",
                            "[0:v][1:v]hstack=inputs=2[v]", "-map", "[v]", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "21",
                            f"{tag}_side_by_side.mp4"], check=True, cwd=str(EV))
    finally:
        api.debug("water_ripples", {"edge_blend": {"on": bool(was.get("on", False))}, "shape": False})
        if a.seam == "band":
            api.post("/api/debug/water_av_shore_follow", {"on": False}); api.debug("water_locality", {"clear_test_viewer": True})
        if a.seam == "reach":
            fb = (out.get("info") or {}).get("follow_before") or {}
            if "on" in fb: api.debug("water_av_river_follow", {"on": bool(fb["on"])})
            for v in volumes(api):
                if v.get("is_reach"): api.debug("water_av_river_reach", {"release": v["id"]})
        if a.seam == "patch": api.debug("clear_dynamics")
    (EV / f"{tag}.json").write_text(json.dumps(out, indent=1))
    print("wrote", EV / f"{tag}.json")


if __name__ == "__main__":
    main()
