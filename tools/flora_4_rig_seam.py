#!/usr/bin/env python3
"""Phase 4 live Rig B -- the SEAM (docs/TreeSystemPlan.md §7.4: "the oak on a chunk border. Edit one chunk, sever a
branch, notch it, advance growth, then undo. Read the voxels back from both chunks."), plus the owner's 2026-12-08
small-tick budget check (each step here is a SMALL re-stamp: the 4 ms per-frame budget binds it).
Release engine, port 8471, project FloraGrowthLab (flora_4_rig_a.setup(): FloraLab's flat streaming world, a fresh
forge-v2 DB, no planned plants), one launch, the stress rig's memory watchdog and hard deadline.

The oak: placed at 60 y, stem at x 31.5 (chunk 0's last metre; chunk 1 starts at x 32), z 16.5. Chunk A = x 0..31,
chunk B = x 32..63 (z 0..31, the 28 m above the ground). Read-back: voxfound_preview count_box (main thread) --
every material's voxels and the GENERATOR's voxels (store == edit-layer base) per chunk; "player voxels" = their
difference.

PREDICTIONS (written before the run):
 1. the oak's crown crosses the seam: plant voxels in BOTH chunks after it is placed.
 2. the player's 1 m stone cube in A (x 31, z 18, one metre above the ground -- beside the trunk, touching the seam):
    after a sever, a notch (0.3) and +40 y: the stone is whole (512 / 512), the ONLY player voxels in A are those 512,
    B has 0, and the plant changed in BOTH chunks (the re-stamps landed on both sides of the seam).
 3. undo: no player voxel left in either chunk, the stone gone, the plant still standing on both sides (its plant
    voxels within 512 of the pre-undo count: the stone's cube returns to whatever the generator draws there).
 4. every re-stamp of the rig (place, sever, notch, +40 y) is a SMALL one: max_frame_ms <= 4 ms each (the budget).
CONTROL: the pre-sever counts (the same chunks, read the same way).
Provenance: the oak is the engine's forge-v2 model drawn by the generator write path; the stone cube is a player edit
through the VoxFound edit route (hand-placed BY DESIGN: it is the player's edit under test).
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_rig_a as A  # noqa: E402
import flora_4_stress as S  # noqa: E402  (count_box, FLORA, watchdog, deadline)

call = A.call
LOG = []


def say(s):
    print(s, flush=True)
    LOG.append(s)


def wait(timeout=240):
    t0 = time.time()
    st = {}
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        st = call("POST", "/api/flora/growth", {})
        if st.get("restamp_pending") is False:
            return True, st.get("restamp_last") or {}
    return False, {"TIMEOUT": True}


def chunk_counts(x0, x1, gy):
    b = S.count_box(x0, x1, 0, 31, gy + 1, gy + 29)
    plants = sum(c for m, c in b["generated_materials"].items() if m in S.FLORA)
    player = sum(b["materials"].values()) - sum(b["generated_materials"].values())
    return {"plant": plants, "player": player, "player_stone": b["materials"].get("Stone", 0) - b["generated_materials"].get("Stone", 0)}


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    LOG.append(__doc__.split("PREDICTIONS")[1].split("Provenance")[0])
    A.setup()
    proc = A.launch()
    S.watchdog(proc)
    S.deadline(proc, 1800)
    res, frames = {}, {}
    try:
        time.sleep(15)
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        wait()
        gy = A.ground_y(31, 16)
        say(f"ground cube y = {gy}")
        call("POST", "/api/flora/place_plant", {"species": "oak", "age": 60, "x": 31.5, "z": 16.5, "force": True})
        ok, last = wait()
        frames["place"] = last.get("max_frame_ms")
        a0, b0 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"1. placed (landed {ok}): A {a0}, B {b0}; re-stamp max frame {frames['place']} ms")
        res["1 the crown crosses the seam"] = ok and a0["plant"] > 0 and b0["plant"] > 0
        # 2. the player's stone in A, beside the trunk, touching the seam
        e = call("POST", "/api/debug/voxfound_preview",
                 {"edit": {"lo": [31 * 8, (gy + 1) * 8, 18 * 8], "hi": [31 * 8 + 7, (gy + 1) * 8 + 7, 18 * 8 + 7], "material": "Stone"}})
        say("stone: " + json.dumps(e)[:160])
        nodes = call("POST", "/api/flora/plant", {"x": 31.5, "z": 16.5}).get("nodes", 0)
        sv = call("POST", "/api/flora/damage", {"x": 31.5, "z": 16.5, "kind": "sever", "node": max(1, int(nodes) // 3)})
        ok1, l1 = wait()
        frames["sever"] = l1.get("max_frame_ms")
        nt = call("POST", "/api/flora/damage", {"x": 31.5, "z": 16.5, "kind": "notch", "notch_fraction": 0.3,
                                                "height": 1.0, "dir": 0.5})
        ok2, l2 = wait()
        frames["notch"] = l2.get("max_frame_ms")
        call("POST", "/api/flora/growth", {"advance_years": 40})
        ok3, l3 = wait()
        frames["+40 y"] = l3.get("max_frame_ms")
        a1, b1 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        stone = A.stone_in(31, gy + 1, 18)
        say(f"2. sever ({nodes} nodes, node {max(1, int(nodes) // 3)}): {json.dumps(sv)[:120]}; notch: {json.dumps(nt)[:120]}; "
            f"after +40 y: A {a1}, B {b1}, stone {stone}/512; landed {ok1} {ok2} {ok3}")
        res["2 stone whole, the only player voxels, plant changed on both sides"] = (
            ok1 and ok2 and ok3 and stone == 512 and a1["player"] == 512 and a1["player_stone"] == 512 and
            b1["player"] == 0 and a1["plant"] != a0["plant"] and b1["plant"] != b0["plant"])
        # 3. undo the stone
        u = call("POST", "/api/undo", {})
        wait()
        a2, b2 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"3. undo: {json.dumps(u)[:160]}; A {a2}, B {b2}, stone {A.stone_in(31, gy + 1, 18)}/512")
        res["3 undo: no player voxel, the plant standing on both sides"] = (
            a2["player"] == 0 and b2["player"] == 0 and A.stone_in(31, gy + 1, 18) == 0 and
            abs(a2["plant"] - a1["plant"]) <= 512 and b2["plant"] == b1["plant"] and b2["plant"] > 0)
        say(f"4. re-stamp max frames (ms): {frames}")
        res["4 every small re-stamp frame <= 4 ms"] = all(isinstance(v, (int, float)) and v <= 4.0 for v in frames.values())
        say("RESULT: " + ("PASS" if all(res.values()) else "FAIL") + " " + json.dumps(res))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()
    with open(os.path.join(A.REPO, "docs", "evidence", "flora", f"p4_rig_seam_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(LOG) + "\n")
    return 0 if res and all(res.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
