"""Cross-platform path & per-machine config resolution.

This module is the ONLY place that knows machine- and OS-specific details (where the engine
repo lives, the executable name, the user-config location). Keeping that knowledge here is
what lets every committed project file (.mcp.json, .phyxel/config.json, CLAUDE.md) stay
path-free and identical on every machine/OS.
"""
from __future__ import annotations

import contextlib
import json
import os
import socket
import sys
import time
from pathlib import Path
from typing import Optional

APP = "phyxel"
PORT_BASE = 8091  # 8090 is reserved for the dev/editor default single instance


# --- per-machine user config -------------------------------------------------------------

def config_dir() -> Path:
    """OS-appropriate per-user config directory for Phyxel."""
    if sys.platform.startswith("win"):
        base = os.environ.get("APPDATA") or str(Path.home() / "AppData" / "Roaming")
        return Path(base) / APP
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / APP
    base = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / APP


def config_path() -> Path:
    return config_dir() / "config.json"


def load_config() -> dict:
    p = config_path()
    if p.is_file():
        try:
            return json.loads(p.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return {}
    return {}


def save_config(cfg: dict) -> Path:
    config_dir().mkdir(parents=True, exist_ok=True)
    p = config_path()
    p.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
    return p


# --- engine location ---------------------------------------------------------------------

def engine_home() -> Optional[Path]:
    """Resolve the Phyxel engine repo root.

    `PHYXEL_HOME` env var wins (handy for CI / one-off overrides); otherwise the value saved
    by `phyxel init`. Returns None if neither is set.
    """
    env = os.environ.get("PHYXEL_HOME")
    if env:
        return Path(env).expanduser()
    h = load_config().get("engine_home")
    return Path(h).expanduser() if h else None


def looks_like_engine(path: Path) -> bool:
    """Heuristic check that `path` is the Phyxel engine repo root."""
    return (path / "scripts" / "mcp" / "phyxel_mcp_server.py").is_file()


def mcp_server_script(home: Path) -> Path:
    return home / "scripts" / "mcp" / "phyxel_mcp_server.py"


def feedback_inbox(home: Path) -> Path:
    return home / "docs" / "feedback" / "inbox.md"


def feedback_archive(home: Path) -> Path:
    return home / "docs" / "feedback" / "archive.md"


def engine_binary(home: Path, promoted: bool = True) -> Optional[Path]:
    """The engine executable game engines run: the PROMOTED runtime when one exists (so engine
    rebuilds never touch a running game - see runtime.py), else the best-effort build output."""
    if promoted:
        from . import runtime
        rb = runtime.current_binary(home)
        if rb is not None:
            return rb
    name = "phyxel.exe" if sys.platform.startswith("win") else "phyxel"
    candidates = [
        home / name,
        home / "build" / "editor" / "Debug" / name,
        home / "build" / "editor" / "Release" / name,
        home / "build" / "editor" / name,
    ]
    # The NEWEST build, not the first one found: the repo-root copy is refreshed by a post-build step that fails
    # while an engine runs from it, so it goes stale; picking it first relaunched a game on a binary hours old
    # (feedback 2026-12-16: a tool the MCP listed was "Unknown RPG action" after a cold restart).
    present = [c for c in candidates if c.is_file()]
    return max(present, key=lambda c: c.stat().st_mtime) if present else None


# --- per-project config (committed, portable: just data, no paths) -----------------------

DEFAULT_API_PORT = 8090  # reserved for the dev/editor default single instance


def project_config(project_dir: Path) -> dict:
    p = project_dir / ".phyxel" / "config.json"
    if p.is_file():
        try:
            return json.loads(p.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return {}
    return {}


def project_api_port(project_dir: Path, default: int = DEFAULT_API_PORT) -> int:
    return int(project_config(project_dir).get("apiPort", default))


# --- port allocation (per-machine registry avoids collisions across projects) ------------

def _port_in_use(port: int) -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.settimeout(0.2)
        return s.connect_ex(("127.0.0.1", port)) == 0


def record_port(port: int) -> None:
    """Remember a port (e.g. one already committed in a project) so we never reallocate it."""
    cfg = load_config()
    assigned = set(cfg.get("assigned_ports", []))
    if port not in assigned:
        assigned.add(port)
        cfg["assigned_ports"] = sorted(assigned)
        save_config(cfg)


def allocate_port() -> int:
    """Pick the lowest free API port (>= PORT_BASE): not already assigned on this machine and
    not currently bound. Records it in the per-machine registry."""
    assigned = set(load_config().get("assigned_ports", []))
    port = PORT_BASE
    while port in assigned or _port_in_use(port):
        port += 1
    record_port(port)
    return port


# --- port OWNERSHIP (which project dir holds which port) ---------------------------------
#
# The committed `.phyxel/config.json` travels with a project folder, so COPYING a project
# copies its port and two projects end up on one engine. The per-machine registry therefore
# records an owner per port; a project whose port is owned by another live project is a copy
# and gets a fresh port. This runs from `phyxel-mcp`, `phyxel up` and `phyxel link`, i.e. at
# session start, so a copy is separated before its first tool call.


_OWNERS_KEY = "port_owners"


def normalize_dir(path: Path) -> str:
    p = Path(path).expanduser()
    try:
        p = p.resolve()
    except OSError:
        p = Path(os.path.abspath(p))
    return os.path.normcase(str(p)).rstrip("\\/")


@contextlib.contextmanager
def registry_lock(timeout: float = 10.0, stale_after: float = 30.0):
    """Cross-process lock around read-modify-write of the per-machine registry (a session's
    `phyxel-mcp` and its SessionStart `phyxel up` start at the same moment)."""
    config_dir().mkdir(parents=True, exist_ok=True)
    lock = config_dir() / "registry.lock"
    deadline = time.monotonic() + timeout
    fd = None
    while fd is None:
        try:
            fd = os.open(str(lock), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            try:
                if time.time() - lock.stat().st_mtime > stale_after:
                    lock.unlink()
                    continue
            except OSError:
                pass
            if time.monotonic() > deadline:
                raise TimeoutError(f"could not acquire {lock}")
            time.sleep(0.05)
    try:
        yield
    finally:
        os.close(fd)
        try:
            lock.unlink()
        except OSError:
            pass


def set_project_port(project_dir: Path, port: int) -> None:
    """Write apiPort into the project's config, keeping any other keys."""
    cfg = project_config(project_dir)
    cfg["apiPort"] = int(port)
    p = project_dir / ".phyxel" / "config.json"
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")


def _owner_still_holds(owner: str, port: int) -> bool:
    """Does the recorded owner dir still exist with this port in its config?"""
    od = Path(owner)
    return od.is_dir() and project_config(od).get("apiPort") == port


def _allocate_locked(cfg: dict) -> int:
    taken = set(cfg.get("assigned_ports", [])) | {int(k) for k in cfg.get(_OWNERS_KEY, {})}
    port = PORT_BASE
    while port in taken or _port_in_use(port):
        port += 1
    return port


def _record_locked(cfg: dict, port: int, owner: str) -> None:
    cfg.setdefault(_OWNERS_KEY, {})[str(port)] = owner
    assigned = set(cfg.get("assigned_ports", []))
    assigned.add(port)
    cfg["assigned_ports"] = sorted(assigned)


def claim_project_port(project_dir: Path, force_new: bool = False,
                       requested: Optional[int] = None) -> dict:
    """Make sure `project_dir` has an API port that no OTHER live project owns.

    Returns {"port", "changed", "previous", "reason"}. Rewrites the project's
    `.phyxel/config.json` only when the port changes. Rules, in order:
      requested       -> take it (explicit `--port`; caller asked for it).
      force_new       -> fresh port.
      no port yet     -> fresh port.
      unowned / ours  -> keep it and record us as owner (legacy registries had no owners).
      owner is stale  -> keep it (owner deleted or moved off it) and take ownership.
      owner is live   -> we are a copy: fresh port.
    """
    project_dir = Path(project_dir).expanduser()
    me = normalize_dir(project_dir)
    with registry_lock():
        cfg = load_config()
        owners = cfg.get(_OWNERS_KEY, {})
        current = project_config(project_dir).get("apiPort")
        current = int(current) if current is not None else None
        reason = "kept"
        if requested is not None:
            port, reason = int(requested), "requested"
        elif force_new or current is None:
            port, reason = _allocate_locked(cfg), ("forced-new" if force_new else "allocated")
        else:
            owner = owners.get(str(current))
            if owner is None or owner == me or not _owner_still_holds(owner, current):
                port = current
            else:
                port, reason = _allocate_locked(cfg), f"collision with {owner}"
        _record_locked(cfg, port, me)
        save_config(cfg)
    changed = port != current
    if changed:
        set_project_port(project_dir, port)
    return {"port": port, "changed": changed, "previous": current, "reason": reason}


def find_linked_project(start: Path) -> Optional[Path]:
    """Nearest directory at or above `start` holding .phyxel/config.json (None if none)."""
    start = Path(start).expanduser()
    for d in (start, *start.parents):
        if (d / ".phyxel" / "config.json").is_file():
            return d
    return None


def find_projects(roots: list) -> list:
    """Linked project dirs (have .phyxel/config.json) directly under each root, plus every
    registered owner that still exists."""
    found = {}
    for root in roots:
        root = Path(root).expanduser()
        if not root.is_dir():
            continue
        for d in root.iterdir():
            if (d / ".phyxel" / "config.json").is_file():
                found[normalize_dir(d)] = d
    for owner in load_config().get(_OWNERS_KEY, {}).values():
        od = Path(owner)
        if (od / ".phyxel" / "config.json").is_file():
            found.setdefault(normalize_dir(od), od)
    return [found[k] for k in sorted(found)]
