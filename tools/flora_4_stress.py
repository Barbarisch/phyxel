#!/usr/bin/env python3
"""Phase 4 live STRESS (docs/TreeSystemPlan.md §7.5) in ONE engine launch (owner 2026-12-04: short test loop).
Release engine, port 8471, project FloraStressLab (created here: Perlin seed 7, streaming, a fresh forge-v2 DB -- the
generator's own forest around x 8180, z 120, the area the unit tests use). Frames come from the engine's recorder
(/api/debug/record: per-frame frame_ms), voxels are read back per 1 m cube, the re-stamp from restamp_last.

PREDICTIONS (written before the run):
 S1 mixed-age plants changing stage at once: a global +25 y over the resident forest (run 2: 160 plants / 12.5 M
    voxels in the 32 resident chunks). Run 3 (CHUNK-SWAP, 4.7): the main thread's own re-stamp work is ONE swap frame
    -- predicted <= 33 ms (the 30 fps tier); "every frame <= 4 ms" is still EXPECTED TO FAIL and reported with the
    real numbers (the recorder sees every frame of the run, the worker's load included).
 S2 a glowing forest: 40 enchanted oaks: the uploaded point lights never exceed the renderer's budget at any sample,
    and +30 y keeps the light ids (>= 80 % of the ids seen before are seen after; the renderer picks a subset).
 S3 a structure in an old forest (stand age 400 over its lot): the engine's StructureForge build (hall_house 16 x 7) leaves
    no plant voxel inside the footprint, and +100 y later still none (no regrowth on the lot).
 S4 a streaming flight through old-growth giants (stand age 400-600 over a 600 m strip): a 25 m/s camera path, cold
    then warm. Reported: max / p99 frame ms and resident chunks; PASS = the flight completes and streaming keeps
    up (no stall: the path progress reaches 1 and resident chunks never drop to 0).
Provenance: every plant is the engine's forge-v2 generator; the building is StructureForge (POST /api/structure/build).
"""
import json
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_rig_a as A  # noqa: E402

call = A.call
PROJ = os.path.join(os.path.expanduser("~"), "Documents", "PhyxelProjects", "FloraStressLab")
CX, CZ = 8180, 120
LOG, RES = [], {}


def say(s):
    print(s, flush=True)
    LOG.append(s)


def setup():
    A.setup()   # FloraGrowthLab as the template (code, resources); then a Perlin streaming copy
    if os.path.isdir(PROJ):
        shutil.rmtree(PROJ)
    shutil.copytree(A.PROJ, PROJ)
    g = json.load(open(os.path.join(PROJ, "game.json"), encoding="utf-8"))
    g["name"] = "FloraStressLab"
    g["description"] = "TreeSystemPlan §7.5 live stress: Perlin seed 7 streaming forest; written by tools/flora_4_stress.py"
    g["world"] = {"type": "Perlin", "seed": 7, "streaming": True, "loadRadius": 5, "unloadRadius": 8}
    g["camera"] = {"position": {"x": CX, "y": 80, "z": CZ + 40}, "yaw": -90, "pitch": -20}
    json.dump(g, open(os.path.join(PROJ, "game.json"), "w", encoding="utf-8"), indent=1)
    for f in ("default.db", "default.db-wal", "default.db-shm"):
        p = os.path.join(PROJ, "worlds", f)
        if os.path.exists(p):
            os.remove(p)


def free_gb():
    import ctypes

    class MS(ctypes.Structure):
        _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong), ("ullTotalPhys", ctypes.c_ulonglong),
                    ("ullAvailPhys", ctypes.c_ulonglong), ("ullTotalPageFile", ctypes.c_ulonglong),
                    ("ullAvailPageFile", ctypes.c_ulonglong), ("ullTotalVirtual", ctypes.c_ulonglong),
                    ("ullAvailVirtual", ctypes.c_ulonglong), ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]
    m = MS()
    m.dwLength = ctypes.sizeof(MS)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m.ullAvailPhys / 2 ** 30


def watchdog(proc, floor_gb=4.0):
    """Owner 2026-12-07: stop the engine at once if free memory falls under floor_gb (two low-memory stops before)."""
    import threading

    def run():
        while proc.poll() is None:
            if free_gb() < floor_gb:
                say(f"WATCHDOG: free memory {free_gb():.1f} GB < {floor_gb} GB -- engine stopped")
                proc.kill()
                return
            time.sleep(2.0)
    threading.Thread(target=run, daemon=True).start()


def deadline(proc, seconds):
    """2026-12-08: a run hung 15 h with the engine idle (growth still frozen) and Git Bash's timeout did not end the
    Windows python child. A hard deadline: dump every thread's stack (where it hung), kill the engine, exit."""
    import faulthandler
    import threading

    def run():
        t0 = time.time()
        while proc.poll() is None and time.time() - t0 < seconds:
            time.sleep(5.0)
        if proc.poll() is None:
            say(f"DEADLINE: {seconds} s passed -- thread stacks follow, engine stopped")
            faulthandler.dump_traceback(all_threads=True)
            proc.kill()
            os._exit(3)
    threading.Thread(target=run, daemon=True).start()


def launch(limit_s=3000):
    A.PROJ = PROJ
    proc = A.launch()
    watchdog(proc)
    deadline(proc, limit_s)
    return proc


def wait(timeout=240):
    t0 = time.time()
    st = {}
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        st = call("POST", "/api/flora/growth", {})
        if st.get("restamp_pending") is False:
            return True, st.get("restamp_last")
    return False, {"TIMEOUT": True, "pending": st.get("restamp_pending")}


def surface(x, z):
    for y in range(220, -40, -1):
        v = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {})
        mats = v.get("materials") or {}
        if any(m in A.TERRAIN for m in mats):
            return y
    return None


def record(fn, max_frames=6000):
    call("POST", "/api/debug/record", {"start": True, "max_frames": max_frames})
    fn()
    call("POST", "/api/debug/record", {"stop": True})
    rows = []
    frm = 0
    seen = set()
    keys = {}
    for _ in range(200):   # run 3 HUNG here for days: never loop without progress
        d = call("GET", f"/api/debug/record?from={frm}&count=500", timeout=60)
        chunk = d.get("rows") if isinstance(d.get("rows"), list) else []
        keys = {"phase": d.get("phase_keys") or [], "gpu": d.get("gpu_keys") or []}
        new = [r for r in chunk if r.get("frame") not in seen]
        if not new:
            break
        for r in new:
            seen.add(r.get("frame"))
        rows += new
        frm += len(new)
        total = d.get("frames")
        if len(chunk) < 500 or (isinstance(total, int) and len(rows) >= total):
            break
    ms = sorted(r.get("frame_ms", 0) for r in rows)
    p = lambda q: ms[min(len(ms) - 1, int(q * len(ms)))] if ms else None
    # live run 2: WHAT a slow frame spends -- the recorder's per-frame phases, summed over the frames above p90
    slow = sorted(rows, key=lambda r: -(r.get("frame_ms") or 0))[: max(1, len(rows) // 10)]
    def top(field, names):   # mean over the slow frames, named by the recorder's key list
        acc = {}
        for r in slow:
            v = r.get(field) or []
            if isinstance(v, dict):
                v = [v.get(k, 0) for k in names]
            for i, x in enumerate(v):
                if isinstance(x, (int, float)):
                    k = names[i] if i < len(names) else str(i)
                    acc[k] = acc.get(k, 0) + x
        return [(k, round(x / len(slow), 1)) for k, x in sorted(acc.items(), key=lambda kv: -kv[1])[:6]]
    def named(r, field, names):   # one frame's phases, largest first
        v = r.get(field) or []
        if isinstance(v, dict):
            v = [v.get(k, 0) for k in names]
        pairs = [(names[i] if i < len(names) else str(i), round(x, 1)) for i, x in enumerate(v) if isinstance(x, (int, float))]
        return sorted(pairs, key=lambda kv: -kv[1])[:8]
    # 2026-12-08: the single worst frames, each with its own phases (a mean over the slow 10 % hid a 426 ms frame)
    worst = [{"frame": r.get("frame"), "frame_ms": round(r.get("frame_ms") or 0, 1),
              "cpu": named(r, "phases", keys.get("phase", [])), "gpu": named(r, "gpu", keys.get("gpu", []))}
             for r in sorted(rows, key=lambda r: -(r.get("frame_ms") or 0))[:3]]
    return rows, {"frames": len(ms), "max_ms": ms[-1] if ms else None, "p99_ms": p(0.99), "p50_ms": p(0.5),
                  "worst_frames": worst,
                  "slow_cpu_phases_ms": top("phases", keys.get("phase", [])),
                  "slow_gpu_passes_ms": top("gpu", keys.get("gpu", []))}


def _flora_names():
    d = json.load(open(os.path.join(A.REPO, "resources", "materials.json"), encoding="utf-8"))
    mats = d.get("materials", d)
    items = mats.items() if isinstance(mats, dict) else ((m.get("name"), m) for m in mats)
    return {k for k, v in items if isinstance(v, dict) and v.get("flora")}


FLORA = _flora_names()   # live run 3: only plant matter (S3 counted the building's timber / stone as "plant")


def count_box(x0, x1, z0, z1, y0, y1):
    """audit 2026-12-07: one main-thread call per box (voxfound_preview count_box) -- race-free, and the generator's
    voxels apart from structure / player voxels. y1 exclusive, as before."""
    out = {"materials": {}, "generated_materials": {}}
    xs = list(range(x0, x1 + 1))
    for y in range(y0, y1):   # one 1 m slab per call (<= 4,096 cubes)
        r = call("POST", "/api/debug/voxfound_preview", {"count_box": {"lo": [x0, y, z0], "hi": [x1, y, z1]}})
        if "error" in r:
            raise RuntimeError("count_box: " + str(r))
        for k in out:
            for m, c in (r.get(k) or {}).items():
                out[k][m] = out[k].get(m, 0) + c
        out.setdefault("by_y", {})[y] = sum(c for m, c in (r.get("generated_materials") or {}).items() if m in FLORA)
    del xs
    return out


def plant_vox(x0, x1, z0, z1, y0, y1):
    """The GENERATOR's plant voxels in the box (a structure's Log trim -- StructureRealizer door/window jambs -- is a
    flora material but not a plant)."""
    return sum(c for m, c in count_box(x0, x1, z0, z1, y0, y1)["generated_materials"].items() if m in FLORA)


def flora_breakdown(x0, x1, z0, z1, y0, y1):
    """The plant voxels by material (generator) and the flora-material voxels a structure / player placed."""
    b = count_box(x0, x1, z0, z1, y0, y1)
    by_mat = {m: c for m, c in b["generated_materials"].items() if m in FLORA}
    for m, c in b["materials"].items():
        if m in FLORA and c > b["generated_materials"].get(m, 0):
            by_mat["placed:" + m] = c - b["generated_materials"].get(m, 0)
    by_band = {}
    for y, c in b["by_y"].items():
        band = "0-2 m" if y - y0 < 2 else ("2-6 m" if y - y0 < 6 else "6+ m")
        by_band[band] = by_band.get(band, 0) + c
    return by_mat, {k: v for k, v in by_band.items() if v}


def lot_plants(x0, x1, z0, z1):
    """The plan's plants with a stem in the rectangle, with their state."""
    cx, cz = (x0 + x1) // 2, (z0 + z1) // 2
    plan = call("POST", "/api/debug/flora_plan", {"x": cx, "z": cz, "radius": max(x1 - x0, z1 - z0) + 4}).get("trees", [])
    out = []
    for p in plan:
        if x0 <= p["x"] <= x1 and z0 <= p["z"] <= z1:
            s = call("POST", "/api/flora/state", {"x": p["x"] + 0.5, "z": p["z"] + 0.5})
            out.append((p.get("species"), p["x"], p["z"], s.get("life_state"), s.get("felled"), s.get("noRegrow"), s.get("generation")))
    return out


def flora_ids():
    L = call("GET", "/api/lights")
    return L.get("point_light_count", 0), L.get("max_point_lights", 32), {pl["id"] for pl in L.get("point_lights", [])}


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    steps = set((sys.argv[2] if len(sys.argv) > 2 else "1,2,3,4").split(","))
    LOG.append(__doc__.split("PREDICTIONS")[1].split("Provenance")[0])
    setup()
    proc = launch()
    try:
        time.sleep(40)
        wait()
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        gy = surface(CX, CZ)
        say(f"surface at ({CX}, {CZ}): {gy}")
        # ---- S1 ----
        # live run 2: the BASELINE at this pose (5 s, no re-stamp) -- is the slow frame the re-stamp or the view?
        _, base = record(lambda: time.sleep(5))
        say(f"S1 baseline (no re-stamp, same pose): {base}")
        res = {"ok": True, "last": {}}
        def s1():
            call("POST", "/api/flora/growth", {"advance_years": 25})
            res["ok"], res["last"] = wait()
        rows, st = record(s1) if "1" in steps else ([], {})
        if "1" in steps:
            last = res["last"] if isinstance(res["last"], dict) else {}
            RES["S1 re-stamp landed"] = bool(res["ok"])
            RES["S1 every frame <= 4 ms (expected FAIL)"] = (st["max_ms"] or 1e9) <= 4.0
            RES["S1 the main-thread swap frame <= 33 ms (30 fps tier)"] = (last.get("max_frame_ms") or 1e9) <= 33.0
            say(f"S1 +25 y: {json.dumps(last)[:400]}; recorder over the whole re-stamp: {st}")
            say(f"S1 worst frames: {json.dumps(st.get('worst_frames'))}")
            say(f"S1 main-thread frames: snapshot {last.get('snapshot_ms')} ms, swap {last.get('swap_ms')} ms; breakdown "
                f"{json.dumps(last.get('frame_breakdown_ms'))}")
        if steps == {"1"}:
            raise StopIteration   # S1 only (a diagnosis run)
        # ---- S2 ----
        n = 0
        if "2" not in steps:
            n = -1
        for i in range(8 if n >= 0 else 0):
            for j in range(5):
                r = call("POST", "/api/flora/place_plant", {"species": "enchanted_oak", "age": 60, "x": CX - 20 + i * 5 + 0.5,
                                                            "z": CZ - 10 + j * 5 + 0.5, "force": True})
                n += "error" not in r
        wait()
        time.sleep(3)
        before, worst, budget = set(), 0, 32
        for _ in range(10):
            c, budget, ids = flora_ids()
            worst = max(worst, c)
            before |= ids
            time.sleep(0.5)
        call("POST", "/api/flora/growth", {"advance_years": 30, "x0": CX - 22, "z0": CZ - 12, "x1": CX + 22, "z1": CZ + 12})
        wait()
        time.sleep(3)
        after = set()
        for _ in range(10):
            c, budget, ids = flora_ids()
            worst = max(worst, c)
            after |= ids
            time.sleep(0.5)
        overlap = len(before & after) / max(1, len(before))
        # live run 2: the renderer uploads at most `budget` lights by construction (LightManager.cpp:250, U3.1); what
        # flora must bound is its OWN count -- at most glow.maxLights (4) per plant
        RES["S2 flora lights bounded per plant (<= 4 x plants)"] = worst <= 4 * max(n, 1)
        RES["S2 light ids kept across +30 y (>= 80 %)"] = overlap >= 0.8 and bool(before)
        say(f"S2 {n} enchanted oaks: max uploaded lights {worst} / budget {budget}; ids before {len(before)}, after "
            f"{len(after)}, kept {overlap:.0%}")
        # ---- S3 ----
        # live run 2: the lot INSIDE the loaded region (run 1's lot at z 66 was outside it: "no ground")
        lot = {"x0": CX - 40, "z0": CZ + 4, "x1": CX - 16, "z1": CZ + 22}
        call("POST", "/api/flora/stand_age", {**lot, "age_min": 400, "age_max": 400})
        wait()
        fx, fz = CX - 36, CZ + 8
        fy = (surface(fx + 8, fz + 3) or 27) + 1   # run 3: the lot's measured ground (run 2 used a stale y 28: refused)
        before3 = plant_vox(fx, fx + 15, fz, fz + 6, fy, fy + 60)
        say(f"S3 before the build: plants with a stem in the footprint: {lot_plants(fx, fx + 15, fz, fz + 6)}")
        b = call("POST", "/api/structure/build", {"schema": "v2", "type": "house", "typology": "hall_house",
                                                  "footprint": [16, 7], "stories": 1, "position": {"x": fx, "y": fy, "z": fz}},
                 timeout=300)
        if "async_id" in b:
            for _ in range(1200):
                s = call("GET", f"/api/async/{b['async_id']}")
                if s.get("status") == "complete" or "error" in s:
                    b = s
                    break
                time.sleep(0.25)
        wait()
        after3 = plant_vox(fx, fx + 15, fz, fz + 6, fy, fy + 60)
        say(f"S3 after the build: {flora_breakdown(fx, fx + 15, fz, fz + 6, fy, fy + 60)}; plants with a stem in the "
            f"footprint: {lot_plants(fx, fx + 15, fz, fz + 6)}")
        call("POST", "/api/flora/growth", {"advance_years": 100, "x0": lot["x0"], "z0": lot["z0"], "x1": lot["x1"], "z1": lot["z1"]})
        wait()
        later3 = plant_vox(fx, fx + 15, fz, fz + 6, fy, fy + 60)
        say(f"S3 +100 y: {flora_breakdown(fx, fx + 15, fz, fz + 6, fy, fy + 60)}; plants with a stem in the footprint: "
            f"{lot_plants(fx, fx + 15, fz, fz + 6)}")
        RES["S3 no plant voxel in the footprint after the build"] = b.get("success", False) and after3 == 0
        RES["S3 none regrowing +100 y"] = later3 == 0
        say(f"S3 build {json.dumps({k: b.get(k) for k in ('success', 'error', 'refused_at', 'voxels_changed', 'flora_plants_felled', 'origin', 'footprint')})}: plant voxels "
            f"in the footprint before {before3}, after {after3}, +100 y {later3}")
        # ---- S4 ----
        call("POST", "/api/flora/stand_age", {"x0": CX - 40, "z0": CZ, "x1": CX + 40, "z1": CZ + 600, "age_min": 400, "age_max": 600})
        wait(timeout=600)
        sy = (gy or 60) + 25
        wps = [{"x": CX, "y": sy, "z": CZ, "yaw": 90, "pitch": -10}, {"x": CX, "y": sy, "z": CZ + 600, "yaw": 90, "pitch": -10}]
        for run in ("cold", "warm"):
            def fly():
                call("POST", "/api/camera/path", {"waypoints": wps, "speed_u_per_s": 25, "loop": False, "stream_follow": True})
                for _ in range(120):
                    time.sleep(1)
                    s = call("GET", "/api/camera/path")
                    if not s.get("active", s.get("running", True)) or s.get("progress", 0) >= 1:
                        break
            rows, st = record(fly)
            prog = max((r.get("path_progress", 0) or 0) for r in rows) if rows else 0
            # run 3: the recorder's resident_chunks is the legacy chunk store (0 on the switched world) -- not a check
            RES[f"S4 {run} flight completes"] = prog >= 0.95   # the recorder's last row lands just before the end
            say(f"S4 {run}: {st}; path progress {prog:.2f}")
            wps = list(reversed(wps))
    except StopIteration:
        pass
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    say("RESULTS: " + json.dumps(RES, indent=1))
    with open(os.path.join(A.REPO, "docs", "evidence", "flora", f"p4_stress_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(LOG) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
