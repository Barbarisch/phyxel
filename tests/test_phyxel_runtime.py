"""Game engines run a PROMOTED copy of the engine binary, so an engine-dev rebuild can always
link and never changes the engine under a running game."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools" / "phyxel-cli"))

from phyxel_cli import engine, paths, runtime  # noqa: E402

WIN = sys.platform.startswith("win")
# A small, dependency-free Windows program that keeps running, standing in for phyxel.exe.
PING = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "PING.EXE"


def _fake_home(tmp_path: Path, exe_bytes: bytes = b"engine-v1") -> Path:
    home = tmp_path / "engine"
    (home / "scripts" / "mcp").mkdir(parents=True)
    (home / "scripts" / "mcp" / "phyxel_mcp_server.py").write_text("", encoding="utf-8")
    out = home / "build" / "editor" / "Release"
    out.mkdir(parents=True)
    (out / runtime.exe_name()).write_bytes(exe_bytes)
    (out / "python312.dll").write_bytes(b"dll")
    (out / "phyxel_editor.lib").write_bytes(b"lib" * 1000)
    (home / "shaders").mkdir()
    (home / "shaders" / "blur.frag.spv").write_bytes(b"spv-v1")
    (home / "shaders" / "blur.frag").write_text("// source", encoding="utf-8")
    return home


def test_promote_copies_binary_and_dlls_and_becomes_what_games_run(tmp_path):
    home = _fake_home(tmp_path)
    r = runtime.promote(home)
    d = Path(r["dir"])
    assert sorted(p.name for p in d.iterdir()) == sorted([runtime.exe_name(), "python312.dll", "shaders"])
    assert "warnings" not in r
    assert paths.engine_binary(home) == d / runtime.exe_name()
    assert paths.engine_binary(home, promoted=False) == home / "build/editor/Release" / runtime.exe_name()

    # An engine-dev rebuild changes the build output, not what games run.
    (home / "build/editor/Release" / runtime.exe_name()).write_bytes(b"engine-v2")
    assert (d / runtime.exe_name()).read_bytes() == b"engine-v1"


def test_promote_carries_the_shaders_a_later_pull_cannot_change(tmp_path):
    # Feedback 2026-12-28 (EndarSpire2): a pull deleted shaders/blur.frag.spv and every promoted engine, which read
    # the repo's shaders/, exited at start. The runtime keeps the .spv files it was promoted with.
    home = _fake_home(tmp_path)
    r = runtime.promote(home)
    d = Path(r["dir"])
    assert r["shaders"] == 1
    assert sorted(p.name for p in (d / "shaders").iterdir()) == ["blur.frag.spv"]   # compiled shaders only
    (home / "shaders" / "blur.frag.spv").unlink()
    assert (d / "shaders" / "blur.frag.spv").read_bytes() == b"spv-v1"


def test_promote_warns_when_the_python_dll_is_missing(tmp_path):
    home = _fake_home(tmp_path)
    (home / "build/editor/Release/python312.dll").unlink()
    r = runtime.promote(home)
    assert WIN is bool(r.get("warnings"))


def test_promote_without_a_build_fails_loudly(tmp_path):
    home = _fake_home(tmp_path)
    with pytest.raises(FileNotFoundError):
        runtime.promote(home, config="Debug")


def test_prune_keeps_recent_and_current(tmp_path):
    home = _fake_home(tmp_path)
    recs = []
    for _ in range(6):
        recs.append(runtime.promote(home))
    dirs = sorted(p.name for p in runtime.runtime_root(home).iterdir() if p.is_dir())
    assert len(dirs) == runtime.KEEP
    assert Path(recs[-1]["dir"]).name in dirs and runtime.current(home)["dir"] == recs[-1]["dir"]


@pytest.mark.skipif(not WIN or not PING.is_file(), reason="Windows exe locking")
def test_rebuild_can_link_while_a_game_runs_the_promoted_engine(tmp_path):
    home = _fake_home(tmp_path)
    build_exe = home / "build/editor/Release" / runtime.exe_name()
    shutil.copy2(PING, build_exe)

    # Control: a game running the BUILD OUTPUT locks it - the "linker" cannot overwrite it.
    p = subprocess.Popen([str(build_exe), "-n", "30", "127.0.0.1"], stdout=subprocess.DEVNULL)
    try:
        time.sleep(0.5)
        with pytest.raises(PermissionError):
            build_exe.write_bytes(b"relinked")
    finally:
        p.kill()
        p.wait()

    # Promoted: the game runs the copy, the rebuild links.
    time.sleep(0.3)
    rec = runtime.promote(home)
    p = subprocess.Popen([rec["binary"], "-n", "30", "127.0.0.1"], stdout=subprocess.DEVNULL)
    try:
        time.sleep(0.5)
        build_exe.write_bytes(b"relinked")  # must not raise
        assert runtime.prune(home, keep=0) == []  # the running runtime is the current one
    finally:
        p.kill()
        p.wait()


def test_phyxel_up_launches_the_promoted_engine(tmp_path, monkeypatch):
    cfg = tmp_path / "userconfig"
    monkeypatch.setenv("APPDATA", str(cfg))
    monkeypatch.setenv("XDG_CONFIG_HOME", str(cfg))
    home = _fake_home(tmp_path)
    monkeypatch.setenv("PHYXEL_HOME", str(home))
    monkeypatch.setattr(paths, "_port_in_use", lambda port: False)
    monkeypatch.setattr(engine, "_ping", lambda port, timeout=1.0: False)
    launched = {}

    class P:
        pid = 1234

    monkeypatch.setattr(engine, "_spawn_detached",
                        lambda args, cwd: (launched.update(args=args, cwd=cwd), P())[1])
    game = tmp_path / "Game"
    (game / ".phyxel").mkdir(parents=True)
    (game / ".phyxel" / "config.json").write_text('{"apiPort": 8160}', encoding="utf-8")

    engine.ensure_up(game)
    assert Path(launched["args"][0]) == home / "build/editor/Release" / runtime.exe_name()
    rec = runtime.promote(home)
    engine.ensure_up(game)
    assert launched["args"][0] == rec["binary"] and Path(launched["cwd"]) == home


def test_game_session_launch_engine_uses_the_promoted_engine(tmp_path):
    home = _fake_home(tmp_path)
    rec = runtime.promote(home)
    (home / "build/editor/Debug").mkdir(parents=True)
    (home / "build/editor/Debug" / "phyxel.exe").write_bytes(b"debug")
    code = f"""
import asyncio, json
from pathlib import Path
import phyxel_mcp_server as s
s.PROJECT_ROOT = Path({str(home)!r})
seen = []
class P:
    pid = 1
    def poll(self): return None
def fake_spawn(cmd, cwd, **kw):
    seen.append(cmd[0]); return P(), []
# The launch checks who owns the port (netstat) and starts the engine through engine_spawn's helper:
# fake both at the seam instead of subprocess.Popen, which the port check also uses.
s.engine_port.port_owner = lambda port: None
s.engine_spawn.spawn_detached = fake_spawn
r1 = asyncio.run(s._launch_engine({{}}))
s._engine_process = None
r2 = asyncio.run(s._launch_engine({{"config": "Debug"}}))
print(json.dumps(seen))
"""
    env = dict(os.environ, PHYXEL_API_PORT="1", PHYXEL_PROJECT=str(tmp_path / "Game"))
    out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                         env=env, capture_output=True, text=True, timeout=60)
    assert out.returncode == 0, out.stderr
    seen = json.loads(out.stdout.strip().splitlines()[-1])
    assert seen[0] == rec["binary"], "game session did not run the promoted engine"
    # An explicit config runs that build - through its shadow copy (shadow/Debug-<stamp>/phyxel.exe) so a
    # rebuild can overwrite build/editor/Debug while the engine runs.
    dbg = Path(seen[1])
    assert dbg.name == "phyxel.exe" and (dbg.parent.name == "Debug" or dbg.parent.name.startswith("Debug-")), \
        f"explicit config ignored: {seen[1]}"
