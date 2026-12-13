from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_common_one_run_surface_record_is_six_floats():
    header = (ROOT / "engine" / "include" / "core" / "water" / "WaterCoreGpu.h").read_text(
        encoding="utf-8"
    )
    source = (ROOT / "engine" / "src" / "core" / "water" / "WaterCoreGpu.cpp").read_text(
        encoding="utf-8"
    )
    shader = (ROOT / "shaders" / "wc_surface.comp").read_text(encoding="utf-8")

    assert "kOneRunSurfaceRecordBytes = 6 * sizeof(float)" in header
    assert "atomicAdd(lists[0], 1u) * 6u" in shader
    assert "const VkDeviceSize kRec[3] = {kOneRunSurfaceRecordBytes" in source
    assert "const uint64_t listBytes[3] = {kOneRunSurfaceRecordBytes" in source
