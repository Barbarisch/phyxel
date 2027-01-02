"""import_character: a rigged, animated model (glTF / GLB, or FBX through FBX2glTF / assimp) -> a project-local voxel
character rig (.anim). Feedback 2026-12-16: projects need a documented bridge from common skeletal-animation interchange
data into .anim that keeps the skeleton hierarchy, skin weights, named clips, root motion and material colours.

glTF 2.0 is the interchange format. The conversion is the engine's own converter (tools/asset_pipeline/extract_animation.py):
  * skeleton   - every joint of the deform armature, with its parent, becomes a bone (names kept);
  * skinning   - the mesh is voxelized and each voxel follows the joint that skins it most (voxel characters are rigidly
                 skinned: a voxel belongs to one bone);
  * clips      - every glTF animation becomes a clip under its own name (rename with 'clips'); extra files merge in;
  * root motion- horizontal (and large vertical) root travel is detected, stripped from the clip and recorded as the
                 clip's speed / root-motion flags, so the engine moves the character instead of the clip;
  * materials  - base colour factors and base-colour textures colour each voxel.

Output: <project>/resources/animated_characters/<name>.anim -- an NPC / the player names it as
"resources/animated_characters/<name>.anim" (the project's file is found first). Nothing is written unless the
conversion, the size check and the lint all pass.
"""
from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
EXTRACT = REPO / "tools" / "asset_pipeline" / "extract_animation.py"
# RenderCoordinator::kCharacterInstanceCapacity: the parts every character drawn in a frame shares (the default).
CHARACTER_PART_CAPACITY = 262144
LINT = REPO / "tools" / "anim_pipeline" / "anim_lint.py"
sys.path.insert(0, str(REPO / "tools" / "anim_pipeline"))
from anim_format import parse, write  # noqa: E402

SUFFIXES = {".glb", ".gltf", ".fbx"}


def _material_contract(stdout: str) -> list:
    """The converter's per-material report: name, roughness, metallic (None = engine default kept), source."""
    import json
    for line in stdout.splitlines():
        if line.startswith("MATERIAL_SURFACES "):
            try:
                return list(json.loads(line[len("MATERIAL_SURFACES "):]).values())
            except ValueError:
                return []
    return []


def _bind_height(af) -> float:
    """World height of the bind pose (box centres +- half size, through the bone hierarchy)."""
    return _bind_extents(af)[1]


def _bind_extents(af) -> tuple:
    """World size of the bind pose on x, y (up), z: box centres +- half size, through the bone hierarchy."""

    def qrot(q, v):
        x, y, z, w = q
        vx, vy, vz = v
        tx, ty, tz = 2 * (y * vz - z * vy), 2 * (z * vx - x * vz), 2 * (x * vy - y * vx)
        return (vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz), vz + w * tz + (x * ty - y * tx))

    def qmul(a, b):
        ax, ay, az, aw = a
        bx, by, bz, bw = b
        return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)

    world = {}
    by_id = {b.id: b for b in af.bones}

    def get(bid):
        if bid in world:
            return world[bid]
        b = by_id[bid]
        if b.parent_id < 0 or b.parent_id not in by_id:
            world[bid] = (tuple(b.pos), tuple(b.rot))
        else:
            pp, pr = get(b.parent_id)
            off = qrot(pr, b.pos)
            world[bid] = ((pp[0] + off[0], pp[1] + off[1], pp[2] + off[2]), qmul(pr, tuple(b.rot)))
        return world[bid]

    lo, hi = [float("inf")] * 3, [float("-inf")] * 3
    for box in af.boxes:
        if box.bone_id not in by_id:
            continue
        p, r = get(box.bone_id)
        c = qrot(r, box.center)
        half = max(box.size) / 2.0
        for a in range(3):
            lo[a] = min(lo[a], p[a] + c[a] - half)
            hi[a] = max(hi[a], p[a] + c[a] + half)
    return tuple((hi[a] - lo[a]) if hi[a] >= lo[a] else 0.0 for a in range(3))



def _displaced_channels(af, height: float) -> list:
    """Clip channels that hold a bone far from its bind position on every key (feedback 2026-12-19: a source whose
    root translation keys were stored RELATIVE put the hips at y 0.001 against a 1.118 m bind, so the clip drew the
    body 1.1 m into the floor). Reported, not changed: the threshold is 30 % of the bind height."""
    out = []
    by_id = {b.id: b for b in af.bones}
    limit = max(0.25, 0.3 * height)
    for c in af.clips:
        for ch in c.channels:
            b = by_id.get(ch.bone_id)
            if not b or not ch.pos_keys:
                continue
            d = [sum((k[1][i] - b.pos[i]) ** 2 for i in range(3)) ** 0.5 for k in ch.pos_keys]
            if min(d) > limit:
                k = ch.pos_keys[0][1]
                out.append({"clip": c.name, "bone": b.name, "offset_m": round(min(d), 3),
                            "bind": [round(v, 3) for v in b.pos], "first_key": [round(v, 3) for v in k]})
    return out

def _clip_report(stdout: str) -> dict:
    """The converter's CLIP_REPORT line (extract_animation.py), {} if absent."""
    import json
    for line in stdout.splitlines():
        if line.startswith("CLIP_REPORT "):
            try:
                return json.loads(line[len("CLIP_REPORT "):])
            except ValueError:
                return {}
    return {}


def _rel(project_dir: Path, p: Path) -> str:
    return p.relative_to(project_dir).as_posix()


def _rest_facing_z(af) -> "float | None":
    """Which way a legged rig faces in its rest pose: the mean Z of (toe - ankle) over its feet, from the bones' world
    positions (+ = faces +Z, the engine's yaw-0 forward). None when no foot/toe bone pair is found."""
    bones = {b.id: b for b in af.bones}

    def qrot(q, v):
        x, y, z, w = q
        ux, uy, uz = x, y, z
        cx = uy * v[2] - uz * v[1]; cy = uz * v[0] - ux * v[2]; cz = ux * v[1] - uy * v[0]
        cx += w * v[0]; cy += w * v[1]; cz += w * v[2]
        return (v[0] + 2 * (uy * cz - uz * cy), v[1] + 2 * (uz * cx - ux * cz), v[2] + 2 * (ux * cy - uy * cx))

    def qmul(a, b):
        ax, ay, az, aw = a; bx, by, bz, bw = b
        return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)

    cache = {}

    def world(i, depth=0):
        if i in cache: return cache[i]
        b = bones.get(i)
        if b is None or depth > 256: return ((0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0))
        if b.parent_id < 0 or b.parent_id not in bones:
            cache[i] = (tuple(b.pos), tuple(b.rot)); return cache[i]
        pt, pq = world(b.parent_id, depth + 1)
        o = qrot(pq, b.pos)
        cache[i] = ((pt[0] + o[0], pt[1] + o[1], pt[2] + o[2]), qmul(pq, b.rot))
        return cache[i]

    diffs = []
    for b in af.bones:
        n = b.name.lower()
        if "toe" not in n and not n.endswith("foott_g") and "foott" not in n:
            continue
        parent = bones.get(b.parent_id)
        if parent is None or ("foot" not in parent.name.lower() and "ankle" not in parent.name.lower()):
            continue
        diffs.append(world(b.id)[0][2] - world(parent.id)[0][2])
    if not diffs:
        return None
    return sum(diffs) / len(diffs)


def import_character(project_dir: str, args: dict, log=print) -> dict:
    project = Path(project_dir).resolve()
    src = Path(str(args.get("path") or "")).expanduser()
    if not src.is_file():
        return {"error": f"no such file: '{src}'"}
    if src.suffix.lower() not in SUFFIXES:
        return {"error": f"'{src.suffix}' is not a rigged-model format: give .glb / .gltf (or .fbx, converted with "
                         "FBX2glTF or assimp on PATH)"}
    name = str(args.get("name") or src.stem)
    if not re.fullmatch(r"[A-Za-z0-9_\-]+", name):
        return {"error": f"name '{name}' must be letters, digits, '_' or '-' (it becomes the .anim file name)"}
    th = args.get("target_height")
    tl = args.get("target_length")
    scale = args.get("scale")
    if th is not None and tl is not None:
        return {"error": "give target_height OR target_length, not both"}
    if th is None and tl is None and scale is None:
        return {"error": "give 'target_height' (metres, the character's standing height), 'target_length' (metres, its "
                         "largest dimension - for creatures longer than they are tall) or an explicit 'scale': the "
                         "scale is never guessed"}
    if th is not None and not (isinstance(th, (int, float)) and 0.05 <= float(th) <= 50.0):
        return {"error": f"target_height must be a number of metres in 0.05..50 (got {th!r})"}
    if tl is not None and not (isinstance(tl, (int, float)) and 0.05 <= float(tl) <= 100.0):
        return {"error": f"target_length must be a number of metres in 0.05..100 (got {tl!r})"}
    voxel = float(args.get("voxel_size", 0.05))
    if not 0.01 <= voxel <= 0.25:
        return {"error": f"voxel_size must be 0.01..0.25 m (got {voxel})"}
    extra = [Path(p) for p in (args.get("animations") or [])]
    for p in extra:
        if not p.is_file():
            return {"error": f"no such animation file: '{p}'"}
    out = project / "resources" / "animated_characters" / f"{name}.anim"
    dry = bool(args.get("dry_run"))
    if out.exists() and not args.get("overwrite") and not dry:
        return {"error": f"{_rel(project, out)} exists - pass overwrite: true to replace it"}

    with tempfile.TemporaryDirectory(prefix="phyxel_charimport_") as td:
        tmp = Path(td) / f"{name}.anim"
        cmd = [sys.executable, str(EXTRACT), str(src), str(tmp), "--style", str(args.get("style", "voxel")),
               "--scale", str(float(scale) if scale is not None else 1.0), "--voxel_size", str(voxel)]
        # The converter normalizes the LARGEST extent (the source's up axis varies), so target_length passes
        # straight through and target_height is checked against the measured height below.
        if tl is not None:
            cmd += ["--target_height", str(float(tl))]
        elif th is not None:
            cmd += ["--target_height", str(float(th))]
        for axis in ("x", "y", "z"):
            if args.get(f"rotate_{axis}"):
                cmd += [f"--rotate_{axis}", str(float(args[f"rotate_{axis}"]))]
        if extra:
            cmd += ["--animations", *[str(p) for p in extra]]
        bmap = args.get("bone_map")
        if bmap is not None:
            if not isinstance(bmap, dict) or not all(isinstance(k, str) and isinstance(v, str) for k, v in bmap.items()):
                return {"error": "'bone_map' must be an object {\"source bone name\": \"rig bone name\"}"}
            bm_path = Path(td) / "bone_map.json"
            import json as _json
            bm_path.write_text(_json.dumps(bmap), encoding="utf-8")
            cmd += ["--bone_map", str(bm_path)]
        log("converting " + src.name)
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=str(REPO))
        tail = (r.stdout + r.stderr).strip().splitlines()[-25:]
        clip_report = _clip_report(r.stdout)
        if clip_report.get("error"):
            return {"error": "bone_map names bones the rig does not have: " + ", ".join(clip_report.get("targets", [])),
                    "rig_bones": clip_report.get("rig_bones", [])[:120]}
        if clip_report.get("failed_animation_files"):
            return {"error": "animation file(s) could not be read; nothing written",
                    "failed_animation_files": clip_report["failed_animation_files"], "output": tail}
        if r.returncode != 0 or not tmp.exists():
            return {"error": "conversion failed", "output": tail}
        af = parse(str(tmp))
        if not af.bones:
            return {"error": "the model has no skeleton (no glTF skin): rig it first, or import it as a prop with "
                             "meshy_import", "output": tail}
        if not af.boxes:
            return {"error": "no voxels: the mesh is not skinned to the skeleton, or voxel_size is larger than the "
                             "model", "output": tail}
        renames = args.get("clips") or {}
        if not isinstance(renames, dict):
            return {"error": "'clips' must be an object {\"source clip name\": \"new name\"}"}
        have = [c.name for c in af.clips]
        unknown = [k for k in renames if k not in have]
        if unknown:
            return {"error": f"clips {unknown} are not in the model (clips: {have})"}
        for c in af.clips:
            c.name = renames.get(c.name, c.name)
        names = [c.name for c in af.clips]
        dup = sorted({n for n in names if names.count(n) > 1})
        if dup:
            return {"error": f"two clips would share the name(s) {dup}: rename one with 'clips'"}
        write(af, str(tmp))
        af = parse(str(tmp))
        ext = _bind_extents(af)
        height = ext[1]
        size = {"x": round(ext[0], 3), "y_height": round(ext[1], 3), "z": round(ext[2], 3)}
        if tl is not None and not (0.9 * float(tl) <= max(ext) <= 1.1 * float(tl)):
            return {"error": f"the converted bind pose's largest dimension is {max(ext):.3f} m, not ~{tl} m",
                    "bind_size_m": size, "output": tail}
        if th is not None and not (0.5 * float(th) <= height <= 1.5 * float(th)):
            longest = max(ext[0], ext[2])
            if longest > 1.5 * height and longest > 0:
                # A creature longer than it is tall (a dragon, a horse): target_height sized its LENGTH (feedback
                # 2026-12-30). Say so, with the numbers, instead of blaming the up axis.
                return {"error": f"this model is longer than it is tall ({longest:.2f} m long, {height:.2f} m high "
                                 f"after sizing its largest dimension to {th} m). target_height sizes the largest "
                                 f"dimension of a creature like this: pass target_length: <its length in metres> "
                                 f"instead (its standing height will be about {height / longest:.2f} x that), or "
                                 "rotate_x: -90 if it is a z-up export lying on its back",
                        "bind_size_m": size, "output": tail}
            return {"error": f"the converted bind pose is {height:.3f} m tall, not ~{th} m: the model's units or up "
                             "axis did not convert (try rotate_x: -90 for a z-up export)", "bind_size_m": size,
                    "output": tail}
        lr = subprocess.run([sys.executable, str(LINT), "lint", str(tmp)], capture_output=True, text=True, cwd=str(REPO))
        lint_out = (lr.stdout + lr.stderr).strip().splitlines()
        lint_ok = lr.returncode == 0 and "0 errors" in (lr.stdout + lr.stderr)
        report = {
            "ok": lint_ok,
            "anim_file": f"resources/animated_characters/{name}.anim",
            "bones": len(af.bones),
            "bone_names": [b.name for b in af.bones][:60],
            "root_bones": [b.name for b in af.bones if b.parent_id < 0],
            "voxels": len(af.boxes),
            "colours": len({tuple(round(v, 3) for v in b.color) for b in af.boxes if b.color}),
            # Source glTF pbrMetallicRoughness kept per voxel (Box "r g b roughness metallic"): the material contract.
            "materials": _material_contract(r.stdout),
            "voxels_with_surface": sum(1 for b in af.boxes if b.surface is not None),
            "bind_height_m": round(height, 3),
            "bind_size_m": size,
            # Every character drawn in one frame shares one buffer of parts (one voxel box = one part at full
            # detail; distant characters draw fewer). A character that does not fit is not drawn at all, and
            # get_render_stats counts it in characters.dropped; characters.part_capacity is the live budget
            # (feedback 2026-12-30).
            "render_budget": {"parts_at_full_detail": len(af.boxes),
                              "default_shared_part_capacity": CHARACTER_PART_CAPACITY,
                              "share": round(len(af.boxes) / CHARACTER_PART_CAPACITY, 3)},
            "clips": [{"name": c.name, "duration_s": round(c.duration, 3),
                       "root_motion": list(c.root_motion) if c.root_motion else None,
                       "speed": c.speed} for c in af.clips],
            "lint": lint_out[-6:],
            # Per clip: mapped bones, the source bones with no rig bone (their channels are dropped - add them to
            # bone_map), and the rig bones the clip never moves (feedback 2026-12-29 skytest).
            "clip_report": clip_report.get("clips", []),
            "npc": {"animFile": f"resources/animated_characters/{name}.anim"},
        }
        displaced = _displaced_channels(af, height)
        if displaced:
            report["warnings"] = [
                f"clip '{d['clip']}' holds bone '{d['bone']}' {d['offset_m']} m from its bind position on every key "
                f"(bind {d['bind']}, first key {d['first_key']}): that clip draws the body displaced - often sunk into "
                "the floor. The source probably stores this bone's translation relative to its bind; fix the export "
                "or drop that clip." for d in displaced[:8]]
        facing = _rest_facing_z(af)
        if facing is not None:
            report["rest_facing"] = {"toes_ahead_z": round(facing, 3), "faces": "+Z" if facing > 0 else "-Z"}
            if facing < 0:
                report.setdefault("warnings", []).append(
                    "the rig faces -Z in its rest pose (toes behind the ankles along Z), but the engine's characters "
                    "face +Z at yaw 0, so it walks backwards: re-import with rotate_y: 180 (feedback 2027-01-02 "
                    "EndarSpire2: every chargen appearance rig faced -Z)")
        if len(af.boxes) > CHARACTER_PART_CAPACITY // 4:
            report.setdefault("warnings", []).append(
                f"{len(af.boxes)} parts is {len(af.boxes) / CHARACTER_PART_CAPACITY:.0%} of the "
                f"{CHARACTER_PART_CAPACITY} parts every character on screen shares at full detail: a few of these "
                "close to the camera will not all draw (the ones that do not fit are skipped whole) - use a larger "
                "voxel_size")
        if not lint_ok:
            report["error"] = "the converted rig failed the .anim lint; nothing written"
            return report
        if dry:
            report["dry_run"] = True
            report["note"] = "nothing written"
            return report
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tmp, out)
        report["path"] = str(out)
        report["note"] = ("restart the engine after replacing an existing rig (the .anim parse cache keeps the old one); "
                          "a new file loads on first use")
        log(f"wrote {out}")
        return report
