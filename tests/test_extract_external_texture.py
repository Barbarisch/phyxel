"""The character importer samples a base-colour texture stored as a separate file beside a .gltf (PNG or DDS),
not only embedded ones (feedback 2026-12-31 skytest: colours were lost on extracted Skyrim models)."""
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "asset_pipeline"))
pygltflib = pytest.importorskip("pygltflib")
PIL = pytest.importorskip("PIL.Image")
import extract_animation as X  # noqa: E402


def _gltf_with_image(tmp_path, filename):
    g = pygltflib.GLTF2()
    g.images = [pygltflib.Image(uri=filename)]
    g.textures = [pygltflib.Texture(source=0)]
    g.materials = [pygltflib.Material(pbrMetallicRoughness=pygltflib.PbrMetallicRoughness(
        baseColorTexture=pygltflib.TextureInfo(index=0)))]
    g._phx_dir = tmp_path
    return g


def test_external_png_is_sampled(tmp_path):
    PIL.new("RGB", (4, 4), (200, 30, 10)).save(tmp_path / "skin.png")
    X._texture_cache.clear()
    img = X.load_material_texture(_gltf_with_image(tmp_path, "skin.png"), 0)
    assert img is not None
    assert X.sample_texture(img, 0.5, 0.5) == [round(200 / 255, 4), round(30 / 255, 4), round(10 / 255, 4)]


def test_external_dds_is_sampled(tmp_path):
    PIL.new("RGBA", (8, 8), (10, 120, 240, 255)).save(tmp_path / "skin.dds")
    X._texture_cache.clear()
    img = X.load_material_texture(_gltf_with_image(tmp_path, "skin.dds"), 0)
    assert img is not None
    r, g, b = X.sample_texture(img, 0.5, 0.5)
    assert b > 0.8 and r < 0.2


def test_missing_file_gives_no_texture(tmp_path):
    X._texture_cache.clear()
    assert X.load_material_texture(_gltf_with_image(tmp_path, "nope.png"), 0) is None
