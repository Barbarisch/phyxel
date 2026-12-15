"""`phyxel-mcp` entry: launch the Phyxel MCP server against the resolved engine.

This is the single portable command a project's committed `.mcp.json` references
(`{"command": "phyxel-mcp"}`). It resolves the engine location (per-machine config) and the
project's API port (`.phyxel/config.json` in the cwd), then hands off to the existing MCP
server. The engine-side `--api-port` plumbing lands in Phase 1; until then the port env is
still exported so the wiring is ready.
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

from . import paths


def main(argv=None) -> int:
    home = paths.engine_home()
    if home is None or not paths.looks_like_engine(home):
        print(
            "phyxel-mcp: engine home not set or invalid. "
            "Run `phyxel init --home <engine repo>` once on this machine.",
            file=sys.stderr,
        )
        return 1

    start = Path(os.environ.get("PHYXEL_PROJECT") or Path.cwd()).expanduser().resolve()
    # The agent may be started in a sub-folder of the game (Codex/Claude both run MCP servers
    # in the session's cwd): use the nearest enclosing linked project, like git finds .git.
    project = paths.find_linked_project(start) or start
    linked = (project / ".phyxel" / "config.json").is_file()
    if linked:
        # A copied project folder carries its source's port; give it its own before any tool
        # call can reach the other project's engine (paths.claim_project_port).
        try:
            claim = paths.claim_project_port(project)
            if claim["changed"]:
                print(f"phyxel-mcp: {project.name}: api port {claim['previous']} -> "
                      f"{claim['port']} ({claim['reason']})", file=sys.stderr)
        except (OSError, TimeoutError) as e:
            print(f"phyxel-mcp: port claim skipped: {e}", file=sys.stderr)
    port = paths.project_api_port(project)
    server = paths.mcp_server_script(home)

    env = dict(os.environ)
    env["PHYXEL_API_PORT"] = str(port)
    if linked:
        # Pins the server to this project: it refuses to drive an engine serving another one.
        env["PHYXEL_PROJECT"] = str(project)
        # Game sessions get the game toolset unless the project opts into more.
        env.setdefault("PHYXEL_TOOLSET",
                       str(paths.project_config(project).get("toolset", "game")))
    else:
        env.pop("PHYXEL_PROJECT", None)
    env["PHYXEL_HOME"] = str(home)

    # Run the server from the engine repo; sibling imports resolve off the script dir.
    args = [sys.executable, str(server)]
    if not sys.platform.startswith("win") and hasattr(os, "execve"):
        # POSIX: replace this process so the stdio MCP transport owns stdin/stdout directly.
        os.chdir(home)
        os.execve(sys.executable, args, env)
        return 0  # unreachable
    # Windows: no exec semantics; run as a child that inherits our stdio, and wait.
    return subprocess.run(args, env=env, cwd=str(home)).returncode


if __name__ == "__main__":
    raise SystemExit(main())
