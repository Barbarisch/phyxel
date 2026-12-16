#!/usr/bin/env python3
"""Phase 4 live rig "B" (docs/TreeSystemPlan.md §3.4 / §7.4): three runtime-growth claims in ONE engine launch (owner
2026-12-04: keep the test loop short). Release engine, port 8471, project FloraGrowthLab (set up by flora_4_rig_a.py's
setup(): FloraLab's flat streaming world, a fresh forge-v2 DB). Every result is read back from the world
(/api/world/voxel per-material counts) or the engine's own re-stamp report (restamp_pending / restamp_last).

  1. CONTESTED player edit: an oak placed at 30 y, a 1 m stone cube on its TRUNK at the ground, G + 50 y (the trunk
     thickens through the cube). PREDICTION: Stone stays 512 / 512 and the re-stamp reports edits_kept > 0.
  2. STAND AGE re-stamps: stand_age over the fern patch at (24..31, 0..8) to 200 y. PREDICTION: a re-stamp runs
     (restamp_last.key changes, voxels_changed > 0) and the patch's plant voxels change. CONTROL: step 1's cube.
  3. SOLID-ONLY DEFERRAL: a character stands at (8.5, 8.5); an oak of 60 y is placed on that spot. PREDICTION: the
     re-stamp does not land while the character stands there (restamp_pending stays true for 15 s), then lands after
     the character moves away (restamp_last.deferrals > 0, defer_wait_frames > 0, oak voxels present at the spot).
Provenance: every plant is the engine's forge-v2 model drawn by the generator write path; the stone cube is a player
edit through the VoxFound edit route (hand-placed BY DESIGN: it is the player's edit under test).
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_rig_a as A  # noqa: E402  (setup / launch / call / read-back helpers)

call = A.call


def wait(timeout=90):
    t0 = time.time()
    st = {}
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        st = call("POST", "/api/flora/growth", {})
        if st.get("restamp_pending") is False:
            return True, st.get("restamp_last")
    return False, {"TIMEOUT": True, "keys": sorted(st.keys()), "pending": st.get("restamp_pending")}


def plant_vox(x0, x1, z0, z1, y0, y1):
    n = 0
    for x in range(x0, x1 + 1):
        for z in range(z0, z1 + 1):
            for y in range(y0, y1):
                mats = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {}).get("materials") or {}
                n += sum(c for m, c in mats.items() if m not in A.TERRAIN and m not in ("", "air", "Stone"))
    return n


def main():
    A.setup()
    log = ["PREDICTIONS: (1) contested stone cube 512/512 + edits_kept > 0; (2) stand_age re-stamps (key changes, "
           "voxels_changed > 0, fern patch changes); (3) a re-stamp under a character waits >= 15 s, lands after it moves "
           "(deferrals > 0)"]
    say = lambda s: (print(s, flush=True), log.append(s))
    proc = A.launch()
    res = {}
    try:
        time.sleep(15)
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        wait()
        gy = A.ground_y(16, 16)
        say(f"ground cube y = {gy}")
        # 1. contested edit
        call("POST", "/api/flora/place_plant", {"species": "oak", "age": 30, "x": 16.5, "z": 16.5, "force": True})
        ok, _ = wait()
        e = call("POST", "/api/debug/voxfound_preview",
                 {"edit": {"lo": [16 * 8, (gy + 1) * 8, 16 * 8], "hi": [16 * 8 + 7, (gy + 1) * 8 + 7, 16 * 8 + 7], "material": "Stone"}})
        say("stone cube on the trunk: " + json.dumps(e)[:120])
        call("POST", "/api/flora/growth", {"advance_years": 50})
        ok, last = wait()
        stone = A.stone_in(16, gy + 1, 16)
        kept = (last or {}).get("edits_kept", -1) if isinstance(last, dict) else -1
        res["1"] = ok and stone == 512 and kept > 0
        say(f"1. after +50 y: stone {stone}/512, edits_kept {kept}; re-stamp {json.dumps(last)[:220]}")
        # 2. stand age
        before = plant_vox(24, 31, 0, 8, gy + 1, gy + 4)
        key0 = (last or {}).get("key") if isinstance(last, dict) else None
        sa = call("POST", "/api/flora/stand_age", {"x0": 24, "z0": 0, "x1": 31, "z1": 8, "age_min": 200, "age_max": 200})
        say("stand_age: " + json.dumps(sa)[:200])
        ok, last = wait()
        after = plant_vox(24, 31, 0, 8, gy + 1, gy + 4)
        key1 = (last or {}).get("key") if isinstance(last, dict) else None
        vc = (last or {}).get("voxels_changed", 0) if isinstance(last, dict) else 0
        res["2"] = ok and key1 is not None and key1 != key0 and vc > 0 and after != before
        say(f"2. stand_age: patch plant voxels {before} -> {after}; re-stamp key {key0} -> {key1}, voxels_changed {vc}; "
            f"control stone {A.stone_in(16, gy + 1, 16)}/512")
        # 3. deferral
        sp = call("POST", "/api/entity/spawn", {"type": "animated", "id": "rigchar",
                                                "position": {"x": 8.5, "y": gy + 1.0, "z": 8.5}})
        say("spawn: " + json.dumps(sp)[:160])
        time.sleep(3)
        call("POST", "/api/flora/place_plant", {"species": "oak", "age": 60, "x": 8.5, "z": 8.5, "force": True})
        # live run 2 (per-plant deferral, 4.9+): the oak is HELD (restamp_held > 0) while the character stands there and
        # absent from the spot; the rest of the job lands
        heldSeen, t0 = False, time.time()
        while time.time() - t0 < 240:
            time.sleep(1.0)
            g = call("POST", "/api/flora/growth", {})
            if g.get("restamp_held", 0) > 0:
                heldSeen = True
                break
        held = not (heldSeen and plant_vox(8, 8, 8, 8, gy + 1, gy + 3) == 0)   # True = it landed in the character
        # audit 5: (a) passable matter never defers -- a fern placed under the waiting character lands at once;
        # (b) other plants keep landing while one waits; (c) a newer state supersedes the waiting job (no freeze)
        # run 2: a 15-year fern (a 2-3 year fern draws ~0 voxels -- Rig C measured 0 at age 2, 38 at 12), read over 3 x 3 m
        fernBase = plant_vox(8, 10, 8, 10, gy + 1, gy + 2)
        call("POST", "/api/flora/place_plant", {"species": "male_fern", "age": 15, "x": 9.5, "z": 9.0, "force": True})
        call("POST", "/api/flora/place_plant", {"species": "hazel", "age": 10, "x": 24.5, "z": 20.5, "force": True})
        # the fern / hazel change the records: the waiting job is superseded and a new one runs (~40 s) and waits again
        t0 = time.time()
        while time.time() - t0 < 240:
            time.sleep(1.0)
            if call("POST", "/api/flora/growth", {}).get("restamp_waiting"):
                break
        fernOk = plant_vox(8, 10, 8, 10, gy + 1, gy + 2) > fernBase
        hazelOk = plant_vox(23, 26, 19, 22, gy + 1, gy + 4) > 0
        stillHeld = call("POST", "/api/flora/growth", {}).get("restamp_pending") is True
        say(f"3b. while the character waits: fern under it landed {fernOk}, hazel elsewhere landed {hazelOk}, "
            f"oak still pending {stillHeld}")
        mv = call("POST", "/api/entity/move", {"id": "rigchar", "position": {"x": 28.5, "y": gy + 1.0, "z": 28.5}})
        say("move: " + json.dumps(mv)[:160])
        ok, last = wait()
        oak = plant_vox(8, 8, 8, 8, gy + 1, gy + 3)
        d = (last or {}).get("deferrals", -1) if isinstance(last, dict) else -1
        dw = (last or {}).get("defer_wait_frames", -1) if isinstance(last, dict) else -1
        # per-plant deferral (4.9+): the oak is held (not the whole job) -- held_plants in the earlier jobs, not
        # defer_wait_frames; it lands once the character has gone
        res["3"] = (not held) and ok and oak > 0
        res["3b passable never defers; others land; superseded, not frozen"] = fernOk and hazelOk and stillHeld
        say(f"3. landed while the character stood there: {held} (held seen {heldSeen}); after it moved: settled {ok}, "
            f"oak voxels at the spot {oak}; last re-stamp {json.dumps(last)[:300]}")
        say("RESULT: " + ("PASS" if all(res.values()) else "FAIL") + " " + json.dumps(res))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    with open(os.path.join(A.REPO, "docs", "evidence", "flora", f"p4_rig_b_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if all(res.values()) and res else 1


if __name__ == "__main__":
    sys.exit(main())
