"""Codex (or any MCP agent) gets what a Claude session gets: MCP wiring, project instructions,
the game-dev guides, and the feedback loop to engine development - all without Claude's plugin.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tomllib
from datetime import date
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools" / "phyxel-cli"))
sys.path.insert(0, str(REPO / "scripts" / "mcp"))

from phyxel_cli import mcp as phyxel_mcp, paths, scaffold  # noqa: E402


@pytest.fixture
def machine(tmp_path, monkeypatch):
    cfg = tmp_path / "userconfig"
    monkeypatch.setenv("APPDATA", str(cfg))
    monkeypatch.setenv("XDG_CONFIG_HOME", str(cfg))
    monkeypatch.delenv("PHYXEL_HOME", raising=False)
    monkeypatch.setattr(paths, "_port_in_use", lambda port: False)
    return tmp_path


# --- scaffold ------------------------------------------------------------------------------

def test_link_wires_codex_and_agents_md(machine):
    g = machine / "Game"
    g.mkdir()
    scaffold.link(g)
    cfg = tomllib.loads((g / ".codex" / "config.toml").read_text(encoding="utf-8"))
    assert cfg["mcp_servers"]["phyxel"]["command"] == "phyxel-mcp"
    agents = (g / "AGENTS.md").read_text(encoding="utf-8")
    port = paths.project_api_port(g)
    assert str(port) in agents
    for must in ("engine_identity", "engine_guide", "engine_feedback", "engine_feedback_status"):
        assert must in agents, must
    for committed in (".codex/config.toml", "AGENTS.md", ".mcp.json"):
        assert ":\\" not in (g / committed).read_text(encoding="utf-8"), "absolute path committed"


def test_link_keeps_existing_files_and_appends_server(machine):
    g = machine / "Game"
    (g / ".codex").mkdir(parents=True)
    (g / ".codex" / "config.toml").write_text('model = "x"\n', encoding="utf-8")
    (g / "AGENTS.md").write_text("mine\n", encoding="utf-8")
    scaffold.link(g)
    scaffold.link(g)  # idempotent: no duplicate table
    cfg = tomllib.loads((g / ".codex" / "config.toml").read_text(encoding="utf-8"))
    assert cfg["model"] == "x" and cfg["mcp_servers"]["phyxel"]["command"] == "phyxel-mcp"
    assert (g / "AGENTS.md").read_text(encoding="utf-8") == "mine\n"


def test_phyxel_mcp_finds_project_from_a_subfolder(machine, monkeypatch):
    g = machine / "Game"
    g.mkdir()
    scaffold.link(g)
    sub = g / "scripts" / "deep"
    sub.mkdir(parents=True)
    seen = {}
    monkeypatch.setenv("PHYXEL_HOME", str(REPO))
    monkeypatch.delenv("PHYXEL_PROJECT", raising=False)
    monkeypatch.setattr(phyxel_mcp.subprocess, "run",
                        lambda args, env=None, cwd=None: (seen.update(env),
                                                          subprocess.CompletedProcess(args, 0))[1])
    monkeypatch.setattr(phyxel_mcp.sys, "platform", "win32")
    monkeypatch.chdir(sub)
    phyxel_mcp.main()
    assert Path(seen["PHYXEL_PROJECT"]) == g.resolve()
    assert seen["PHYXEL_API_PORT"] == str(paths.project_api_port(g))


# --- MCP tools through the real server -----------------------------------------------------

def _call(tool: str, args: dict, home: Path, project: str = "MyGame",
          toolset: str = "game") -> dict:
    code = ("import asyncio, json\nimport phyxel_mcp_server as s\n"
            f"print(json.dumps(asyncio.run(s._dispatch_tool({tool!r}, {args!r}))))\n")
    env = dict(os.environ, PHYXEL_API_PORT="1", PHYXEL_TOOLSET=toolset,
               PHYXEL_PROJECT=str(home / project), PHYXEL_FEEDBACK_HOME=str(home))
    out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                         env=env, capture_output=True, text=True, timeout=60)
    assert out.returncode == 0, out.stderr
    return json.loads(out.stdout.strip().splitlines()[-1])


def test_feedback_round_trip_open_then_resolved(tmp_path):
    r = _call("engine_feedback", {"type": "bug", "text": "list_doors returns []\nafter a reload"},
              tmp_path)
    assert r.get("success"), r
    inbox = (tmp_path / "docs" / "feedback" / "inbox.md").read_text(encoding="utf-8")
    assert f"## {date.today().isoformat()} — MyGame — bug\nlist_doors returns [] after a reload\n" in inbox

    st = _call("engine_feedback_status", {}, tmp_path)
    assert st["counts"]["open"] == 1 and st["entries"][0]["id"] == r["id"]

    # The engine session triages: moves it to the archive with a resolution note.
    entry = inbox[inbox.index("## "):]
    (tmp_path / "docs" / "feedback" / "inbox.md").write_text("# Feedback inbox\n", encoding="utf-8")
    (tmp_path / "docs" / "feedback" / "archive.md").write_text(
        "# Feedback archive\n\n" + entry + "> **RESOLVED:** door registry survives reload.\n",
        encoding="utf-8")
    st = _call("engine_feedback_status", {}, tmp_path)
    e = st["entries"][0]
    assert (e["status"], e["id"]) == ("resolved", r["id"]), e
    assert "door registry survives reload" in e["resolution"]
    other = _call("engine_feedback_status", {}, tmp_path, project="OtherGame")
    assert other["entries"] == []


def test_feedback_rejects_bad_type_and_empty_text(tmp_path):
    assert "error" in _call("engine_feedback", {"type": "wish", "text": "x"}, tmp_path)
    assert "error" in _call("engine_feedback", {"type": "bug", "text": "  \n "}, tmp_path)
    assert not (tmp_path / "docs" / "feedback" / "inbox.md").exists()


def test_engine_guide_serves_the_plugin_skills(tmp_path):
    lst = _call("engine_guide", {}, tmp_path)
    names = {t["topic"] for t in lst["topics"]}
    skills = {p.parent.name for p in (REPO / "tools/phyxel-gamedev/skills").glob("*/SKILL.md")}
    assert skills <= names and "phyxel-playtest" in names
    g = _call("engine_guide", {"topic": "playtest"}, tmp_path)
    body = (REPO / "tools/phyxel-gamedev/skills/phyxel-playtest/SKILL.md").read_text(encoding="utf-8")
    assert g["topic"] == "phyxel-playtest" and g["guide"].strip() in body
    assert "error" in _call("engine_guide", {"topic": "nope"}, tmp_path)


def test_new_tools_are_in_the_game_toolset():
    code = "import asyncio, json\nimport phyxel_mcp_server as s\nprint(json.dumps([t.name for t in asyncio.run(s.list_tools())]))\n"
    env = dict(os.environ, PHYXEL_API_PORT="1", PHYXEL_TOOLSET="game")
    env.pop("PHYXEL_PROJECT", None)
    out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                         env=env, capture_output=True, text=True, timeout=60)
    names = set(json.loads(out.stdout.strip().splitlines()[-1]))
    assert {"engine_guide", "engine_feedback", "engine_feedback_status"} <= names
