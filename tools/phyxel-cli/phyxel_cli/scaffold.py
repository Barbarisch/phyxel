"""Project scaffolding: write the path-free Claude-facing files into a game project.

`link` retrofits an existing project dir; `new` creates a minimal dev project then links it.
All emitted files are portable (no absolute paths, no OS assumptions) — see
docs/GameDevWorkflow.md.
"""
from __future__ import annotations

import json
from pathlib import Path
from typing import Optional

from . import paths, production

# The single portable MCP wiring every project commits. `phyxel-mcp` (a console script on
# PATH) resolves the engine per-machine and reads the port from .phyxel/config.json.
MCP_JSON = {
    "mcpServers": {
        "phyxel": {
            "command": "phyxel-mcp"
        }
    }
}

# Codex reads project MCP servers from .codex/config.toml (trusted projects only - Codex asks
# to trust a folder the first time it opens there). Same path-free command as .mcp.json.
CODEX_MCP_TOML = """\
[mcp_servers.phyxel]
command = "phyxel-mcp"
"""

# Agent-neutral instructions (Codex and other AGENTS.md readers). Guidance + feedback travel
# over MCP (engine_guide / engine_feedback) so they don't depend on Claude's plugin system.
AGENTS_MD_TEMPLATE = """\
# {name} — Phyxel game project

This folder is a **game** made with the Phyxel voxel engine. The engine itself lives in the
Phyxel repo and is developed by a separate engine session: do not edit engine source from
here. When the engine blocks or surprises you, report it (below) instead of working around it.

## Driving the engine (MCP server `phyxel`)
- `.codex/config.toml` / `.mcp.json` wire the `phyxel` MCP server to THIS project's engine on
  port **{port}** (`.phyxel/config.json`). Several games can run at once; each has its own.
- Start of session: `engine_identity` (must show `match: true`), then `engine_running`; if the
  engine is down, `launch_engine` (it opens this project) or run `phyxel up` in a shell.
- Procedures: `engine_guide` lists the game-dev guides; read `phyxel-playtest` first, then the
  one for your task (world, characters, assets, mechanics, package, gamedev-next).
- Verify by running: act, then `screenshot` / query tools. Editing files is not verification.
- Engine-repo builds, global materials and engine-internals debugging are not offered to game
  sessions; ask the engine session for what you need.

## Reporting to engine development
- `engine_feedback` with type `bug` | `gotcha` | `feature-request` and one paragraph: what you
  needed, what happened, the command and its raw result. Log as you go.
- `engine_feedback_status` shows whether earlier reports were triaged or resolved.

## Layout
- `game.json` — world, player, camera, NPCs, story (loaded when the engine opens the project).
- `worlds/` — SQLite world DB(s).
- `.phyxel/config.json` — this project's engine API port (committed, portable).
"""

CLAUDE_MD_TEMPLATE = """\
# {name} — Phyxel game project

A **Phyxel game project** developed with Claude Code driving the engine. (Engine *internals*
live in the Phyxel repo — do not edit engine source from here; this is the *game*.)

## Engine & MCP
- The **`phyxel` MCP server** is wired (`.mcp.json`) and targets THIS project's own engine
  instance on port **{port}** (from `.phyxel/config.json`), so multiple projects can run at once.
- The engine auto-starts for this project on session start (or run `phyxel up`).
- The MCP server only drives THIS project's engine: if another project's engine holds the
  port, tools refuse with `engine_project_mismatch` (check with `engine_identity`; fix with
  `phyxel doctor --fix`, then restart the session).
- Drive everything through the MCP tools: `build_project`, `launch_engine`/`stop_engine`/
  `engine_running`, `screenshot`, `get_engine_logs`, and the game-building tools
  (`load_game_definition`, `create_game_npc`, `add_scene`, `spawn_template`, `fill_region`, …).
- **Verify changes by running the engine** (launch → act → `screenshot`), not just by editing.

## Layout
- `game.json` — world + player + camera + npcs + story (loaded at launch via `--project`).
- `worlds/` — SQLite world DB(s).
- `.phyxel/config.json` — this project's engine API port (committed, portable).

## Workflow
Use the `phyxel-*` skills (world, characters, assets, mechanics, playtest, package) for standard
procedures (any agent can also read them with the `engine_guide` MCP tool). Log gotchas /
engine feature-requests with `/feedback` or the `engine_feedback` MCP tool so they reach engine
dev; `engine_feedback_status` shows what happened to them.

## UI (data-driven, no ImGui)
The game UI runs on the engine's custom-Vulkan `UISystem`. A **default HUD ships out of the box**
(health, hotbar, objectives, dialogue box, combat HUD); customize it per game with a top-level
`"hud"` block in `game.json` (anchored panels of progressbar/label/repeater/image/button widgets
bound to live state). **Menu** scenes (`sceneType:"menu"`) use a `menuLayout` (buttons with
`transition_scene`/`open_submenu` actions + `{{playtime}}`/`{{story.<var>}}` tokens). See the
`phyxel-mechanics` skill and the engine's `docs/HudSystem.md`.

## Customizing engine behavior (two layers)
1. **Data first** — most behavior is declarative: `game.json` (world, player, per-scene
   `camera.mode` / `camera.controlScheme`, npcs, story, triggers) + the live MCP tools.
   Always prefer this layer.
2. **C++ overrides** — IF this project has its own sources (`<Game>.h/.cpp`,
   `CMakeLists.txt`), the game class subclasses **`Phyxel::Core::GameShell`** and that
   subclass is YOURS to edit (the "don't edit engine source" rule means the engine repo,
   not the game's own code). Override points: `defaultRigName()` / `defaultSchemeName()`
   (camera defaults), `onCameraRigResolved(rig)` (tweak distance/fov/eyeHeight/orthoScale),
   or install a fully custom `Graphics::CameraRig` / `Input::ControlScheme` subclass via
   `gameplayCamera().setRig(...)` / `.setScheme(...)`. Full override ladder: the engine's
   `docs/CameraControlSystem.md` §4. Rebuild with `cmake --build build --config Debug`,
   then repackage. (JSON-only dev projects made by `phyxel new` have no C++ — their
   ceiling is data + MCP; scaffold a full project via `create_project.py` to get code.)
"""

# A minimal dev-project game.json for `phyxel new`: flat ground and a camera, no character. A new project
# is a blank world to build in; a player is added when the game has somewhere to put one (a genre
# starter brings its own, or add a "player" block / spawn_entity).
NEW_GAME_JSON = {
    "name": "",
    "description": "A new Phyxel game project.",
    "version": "1.0",
    "camera": {"position": {"x": 16, "y": 25, "z": 30}, "yaw": -180, "pitch": -25},
    "world": {"type": "Flat", "from": {"x": 0, "y": 0, "z": 0}, "to": {"x": 0, "y": 0, "z": 0}},
}

# engine.json is REQUIRED for a project to be openable (open_project validates its presence).
NEW_ENGINE_JSON = {
    "window": {"width": 1280, "height": 720, "title": ""},
    "rendering": {"max_chunk_render_distance": 96.0, "chunk_inclusion_distance": 128.0},
}


def _write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def link(project_dir: Path, port: Optional[int] = None,
         genres: Optional[list] = None, new_port: bool = False) -> dict:
    """Write the Claude-facing files into an existing project dir. Idempotent: reuses an
    already-assigned port; never clobbers an existing CLAUDE.md / production.json / GAMEPLAN.md.

    Also scaffolds the production tracker (.phyxel/production.json + GAMEPLAN.md) from `genres`
    (core-only if empty). Best-effort — skipped with a note if the engine repo isn't resolvable."""
    project_dir = project_dir.expanduser().resolve()
    if not project_dir.is_dir():
        raise NotADirectoryError(f"{project_dir} is not a directory")

    # Port: explicit arg > already-committed port (unless another live project owns it, i.e.
    # this folder is a copy) > freshly allocated. See paths.claim_project_port.
    claim = paths.claim_project_port(project_dir, force_new=new_port, requested=port)
    chosen = claim["port"]

    actions = []
    actions.append(".phyxel/config.json" + (
        f" (port {claim['previous']} -> {chosen}: {claim['reason']})" if claim["changed"]
        and claim["previous"] is not None else ""))
    # The engine pidfile (written by `phyxel up`) is runtime state — don't commit it.
    (project_dir / ".phyxel" / ".gitignore").write_text("engine.pid\n", encoding="utf-8")
    _write_json(project_dir / ".mcp.json", MCP_JSON)
    actions.append(".mcp.json")

    agents_md = project_dir / "AGENTS.md"
    if agents_md.exists():
        actions.append("AGENTS.md (kept existing)")
    else:
        agents_md.write_text(
            AGENTS_MD_TEMPLATE.format(name=project_dir.name, port=chosen), encoding="utf-8")
        actions.append("AGENTS.md")

    codex_toml = project_dir / ".codex" / "config.toml"
    if not codex_toml.exists():
        codex_toml.parent.mkdir(parents=True, exist_ok=True)
        codex_toml.write_text(CODEX_MCP_TOML, encoding="utf-8")
        actions.append(".codex/config.toml")
    elif "[mcp_servers.phyxel]" not in codex_toml.read_text(encoding="utf-8"):
        with codex_toml.open("a", encoding="utf-8") as f:
            f.write("\n" + CODEX_MCP_TOML)
        actions.append(".codex/config.toml (added phyxel server)")
    else:
        actions.append(".codex/config.toml (kept existing)")

    claude_md = project_dir / "CLAUDE.md"
    if claude_md.exists():
        actions.append("CLAUDE.md (kept existing)")
    else:
        claude_md.write_text(
            CLAUDE_MD_TEMPLATE.format(name=project_dir.name, port=chosen), encoding="utf-8")
        actions.append("CLAUDE.md")

    # Production tracker (new): production.json + GAMEPLAN.md from core + genre template(s).
    prod = production.scaffold_production(project_dir, genres or [], name=project_dir.name)
    if "wrote" in prod:
        actions.extend(prod["wrote"])
    else:
        actions.append(f"production tracker skipped ({prod['skipped']})")

    return {"project": str(project_dir), "port": chosen, "wrote": actions,
            "genres": genres or [], "port_claim": claim}


def new(name: str, output_dir: Path, port: Optional[int] = None,
        genres: Optional[list] = None) -> dict:
    """Create a minimal dev project (game.json + worlds/) then link it (incl. production tracker)."""
    output_dir = output_dir.expanduser().resolve()
    if output_dir.exists() and any(output_dir.iterdir()):
        raise FileExistsError(f"{output_dir} already exists and is not empty")
    output_dir.mkdir(parents=True, exist_ok=True)

    gj = dict(NEW_GAME_JSON)
    # A genre starter (if any) sets a genre-appropriate world/player/camera over the flat default.
    starter = production.starter_game(genres or [])
    if starter:
        gj.update(starter)
    gj["name"] = name
    _write_json(output_dir / "game.json", gj)

    ej = {**NEW_ENGINE_JSON, "window": {**NEW_ENGINE_JSON["window"], "title": name}}
    _write_json(output_dir / "engine.json", ej)

    (output_dir / "worlds").mkdir(exist_ok=True)

    result = link(output_dir, port=port, genres=genres)
    result["created"] = True
    return result
