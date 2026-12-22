#!/usr/bin/env python3
"""look_lab.py - build the Look Lab and capture its fixed poses (docs/LookQualityPlan.md section 3).

The Look Lab is the one-chunk rig that puts every kind of lit surface in frame for each look effect
(anti-aliasing, contact shading, local-light shadows, fog, reflections, weather). It sits beside the
Lighting Lab (tools/lighting_lab.py), which stays the rig for the AMBIENT model.

PROVENANCE: everything here is a HAND-PLACED RIG (job fill_region / clear_region, a spawned door
template, a spawned item, a spawned NPC, one API point light). Nothing is generator output.

EVERYTHING IS INSIDE CHUNK (0,0,0): x 0..31, z 0..31. Flat ground is generated for chunks -1..1 so
the horizon is ground and not void, but no rig voxel is outside chunk 0.

THE WORLD IS THE 1/8 m VOXEL WORLD. The Flat ground's surface is at y = 16.5 m (cell y=16 is half
solid). The rig is specified in voxels and stands on that surface; verify reads it back through
POST /api/world/scan_micro and compares voxel counts per material per cube.

STATIONS (coordinates in whole metres; "walls y=17..20" means from the surface up to y = 21 m;
roofs are the cell y=21):

  posts      z=2 and z=5, a 1x1 Stone post 4 tall at every second x (2..30). The corridor between
             the rows runs along X. Outside it, at z = 0.375..0.625 m, a row of THIN posts (0.25 m
             square, one per metre). For: stair-stepped edges and their crawl under a camera pan;
             the thin row is the sub-pixel case at distance.
  lamps      a sealed gallery x 1..29, z 8..14 split into four bays. Each bay has one light in the
             -Z wall and a horizontal Stone bar across the bay at y=19, z=11, so the bar's shadow
             edge falls on the +Z wall. Bay 0: an API POINT light (no extent). Bays 1..3: a `glow`
             emitter 1x1, 2x2, 3x3. Predict (after P3c): penumbra width on the far wall rises with
             emitter size and is zero for the point light. Today: only the strongest area light per
             fragment has a two-endpoint filter.
  materials  z 17..18, a 2x2x2 block of each of MATERIAL_STRIP, rough to polished, then metals,
             under open sky. For: reflections, dark metals.
  bays       z 21..27, three bays open toward -Z: ROOFED (x 1..7), OPEN (x 9..15), HOLED (x 17..23,
             roof with one missing cell). A Metal and a Gold cube in each. For: weather cover, sun
             shafts (present under the hole, absent under the closed roof), metal indoors/outdoors.
  movers     x 25..30, z 21..29: a hinged door (door_wood template between two posts), an item
             dropped on a Stone pedestal, a standing character. For: every non-static surface class in one frame.

USAGE (engine running on the LookLab project; pass --api for a port other than 8090)
  python tools/look_lab.py --api http://127.0.0.1:8460 --build      # terrain + static rig
  python tools/look_lab.py --api ... --verify                        # read the world back, cell by cell
  python tools/look_lab.py --api ... --movers                        # door, item, character, point light
  python tools/look_lab.py --write-poses docs/evidence/look/p0/looklab/poses.json
  python tools/look_capture.py --base ... --poses <that file> --tag baseline --out ... --provenance ...
  python tools/perf_harness.py sample --base ... --poses <that file> --provenance ... --out ...
  python tools/look_lab.py --poses                                   # print the pose list
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

API = os.environ.get("PHYXEL_API_URL", "http://127.0.0.1:8090")

GROUND_Y = 16
WALL_LO, WALL_HI = 17, 20
ROOF_Y = 21

# Rough to polished dielectrics, then metals (materials.json roughness /
# metallic as of 2026-12-22: Wood 0.7, Slate 0.6, StoneTiles 0.55, Ice 0.05; Metal 0.4/0.8,
# Steel 0.35/0.85, Gold 0.2/0.9).
MATERIAL_STRIP = ["Stone", "Wood", "Slate", "StoneTiles", "Ice", "Metal", "Steel", "Gold"]
# NO Mirror in the rig, on purpose. One Mirror voxel anywhere switches on the planar reflection pass,
# which re-draws the scene: measured 2026-12-22 on the RTX 1000 Ada laptop at 6.2 to 18.8 ms of GPU
# frame at these poses, including inside the sealed lamp bays where the mirror is not in view
# (docs/evidence/look/p0/looklab/with_mirror/). To check that the mirror pass still works after a
# change, place one Mirror voxel by hand, look, and remove it.

POST_XS = list(range(2, 31, 2))
POST_ZS = (2, 5)

GALLERY = {"x0": 1, "x1": 29, "z0": 8, "z1": 14}
# Bay interiors (inclusive x ranges) between the outer walls (x=1, x=29) and dividers (8, 15, 22).
LAMP_BAYS = [(2, 7), (9, 14), (16, 21), (23, 28)]
LAMP_DIVIDERS = (8, 15, 22)
BAR_Y, BAR_Z = 19, 11
# Emitter cells in the -Z wall (z = GALLERY z0): (x0, x1, y0, y1) per bay; bay 0 has none.
LAMP_EMITTERS = [None, (11, 11, 18, 18), (18, 19, 18, 19), (25, 27, 18, 20)]
POINT_LIGHT = {"x": 4.5, "y": 18.5, "z": 9.5}

BAYS = {"roofed": 1, "open": 9, "holed": 17}     # name -> outer x0; each is 7 wide (x0..x0+6)
BAY_Z0, BAY_Z1 = 21, 27                           # front (open) edge z=21, back wall z=27
HOLE = (20, 24)                                   # the holed bay's missing roof cell (x, z)

DOOR_AT = {"x": 27, "y": WALL_LO, "z": 22}
DOOR_POSTS = (26, 28)
DOOR_ID = "looklab_door"
ITEM_PEDESTAL = (30, 24)                          # a 1 m Stone block so the item is not lost in the grass
ITEM_AT = {"x": 30.5, "y": 18.3, "z": 24.5}
NPC_AT = {"x": 28.5, "y": 17.0, "z": 27.5}


# ---- the static rig as data: an ordered list of fills and clears, in 1/8 m VOXEL coordinates ----

V = 8                              # voxels per metre (the world's 1/8 m foundation)
SURFACE_V = GROUND_Y * V + 4       # the Flat world's ground cell y=16 is solid for its lower half:
                                   # the walkable surface is y = 16.5 m. Everything stands on it.
TOP_CELL = 26                      # highest cell the rig owns (the firefly voxel sits in it)
TOP_V = (TOP_CELL + 1) * V - 1     # top of the volume the rig owns (cleared on every build)
THIN_POST_XS = list(range(1, 31))  # 0.25 m square posts, one per metre, at z = 0.375..0.625 m
THIN_POST_Z = (3, 4)               # voxel z range


FIREFLY = (31 * V + 4, TOP_CELL * V, 31 * V + 4)   # voxel coords of the single glow voxel


def static_ops() -> list[tuple]:
    """('fill'|'clear', x1, y1, z1, x2, y2, z2, material) in voxel units, inclusive. Later ops win.

    Station coordinates in the module docstring are whole metres; a cell range a..b there is voxels
    a*8 .. b*8+7. Anything whose bottom is the wall base starts at the ground surface instead of
    y = 17 m, so nothing floats and nothing is buried."""
    ops: list[tuple] = []

    def vbox(x1, y1, z1, x2, y2, z2):
        ylo = SURFACE_V if y1 == WALL_LO else y1 * V
        return (x1 * V, ylo, z1 * V, x2 * V + V - 1, y2 * V + V - 1, z2 * V + V - 1)

    def fill(x1, y1, z1, x2, y2, z2, mat):
        ops.append(("fill", *vbox(x1, y1, z1, x2, y2, z2), mat))

    def clear(x1, y1, z1, x2, y2, z2):
        ops.append(("clear", *vbox(x1, y1, z1, x2, y2, z2), None))

    # posts: two rows of 1 m posts, one row of 0.25 m posts
    for z in POST_ZS:
        for x in POST_XS:
            fill(x, WALL_LO, z, x, WALL_HI, z, "Stone")
    for x in THIN_POST_XS:
        ops.append(("fill", x * V + 3, SURFACE_V, THIN_POST_Z[0], x * V + 4, WALL_HI * V + V - 1,
                    THIN_POST_Z[1], "Stone"))

    # firefly: ONE glow voxel (1/8 m) on a one-voxel pole, to be viewed from ~56 m where it covers
    # about one pixel. The test source for anything that must not turn a lone hot pixel into a blob.
    fx, fz = FIREFLY[0], FIREFLY[2]
    ops.append(("fill", fx, SURFACE_V, fz, fx, FIREFLY[1] - 1, fz, "Stone"))
    ops.append(("fill", fx, FIREFLY[1], fz, fx, FIREFLY[1], fz, "glow"))

    # lamp gallery: four walls, a roof, three dividers, a bar per bay, the emitters
    g = GALLERY
    fill(g["x0"], WALL_LO, g["z0"], g["x1"], WALL_HI, g["z0"], "StoneBricks")
    fill(g["x0"], WALL_LO, g["z1"], g["x1"], WALL_HI, g["z1"], "StoneBricks")
    fill(g["x0"], WALL_LO, g["z0"], g["x0"], WALL_HI, g["z1"], "StoneBricks")
    fill(g["x1"], WALL_LO, g["z0"], g["x1"], WALL_HI, g["z1"], "StoneBricks")
    fill(g["x0"], ROOF_Y, g["z0"], g["x1"], ROOF_Y, g["z1"], "StoneBricks")
    for x in LAMP_DIVIDERS:
        fill(x, WALL_LO, g["z0"] + 1, x, WALL_HI, g["z1"] - 1, "StoneBricks")
    for (bx0, bx1) in LAMP_BAYS:
        fill(bx0, BAR_Y, BAR_Z, bx1, BAR_Y, BAR_Z, "Stone")
    for em in LAMP_EMITTERS:
        if em:
            fill(em[0], em[2], g["z0"], em[1], em[3], g["z0"], "glow")

    # material strip
    for i, mat in enumerate(MATERIAL_STRIP):
        x = 2 + 3 * i
        fill(x, WALL_LO, 17, x + 1, WALL_LO + 1, 18, mat)

    # weather bays
    for name, x0 in BAYS.items():
        x1 = x0 + 6
        fill(x0, WALL_LO, BAY_Z0, x0, WALL_HI, BAY_Z1, "StoneBricks")      # -X wall
        fill(x1, WALL_LO, BAY_Z0, x1, WALL_HI, BAY_Z1, "StoneBricks")      # +X wall
        fill(x0, WALL_LO, BAY_Z1, x1, WALL_HI, BAY_Z1, "StoneBricks")      # back wall
        if name != "open":
            fill(x0, ROOF_Y, BAY_Z0, x1, ROOF_Y, BAY_Z1, "Wood")
        if name == "holed":
            clear(HOLE[0], ROOF_Y, HOLE[1], HOLE[0], ROOF_Y, HOLE[1])
        fill(x0 + 2, WALL_LO, 25, x0 + 2, WALL_LO, 25, "Metal")
        fill(x0 + 4, WALL_LO, 25, x0 + 4, WALL_LO, 25, "Gold")

    fill(ITEM_PEDESTAL[0], WALL_LO, ITEM_PEDESTAL[1], ITEM_PEDESTAL[0], WALL_LO, ITEM_PEDESTAL[1], "Stone")

    # door frame posts (the door leaf itself is a mover)
    for x in DOOR_POSTS:
        fill(x, WALL_LO, DOOR_AT["z"], x, WALL_HI, DOOR_AT["z"], "StoneBricks")
    return ops


def expected_cubes() -> dict[tuple[int, int, int], dict[str, int]]:
    """Per 1 m cube: {material: voxel count}, for every cube the rig puts a voxel in, ground included
    (the ground cell y=16 keeps its 256 Grass voxels under whatever stands on it)."""
    vox: dict[tuple[int, int, int], str] = {}
    for kind, x1, y1, z1, x2, y2, z2, mat in static_ops():
        for x in range(x1, x2 + 1):
            for y in range(y1, y2 + 1):
                for z in range(z1, z2 + 1):
                    if kind == "fill":
                        vox[(x, y, z)] = mat
                    else:
                        vox.pop((x, y, z), None)
    cubes: dict[tuple[int, int, int], dict[str, int]] = {}
    for (x, y, z), mat in vox.items():
        c = cubes.setdefault((x // V, y // V, z // V), {})
        c[mat] = c.get(mat, 0) + 1
    for x in range(32):
        for z in range(32):
            c = cubes.setdefault((x, GROUND_Y, z), {})
            c["Grass"] = 256
    return cubes


# ---- HTTP ---------------------------------------------------------------------------------------

def _read(req, timeout):
    with urllib.request.urlopen(req, timeout=timeout) as r:
        raw = r.read().decode("utf-8", "replace")
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        return {"raw": raw}


def post(path: str, body: dict | None = None, timeout: float = 120.0) -> dict:
    req = urllib.request.Request(f"{API}{path}", data=json.dumps(body or {}).encode("utf-8"),
                                 headers={"Content-Type": "application/json"}, method="POST")
    return _read(req, timeout)


def get(path: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    url = f"{API}{path}"
    if params:
        url += "?" + urllib.parse.urlencode(params)
    return _read(url, timeout)


def job(job_type: str, params: dict, timeout: float = 180.0) -> dict:
    """World-mutating operations go through the JobSystem (submit, then poll), as the MCP server does."""
    initial = post("/api/job/submit", {"type": job_type, "params": params})
    job_id = initial.get("job_id")
    if job_id is None:
        return initial
    waited = 0.0
    while waited < timeout:
        time.sleep(0.25)
        waited += 0.25
        status = get(f"/api/job/{job_id}")
        if status.get("state") in ("complete", "failed", "cancelled"):
            res = status.get("result")
            return res if isinstance(res, dict) else status
    return {"error": f"job {job_type} did not finish within {timeout}s"}


def require_engine() -> None:
    try:
        get("/api/camera", timeout=5)
    except (urllib.error.URLError, OSError) as e:
        sys.exit(f"engine not reachable at {API} ({e}). Launch it on the LookLab project first.")


def set_camera(cam: dict) -> dict:
    return post("/api/camera", {"position": {"x": cam["x"], "y": cam["y"], "z": cam["z"]},
                                "yaw": cam["yaw"], "pitch": cam["pitch"], "mode": "free"})


# ---- build / verify -----------------------------------------------------------------------------

def build() -> None:
    """The ground is the project's own Flat world (LookLab game.json, chunks -1..1); this clears the
    volume the rig owns, down to the ground surface, and places the rig."""
    require_engine()
    whole = {"x1": 0, "y1": SURFACE_V, "z1": 0, "x2": 32 * V - 1, "y2": TOP_V, "z2": 32 * V - 1, "units": "voxel"}
    print("clear:", json.dumps(job("clear_region", whole))[:200])
    placed = 0
    for kind, x1, y1, z1, x2, y2, z2, mat in static_ops():
        box = {"x1": x1, "y1": y1, "z1": z1, "x2": x2, "y2": y2, "z2": z2, "units": "voxel"}
        r = job("fill_region", {**box, "material": mat, "hollow": False, "replace": True}) if kind == "fill" \
            else job("clear_region", box)
        if not r.get("success"):
            print(f"  !! {kind} {box} -> {json.dumps(r)[:300]}")
        placed += int(r.get("voxels_changed", 0)) if kind == "fill" else 0
    print(f"ran {len(static_ops())} operations, {placed} voxels changed by fills; now run --verify")


def scan_cubes() -> dict[tuple[int, int, int], dict[str, int]]:
    """POST /api/world/scan_micro reads the 1/8 m world: per cube, voxel counts per material."""
    out: dict[tuple[int, int, int], dict[str, int]] = {}
    for y in range(GROUND_Y, TOP_CELL + 1):          # one layer per request keeps each response small
        res = post("/api/world/scan_micro", {"x1": 0, "y1": y, "z1": 0, "x2": 31, "y2": y, "z2": 31})
        cells = res.get("cells")
        if cells is None:
            sys.exit(f"scan_micro returned no cells: {json.dumps(res)[:400]}")
        for c in cells:
            if c.get("units") != "voxel":
                sys.exit(f"scan_micro cell is not in voxel units: {json.dumps(c)[:200]}")
            out[(c["x"], c["y"], c["z"])] = dict(c["counts"])
    return out


def verify() -> int:
    """The WORLD must equal the spec cube for cube, voxel count for voxel count per material: no
    missing voxel, no extra one, no wrong material. Also a control: the bare ground must read back as
    1024 half-solid Grass cells less the ones the rig stands on, so an empty scan cannot pass."""
    require_engine()
    want = expected_cubes()
    got = scan_cubes()
    missing = sorted(c for c in want if c not in got)
    extra = sorted(c for c in got if c not in want)
    wrong = sorted(c for c in want if c in got and got[c] != want[c])
    rig_voxels = sum(n for c in want.values() for m, n in c.items() if m != "Grass")
    got_voxels = sum(n for c in got.values() for m, n in c.items() if m != "Grass")
    ground_ok = sum(1 for (x, y, z), c in got.items() if y == GROUND_Y and c.get("Grass") == 256)
    print(f"expected {len(want)} cubes / {rig_voxels} rig voxels; world has {len(got)} cubes / {got_voxels} "
          f"rig voxels: {len(missing)} missing, {len(extra)} extra, {len(wrong)} wrong")
    for label, cells in (("missing", missing), ("extra", extra), ("wrong", wrong)):
        for c in cells[:12]:
            print(f"  {label}: cube {c} want {want.get(c)} got {got.get(c)}")
    print(f"ground layer y={GROUND_Y}: {ground_ok} of 1024 cells carry 256 Grass voxels")
    bad = bool(missing or extra or wrong) or ground_ok != 1024
    print("RIG OK" if not bad else "RIG DOES NOT MATCH THE SPEC - fix it before trusting any capture")
    return 1 if bad else 0


def movers() -> None:
    """The non-static surfaces and the point light. Prints every raw response: a refused spawn
    must be seen, not assumed."""
    require_engine()
    # Biome wildlife wanders through the rig and is a different animal each run: off.
    print("wildlife off:", json.dumps(post("/api/debug/residents", {"fauna": False})))
    print("point light:", json.dumps(post("/api/light/point/add", {
        **POINT_LIGHT, "color": {"r": 1.0, "g": 0.85, "b": 0.6}, "intensity": 1.0, "radius": 10.0})))
    # A swing door is a kinematic leaf built from the template; it needs no painted voxels and no
    # placed-object record, only an id and a hinge (the leaf extends +X from the hinge).
    print("door register:", json.dumps(post("/api/door/register", {
        "placed_object_id": DOOR_ID, "template_name": "door_wood", "base_rotation": 0,
        "open_angle": 90.0, "swing_speed": 60.0,
        "hinge": {"x": float(DOOR_AT["x"]), "y": SURFACE_V / V, "z": float(DOOR_AT["z"])}})))
    print("doors:", json.dumps(get("/api/doors"))[:300])
    print("item:", json.dumps(post("/api/items/spawn", {"item": "iron_sword", **ITEM_AT}))[:300])
    print("npc:", json.dumps(post("/api/npc/spawn", {
        "name": "looklab_figure", "position": NPC_AT, "behavior": "idle"}))[:300])


# ---- poses / capture ----------------------------------------------------------------------------

def poses() -> list[tuple[str, dict]]:
    """Fixed poses. Yaw is the XZ heading (cos yaw, sin yaw): 0 = +X, 90 = +Z, 180 = -X, -90 = -Z."""
    out: list[tuple[str, dict]] = []
    # Down the post corridor, eye height, looking +X: every post edge against sky and ground.
    out.append(("posts_corridor", {"x": 0.5, "y": 18.6, "z": 4.0, "yaw": 0.0, "pitch": 0.0}))
    # Across the posts at a shallow angle: thin near-vertical edges, the worst case for stair-steps.
    out.append(("posts_oblique", {"x": 1.0, "y": 19.5, "z": -3.0, "yaw": 20.0, "pitch": -5.0}))
    # Facing the 1x1 and 3x3 emitters from across their bays: what glows, and how far the glow reaches.
    out.append(("glow_1x1", {"x": 12.0, "y": 18.5, "z": 13.0, "yaw": 270.0, "pitch": 0.0}))
    out.append(("glow_3x3", {"x": 26.0, "y": 18.5, "z": 13.0, "yaw": 270.0, "pitch": 0.0}))
    # The single glow voxel from 56 m: about one pixel of very bright source against sky.
    out.append(("firefly", {"x": FIREFLY[0] / V + 0.0625, "y": FIREFLY[1] / V + 0.0625, "z": -25.0,
                            "yaw": 90.0, "pitch": 0.0}))
    # Low over open grass toward the tree line: speckle, and whatever is bright in the distance.
    out.append(("grass_low", {"x": -6.0, "y": 17.3, "z": -6.0, "yaw": 225.0, "pitch": -4.0}))
    # Inside each lamp bay, back to the light wall, looking +Z at the bar's shadow on the far wall.
    for i, (bx0, bx1) in enumerate(LAMP_BAYS):
        out.append((f"lamp_bay{i}", {"x": (bx0 + bx1 + 1) / 2.0, "y": 18.5, "z": GALLERY["z0"] + 1.3,
                                     "yaw": 90.0, "pitch": 0.0}))
    # The material strip from high above, looking +Z and steeply down (the whole strip in frame).
    out.append(("materials", {"x": 15.0, "y": 36.0, "z": 8.0, "yaw": 90.0, "pitch": -62.0}))
    # Along the strip at block height from the +Z side: grazing views of every material's side face.
    out.append(("materials_low", {"x": 0.0, "y": 17.6, "z": 20.0, "yaw": -4.0, "pitch": -2.0}))
    # The three bays from above the gallery roof, over the material strip.
    out.append(("bays", {"x": 12.0, "y": 24.0, "z": 13.0, "yaw": 90.0, "pitch": -22.0}))
    for name, x0 in BAYS.items():
        out.append((f"bay_{name}", {"x": x0 + 3.5, "y": 18.6, "z": BAY_Z0 - 0.5, "yaw": 90.0, "pitch": -10.0}))
    # Door, item and character together, from the +X side so the frame posts hide none of them.
    out.append(("movers", {"x": 31.5, "y": 18.4, "z": 19.0, "yaw": 122.0, "pitch": -10.0}))
    # The whole rig from above.
    out.append(("overview", {"x": -10.0, "y": 34.0, "z": -10.0, "yaw": 45.0, "pitch": -30.0}))
    return out


def paths() -> dict:
    """Camera paths for tools/look_clip.py: {name: {speed (u/s), waypoints [[x,y,z,yaw,pitch]..],
    at_start / at_end: [[METHOD, PATH, BODY]..]}}. Each is one of the P2 stress motions."""
    import math
    door = {"placed_object_id": DOOR_ID}
    orbit = []
    for i in range(0, 17):                       # one full turn on a 3 m circle in the open, 5 m off the posts
        a = 2.0 * math.pi * i / 16.0
        orbit.append([15.5 + 3.0 * math.cos(a), 19.0, -8.0 + 3.0 * math.sin(a), 360.0 * i / 16.0 + 90.0, -4.0])
    return {
        # A fast strafe past all three post rows, looking across them: edge crawl and thin-post flicker.
        "posts_strafe": {"speed": 4.0, "waypoints": [[0.0, 18.6, -5.0, 90.0, -2.0], [31.0, 18.6, -5.0, 90.0, -2.0]]},
        # A walk down the corridor between the post rows.
        "posts_walk": {"speed": 3.0, "waypoints": [[0.5, 18.6, 3.5, 0.0, 0.0], [30.5, 18.6, 3.5, 0.0, 0.0]]},
        # A full turn beside the posts: the rows sweep through the frame, then open field and sky.
        "posts_spin": {"speed": 3.0, "waypoints": orbit},
        # Along the material strip at grazing height.
        "materials_dolly": {"speed": 2.5, "waypoints": [[0.0, 17.6, 20.0, -4.0, -2.0], [24.0, 17.6, 20.0, -4.0, -2.0]]},
        # Across the 3x3 emitter's bay, turning to face it: a large bright source entering the frame
        # (bloom reach, exposure easing).
        "glow_turn": {"speed": 1.2, "waypoints": [[23.5, 18.5, 13.4, 180.0, 0.0], [25.0, 18.5, 13.4, 225.0, 0.0],
                                                  [26.5, 18.5, 13.4, 270.0, 0.0], [28.0, 18.5, 13.4, 300.0, 0.0]]},
        # The movers: the door swings open while the camera drifts; closed again afterwards.
        "movers_door": {"speed": 0.7, "waypoints": [[31.5, 18.4, 19.0, 122.0, -10.0], [29.5, 18.4, 18.0, 112.0, -10.0]],
                        "at_start": [["POST", "/api/door/open", door]],
                        "at_end": [["POST", "/api/door/close", door]]},
    }


def write_poses(path: Path) -> None:
    """The pose list in the perf_harness.py / look_capture.py format: {name: [x, y, z, yaw, pitch]}."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({n: [c["x"], c["y"], c["z"], c["yaw"], c["pitch"]] for n, c in poses()},
                               indent=2), encoding="utf-8")
    print(f"wrote {path}")


def main(argv: list[str] | None = None) -> int:
    global API
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--api", default=API, help="engine API base URL (default %(default)s)")
    ap.add_argument("--build", action="store_true", help="generate ground and place the static rig")
    ap.add_argument("--verify", action="store_true", help="read the world back and compare to the spec")
    ap.add_argument("--movers", action="store_true", help="spawn the door, item, character and point light")
    ap.add_argument("--write-poses", metavar="FILE",
                    help="write the pose list for tools/look_capture.py and tools/perf_harness.py")
    ap.add_argument("--write-paths", metavar="FILE", help="write the camera paths for tools/look_clip.py")
    ap.add_argument("--poses", action="store_true", help="print the pose list and exit")
    ap.add_argument("--spec", action="store_true", help="print the expected voxel count per material and exit")
    args = ap.parse_args(argv)
    API = args.api.rstrip("/")

    if args.poses:
        for n, c in poses():
            print(f"{n:<16} {json.dumps(c)}")
        return 0
    if args.spec:
        counts: dict[str, int] = {}
        for c in expected_cubes().values():
            for m, n in c.items():
                counts[m] = counts.get(m, 0) + n
        print(json.dumps(dict(sorted(counts.items())), indent=2))
        return 0
    if args.write_poses:
        write_poses(Path(args.write_poses))
    if args.write_paths:
        Path(args.write_paths).parent.mkdir(parents=True, exist_ok=True)
        Path(args.write_paths).write_text(json.dumps(paths(), indent=1), encoding="utf-8")
        print(f"wrote {args.write_paths}")
    if args.write_poses or args.write_paths:
        return 0
    if not (args.build or args.verify or args.movers):
        ap.print_help()
        return 2
    rc = 0
    if args.build:
        build()
    if args.verify:
        rc |= verify()
    if args.movers:
        movers()
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
