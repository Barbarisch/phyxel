import math
import pathlib
import sys

import numpy as np


sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from water_disturbance_overlay import camera_basis, project
from water_disturbance_pixels import water_projection


POSE = {"x": -2219.0, "y": 92.5, "z": -1331.0, "yaw": -135.0, "pitch": -16.0}


def test_camera_basis_is_orthonormal():
    forward, right, up = camera_basis(POSE)
    assert math.isclose(float(forward @ right), 0.0, abs_tol=1e-12)
    assert math.isclose(float(forward @ up), 0.0, abs_tol=1e-12)
    assert math.isclose(float(right @ up), 0.0, abs_tol=1e-12)
    assert np.allclose([np.linalg.norm(forward), np.linalg.norm(right), np.linalg.norm(up)], 1.0)


def test_lake_drop_world_coordinate_projects_to_known_video_pixel():
    # Independently established by the engine camera convention used by water_seam_seen.py.
    pixel = project(POSE, [-2226.5, 90.0, -1339.5], 1280, 842, 45.0)
    assert pixel is not None
    assert np.allclose(pixel, [702.1462418823592, 358.1313469215423], atol=1e-6)


def test_point_behind_camera_is_not_projected():
    forward, _, _ = camera_basis(POSE)
    eye = np.array([POSE["x"], POSE["y"], POSE["z"]])
    assert project(POSE, eye - forward, 1280, 842, 45.0) is None


def test_pixel_to_water_plane_mapping_inverts_lake_drop_projection():
    meta = {
        "pose": POSE,
        "fov_y_deg": 45.0,
        "water_level": 90.0,
        "scan": {"centre": [-2226.5, -1339.5]},
    }
    mask, world_x, world_z = water_projection(meta, 1280, 842, 16.0)
    pixel_x, pixel_y = project(POSE, [-2226.5, 90.0, -1339.5], 1280, 842, 45.0)
    x = int(math.floor(pixel_x))
    y = int(math.floor(pixel_y))
    assert mask[y, x]
    # The inverse samples the centre of the containing pixel, hence this tolerance.
    assert np.allclose([world_x[y, x], world_z[y, x]], [-2226.5, -1339.5], atol=0.02)
