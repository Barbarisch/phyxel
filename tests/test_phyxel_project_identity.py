"""A game project's agent session must only ever drive ITS OWN engine.

Two failure paths, both seen on a real machine (9 projects sharing port 8106 - copied
project folders copy `.phyxel/config.json`):
  1. CLI: a copied project keeps its source's port, so both sessions target one engine.
  2. MCP server: it only checked that *a* project was loaded, never that it was *this* one,
     so the copy's session silently edited the source project's world.

These tests go through the public entry points (scaffold.link, engine.ensure_up, the MCP
server's _dispatch_tool) so they are meaningful against the pre-fix code too.
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools" / "phyxel-cli"))
sys.path.insert(0, str(REPO / "scripts" / "mcp"))

from phyxel_cli import engine, paths, scaffold  # noqa: E402
import engine_identity  # noqa: E402


@pytest.fixture
def machine(tmp_path, monkeypatch):
    """A hermetic per-machine config dir; no real sockets considered busy."""
    cfg = tmp_path / "userconfig"
    monkeypatch.setenv("APPDATA", str(cfg))
    monkeypatch.setenv("XDG_CONFIG_HOME", str(cfg))
    monkeypatch.delenv("PHYXEL_HOME", raising=False)
    monkeypatch.setattr(paths, "_port_in_use", lambda port: False)
    return tmp_path


def _port(d: Path) -> int:
    return json.loads((d / ".phyxel" / "config.json").read_text(encoding="utf-8"))["apiPort"]


# --- CLI: copies get their own port ----------------------------------------------------

def test_copied_project_gets_its_own_port(machine):
    a = machine / "Projects" / "CityBench"
    a.mkdir(parents=True)
    scaffold.link(a)
    pa = _port(a)
    b = machine / "Projects" / "CityBench_F2"
    shutil.copytree(a, b)
    assert _port(b) == _port(a)  # the copy starts out sharing (the real-world state)

    scaffold.link(b)  # what `phyxel link`/`up`/`phyxel-mcp` run in the copy
    assert _port(b) != _port(a), "copy still shares its source's engine port"
    scaffold.link(a)
    assert _port(a) == pa  # the source keeps its port


def test_claim_is_idempotent_and_keeps_other_config_keys(machine):
    a = machine / "A"
    a.mkdir()
    scaffold.link(a)
    cfg = json.loads((a / ".phyxel" / "config.json").read_text(encoding="utf-8"))
    cfg["extra"] = {"keep": True}
    (a / ".phyxel" / "config.json").write_text(json.dumps(cfg), encoding="utf-8")
    first = _port(a)
    for _ in range(5):
        r = paths.claim_project_port(a)
        assert r == {"port": first, "changed": False, "previous": first, "reason": "kept"}
    assert json.loads((a / ".phyxel" / "config.json").read_text())["extra"] == {"keep": True}


def test_legacy_registry_without_owners_first_claimer_keeps(machine):
    """Today's machines: registry is a bare port list, several projects on one port."""
    paths.save_config({"assigned_ports": [8106]})
    ds = []
    for name in ("C1", "C2", "C3"):
        d = machine / name
        (d / ".phyxel").mkdir(parents=True)
        (d / ".phyxel" / "config.json").write_text('{"apiPort": 8106}', encoding="utf-8")
        ds.append(d)
    results = [paths.claim_project_port(d) for d in ds]
    assert results[0]["port"] == 8106 and not results[0]["changed"]
    assert len({_port(d) for d in ds}) == 3


def test_stale_owner_releases_the_port(machine):
    a = machine / "A"
    a.mkdir()
    scaffold.link(a)
    p = _port(a)
    b = machine / "B"
    shutil.copytree(a, b)
    shutil.rmtree(a)  # the original was deleted: the copy may inherit its port
    assert paths.claim_project_port(b)["port"] == p


def test_doctor_fix_separates_many_copies(machine, capsys):
    """Stress: the real 9-way 8106 collision, legacy registry, fixed in one pass."""
    from phyxel_cli import cli
    root = machine / "Projects"
    names = ["CityBench"] + [f"CityBench_{s}" for s in ("C25L", "C25M", "C100b", "F1", "F2",
                                                         "F3", "F4", "ProxyRig")]
    for n in names:
        (root / n / ".phyxel").mkdir(parents=True)
        (root / n / ".phyxel" / "config.json").write_text('{"apiPort": 8106}', encoding="utf-8")
    assert cli.main(["doctor", "--root", str(root)]) == 1  # reports, changes nothing
    assert {_port(root / n) for n in names} == {8106}
    assert cli.main(["doctor", "--root", str(root), "--fix"]) == 0
    ports = [_port(root / n) for n in names]
    assert len(set(ports)) == len(names), ports
    assert 8106 in ports
    assert cli.main(["doctor", "--root", str(root)]) == 0  # clean afterwards


# --- a fake engine: records every request, reports a loaded project -----------------------

class FakeEngine:
    def __init__(self, loaded_project):
        self.loaded = loaded_project
        self.paths: list = []
        outer = self

        class H(BaseHTTPRequestHandler):
            def _reply(self, body):
                data = json.dumps(body).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                outer.paths.append(self.path.split("?")[0])
                if self.path.startswith("/api/engine/status"):
                    self._reply({"running": True, "mode": "project", "pid": 4242,
                                 "loaded_project": outer.loaded, "port": outer.port})
                elif self.path.startswith("/api/project/info"):
                    self._reply({"project_dir": outer.loaded})
                else:
                    self._reply({"entities": []})

            def do_POST(self):
                self.do_GET()

            def log_message(self, *a):
                pass

        self.httpd = HTTPServer(("127.0.0.1", 0), H)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()


def _dispatch_in_server(port: int, project: str, tool: str, extra_env=None) -> dict:
    """Run one tool through the real MCP server module, pinned like phyxel-mcp pins it."""
    code = (
        "import asyncio, json, sys\n"
        "import phyxel_mcp_server as s\n"
        f"r = asyncio.run(s._dispatch_tool({tool!r}, {{}}))\n"
        "print(json.dumps(r))\n")
    env = dict(os.environ, PHYXEL_API_PORT=str(port), PHYXEL_PROJECT=project,
               **(extra_env or {}))
    env.pop("PHYXEL_API_URL", None)
    out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                         env=env, capture_output=True, text=True, timeout=60)
    assert out.returncode == 0, out.stderr
    return json.loads(out.stdout.strip().splitlines()[-1])


@pytest.fixture
def two_projects(tmp_path):
    mine, theirs = tmp_path / "MyGame", tmp_path / "OtherGame"
    mine.mkdir()
    theirs.mkdir()
    return mine, theirs


def test_mcp_refuses_to_drive_another_projects_engine(two_projects):
    mine, theirs = two_projects
    eng = FakeEngine(str(theirs))
    try:
        r = _dispatch_in_server(eng.port, str(mine), "list_entities")
    finally:
        eng.close()
    assert r.get("error") == "engine_project_mismatch", r
    assert set(eng.paths) <= {"/api/engine/status"}, f"tool reached the engine: {eng.paths}"


def test_mcp_drives_its_own_engine(two_projects):
    mine, _ = two_projects
    # Same dir, spelled differently (case + trailing separator) must still match.
    spelled = str(mine).upper() + os.sep if sys.platform.startswith("win") else str(mine) + os.sep
    eng = FakeEngine(spelled)
    try:
        r = _dispatch_in_server(eng.port, str(mine), "list_entities")
    finally:
        eng.close()
    assert "error" not in r, r
    assert "/api/entities" in eng.paths


def test_mcp_foreign_override(two_projects):
    mine, theirs = two_projects
    eng = FakeEngine(str(theirs))
    try:
        r = _dispatch_in_server(eng.port, str(mine), "list_entities",
                                {engine_identity.ALLOW_FOREIGN_ENV: "1"})
    finally:
        eng.close()
    assert "error" not in r and "/api/entities" in eng.paths


def test_engine_identity_tool_reports_mismatch(two_projects):
    mine, theirs = two_projects
    eng = FakeEngine(str(theirs))
    try:
        r = _dispatch_in_server(eng.port, str(mine), "engine_identity")
    finally:
        eng.close()
    assert r["match"] is False and r["engine_pid"] == 4242
    assert r["problem"]["error"] == "engine_project_mismatch"


def test_phyxel_up_refuses_a_port_held_by_another_project(machine, two_projects):
    mine, theirs = two_projects
    eng = FakeEngine(str(theirs))
    try:
        paths.set_project_port(mine, eng.port)
        r = engine.ensure_up(mine)
    finally:
        eng.close()
    assert r["status"] == "error" and "another project" in r["error"], r


# --- pure rule -------------------------------------------------------------------------

@pytest.mark.parametrize("expected,status,verdict", [
    (None, {"loaded_project": "/x"}, None),            # unpinned engine-repo session
    ("/x", None, None),                                # engine unreachable
    ("/x", {"error": "boom"}, None),
    ("/x", {"loaded_project": None}, None),            # no project loaded yet
    ("/x", {"loaded_project": "/y"}, "engine_project_mismatch"),
])
def test_check_identity_rule(expected, status, verdict):
    r = engine_identity.check_identity(expected, status)
    assert (r or {}).get("error") == verdict


def test_relative_engine_path_resolves_against_engine_cwd(tmp_path):
    (tmp_path / "proj").mkdir()
    assert engine_identity.check_identity(
        str(tmp_path / "proj"), {"loaded_project": "proj"}, engine_cwd=tmp_path) is None
