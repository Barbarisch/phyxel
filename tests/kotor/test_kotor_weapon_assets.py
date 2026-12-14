import json
from pathlib import Path

import pytest


ROOT = Path(__file__).resolve().parents[2]
TEMPLATES = ROOT / "resources" / "templates"


def _fine_voxels(path: Path):
    lines = path.read_text(encoding="utf-8").splitlines()
    geometry = [line.split() for line in lines if line and not line.startswith("#")]
    assert "# grid: 81" in lines
    assert geometry
    assert {parts[0] for parts in geometry} == {"V"}
    return geometry


@pytest.mark.parametrize(
    ("item_id", "glow_material", "light_color"),
    [
        ("energy_blade_blue", "glow_blue", [0.2, 0.55, 1.0]),
        ("energy_blade_red", "glow_red", [1.0, 0.12, 0.08]),
    ],
)
def test_energy_blades_use_fine_item_voxels_and_following_light(
    item_id, glow_material, light_color
):
    manifest = json.loads((TEMPLATES / "items_manifest.json").read_text(encoding="utf-8"))
    entry = manifest[item_id]
    assert entry == {
        "cells": 682,
        "dims_units": [0.0864, 1.3951, 0.0864],
        "file": f"weapons/{item_id}.voxel",
        "grid": 81,
        "grip_point_units": [0.0432, 0.1296, 0.0432],
    }

    geometry = _fine_voxels(TEMPLATES / entry["file"])
    assert len(geometry) == entry["cells"]
    assert glow_material in {parts[4] for parts in geometry}
    assert "Steel" in {parts[4] for parts in geometry}

    items = json.loads((ROOT / "resources" / "items.json").read_text(encoding="utf-8"))
    item = next(candidate for candidate in items["items"] if candidate["id"] == item_id)
    assert item["templateFile"] == entry["file"]
    assert item["held"]["gripOffset"] == pytest.approx(
        [-value for value in entry["grip_point_units"]]
    )
    assert "light" not in item["held"], "lights must use the torch/item-effects runtime path"
    assert item["effects"] == [
        {
            "id": "blade_glow",
            "anchor": [0.0432, 0.8457, 0.0432],
            "light": {
                "color": light_color,
                "intensity": 1.7,
                "radius": 4.5,
            },
        }
    ]


def test_energy_blades_are_registered_as_fine_emissive_weapons():
    catalog = json.loads((TEMPLATES / "template_catalog.json").read_text(encoding="utf-8"))
    for item_id, material in (
        ("energy_blade_blue", "glow_blue"),
        ("energy_blade_red", "glow_red"),
    ):
        entry = catalog[item_id]
        assert entry["category"] == "weapons"
        assert entry["resolution_class"] == "fine-81"
        assert entry["fine_voxels"] == 682
        assert entry["cubes"] == entry["subcubes"] == entry["microcubes"] == 0
        assert material in entry["materials"]
        assert entry["item_ids"] == [item_id]


def test_energy_pistol_uses_fine_voxels_and_authored_muzzle():
    manifest = json.loads((TEMPLATES / "items_manifest.json").read_text(encoding="utf-8"))
    entry = manifest["energy_pistol"]
    assert entry == {
        "cells": 975,
        "dims_units": [0.1358, 0.4444, 0.0741],
        "file": "weapons/energy_pistol.voxel",
        "grid": 81,
        "grip_point_units": [0.0679, 0.0926, 0.0432],
    }
    geometry = _fine_voxels(TEMPLATES / entry["file"])
    assert len(geometry) == entry["cells"]
    assert {"Steel", "glow_red"}.issubset({parts[4] for parts in geometry})

    items = json.loads((ROOT / "resources" / "items.json").read_text(encoding="utf-8"))
    pistol = next(item for item in items["items"] if item["id"] == "energy_pistol")
    assert pistol["held"]["gripOffset"] == pytest.approx(
        [-value for value in entry["grip_point_units"]]
    )
    assert pistol["held"]["gripEulerDeg"] == [90, 0, 0]
    ranged = pistol["ranged"]
    assert ranged["muzzleAnchor"] == pytest.approx([0.0679, 0.4383, 0.0432])
    assert ranged["projectileSpeed"] > 0
    assert ranged["range"] > 10
    assert ranged["light"] is True
    assert ranged["lightIntensity"] > 0
    assert ranged["lightRadius"] > 0

    catalog = json.loads((TEMPLATES / "template_catalog.json").read_text(encoding="utf-8"))
    asset = catalog["energy_pistol"]
    assert asset["category"] == "weapons"
    assert asset["resolution_class"] == "fine-81"
    assert asset["fine_voxels"] == 975
    assert asset["item_ids"] == ["energy_pistol"]

