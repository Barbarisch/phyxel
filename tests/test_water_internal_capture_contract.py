"""Contracts for water evidence captured without an interactive Windows desktop.

The editor's existing screenshot path reads the presented swapchain image, so it is the
authoritative fallback when desktop/window capture is unavailable.  Raw RGBA support avoids an
image encoder in the timed path and can be streamed directly into ffmpeg.
"""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def source(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def test_screenshot_route_forwards_requested_format() -> None:
    api = source("engine/src/core/EngineAPIServer.cpp")
    start = api.index('// GET /api/screenshot')
    route = api[start : api.index('// POST /api/orbit-screenshots', start)]
    assert 'req.has_param("format")' in route
    assert 'params["format"]' in route
    assert 'queueAndWait("capture_screenshot", params' in route


def test_editor_screenshot_command_supports_raw_rgba_frames() -> None:
    app = source("editor/src/Application.cpp")
    start = app.index('cmd.action == "capture_screenshot"')
    handler = app[start : app.index('cmd.action == "run_script"', start)]
    assert 'cmd.params.value("format", "png")' in handler
    assert 'format == "rgba"' in handler
    assert 'std::ios::binary' in handler
    assert 'raw ? "rgba8"' in handler


def test_swapchain_capture_does_not_wait_for_unrelated_async_compute() -> None:
    render = source("engine/src/graphics/RenderCoordinator.cpp")
    start = render.index("std::vector<uint8_t> RenderCoordinator::captureScreenshot()")
    handler = render[start : render.index("void RenderCoordinator::wireItemEffects", start)]
    assert "vkDeviceWaitIdle" not in handler
    assert "vkQueueWaitIdle(vulkanDevice->getGraphicsQueue())" in handler
    assert "vkQueueWaitIdle(vulkanDevice->getPresentQueue())" in handler


def test_water_tour_can_record_from_internal_swapchain_frames() -> None:
    tour = source("tools/water_demo_tour.py")
    assert '"/api/screenshot?format=rgba"' in tour
    assert "frame_path.parent != screenshots_dir" in tour
    assert '"source": "internal_swapchain"' in tour
    assert 'ap.add_argument("--internal-capture"' in tour
    assert '"-r", "30"' in tour
