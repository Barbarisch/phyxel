#!/usr/bin/env python3
"""Phase 4 live rigs C (growth modes), D (life and death) and g4 (glow light ids) -- docs/TreeSystemPlan.md §7.4 -- in
TWO engine launches (owner 2026-12-04: keep the loop short): launch 1 runs every step, launch 2 is Rig C's reload.
Release engine, port 8471, FloraGrowthLab (fresh forge-v2 DB via flora_4_rig_a.setup()). Voxels are read back per
1 m cube (/api/world/voxel per-material counts); ages / states from /api/flora/state; lights from /api/lights.

PREDICTIONS (written before the run):
 Rig C (chunk x 0..31): oak 20 y (16.5, 16.5), hazel 5 y (6.5, 26.5), male fern 2 y (26.5, 26.5), CONTROL pinned
   oak 40 y (6.5, 6.5).
   C1 frozen, day 100 -> 110: no plant's voxels change, ages unchanged.
   C2 clock 1 y/day, day 110 -> 120: oak / hazel / fern ages +10 (pinned +0); back to 115 then 120: no change;
      121: +1 more.
   C3 scripted, advance 25 y over a rectangle holding only the hazel: hazel age +25 and its voxels change; the
      others' voxels are identical.
   C4 switch to frozen at the same G: no re-stamp, voxels identical.
   C5 save, quit, relaunch: every plant's voxels identical to before the save.
 Rig D (chunk x 32..63, placed after Rig C): oak 1 60 y (34.5, 6.5) notched 0.3 (< kill 0.5), oak 2 60 y
   (60.5, 6.5) notched 0.8, fly agaric (47.5, 16.5) placed young, CONTROL pinned oak 40 y (34.5, 26.5). Scripted
   advances over D's chunk +0.02 / +0.1 / +1 / +1 / +1 / +1 / +1 / +5 / +10 / +20 y:
   oak 1 stunted, voxels identical at every step; oak 2 dead at once and (its first generation) decay stage never
   decreases, its voxels never increase, and from decay stage 6 nothing stands at or above the 1 m notch (§3.2); the
   fungus dies, goes and comes back as a later generation; the pinned oak's voxels never change.
 g4 (chunk x 32..63): an enchanted oak 50 y at (56.5, 26.5): its flora lights (<= 4) keep the SAME ids across
   +30 y (a stage change).
Provenance: every plant is the engine's forge-v2 model drawn by the generator write path (no hand-placed voxels).
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flora_4_rig_a as A  # noqa: E402

call = A.call
LOG = []
RES = {}


def say(s):
    print(s, flush=True)
    LOG.append(s)


def wait(timeout=90):
    t0 = time.time()
    st = {}
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        st = call("POST", "/api/flora/growth", {})
        if st.get("restamp_pending") is False:
            return True, st.get("restamp_last")
    return False, {"TIMEOUT": True, "pending": st.get("restamp_pending")}


def vox(cx, cz, r, y0, y1, above=None):
    """Plant voxels in the 1 m cubes within r of (cx, cz) between y0..y1 (cubes); above: only cubes y >= above."""
    n = 0
    for x in range(int(cx) - r, int(cx) + r + 1):
        for z in range(int(cz) - r, int(cz) + r + 1):
            for y in range(above if above is not None else y0, y1):
                mats = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {}).get("materials") or {}
                n += sum(c for m, c in mats.items() if m not in A.TERRAIN and m not in ("", "air", "Stone"))
    return n


OAK_MATS = ("Log", "Twig", "Leaf")   # audit 5: oak 2's OWN materials -- neighbours (ferns, herbs) keep growing for years


def oak_vox(cx, cz, r, y0, y1):
    n = 0
    for x in range(int(cx) - r, int(cx) + r + 1):
        for z in range(int(cz) - r, int(cz) + r + 1):
            for y in range(y0, y1):
                mats = call("GET", f"/api/world/voxel?x={x}&y={y}&z={z}").get("voxfound", {}).get("materials") or {}
                n += sum(mats.get(m, 0) for m in OAK_MATS)
    return n


def state(x, z):
    return call("POST", "/api/flora/state", {"x": x, "z": z})


C_PLANTS = {"oak": (16.5, 16.5, 5, 18), "hazel": (6.5, 26.5, 3, 6), "fern": (26.5, 26.5, 1, 2), "pinned": (6.5, 6.5, 5, 18)}
# run 2 (2026-12-04): oak 1 / oak 2 26 m apart (run 1: oak 2's REGROWN crown reached oak 1's box at +200 y)
D_PLANTS = {"oak1": (34.5, 6.5, 5, 20), "oak2": (60.5, 6.5, 5, 20), "agaric": (47.5, 16.5, 0, 1), "pinnedD": (34.5, 26.5, 5, 18)}


def counts(plants, gy):
    return {k: vox(x, z, r, gy, gy + 1 + h) for k, (x, z, r, h) in plants.items()}


def ages(plants):
    return {k: round(state(x, z).get("age", -1), 3) for k, (x, z, r, h) in plants.items()}


def flora_lights(cx, cz, rad=10.0):
    out = {}
    for pl in call("GET", "/api/lights").get("point_lights", []):
        p = pl["position"]
        if (p["x"] - cx) ** 2 + (p["z"] - cz) ** 2 <= rad * rad:
            out[pl["id"]] = (round(p["x"], 2), round(p["y"], 2), round(p["z"], 2))
    return out


def run_main():
    A.setup()
    proc = A.launch()
    try:
        time.sleep(15)
        call("POST", "/api/daynight/set", {"paused": True, "dayNumber": 100})
        call("POST", "/api/flora/growth", {"mode": "frozen"})
        gy = A.ground_y(16, 16) + 1   # first air cube above the ground
        say(f"first air cube y = {gy}")
        place = [("oak", 20, *C_PLANTS["oak"][:2], False), ("hazel", 5, *C_PLANTS["hazel"][:2], False),
                 ("male_fern", 2, *C_PLANTS["fern"][:2], False), ("oak", 40, *C_PLANTS["pinned"][:2], True),
                 ]
        for sp, age, x, z, pin in place:
            r = call("POST", "/api/flora/place_plant", {"species": sp, "age": age, "x": x, "z": z, "pinned": pin, "force": True})
            if "error" in r:
                say(f"place {sp}: {r}")
        ok, _ = wait()
        # ---------------- Rig C ----------------
        c0, a0 = counts(C_PLANTS, gy), ages(C_PLANTS)
        say(f"C0 frozen day 100: voxels {c0} ages {a0}")
        call("POST", "/api/daynight/set", {"dayNumber": 110})
        time.sleep(3); wait()
        c1, a1 = counts(C_PLANTS, gy), ages(C_PLANTS)
        RES["C1 frozen 10 days: nothing changes"] = c1 == c0 and a1 == a0
        say(f"C1 day 110 frozen: voxels {c1} ages {a1}")
        call("POST", "/api/flora/growth", {"mode": "clock", "years_per_day": 1})
        call("POST", "/api/daynight/set", {"dayNumber": 120})
        time.sleep(3); wait()
        c2, a2 = counts(C_PLANTS, gy), ages(C_PLANTS)
        d2 = {k: round(a2[k] - a1[k], 3) for k in a2}
        RES["C2 clock +10 days: +10 y (pinned 0)"] = all(abs(d2[k] - 10) < 1e-6 for k in ("oak", "hazel", "fern")) and d2["pinned"] == 0
        say(f"C2 day 120 clock: age deltas {d2}, voxels {c2}")
        call("POST", "/api/daynight/set", {"dayNumber": 115})
        time.sleep(2)
        call("POST", "/api/daynight/set", {"dayNumber": 120})
        time.sleep(3); wait()
        c2b, a2b = counts(C_PLANTS, gy), ages(C_PLANTS)
        RES["C2 wind back 5 + forward 5: nothing"] = c2b == c2 and a2b == a2
        call("POST", "/api/daynight/set", {"dayNumber": 121})
        time.sleep(3); wait()
        a2c = ages(C_PLANTS)
        d2c = {k: round(a2c[k] - a2b[k], 3) for k in a2c}
        RES["C2 one more day: +1 y"] = all(abs(d2c[k] - 1) < 1e-6 for k in ("oak", "hazel", "fern")) and d2c["pinned"] == 0
        say(f"C2 back 115 / fwd 120: unchanged {c2b == c2 and a2b == a2}; day 121: deltas {d2c}")
        c2c = counts(C_PLANTS, gy)
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        hx, hz = C_PLANTS["hazel"][:2]
        call("POST", "/api/flora/growth", {"advance_years": 25, "x0": int(hx) - 2, "z0": int(hz) - 2, "x1": int(hx) + 2, "z1": int(hz) + 2})
        ok, last = wait()
        c3, a3 = counts(C_PLANTS, gy), ages(C_PLANTS)
        d3 = {k: round(a3[k] - a2c[k], 3) for k in a3}
        RES["C3 regional advance: only the hazel"] = (abs(d3["hazel"] - 25) < 1e-6 and c3["hazel"] != c2c["hazel"]
                                                       and all(c3[k] == c2c[k] for k in ("oak", "fern", "pinned")))
        say(f"C3 scripted +25 y over the hazel: age deltas {d3}; voxels {c2c} -> {c3}")
        st = call("POST", "/api/flora/growth", {"mode": "frozen"})
        time.sleep(3)
        c4 = counts(C_PLANTS, gy)
        RES["C4 mode switch at the same G: nothing"] = c4 == c3 and st.get("restamp_pending") is False
        say(f"C4 switch to frozen: restamp_pending {st.get('restamp_pending')}, voxels {c4}")
        # run 3: the BASELINE of oak 2's box above 1 m before oak 2 exists (run 2: 14,352 neighbour voxels counted as "top")
        top2Base = oak_vox(D_PLANTS["oak2"][0], D_PLANTS["oak2"][1], 5, gy + 1, gy + 21)
        say(f"D oak2 box above 1 m before oak 2 is placed: {top2Base}")
        # ---------------- g4 + Rig D plants, placed NOW (run 1 placed them before Rig C's clock moved G 11 y) ----------
        call("POST", "/api/flora/growth", {"mode": "scripted"})
        for sp, age, x, z, pin in [("oak", 60, *D_PLANTS["oak1"][:2], False), ("oak", 60, *D_PLANTS["oak2"][:2], False),
                                   ("fly_agaric", 0.002, *D_PLANTS["agaric"][:2], False),
                                   ("oak", 40, *D_PLANTS["pinnedD"][:2], True), ("enchanted_oak", 50, 56.5, 26.5, False)]:
            r = call("POST", "/api/flora/place_plant", {"species": sp, "age": age, "x": x, "z": z, "pinned": pin, "force": True})
            if "error" in r:
                say(f"place {sp}: {r}")
        wait()
        L0 = flora_lights(56.5, 26.5)
        call("POST", "/api/flora/growth", {"advance_years": 30, "x0": 50, "z0": 20, "x1": 63, "z1": 31})
        wait(); time.sleep(2)
        L1 = flora_lights(56.5, 26.5)
        e0 = state(56.5, 26.5)
        RES["g4 light ids stable across a stage change"] = bool(L0) and set(L0) == set(L1) and len(L1) <= 4
        say(f"g4 enchanted oak lights before {L0} after +30 y {L1} (stage now {e0.get('stage')}, age {e0.get('age')})")
        # ---------------- Rig D ----------------
        n1 = call("POST", "/api/flora/damage", {"x": D_PLANTS["oak1"][0], "z": D_PLANTS["oak1"][1], "kind": "notch", "notch_fraction": 0.3, "height": 1.0, "dir": 0.0})
        n2 = call("POST", "/api/flora/damage", {"x": D_PLANTS["oak2"][0], "z": D_PLANTS["oak2"][1], "kind": "notch", "notch_fraction": 0.8, "height": 1.0, "dir": 0.0})
        say(f"D notch oak1 -> {n1.get('state_after')} / {n1.get('life_state')}; oak2 -> {n2.get('state_after')} / {n2.get('life_state')}")
        wait()
        rows = []
        prev = None
        for step in (0.0, 0.02, 0.1, 1.0, 2.0, 3.0, 4.0, 5.0, 5.0, 10.0, 20.0):
            if step:
                # D's chunk only (the regional advance keeps Rig C's plants where C5 compares them)
                call("POST", "/api/flora/growth", {"advance_years": step, "x0": 34, "z0": 0, "x1": 63, "z1": 20})
                wait()
            s1, s2, sf = state(*D_PLANTS["oak1"][:2]), state(*D_PLANTS["oak2"][:2]), state(*D_PLANTS["agaric"][:2])
            c = counts(D_PLANTS, gy)
            top2 = oak_vox(D_PLANTS["oak2"][0], D_PLANTS["oak2"][1], 5, gy + 1, gy + 21)   # oak matter >= 1 m (notch 1.0 m)
            row = {"step": step, "oak1": (s1.get("life_state"), c["oak1"]),
                   "oak2": (s2.get("life_state"), s2.get("decay_stage"), c["oak2"], top2, s2.get("generation")),
                   "agaric": (sf.get("life_state"), sf.get("generation"), sf.get("seed"), c["agaric"]), "pinnedD": c["pinnedD"]}
            rows.append(row)
            say(f"D +{step} y: {json.dumps(row)}")
        o1 = [r["oak1"] for r in rows]
        o2 = [r["oak2"] for r in rows]
        ag = [r["agaric"] for r in rows]
        RES["D oak1 alive+stunted, identical"] = all(s in ("alive", "stunted") for s, _ in o1) and len({v for _, v in o1}) == 1
        # oak 2's FIRST generation only (a regrown oak is a new plant: its own life)
        g0 = o2[0][4]
        dead = [r for r in o2 if r[4] == g0 and r[0] == "dead"]
        RES["D oak2 dead at once, decay never back, voxels never up"] = (
            o2[0][0] == "dead" and all(b[1] >= a[1] for a, b in zip(dead, dead[1:])) and all(b[2] <= a[2] for a, b in zip(dead, dead[1:])))
        at6 = [r for r in dead if r[1] >= 6]
        RES["D oak2 top gone above the notch from decay stage 6"] = (
            o2[0][3] > top2Base and bool(at6) and all(r[3] == top2Base for r in at6))
        say(f"D oak2 dead rows (state, decay, voxels, voxels >= 1 m, generation): {dead}")
        # the per-generation seed is floraHash(seed, generation) (FloraModel, unit-tested): a new generation = a new seed
        RES["D fungus dies, goes, regrows as a later generation"] = (
            any(st_ == "dead" for st_, *_ in ag) and any(st_ == "alive" for st_, *_ in ag) and len({g for _, g, _, _ in ag}) > 1)
        RES["D pinned control unchanged"] = len({r["pinnedD"] for r in rows}) == 1
        RES["D oak1 alive+stunted, identical"] = all(s == "stunted" for s, _ in o1) and len({v for _, v in o1}) == 1
        # ---------------- C5 save (reload in launch 2) ----------------
        sv = call("POST", "/api/debug/voxfound_preview", {"save": True}, timeout=300)
        say("save: " + json.dumps(sv)[:200])
        snap = {"C": counts(C_PLANTS, gy), "D": counts(D_PLANTS, gy), "gy": gy}
        json.dump(snap, open(os.path.join(A.REPO, "docs", "evidence", "flora", "p4_rig_cd_snapshot.json"), "w"))
        say(f"C5 snapshot before quit: {snap}")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()


def run_reload():
    snap = json.load(open(os.path.join(A.REPO, "docs", "evidence", "flora", "p4_rig_cd_snapshot.json")))
    proc = A.launch()   # NO setup(): the same project + DB
    try:
        time.sleep(15)
        wait()
        gy = snap["gy"]
        c, d = counts(C_PLANTS, gy), counts(D_PLANTS, gy)
        RES["C5 save + reload: identical"] = c == snap["C"] and d == snap["D"]
        say(f"C5 after relaunch: C {c} D {d} (saved C {snap['C']} D {snap['D']})")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:
            proc.kill()


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else "run"
    LOG.append(__doc__.split("PREDICTIONS")[1].split("Provenance")[0])
    run_main()
    run_reload()
    say("RESULTS: " + json.dumps(RES, indent=1))
    say("RESULT: " + ("PASS" if RES and all(RES.values()) else "FAIL"))
    with open(os.path.join(A.REPO, "docs", "evidence", "flora", f"p4_rig_cd_{tag}.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(LOG) + "\n")
    return 0 if RES and all(RES.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
