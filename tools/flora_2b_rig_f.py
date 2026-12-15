#!/usr/bin/env python3
"""Rig F (docs/TreeSystemPlan.md §7.4, phase 2b): passable plant matter, L4 -- the live player walks into each object.

One chunk of the FloraLab world (flat ground, top y = 16.5 m -- measured -- lanes empty above it before the run). Five lanes along +x, 5 m apart in z; the
player starts at x = 4 and holds MoveForward for 6 s toward an object centred at x = 10:
  lane fern  (z = 4)  : a patch of male_fern (the model, age 6) at x 9..11
  lane bush  (z = 9)  : a hazel (age 15) at (10, 11.0): the lane passes 2.0 m from its stem, through its leaves, clear of
                        its LOG limbs (solid by design). Runs 1 (1.2 m off) and 2 (1.8 m off, with the stamp's voxel
                        rounding) let a LOG limb voxel reach the player's body edge and stop it -- correctly; the
                        pure-leaf lane below proved leaves themselves pass (p2b_rig_f_run1/run2.txt)
  lane reeds (z = 14) : a bed of common_reed (age 3) at x 9..11
  lane trunk (z = 19) : an oak (age 60) at (10, 19): straight into the trunk
  lane pillar(z = 24) : a Stone pillar (fill API, 1 x 3 x 1 m) at x 10 -- the control
  lane leafwall (z 29): a block of pure Leaf (fill API, x 10..11, y 17..18, z 28..30) -- §7.4's "a 1 m block full of
                        leaves", as a physics control: no wood anywhere, so a stop could only be the leaves
PREDICTION (written before the run, docs/evidence/flora/p2b_rig_f.txt): fern, bush and reeds lanes end at x >= 13.5;
trunk and pillar lanes are stopped at x <= 9.76 -- the pillar's face (x 10) minus the controller's 0.25 m half-width.
(Run 1 predicted <= 9.7, forgetting the half-width; the pillar stopped the player at 9.75.) Each passable lane also
reports the plant voxels the player's body sweeps (|dz| < 0.25 m, 0.05 .. 1.9 m above ground) and the highest feet y on
the lane: plant voxels swept with the feet staying on the ground (<= 16.6) = the player went THROUGH the plants -- a
solid plant under the step height would be stepped ONTO (feet up), a taller one would stop the player. (Run 3 counted
only >= 0.44 m: the ferns sweep 0 there -- they are below the step height where the lane runs.)

Provenance: every plant is phyxel_floraforge --species ... (core/voxfound/FloraModel) output, stamped by the engine's
own spawn_template (no hand-placed plant voxels); the pillar is the engine's fill API (a control, not a plant). Each
object's material is READ BACK from the world before walking. Engine: build/editor/Release/phyxel.exe --project
<FloraLab> --port 8471.
"""
import json
import os
import subprocess
import sys
import time
import urllib.parse
import urllib.request

API = "http://127.0.0.1:8471"
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
OUTDIR = os.path.join(REPO, "resources", "templates_g8", "flora_preview")
CLI = os.path.join(REPO, "build", "Release", "phyxel_floraforge.exe")
GROUND = 16.5   # measured: cube y 15 solid Dirt, cube y 16 = 256 Grass voxels (half a cube) everywhere in the lanes


def call(method, path, body=None, timeout=60):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(API + path, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode() or "{}")


def cube(x, y, z):
    """The 1 m cube at (x, y, z): its solid-voxel count and material, read from the world."""
    r = call("GET", "/api/world/voxel?" + urllib.parse.urlencode({"x": x, "y": y, "z": z}))
    vf = r.get("voxfound", {})
    return {"material": vf.get("material", r.get("material")), "solid_voxels": vf.get("solid_voxels", 0)}


def make(name, species, age, seed):
    out = os.path.join(OUTDIR, name + ".voxel")
    r = subprocess.run([CLI, "--species", species, "--age", str(age), "--seed", str(seed), "--out", out],
                       capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(out):
        raise RuntimeError(f"{name}: {r.stderr or r.stdout}")
    return out


def stem_offset(path):
    """The plant's stem cell in template coordinates: a model .voxel's origin comment, else the footprint centre."""
    xs = zs = 0
    origin = None
    for ln in open(path, encoding="utf-8"):
        t = ln.split()
        if ln.startswith("# origin"):
            origin = (int(t[2]), int(t[3]), int(t[4]))
        if not t or t[0] not in ("B", "V"):
            continue
        x, z = int(t[1]), int(t[3])
        sx, sz = (int(t[4]), int(t[6])) if t[0] == "B" else (1, 1)
        xs, zs = max(xs, x + sx), max(zs, z + sz)
    if origin:   # the stem cell is file cell (-origin): its centre column, its bottom face
        return (-origin[0] + 0.5) / 8.0, -origin[1] / 8.0, (-origin[2] + 0.5) / 8.0
    return xs / 16.0, 0.0, zs / 16.0


def spawn_at_stem(name, path, sx, sz):
    ox, oy, oz = stem_offset(path)
    r = call("POST", "/api/world/template", {"name": name, "position": {"x": sx - ox, "y": GROUND - oy, "z": sz - oz},
                                              "static": True, "snap": False}, timeout=120)
    if not r.get("success"):
        raise RuntimeError(f"{name}: {r}")


def walk(z, seconds=6.0):
    call("POST", "/api/input/inject", {"release_all": True})
    call("POST", "/api/entity/move", {"id": "player", "position": {"x": 4.0, "y": GROUND + 1.0, "z": z}})
    call("POST", "/api/camera", {"control_scheme": "fps", "yaw": 0, "pitch": -10})
    time.sleep(1.0)
    call("POST", "/api/input/inject", {"keys": ["MoveForward"], "hold": seconds})
    track = []
    t0 = time.time()
    while time.time() - t0 < seconds + 1.0:
        p = call("POST", "/api/character/player_state", {}).get("position", {})
        track.append((round(time.time() - t0, 2), p.get("x"), p.get("z"), p.get("y")))
        time.sleep(0.25)
    call("POST", "/api/input/inject", {"release_all": True})
    return track


def main():
    log = []
    say = lambda s: (print(s), log.append(s))
    say("PREDICTION: fern, bush, reeds, leafwall lanes end at x >= 13.5; trunk and pillar lanes stop at x <= 9.76")
    os.makedirs(OUTDIR, exist_ok=True)
    plants = []
    for i, (sx, sz) in enumerate([(9.0, 4.0), (9.5, 3.9), (10.0, 4.1), (10.5, 4.0), (11.0, 3.95)]):   # stems ON the lane
        plants.append((f"rf_fern{i}", "male_fern", 6, 11 + i, sx, sz))
    plants.append(("rf_hazel", "hazel", 15, 5, 10.0, 11.0))
    for i, (sx, sz) in enumerate([(9.2, 13.7), (9.9, 14.3), (10.5, 13.8), (11.1, 14.2), (10.2, 14.0)]):
        plants.append((f"rf_reed{i}", "common_reed", 3, 21 + i, sx, sz))
    plants.append(("rf_oak", "oak", 60, 3, 10.0, 19.0))
    lanes = {"fern": 4.0, "bush": 9.0, "reeds": 14.0}
    swept = {k: 0 for k in lanes}
    for name, sp, age, seed, sx, sz in plants:
        path = make(name, sp, age, seed)
        spawn_at_stem(name, path, sx, sz)
        # the plant voxels the player's body sweeps in each lane (from the file stamped, at its world placement)
        ox, oy, oz = stem_offset(path)
        for ln in open(path, encoding="utf-8"):
            t = ln.split()
            if not t or t[0] != "B":
                continue
            x, y, z, bx, by, bz = map(int, t[1:7])
            for i in range(bx):
                for j in range(by):
                    for k in range(bz):
                        wy = (y + j + 0.5) / 8.0 - oy
                        wz = sz - oz + (z + k + 0.5) / 8.0
                        wx = sx - ox + (x + i + 0.5) / 8.0
                        if not (0.05 < wy < 1.9 and 8.0 < wx < 12.5):
                            continue
                        for lane, lz in lanes.items():
                            if abs(wz - lz) < 0.25:
                                swept[lane] += 1
        say(f"stamped {name} ({sp}, age {age}, seed {seed}) stem at ({sx}, {sz}) from {os.path.relpath(path, REPO)}")
    # the control pillar: the engine's fill API (async) -- verified by reading voxels back below
    call("POST", "/api/world/fill", {"x1": 10, "y1": 16, "z1": 24, "x2": 10, "y2": 18, "z2": 24, "material": "Stone"})
    call("POST", "/api/world/fill", {"x1": 10, "y1": 17, "z1": 28, "x2": 11, "y2": 18, "z2": 30, "material": "Leaf"})
    time.sleep(3.0)
    # read the world back: what is ACTUALLY in the cube each lane walks through (chest-height cube y 17, at x 10)
    for lane, z in [("fern", 4), ("bush", 9), ("reeds", 14), ("trunk", 19), ("pillar", 24), ("leafwall", 29)]:
        say(f"read back lane {lane}: cube (10, 16, {z}) {cube(10, 16, z)}; cube (10, 17, {z}) {cube(10, 17, z)}")
    if not call("GET", "/api/entities").get("entities"):
        pass
    try:
        call("POST", "/api/entity/spawn", {"type": "animated", "position": {"x": 4.0, "y": GROUND + 1.0, "z": 4.0}, "id": "player"})
    except Exception as e:  # already present
        say(f"spawn player: {e}")
    time.sleep(2.0)
    results, feet = {}, {}
    for lane, z in [("fern", 4.0), ("bush", 9.0), ("reeds", 14.0), ("trunk", 19.0), ("pillar", 24.0), ("leafwall", 29.0)]:
        tr = walk(z)
        xs = [p[1] for p in tr if p[1] is not None]
        results[lane] = max(xs) if xs else None
        feet[lane] = max((p[3] for p in tr if p[3] is not None and p[1] is not None and 8.0 < p[1] < 12.5), default=None)
        say(f"lane {lane} (z {z}): max x {results[lane]}; track {tr[::4]}")
    ok = (all(results[k] is not None and results[k] >= 13.5 for k in ("fern", "bush", "reeds", "leafwall")) and
          all(results[k] is not None and results[k] <= 9.76 for k in ("trunk", "pillar")) and
          all(swept[k] > 0 for k in ("fern", "bush", "reeds")) and
          all(feet[k] is not None and feet[k] <= GROUND + 0.1 for k in ("fern", "bush", "reeds", "leafwall")))
    say(f"plant voxels swept by the player's body per passable lane: {swept}")
    say(f"highest feet y while crossing x 8 .. 12.5 (ground {GROUND}): {feet}")
    say("RESULT: " + ("PASS" if ok else "FAIL") + f" {results}")
    with open(os.path.join(REPO, "docs", "evidence", "flora", "p2b_rig_f.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(log) + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
