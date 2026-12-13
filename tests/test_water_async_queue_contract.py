from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_async_ripples_use_the_water_compute_queue_not_the_render_queue():
    source = (ROOT / "engine" / "src" / "core" / "water" / "WaterCoreManager.cpp").read_text(
        encoding="utf-8"
    )
    start = source.index("bool WaterCoreManager::initGpuAsync")
    end = source.index("void WaterCoreManager::refreshRippleShapeStats", start)
    init = source[start:end]

    assert "rg->init(device, physical, waterQueue, waterQueueFamily" in init
    assert "rg->init(device, physical, graphicsQueue, graphicsQueueFamily" not in init
