"""Contracts for the shell-to-MCP bridge used by build agents."""

import importlib.util
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def _load_bridge():
    spec = importlib.util.spec_from_file_location(
        "call_phyxel_mcp", ROOT / "tools" / "call_phyxel_mcp.py"
    )
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def test_bridge_forwards_vulkan_sdk_to_mcp_server(monkeypatch):
    monkeypatch.setenv("VULKAN_SDK", r"C:\VulkanSDK\test")

    environment = _load_bridge()._server_environment()

    assert environment["VULKAN_SDK"] == r"C:\VulkanSDK\test"
