"""import_character (feedback 2026-12-16): a rigged, animated glTF becomes a PROJECT-LOCAL voxel rig (.anim) keeping the
skeleton hierarchy, skinning (voxels follow their joint), named clips, root motion and material colours. The fixture is
a hand-built two-bone skinned GLB, so the expected result is known exactly."""
import struct
import sys
from pathlib import Path

import pytest

pygltflib = pytest.importorskip("pygltflib")
np = pytest.importorskip("numpy")

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import character_mcp  # noqa: E402
from anim_format import parse  # noqa: E402  (character_mcp put tools/anim_pipeline on the path)


def _box(x0, y0, z0, x1, y1, z1):
    v = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    f = [(0, 2, 1), (0, 3, 2), (4, 5, 6), (4, 6, 7), (0, 1, 5), (0, 5, 4), (3, 6, 2), (3, 7, 6), (0, 4, 7), (0, 7, 3),
         (1, 2, 6), (1, 6, 5)]
    return v, f


def _rig_glb(path: Path) -> Path:
    """Hips (root, y 0) -> Spine (y 1). Lower box (red) skinned to Hips, upper box (blue) to Spine.
    Clips: 'Bend' (Spine tilts 45 deg about Z) and 'Walk' (Hips travels 1.5 m along +Z in 1 s, Spine sways)."""
    g = pygltflib
    blob = bytearray()
    views, accs = [], []

    def add(arr, comp, typ, target=None, minmax=False):
        data = arr.tobytes()
        while len(blob) % 4:
            blob.append(0)
        off = len(blob)
        blob.extend(data)
        views.append(g.BufferView(buffer=0, byteOffset=off, byteLength=len(data), target=target))
        a = g.Accessor(bufferView=len(views) - 1, componentType=comp, count=len(arr), type=typ)
        if minmax:
            a.min = arr.min(axis=0).tolist()
            a.max = arr.max(axis=0).tolist()
        accs.append(a)
        return len(accs) - 1

    prims = []
    for i, (lo, hi) in enumerate([(0.0, 1.0), (1.0, 2.0)]):
        v, f = _box(-0.2, lo, -0.2, 0.2, hi, 0.2)
        pos = np.array(v, dtype=np.float32)
        idx = np.array(f, dtype=np.uint16).reshape(-1)
        joints = np.tile(np.array([i, 0, 0, 0], dtype=np.uint16), (len(v), 1))
        weights = np.tile(np.array([1, 0, 0, 0], dtype=np.float32), (len(v), 1))
        prims.append(g.Primitive(
            attributes=g.Attributes(POSITION=add(pos, g.FLOAT, g.VEC3, g.ARRAY_BUFFER, True),
                                    JOINTS_0=add(joints, g.UNSIGNED_SHORT, g.VEC4, g.ARRAY_BUFFER),
                                    WEIGHTS_0=add(weights, g.FLOAT, g.VEC4, g.ARRAY_BUFFER)),
            indices=add(idx, g.UNSIGNED_SHORT, g.SCALAR, g.ELEMENT_ARRAY_BUFFER), material=i))
    ibm = np.array([np.eye(4, dtype=np.float32).T.reshape(-1),
                    np.array([[1, 0, 0, 0], [0, 1, 0, -1], [0, 0, 1, 0], [0, 0, 0, 1]], dtype=np.float32).T.reshape(-1)])
    ibm_acc = add(ibm.astype(np.float32), g.FLOAT, g.MAT4)

    def keys(times, values, typ):
        t = np.array(times, dtype=np.float32).reshape(-1, 1)
        ta = add(t, g.FLOAT, g.SCALAR, minmax=True)
        return ta, add(np.array(values, dtype=np.float32), g.FLOAT, typ)

    s = np.sin(np.radians(22.5))
    c = np.cos(np.radians(22.5))
    bt, br = keys([0.0, 1.0], [[0, 0, 0, 1], [0, 0, s, c]], g.VEC4)
    wt, wp = keys([0.0, 0.5, 1.0], [[0, 0, 0], [0, 0, 0.75], [0, 0, 1.5]], g.VEC3)
    st, sr = keys([0.0, 0.5, 1.0], [[0, 0, 0, 1], [0, 0, 0.1, 0.995], [0, 0, 0, 1]], g.VEC4)
    anims = [
        g.Animation(name="Bend", samplers=[g.AnimationSampler(input=bt, output=br)],
                    channels=[g.AnimationChannel(sampler=0, target=g.AnimationChannelTarget(node=1, path="rotation"))]),
        g.Animation(name="Walk", samplers=[g.AnimationSampler(input=wt, output=wp), g.AnimationSampler(input=st, output=sr)],
                    channels=[g.AnimationChannel(sampler=0, target=g.AnimationChannelTarget(node=0, path="translation")),
                              g.AnimationChannel(sampler=1, target=g.AnimationChannelTarget(node=1, path="rotation"))]),
    ]
    gltf = g.GLTF2(
        scene=0, scenes=[g.Scene(nodes=[0, 2])],
        nodes=[g.Node(name="Hips", translation=[0, 0, 0], children=[1]), g.Node(name="Spine", translation=[0, 1, 0]),
               g.Node(name="Body", mesh=0, skin=0)],
        meshes=[g.Mesh(primitives=prims)], skins=[g.Skin(joints=[0, 1], inverseBindMatrices=ibm_acc, skeleton=0)],
        # red: metallic armour (EndarSpire2 2026-12-27: metallic 0.9 / roughness 0.28); blue: no factors (glTF default)
        materials=[g.Material(name="armor", pbrMetallicRoughness=g.PbrMetallicRoughness(
                       baseColorFactor=[0.8, 0.1, 0.1, 1.0], metallicFactor=0.9, roughnessFactor=0.28)),
                   g.Material(pbrMetallicRoughness=g.PbrMetallicRoughness(baseColorFactor=[0.1, 0.2, 0.8, 1.0]))],
        animations=anims, accessors=accs, bufferViews=views, buffers=[g.Buffer(byteLength=len(blob))])
    gltf.set_binary_blob(bytes(blob))
    gltf.save_binary(str(path))
    return path


@pytest.fixture()
def rig(tmp_path):
    return _rig_glb(tmp_path / "pole.glb")


def test_a_rigged_glb_becomes_a_project_rig_with_its_skeleton_clips_root_motion_and_colours(tmp_path, rig):
    proj = tmp_path / "Game"
    proj.mkdir()
    out = character_mcp.import_character(str(proj), {"path": str(rig), "name": "pole", "target_height": 2.0,
                                                     "clips": {"Walk": "walk"}}, log=lambda *_: None)
    assert out.get("ok"), out
    anim = proj / "resources" / "animated_characters" / "pole.anim"
    assert out["anim_file"] == "resources/animated_characters/pole.anim" and anim.is_file()
    assert out["npc"] == {"animFile": "resources/animated_characters/pole.anim"}
    af = parse(str(anim))
    names = {b.id: b.name for b in af.bones}
    assert set(names.values()) >= {"Hips", "Spine"}, names
    spine = next(b for b in af.bones if b.name == "Spine")
    assert names[spine.parent_id] == "Hips"                                   # hierarchy kept
    assert abs(out["bind_height_m"] - 2.0) < 0.15, out["bind_height_m"]
    # skinning: voxels below y 1 follow Hips, above follow Spine (both bones own voxels)
    owners = {names[b.bone_id] for b in af.boxes}
    assert {"Hips", "Spine"} <= owners, owners
    # ... and the split is where the mesh's skin changes joint (y 1 m), to within a voxel: voxels take the weights of
    # the closest SURFACE point, not of the nearest vertex (which put this split at 1.5 m on the long faces)
    hips_top = max(b.center[1] for b in af.boxes if names[b.bone_id] == "Hips")
    spine_bottom = min(b.center[1] for b in af.boxes if names[b.bone_id] == "Spine")   # Spine-local (Spine at y 1)
    assert hips_top <= 1.0 + 0.05, hips_top
    assert spine_bottom >= -0.05, spine_bottom
    assert out["colours"] >= 2                                                 # red + blue materials
    # the source PBR factors survive per voxel; the default (1/1) material keeps the engine default
    surf = {b.surface for b in af.boxes}
    assert (0.28, 0.9) in surf, surf
    assert None in surf, surf
    assert all(b.surface is None or b.surface == (0.28, 0.9) for b in af.boxes)
    mats = {m["name"]: m for m in out["materials"]}
    assert mats["armor"]["metallic"] == 0.9 and mats["armor"]["roughness"] == 0.28, out["materials"]
    assert any(m["metallic"] is None for m in out["materials"]), out["materials"]
    assert 0 < out["voxels_with_surface"] < out["voxels"]
    clips = {c["name"]: c for c in out["clips"]}
    assert set(clips) == {"Bend", "walk"}, clips                               # named clips, one renamed
    assert abs(clips["Bend"]["duration_s"] - 1.0) < 1e-3
    assert clips["walk"]["speed"] and abs(clips["walk"]["speed"] - 1.5) < 0.2, clips["walk"]   # root motion -> speed
    # the engine's own resources were not touched
    assert not (Path(character_mcp.REPO) / "resources" / "animated_characters" / "pole.anim").exists()


def test_refusals_write_nothing(tmp_path, rig):
    proj = tmp_path / "Game"
    proj.mkdir()
    quiet = {"log": lambda *_: None}
    imp = character_mcp.import_character
    assert "target_height" in imp(str(proj), {"path": str(rig)}, **quiet)["error"]
    assert "no such file" in imp(str(proj), {"path": str(tmp_path / "nope.glb"), "target_height": 2}, **quiet)["error"]
    bad = imp(str(proj), {"path": str(rig), "target_height": 2, "clips": {"Run": "run"}}, **quiet)
    assert "not in the model" in bad["error"] and "Walk" in bad["error"]
    clash = imp(str(proj), {"path": str(rig), "target_height": 2, "clips": {"Walk": "Bend"}}, **quiet)
    assert "share the name" in clash["error"]
    dry = imp(str(proj), {"path": str(rig), "target_height": 2, "dry_run": True}, **quiet)
    assert dry.get("ok") and dry.get("dry_run")
    assert not (proj / "resources" / "animated_characters").exists()
    assert imp(str(proj), {"path": str(rig), "name": "pole", "target_height": 2}, **quiet).get("ok")
    again = imp(str(proj), {"path": str(rig), "name": "pole", "target_height": 2}, **quiet)
    assert "overwrite" in again["error"]
    assert imp(str(proj), {"path": str(rig), "name": "pole", "target_height": 2, "overwrite": True}, **quiet).get("ok")


def _renamed_clip_file(tmp_path, rig) -> Path:
    """The same skeleton exported with other bone names (a Havok-style rig): NPC Pelvis / NPC Spine1."""
    g = pygltflib.GLTF2().load(str(rig))
    g.nodes[0].name = "NPC Pelvis"
    g.nodes[1].name = "NPC Spine1"
    out = tmp_path / "skyclips.glb"
    g.save_binary(str(out))
    return out


# Feedback 2026-12-29 skytest: clips from another file must be mappable onto an imported rig, with an explicit report
# of the bones that did not map (before, every channel on an unknown bone name was dropped without a word).
def test_clip_files_map_onto_the_rig_by_bone_map_and_report_what_did_not_map(tmp_path, rig):
    proj = tmp_path / "Game"
    proj.mkdir()
    clips = _renamed_clip_file(tmp_path, rig)
    base = {"path": str(rig), "name": "pole", "target_height": 2.0, "animations": [str(clips)], "dry_run": True}

    plain = character_mcp.import_character(str(proj), dict(base), log=lambda *_: None)
    assert plain.get("ok"), plain
    rep = {c["clip"]: c for c in plain["clip_report"]}
    walk = rep["skyclips_Walk"]
    assert walk["channels"] == 0 and walk["source"] == "skyclips.glb", walk
    assert walk["source_bones_unmapped"] == ["NPC Pelvis", "NPC Spine1"], walk
    assert walk["rig_bones_not_animated"] >= 2
    assert rep["Walk"]["channels"] == 2 and rep["Walk"]["source_bones_unmapped"] == []   # the model's own clip

    mapped = character_mcp.import_character(
        str(proj), dict(base, bone_map={"NPC Pelvis": "Hips", "NPC Spine1": "Spine"}), log=lambda *_: None)
    assert mapped.get("ok"), mapped
    walk = {c["clip"]: c for c in mapped["clip_report"]}["skyclips_Walk"]
    assert walk["channels"] == 2 and walk["source_bones_unmapped"] == [], walk
    assert walk["bones_mapped"] == 2

    bad = character_mcp.import_character(str(proj), dict(base, bone_map={"NPC Pelvis": "Pelvis"}), log=lambda *_: None)
    assert "Pelvis" in bad.get("error", ""), bad

    junk = tmp_path / "broken.glb"
    junk.write_bytes(b"not a gltf")
    broken = character_mcp.import_character(str(proj), dict(base, animations=[str(junk)], dry_run=False),
                                            log=lambda *_: None)
    assert "could not be read" in broken.get("error", ""), broken
    assert broken["failed_animation_files"][0]["file"] == "broken.glb"
    assert not (proj / "resources" / "animated_characters" / "pole.anim").exists()
