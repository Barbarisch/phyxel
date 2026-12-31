"""import_character rotate_x/y/z must turn the CLIPS, not only the rest pose (feedback 2026-12-31 EndarSpire2:
rotate_y 180 changed the root bone's rest rotation in the .anim, but the rig still walked facing the old way -
every clip's root rotation/translation keys replace the rest pose each frame)."""
from __future__ import annotations

import base64
import math
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

pytest.importorskip("pygltflib")
pytest.importorskip("trimesh")

ROOT = Path(__file__).resolve().parents[1]
EXTRACT = ROOT / "tools" / "asset_pipeline" / "extract_animation.py"
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tools" / "anim_pipeline"))
from anim_format import parse  # noqa: E402
from test_gltf_joint_matrix import _column  # noqa: E402

# Root ("base") keys: at t=0 identity and at the origin; at t=1 a 30 deg yaw and 1 m along +Z.
_YAW = math.radians(30.0)
_ROT_KEYS = [(0.0, 0.0, 0.0, 1.0), (0.0, math.sin(_YAW / 2), 0.0, math.cos(_YAW / 2))]
_POS_KEYS = [(0.0, 0.0, 0.0), (0.0, 0.0, 1.0)]


def _with_clip(g):
    from pygltflib import Accessor, Animation, AnimationChannel, AnimationChannelTarget, AnimationSampler, BufferView
    data = base64.b64decode(g.buffers[0].uri.split(",", 1)[1])
    blobs = [np.array([0.0, 1.0], np.float32).tobytes(), np.array(_ROT_KEYS, np.float32).tobytes(),
             np.array(_POS_KEYS, np.float32).tobytes()]
    first = len(g.accessors)
    for i, blob in enumerate(blobs):
        g.bufferViews.append(BufferView(buffer=0, byteOffset=len(data), byteLength=len(blob)))
        data += blob + b"\0" * ((4 - len(blob) % 4) % 4)
    g.accessors += [Accessor(bufferView=len(g.bufferViews) - 3, componentType=5126, count=2, type="SCALAR",
                             min=[0.0], max=[1.0]),
                    Accessor(bufferView=len(g.bufferViews) - 2, componentType=5126, count=2, type="VEC4"),
                    Accessor(bufferView=len(g.bufferViews) - 1, componentType=5126, count=2, type="VEC3")]
    g.buffers[0].byteLength = len(data)
    g.buffers[0].uri = "data:application/octet-stream;base64," + base64.b64encode(data).decode()
    g.animations = [Animation(name="walk", samplers=[AnimationSampler(input=first, output=first + 1),
                                                     AnimationSampler(input=first, output=first + 2)],
                              channels=[AnimationChannel(sampler=0, target=AnimationChannelTarget(node=2, path="rotation")),
                                        AnimationChannel(sampler=1, target=AnimationChannelTarget(node=2, path="translation"))])]
    return g


def _convert(tmp: Path, rotate_y: float):
    src = tmp / f"rig_{int(rotate_y)}.gltf"
    _with_clip(_column(False)).save(str(src))
    out = tmp / (src.stem + ".anim")
    r = subprocess.run([sys.executable, str(EXTRACT), str(src), str(out), "--style", "voxel", "--voxel_size", "0.05",
                        "--rotate_y", str(rotate_y)], capture_output=True, text=True, cwd=str(ROOT))
    assert out.exists(), (r.stdout + r.stderr)[-2000:]
    return parse(str(out))


def _root_channel(af):
    base = af.bone_map()["base"]
    clip = af.clips[0]
    return next(c for c in clip.channels if c.bone_id == base)


def _yaw_of(q):
    x, y, z, w = q
    # forward (+Z) rotated by q, projected on XZ
    fx = 2 * (x * z + w * y)
    fz = 1 - 2 * (x * x + y * y)
    return math.degrees(math.atan2(fx, fz))


def test_rotate_y_turns_the_root_clip_keys(tmp_path):
    plain, turned = _root_channel(_convert(tmp_path, 0.0)), _root_channel(_convert(tmp_path, 180.0))
    assert plain.rot_keys and turned.rot_keys, "the clip has root rotation keys"
    # control: unrotated keys keep their yaw (0 then 30 deg)
    assert abs(_yaw_of(plain.rot_keys[-1][1]) - 30.0) < 1.0
    # rotated: every key turns by 180 deg (0 -> 180, 30 -> -150)
    for (_, qp), (_, qt) in zip(plain.rot_keys, turned.rot_keys):
        d = (_yaw_of(qt) - _yaw_of(qp)) % 360.0
        assert abs(d - 180.0) < 1.0, f"key yaw {_yaw_of(qp):.1f} -> {_yaw_of(qt):.1f}"
    # translation: the +Z step becomes a -Z step
    assert plain.pos_keys[-1][1][2] > 0.5 * abs(plain.pos_keys[-1][1][2]) > 0
    assert turned.pos_keys[-1][1][2] < 0 and np.isclose(turned.pos_keys[-1][1][2], -plain.pos_keys[-1][1][2], atol=1e-3)
