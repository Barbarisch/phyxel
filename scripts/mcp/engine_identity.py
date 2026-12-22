"""Engine identity guard: a project's MCP server must only drive ITS OWN engine.

Each game project pins its MCP server to an engine API port (`.phyxel/config.json` ->
`phyxel-mcp` -> PHYXEL_API_PORT) and names its project dir (PHYXEL_PROJECT). Ports used to be
the only link between the two, so two projects sharing a port (a copied project folder copies
its config) meant session A silently edited project B's world. This module compares the
project the engine reports it has loaded (`GET /api/engine/status` -> `loaded_project`) with
the project this MCP server belongs to, and produces a refusal when they differ.

Pure functions only (no I/O) so the rule is unit-testable; the server does the HTTP call.
"""
from __future__ import annotations

import os
from pathlib import Path
from typing import Optional

# Tools that never talk to the engine on this server's port (pure Python, file reads, other
# ports, or only touching a process this server itself spawned). They skip the guard.
LOCAL_TOOLS = frozenset({
    "build_project", "build_status",
    "roll_dice", "check_dc",
    "production",
    "get_engine_logs", "clear_engine_logs",
    "stop_engine",  # only ever terminates the child this MCP server launched
    # Asset pipeline: Python-side or the asset editor on its own port.
    "generate_template", "generate_asset",
    "meshy_import", "meshy_generate", "meshy_job_status", "meshy_balance", "import_character", "convert_video",
    "launch_asset_editor", "close_asset_editor", "reload_asset_editor",
    "inspect_template", "critique_template", "refine_template",
    "list_generated_templates", "search_templates",
    "engine_identity",  # reports the comparison itself; must work when mismatched
    # Engine-repo files (guides, feedback inbox): no engine contact.
    "engine_guide", "engine_feedback", "engine_feedback_status",
})

ALLOW_FOREIGN_ENV = "PHYXEL_ALLOW_FOREIGN_ENGINE"


def normalize_project_path(path: str, base: Optional[Path] = None) -> str:
    """Canonical comparison form of a project dir: absolute, resolved, case-folded on Windows.

    A relative path is resolved against `base` (the engine's working directory - the engine
    stores `--project` verbatim, so a relative argument is relative to where it runs)."""
    p = Path(os.path.expanduser(path))
    if not p.is_absolute() and base is not None:
        p = base / p
    try:
        p = p.resolve()
    except OSError:
        p = Path(os.path.abspath(p))
    return os.path.normcase(str(p)).rstrip("\\/")


def check_identity(expected_project: Optional[str], engine_status: Optional[dict],
                   engine_cwd: Optional[Path] = None, allow_foreign: bool = False,
                   api_url: str = "") -> Optional[dict]:
    """Return an error dict if the engine is serving a different project, else None.

    - `expected_project` None: this server is not pinned to a project (an engine-repo session
      that may drive any engine) -> no guard.
    - `engine_status` None / an error: the engine is unreachable -> no verdict; the call
      proceeds and fails (or launches) naturally.
    - engine has no project loaded -> no verdict; the existing "no project loaded" checks
      apply, and open_project/create_project/launch_engine can still bring ours up.
    """
    if not expected_project or allow_foreign:
        return None
    if not isinstance(engine_status, dict) or "error" in engine_status:
        return None
    loaded = engine_status.get("loaded_project")
    if not loaded:
        return None
    if normalize_project_path(loaded, engine_cwd) == normalize_project_path(expected_project):
        return None
    return {
        "error": "engine_project_mismatch",
        "message": (
            f"The engine at {api_url or 'this port'} is serving a DIFFERENT project. "
            "Refusing so this session cannot modify another game's world."),
        "this_project": str(expected_project),
        "engine_project": str(loaded),
        "engine_pid": engine_status.get("pid"),
        "engine_port": engine_status.get("port"),
        "hint": (
            "Two projects share one API port (usually a copied project folder). Run "
            "`phyxel doctor --fix` (or `phyxel link --new-port`) in this project to give it "
            "its own port, then restart this agent session so the MCP server picks it up. "
            f"Set {ALLOW_FOREIGN_ENV}=1 only if you deliberately want to drive the other "
            "project's engine."),
    }
