"""A glTF joint may store its rest transform as a 4x4 "matrix" instead of translation/rotation/scale.
The character converter read only TRS for non-root joints, so a matrix-form rig came out with every
bone at the origin and the character collapsed (feedback 2026-12-28 LOTR_FOFTR: 62 bones, all at 0).
RED 2026-12-29: the matrix copy of the rig converted with every bone position 0."""
from __future__ import annotations

import base64
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

pygltflib = pytest.importorskip("pygltflib")
pytest.importorskip("trimesh")

ROOT = Path(__file__).resolve().parents[1]
EXTRACT = ROOT / "tools" / "asset_pipeline" / "extract_animation.py"
sys.path.insert(0, str(ROOT / "tools" / "anim_pipeline"))
from anim_format import parse  # noqa: E402

# A 0.2 x 1.0 x 0.2 m column on two bones: "base" at the origin, "top" 0.5 m up. The lower half of
# the column is skinned to base, the upper half to top.
_BONES = [("base", -1, [0.0, 0.0, 0.0]), ("top", 0, [0.0, 0.5, 0.0])]


def _column(matrix_joints: bool, vertex_colors: bool = False) -> "pygltflib.GLTF2":
    from pygltflib import (GLTF2, Accessor, Asset, Buffer, BufferView, Mesh, Node, Primitive,
                           Attributes, Scene, Skin)
    xs, zs = (-0.1, 0.1), (-0.1, 0.1)
    ys = (0.0, 0.25, 0.5, 0.75, 1.0)
    verts, joints = [], []
    for y in ys:
        for x in xs:
            for z in zs:
                verts.append((x, y, z))
                joints.append((0 if y < 0.5 else 1, 0, 0, 0))
    idx = lambda yi, xi, zi: yi * 4 + xi * 2 + zi  # noqa: E731
    tris = []
    for yi in range(len(ys) - 1):   # four side walls per layer
        for (a, b) in [((0, 0), (1, 0)), ((1, 0), (1, 1)), ((1, 1), (0, 1)), ((0, 1), (0, 0))]:
            p0, p1 = idx(yi, *a), idx(yi, *b)
            q0, q1 = idx(yi + 1, *a), idx(yi + 1, *b)
            tris += [(p0, p1, q1), (p0, q1, q0)]
    for yi, flip in ((0, False), (len(ys) - 1, True)):   # caps
        a, b, c, d = idx(yi, 0, 0), idx(yi, 1, 0), idx(yi, 1, 1), idx(yi, 0, 1)
        tris += [(a, c, b), (a, d, c)] if not flip else [(a, b, c), (a, c, d)]
    weights = [(1.0, 0.0, 0.0, 0.0)] * len(verts)
    world = [np.array(t) for _, _, t in _BONES]
    world[1] = world[0] + world[1]
    ibms = []
    for w in world:
        m = np.eye(4)
        m[0:3, 3] = -w
        ibms.append(m.flatten(order="F"))

    blobs = [np.array(verts, np.float32).tobytes(), np.array(joints, np.uint16).tobytes(),
             np.array(weights, np.float32).tobytes(), np.array(tris, np.uint16).flatten().tobytes(),
             np.array(ibms, np.float32).tobytes()]
    if vertex_colors:   # lower half red, upper half blue, as normalized bytes
        blobs.append(np.array([(255, 0, 0, 255) if y < 0.5 else (0, 0, 255, 255) for (_x, y, _z) in verts],
                              np.uint8).tobytes())
    data, views, off = b"", [], 0
    for blob in blobs:
        views.append(BufferView(buffer=0, byteOffset=off, byteLength=len(blob)))
        data += blob + b"\0" * ((4 - len(blob) % 4) % 4)
        off = len(data)
    v = np.array(verts)
    acc = [Accessor(bufferView=0, componentType=5126, count=len(verts), type="VEC3",
                    min=v.min(0).tolist(), max=v.max(0).tolist()),
           Accessor(bufferView=1, componentType=5123, count=len(verts), type="VEC4"),
           Accessor(bufferView=2, componentType=5126, count=len(verts), type="VEC4"),
           Accessor(bufferView=3, componentType=5123, count=len(tris) * 3, type="SCALAR"),
           Accessor(bufferView=4, componentType=5126, count=2, type="MAT4")]
    if vertex_colors:
        acc.append(Accessor(bufferView=5, componentType=5121, normalized=True, count=len(verts), type="VEC4"))
    bone_nodes = []
    for i, (name, _parent, t) in enumerate(_BONES):
        n = Node(name=name, children=[3] if i == 0 else [])
        if matrix_joints:
            m = np.eye(4)
            m[0:3, 3] = t
            n.matrix = m.flatten(order="F").tolist()
        else:
            n.translation = list(t)
        bone_nodes.append(n)
    # nodes: 0 = mesh, 1 = armature, 2 = base, 3 = top
    nodes = [Node(name="column", mesh=0, skin=0), Node(name="armature", children=[2])] + bone_nodes
    nodes[2].children = [3]
    attrs = Attributes(POSITION=0, JOINTS_0=1, WEIGHTS_0=2)
    if vertex_colors:
        attrs.COLOR_0 = 5
    prim = Primitive(attributes=attrs, indices=3)
    return GLTF2(asset=Asset(version="2.0"), scene=0, scenes=[Scene(nodes=[0, 1])], nodes=nodes,
                 meshes=[Mesh(primitives=[prim])], skins=[Skin(joints=[2, 3], inverseBindMatrices=4, skeleton=2)],
                 accessors=acc, bufferViews=views,
                 buffers=[Buffer(byteLength=len(data),
                                 uri="data:application/octet-stream;base64," + base64.b64encode(data).decode())])


def _convert(tmp: Path, matrix_joints: bool, vertex_colors: bool = False):
    src = tmp / (("matrix" if matrix_joints else "trs") + ("_vc" if vertex_colors else "") + ".gltf")
    _column(matrix_joints, vertex_colors).save(str(src))
    out = tmp / (src.stem + ".anim")
    r = subprocess.run([sys.executable, str(EXTRACT), str(src), str(out), "--style", "voxel",
                        "--voxel_size", "0.05"], capture_output=True, text=True, cwd=str(ROOT))
    assert out.exists(), (r.stdout + r.stderr)[-2000:]
    return parse(str(out))


def test_matrix_joints_convert_like_trs_joints(tmp_path):
    trs, mat = _convert(tmp_path, False), _convert(tmp_path, True)
    assert [b.name for b in mat.bones] == [b.name for b in trs.bones]
    top = next(b for b in trs.bones if b.name == "top")
    assert abs(top.pos[1]) > 0.1, "control: the TRS rig's 'top' bone sits above its parent"
    for a, b in zip(trs.bones, mat.bones):
        assert np.allclose(a.pos, b.pos, atol=1e-4), f"bone {a.name}: trs {a.pos} vs matrix {b.pos}"
    assert len(mat.boxes) == len(trs.boxes) > 0


def test_vertex_colors_are_kept(tmp_path):
    """COLOR_0 (feedback 2026-12-29 skytest): the red lower half and blue upper half survive the import.
    RED 2026-12-29: every box had no colour (the vertex colours were ignored)."""
    af = _convert(tmp_path, False, vertex_colors=True)
    ids = {b.name: i for i, b in enumerate(af.bones)}
    for bone, want in (("base", (1.0, 0.0, 0.0)), ("top", (0.0, 0.0, 1.0))):
        cols = [bx.color for bx in af.boxes if bx.bone_id == ids[bone]]
        assert cols, f"no boxes on {bone}"
        # voxels on the y = 0.5 seam sit on triangles spanning both colours, so check the clear majority
        hits = sum(1 for c in cols if c is not None and np.allclose(c[:3], want, atol=0.02))
        assert hits >= 0.75 * len(cols), f"{bone}: {hits}/{len(cols)} boxes {want}"
