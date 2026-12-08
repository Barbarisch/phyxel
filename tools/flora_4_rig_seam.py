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
 4. every re-stamp of the rig (place, sever, notch, +40 y) is a SMALL one. RUN 2 (audit 2026-12-08: run 1 read only
    restamp_last.max_frame_ms -- the re-stamp's own snapshot / swap, not the renderer's uploads or the grass /
    occupancy work in the same or later frames): each step runs inside the frame RECORDER; the budget check is the
    worst WHOLE frame of the step vs the idle baseline's p99 -- PREDICTION: <= baseline p99 + 4 ms each.
 5. (run 2) each step is read back on its own: the sever is in the plant's record (state.severed 0 -> 1) and changes the
    plant voxels; the notch changes the record (stunted) ; +40 y changes both chunks.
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


def step(fn):
    """run fn (which starts a re-stamp) inside the frame recorder; (landed, restamp_last, recorder summary).
    Run 4: also the water block's worst frame by part (water_av_host_phases, reset before the step)."""
    out = {}
    call("POST", "/api/debug/water_av_host_phases", {"reset": True})
    def go():
        fn()
        out["ok"], out["last"] = wait()
    _, st = S.record(go, max_frames=4000)
    wp = call("POST", "/api/debug/water_av_host_phases", {})
    st["water_worst"] = wp.get("app_water_cpu_ms_worst_frame")
    say(f"   water worst frame by part: {json.dumps(st['water_worst'])[:600]}")
    return out.get("ok"), out.get("last") or {}, st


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
        if "--span-stub" in sys.argv:   # diagnosis A/B (2026-12-08): region edits leave the water spans alone
            say("SPAN STUB ON: " + json.dumps(call("POST", "/api/debug/voxfound_preview", {"span_edit_stub": True})))
        sp = call("POST", "/api/debug/water_stats", {})
        say(f"water near the rig: {json.dumps(sp)[:300]}")
        _, base = S.record(lambda: time.sleep(4.0), max_frames=2000)   # the idle baseline (no re-stamp)
        frames["idle baseline p99"] = base.get("p99_ms")
        say(f"idle baseline: p50 {base.get('p50_ms')} p99 {base.get('p99_ms')} max {base.get('max_ms')} ms")
        worst = {}
        ok, last, st = step(lambda: call("POST", "/api/flora/place_plant",
                                         {"species": "oak", "age": 60, "x": 31.5, "z": 16.5, "force": True}))
        worst["place"] = st.get("max_ms")
        a0, b0 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"1. placed (landed {ok}): A {a0}, B {b0}; worst frame {st.get('max_ms')} ms, worst frames {json.dumps(st.get('worst_frames'))[:400]}")
        res["1 the crown crosses the seam"] = bool(ok) and a0["plant"] > 0 and b0["plant"] > 0
        # 2. the player's stone in A, beside the trunk, touching the seam
        e = call("POST", "/api/debug/voxfound_preview",
                 {"edit": {"lo": [31 * 8, (gy + 1) * 8, 18 * 8], "hi": [31 * 8 + 7, (gy + 1) * 8 + 7, 18 * 8 + 7], "material": "Stone"}})
        say("stone: " + json.dumps(e)[:160])
        s0 = call("POST", "/api/flora/state", {"x": 31.5, "z": 16.5})
        okS, _, st = step(lambda: call("POST", "/api/flora/damage", {"x": 31.5, "z": 16.5, "kind": "sever", "node": 7}))
        worst["sever"] = st.get("max_ms")
        say(f"   sever worst frames: {json.dumps(st.get('worst_frames'))[:700]}")
        s1 = call("POST", "/api/flora/state", {"x": 31.5, "z": 16.5})
        aS, bS = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"2a. sever node 7: state.severed {s0.get('severed')} -> {s1.get('severed')}; A {aS}, B {bS}; worst frame {st.get('max_ms')} ms")
        okN, _, st = step(lambda: call("POST", "/api/flora/damage", {"x": 31.5, "z": 16.5, "kind": "notch", "notch_fraction": 0.3,
                                                                     "height": 1.0, "dir": 0.5}))
        worst["notch"] = st.get("max_ms")
        say(f"   notch worst frames: {json.dumps(st.get('worst_frames'))[:700]}")
        s2 = call("POST", "/api/flora/state", {"x": 31.5, "z": 16.5})
        aN, bN = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"2b. notch: life state {s1.get('life_state')} -> {s2.get('life_state')}; A {aN}, B {bN}; worst frame {st.get('max_ms')} ms")
        okG, _, st = step(lambda: call("POST", "/api/flora/growth", {"advance_years": 40}))
        worst["+40 y"] = st.get("max_ms")
        say(f"   +40 y worst frames: {json.dumps(st.get('worst_frames'))[:700]}")
        a1, b1 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        stone = A.stone_in(31, gy + 1, 18)
        say(f"2c. +40 y: A {a1}, B {b1}, stone {stone}/512; worst frame {st.get('max_ms')} ms")
        res["5 sever recorded + changed the plant; notch stunted; +40 y changed both chunks"] = (
            bool(okS and okN and okG) and s1.get("severed", 0) == s0.get("severed", 0) + 1 and
            (aS["plant"] != a0["plant"] or bS["plant"] != b0["plant"]) and s2.get("life_state") == "stunted" and
            a1["plant"] != aN["plant"] and b1["plant"] != bN["plant"])
        res["2 stone whole, the only player voxels, plant changed on both sides"] = (
            stone == 512 and a1["player"] == 512 and a1["player_stone"] == 512 and b1["player"] == 0 and
            a1["plant"] != a0["plant"] and b1["plant"] != b0["plant"])
        # 3. undo the stone
        u = call("POST", "/api/undo", {})
        wait()
        a2, b2 = chunk_counts(0, 31, gy), chunk_counts(32, 63, gy)
        say(f"3. undo: {json.dumps(u)[:160]}; A {a2}, B {b2}, stone {A.stone_in(31, gy + 1, 18)}/512")
        res["3 undo: no player voxel, the plant standing on both sides"] = (
            a2["player"] == 0 and b2["player"] == 0 and A.stone_in(31, gy + 1, 18) == 0 and
            abs(a2["plant"] - a1["plant"]) <= 512 and b2["plant"] == b1["plant"] and b2["plant"] > 0)
        p99 = base.get("p99_ms") or 0.0
        say(f"4. worst WHOLE frame per small re-stamp (ms): {worst}; idle baseline p99 {p99} ms")
        res["4 every small re-stamp's worst frame <= idle p99 + 4 ms"] = all(
            isinstance(v, (int, float)) and v <= p99 + 4.0 for v in worst.values())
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
