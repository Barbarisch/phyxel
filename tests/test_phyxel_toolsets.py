"""Game sessions get the game toolset: no engine build, no engine-global resource edits, no
engine-internals debugging. The engine repo's own (unpinned) session keeps every tool."""
from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools" / "phyxel-cli"))
sys.path.insert(0, str(REPO / "scripts" / "mcp"))

import toolsets  # noqa: E402
from phyxel_cli import mcp as phyxel_mcp, paths  # noqa: E402


def _server(code: str, toolset) -> dict:
    """Run code against the real server module with PHYXEL_TOOLSET set (None = unset)."""
    env = dict(os.environ)
    env.pop("PHYXEL_PROJECT", None)
    env["PHYXEL_API_PORT"] = "1"  # nothing listens: no tool may need the engine here
    if toolset is None:
        env.pop("PHYXEL_TOOLSET", None)
    else:
        env["PHYXEL_TOOLSET"] = toolset
    prog = "import asyncio, json\nimport phyxel_mcp_server as s\n" + code
    out = subprocess.run([sys.executable, "-c", prog], cwd=str(REPO / "scripts" / "mcp"),
                         env=env, capture_output=True, text=True, timeout=60)
    assert out.returncode == 0, out.stderr
    return json.loads(out.stdout.strip().splitlines()[-1])


LIST = "print(json.dumps([t.name for t in asyncio.run(s.list_tools())]))\n"


@pytest.fixture(scope="module")
def listings():
    return {ts: _server(LIST, ts) for ts in (None, "all", "game", "bogus")}


def test_game_toolset_hides_engine_tools(listings):
    game = set(listings["game"])
    assert "build_project" not in game, "game sessions can rebuild the shared engine binary"
    assert not (game & toolsets.ENGINE_ONLY)
    for keep in ("screenshot", "load_game_definition", "create_game_npc", "launch_engine",
                 "engine_identity", "generate_asset", "package_game"):
        assert keep in game, keep


def test_unpinned_and_all_and_unknown_keep_everything(listings):
    full = listings[None]
    assert listings["all"] == full and listings["bogus"] == full
    assert len(listings["game"]) == len(full) - len(toolsets.ENGINE_ONLY)


def test_engine_only_names_exist(listings):
    """Drift guard: a renamed/removed tool must not linger in ENGINE_ONLY."""
    missing = toolsets.ENGINE_ONLY - set(listings[None])
    assert not missing, missing


def test_hidden_tool_call_is_refused_not_run():
    r = _server("print(json.dumps(asyncio.run(s._dispatch_tool('build_project', {}))))\n",
                "game")
    assert r.get("error") == "tool_not_in_toolset", r


def test_phyxel_mcp_sets_game_toolset_for_linked_projects(tmp_path, monkeypatch):
    cfg = tmp_path / "userconfig"
    monkeypatch.setenv("APPDATA", str(cfg))
    monkeypatch.setenv("XDG_CONFIG_HOME", str(cfg))
    monkeypatch.setenv("PHYXEL_HOME", str(REPO))
    monkeypatch.delenv("PHYXEL_TOOLSET", raising=False)
    monkeypatch.setattr(paths, "_port_in_use", lambda port: False)
    seen = {}

    def fake_run(args, env=None, cwd=None):
        seen.update(env)
        return subprocess.CompletedProcess(args, 0)

    monkeypatch.setattr(phyxel_mcp.subprocess, "run", fake_run)
    monkeypatch.setattr(phyxel_mcp.sys, "platform", "win32")  # take the subprocess path

    game = tmp_path / "Game"
    (game / ".phyxel").mkdir(parents=True)
    (game / ".phyxel" / "config.json").write_text('{"apiPort": 8150}', encoding="utf-8")
    monkeypatch.chdir(game)
    monkeypatch.delenv("PHYXEL_PROJECT", raising=False)
    assert phyxel_mcp.main() == 0
    assert seen["PHYXEL_TOOLSET"] == "game"

    (game / ".phyxel" / "config.json").write_text('{"apiPort": 8150, "toolset": "all"}',
                                                  encoding="utf-8")
    seen.clear()
    phyxel_mcp.main()
    assert seen["PHYXEL_TOOLSET"] == "all"

    plain = tmp_path / "NotAProject"
    plain.mkdir()
    monkeypatch.chdir(plain)
    seen.clear()
    phyxel_mcp.main()
    assert "PHYXEL_TOOLSET" not in seen and "PHYXEL_PROJECT" not in seen
