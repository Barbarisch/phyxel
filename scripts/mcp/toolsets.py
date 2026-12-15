"""Tool sets: which MCP tools a session is offered.

A game project's session (Claude or Codex in a game folder) should see the tools for building
a game, not the engine's own build, global-resource and internals-debugging tools:
  - a smaller tool list costs less context (clients that load every schema up front), and
  - a game session must not rebuild the engine binary every running game shares, edit the
    engine's global material table, or clear the log every engine instance writes to.

`PHYXEL_TOOLSET` picks the set. `phyxel-mcp` sets it for linked projects (default "game",
overridable per project with `"toolset"` in .phyxel/config.json); the engine repo's own
session runs the server unpinned and gets "all".
"""
from __future__ import annotations

from typing import Optional

TOOLSETS = ("game", "all")
ALIASES = {"engine": "all", "full": "all"}

# Hidden from "game". Grouped by why.
ENGINE_ONLY = frozenset({
    # Builds the ENGINE repo (the shared binary). A game's own C++ builds with its own CMake.
    "build_project", "build_status",
    # Edit engine-global resources shared by every game (resources/materials.json, atlas).
    "add_material", "remove_material", "save_materials", "reload_atlas",
    # Engine log is one shared file across all running engines.
    "clear_engine_logs",
    # Engine-internals diagnostics.
    "rebuild_physics",
    "water_stats", "water_spans_stored", "water_validate", "water_find_river",
    "water_table_level", "water_bake_info", "water_waves", "water_look",
    # Animation-pipeline / interaction-editor authoring (engine asset tooling).
    "animation_record", "animation_validate", "get_animation_grounding", "set_foot_ik",
    "ie_sit_preview", "ie_stand_preview", "ie_preview_state", "validate_ie_pose",
    "seek_ie_animation", "ie_resume_animation", "validate_ie_animation",
    # Engine dev rigs.
    "bestiary_stage", "bestiary_list", "bestiary_select", "bestiary_play",
    "cast_test_spell",
})


def normalize(name: Optional[str]) -> str:
    """Resolve a PHYXEL_TOOLSET value; unknown or empty -> 'all' (never hide by accident)."""
    n = (name or "").strip().lower()
    n = ALIASES.get(n, n)
    return n if n in TOOLSETS else "all"


def allowed(tool: str, toolset: str) -> bool:
    return toolset == "all" or tool not in ENGINE_ONLY


def refusal(tool: str, toolset: str) -> dict:
    return {
        "error": "tool_not_in_toolset",
        "message": f"'{tool}' is an engine-development tool, not offered to '{toolset}' sessions.",
        "hint": ("Ask the engine-dev session for it (file the need with engine_feedback / "
                 "`phyxel feedback`), or set \"toolset\": \"all\" in .phyxel/config.json and "
                 "restart the session if this project genuinely needs it."),
    }
