#!/usr/bin/env python3
"""
Phyxel Engine MCP Server — Claude Code / AI Agent Bridge

An MCP (Model Context Protocol) server that connects AI coding agents
(Claude Code, Goose, etc.) to the running Phyxel game engine via the
HTTP API on localhost:8090.

Unlike the original phyxel_extension.py (which maintained local state
and never connected to the engine), this server makes real HTTP calls
to the EngineAPIServer running inside the game process.

Setup for Claude Code:
  Add to ~/.claude/claude_code_config.json:
  {
    "mcpServers": {
      "phyxel": {
        "command": "python",
        "args": ["scripts/mcp/phyxel_mcp_server.py"],
        "cwd": "<path-to-phyxel-repo>"
      }
    }
  }

Requirements:
  pip install mcp httpx

The game must be running (phyxel.exe) for tools to work.
"""

import json
import sys
import os
import re
import logging
import subprocess
import shutil
import asyncio
import random
import httpx
from typing import Any
from pathlib import Path

# MCP SDK imports
from mcp.server import Server
from mcp.server.stdio import stdio_server
import base64
from mcp.types import Tool, TextContent, ImageContent

# Local same-dir module: game-production milestone-tracker ops (reads/writes .phyxel/production.json;
# no engine needed — it's a project file). docs/game-production/README.md.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import production_tracker  # noqa: E402
import engine_identity  # noqa: E402
import toolsets  # noqa: E402
import feedback_inbox  # noqa: E402
import engine_spawn  # noqa: E402
import engine_guide  # noqa: E402
import engine_port  # noqa: E402
import acceptance_runner  # noqa: E402

# ============================================================================
# Configuration
# ============================================================================

# Target engine: PHYXEL_API_URL (full override) wins; else build from PHYXEL_API_PORT
# (set by the `phyxel-mcp` launcher per project for multi-instance); else the 8090 default.
_api_port = os.environ.get("PHYXEL_API_PORT")
# 127.0.0.1, not "localhost": on Windows "localhost" tries ::1 first, and against an IPv4-only engine (every build
# before 2027-01-02) each call waited ~2 s for that refused connect.
_default_api_url = f"http://127.0.0.1:{_api_port}" if _api_port else "http://127.0.0.1:8090"
ENGINE_API_URL = os.environ.get("PHYXEL_API_URL", _default_api_url)
ENGINE_API_TIMEOUT = float(os.environ.get("PHYXEL_API_TIMEOUT", "10"))

def _engine_log_path():
    """This server's engine's log: phyxel.log for the default port 8090, phyxel_<port>.log for any other (the
    editor names its file by --port, so engines sharing the repo never read each other's lines - EndarSpire2
    2027-01-02)."""
    from urllib.parse import urlparse
    port = urlparse(ENGINE_API_URL).port or 8090
    return PROJECT_ROOT / ("phyxel.log" if port == 8090 else f"phyxel_{port}.log")
# The project this server belongs to (set by `phyxel-mcp` from the session's cwd). When set,
# every engine-touching tool first checks the engine on our port is serving THIS project
# (engine_identity.py) - a shared port must never let one game's session edit another's world.
EXPECTED_PROJECT = os.environ.get("PHYXEL_PROJECT") or None
ALLOW_FOREIGN_ENGINE = os.environ.get(engine_identity.ALLOW_FOREIGN_ENV, "") not in ("", "0")
# Which tools this session is offered (toolsets.py): "game" for game projects, "all" otherwise.
TOOLSET = toolsets.normalize(os.environ.get("PHYXEL_TOOLSET"))

# Logging to stderr (stdout is MCP protocol)
logging.basicConfig(
    stream=sys.stderr,
    level=logging.INFO,
    format="[phyxel-mcp] %(levelname)s: %(message)s"
)
logger = logging.getLogger("phyxel_mcp")

# ============================================================================
# HTTP Client (async — must not block the MCP event loop)
# ============================================================================

http_client = httpx.AsyncClient(base_url=ENGINE_API_URL, timeout=ENGINE_API_TIMEOUT)


async def api_get(path: str, params: dict | None = None) -> dict:
    """GET request to the engine API. Returns parsed JSON."""
    try:
        resp = await http_client.get(path, params=params)
        resp.raise_for_status()
        return resp.json()
    except httpx.ConnectError:
        return {"error": f"Engine not running. Start phyxel.exe first. (tried {ENGINE_API_URL}{path})"}
    except Exception as e:
        return {"error": str(e)}


async def api_post(path: str, body: dict, timeout: float | None = None) -> dict:
    """POST request to the engine API. Returns parsed JSON."""
    try:
        resp = await http_client.post(path, json=body, timeout=timeout)
        resp.raise_for_status()
        return resp.json()
    except httpx.ConnectError:
        return {"error": f"Engine not running. Start phyxel.exe first. (tried {ENGINE_API_URL}{path})"}
    except Exception as e:
        return {"error": str(e)}


ASYNC_POLL_INTERVAL = 1.0    # seconds between polls
ASYNC_POLL_TIMEOUT  = 300.0  # max seconds to wait for async result


async def api_post_async(path: str, body: dict) -> dict:
    """POST to an async endpoint and poll until the result is ready.

    The engine returns {"status": "accepted", "async_id": "..."} immediately.
    We then poll GET /api/async/:id until status becomes "complete".
    """
    initial = await api_post(path, body)
    if "error" in initial:
        return initial
    if initial.get("status") != "accepted" or "async_id" not in initial:
        # Not an async response — return as-is (backwards compat)
        return initial

    async_id = initial["async_id"]
    elapsed = 0.0
    while elapsed < ASYNC_POLL_TIMEOUT:
        await asyncio.sleep(ASYNC_POLL_INTERVAL)
        elapsed += ASYNC_POLL_INTERVAL
        poll = await api_get(f"/api/async/{async_id}")
        if "error" in poll:
            return poll
        if poll.get("status") == "complete":
            return poll
        # Still processing — continue polling
    return {"error": f"Async operation timed out after {ASYNC_POLL_TIMEOUT}s", "async_id": async_id}


async def submit_job_and_wait(job_type: str, params: dict) -> dict:
    """Submit a JobSystem job and poll until it finishes, returning its result.

    Unlike api_post_async (whose work still runs on the engine's MAIN thread, so
    the app freezes), this routes the work onto the JobSystem worker thread — the
    engine keeps rendering while the job runs. We submit via POST /api/job/submit
    and poll GET /api/job/:id until the job reaches a terminal state, then return
    the job's `result` payload so the tool still feels synchronous to the caller.
    """
    initial = await api_post("/api/job/submit", {"type": job_type, "params": params})
    if "error" in initial:
        return initial
    job_id = initial.get("job_id")
    if job_id is None:
        # Not a job response (e.g. validation error) — return as-is
        return initial

    elapsed = 0.0
    while elapsed < ASYNC_POLL_TIMEOUT:
        await asyncio.sleep(ASYNC_POLL_INTERVAL)
        elapsed += ASYNC_POLL_INTERVAL
        status = await api_get(f"/api/job/{job_id}")
        if "error" in status:
            return status
        state = status.get("state")
        if state in ("complete", "failed", "cancelled"):
            # Surface the job result if present; otherwise the status envelope.
            result = status.get("result")
            if isinstance(result, dict):
                result.setdefault("job_id", job_id)
                result.setdefault("state", state)
                return result
            return status
        # pending / running / completing — keep polling
    return {"error": f"Job timed out after {ASYNC_POLL_TIMEOUT}s", "job_id": job_id, "type": job_type}


# ============================================================================
# Character authoring (define_character)
# ============================================================================

CHARACTER_PROFILE_SCHEMA_HINT = """{
  "id": "<slug>", "name": "<display name>",
  "description": "<one line: who they are>",
  "backstory": "<2-4 sentence history>",
  "factionId": "<faction id or empty>",
  "agencyLevel": "guided",
  "traits": {"openness": 0.5, "conscientiousness": 0.5, "extraversion": 0.5,
             "agreeableness": 0.5, "neuroticism": 0.5},
  "drives": ["..."], "likes": ["..."], "dislikes": ["..."], "prejudices": ["..."],
  "speechStyle": "<e.g. terse and sarcastic>",
  "voice": {"gender": "male|female|neutral", "age": "child|young|adult|elderly",
            "pitch": 0.5, "rate": 0.5, "gruffness": 0.5, "accent": "<hint>"},
  "goals": [{"id": "<slug>", "description": "...", "priority": 0.5}],
  "roles": ["merchant"]
}"""

CHARACTER_GEN_SYSTEM = (
    "You are a game character designer for a voxel RPG. Given a short character-type prompt, "
    "output a SINGLE JSON object describing a believable NPC, matching this schema exactly "
    "(JSON only, no prose, no markdown fences):\n" + CHARACTER_PROFILE_SCHEMA_HINT +
    "\nAll traits (0..1), likes/dislikes/prejudices, speechStyle, and voice must be consistent "
    "with the prompt. The voice must match the implied gender/age/temperament — e.g. a grumpy "
    "old clerk -> gender male, age elderly, low pitch, slow rate, high gruffness."
)


def _slugify(s: str) -> str:
    out = "".join(c if c.isalnum() else "_" for c in s.strip().lower()).strip("_")
    return out or "npc"


async def _generate_character_profile(name: str, prompt: str, role: str = "",
                                      agency: str = "guided") -> dict:
    """Author a CharacterProfile dict from a natural-language prompt via litellm.

    Returns the profile dict, or {"error": ...} when generation is unavailable/failed —
    in which case the caller should pass an explicit 'profile' instead.
    """
    try:
        import litellm  # type: ignore
        import json as _json
    except ImportError:
        return {"error": "litellm is not installed in the MCP environment. Pass an explicit "
                         "'profile' dict instead, or `pip install litellm` and set ANTHROPIC_API_KEY."}

    model = os.environ.get("PHYXEL_CHARACTER_MODEL", "anthropic/claude-sonnet-4-6")
    user_msg = (f"Character name: {name}\nRole: {role or 'unspecified'}\n"
                f"Prompt: {prompt}\nReturn the JSON profile only.")
    try:
        resp = await asyncio.to_thread(
            litellm.completion,
            model=model,
            messages=[{"role": "system", "content": CHARACTER_GEN_SYSTEM},
                      {"role": "user", "content": user_msg}],
            max_tokens=1400, temperature=0.8,
        )
        text = resp["choices"][0]["message"]["content"].strip()
        if text.startswith("```"):  # strip accidental code fences
            text = text.strip("`")
            if text.lower().startswith("json"):
                text = text[4:]
        profile = _json.loads(text)
    except Exception as e:  # noqa: BLE001 — surface any backend/parse error to the caller
        return {"error": f"Character generation failed: {e}. Pass an explicit 'profile' instead."}

    profile.setdefault("id", _slugify(name))
    profile.setdefault("name", name)
    profile.setdefault("agencyLevel", agency)
    if role and "roles" not in profile:
        profile["roles"] = [role]
    return profile


def _build_character_npc_def(args: dict, profile: dict) -> dict:
    """Turn a CharacterProfile + spawn args into the npcDef the engine's create_npc expects."""
    profile.setdefault("id", _slugify(args["name"]))
    profile.setdefault("name", args["name"])
    profile.setdefault("agencyLevel", args.get("agency", "guided"))
    if args.get("role") and "roles" not in profile:
        profile["roles"] = [args["role"]]

    npc_def: dict = {
        "name": args["name"],
        "behavior": args.get("behavior", "idle"),
        "storyCharacter": profile,
    }
    # Visual selection: pass race/appearance/animFile through to the engine's
    # CharacterVisualResolver (race -> preset + palette + model) instead of
    # hard-defaulting humanoid.anim here.
    if "animFile" in args:
        npc_def["animFile"] = args["animFile"]
    if "race" in args:
        npc_def["race"] = args["race"]
    if "appearance" in args:
        npc_def["appearance"] = args["appearance"]
    if "position" in args:
        npc_def["position"] = args["position"]
    elif all(k in args for k in ("x", "y", "z")):
        npc_def["position"] = {"x": args["x"], "y": args["y"], "z": args["z"]}
    if "waypoints" in args:
        npc_def["waypoints"] = args["waypoints"]
        npc_def["behavior"] = args.get("behavior", "patrol")
    return npc_def


# ============================================================================
# MCP Server Setup
# ============================================================================

server = Server("phyxel-engine")


@server.list_tools()
async def list_tools() -> list[Tool]:
    """The tools this session's toolset offers (all of them for an unpinned session)."""
    return [t for t in _all_tools() if toolsets.allowed(t.name, TOOLSET)]


def _all_tools() -> list[Tool]:
    """Every tool the server implements."""
    return [
        # ================================================================
        # Status & State
        # ================================================================
        Tool(
            name="engine_status",
            description="Check if the Phyxel game engine is running and responsive.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="engine_guide",
            description=(
                "Phyxel game-dev procedures (world, characters, assets, mechanics, playtest, "
                "package, production loop) - the same guides Claude Code loads as skills, served "
                "to any agent. No topic: list topics + when to use each. With topic: the guide. "
                "Read 'phyxel-playtest' before driving the engine. Reference topics serve engine docs "
                "a game needs: hud (full HUD schema + the default HUD as an example), localization, "
                "ambient-vfx, weapons, hands."),
            inputSchema={"type": "object", "properties": {
                "topic": {"type": "string", "description": "Guide name, e.g. phyxel-world or world"}
            }, "required": []}
        ),
        Tool(
            name="engine_feedback",
            description=(
                "File a bug, gotcha or feature-request with ENGINE development (appends to the "
                "engine repo's docs/feedback/inbox.md, which the engine-dev session triages). Use "
                "it whenever the engine blocks you or surprises you - do not work around engine "
                "bugs silently. One concise paragraph: what you needed, what happened, the "
                "command + raw result. Returns an id; check it later with engine_feedback_status."),
            inputSchema={"type": "object", "properties": {
                "type": {"type": "string", "enum": ["bug", "gotcha", "feature-request"]},
                "text": {"type": "string", "description": "The feedback (one paragraph)."},
                "project": {"type": "string",
                            "description": "Project name (default: this session's project)."}
            }, "required": ["type", "text"]}
        ),
        Tool(
            name="run_acceptance",
            description=(
                "Prove a player-facing route the way a player takes it: cold-restart the engine at the project's "
                "start scene (default), then run a scenario that may ONLY click/hover UI widgets, inject input, "
                "wait/assert on read-only state (GET routes, dotted paths) and on the game event stream (ordered, "
                "with deadlines), and take named screenshots. Any other step (fire a trigger, start dialogue, give "
                "an item...) is recorded as FORBIDDEN and fails the run. Writes one artifact "
                "<project>/acceptance/<name>-<time>/result.json (every step's request + raw response, the event "
                "transcript, screenshot paths) and answers with the verdict. Step kinds: click {screen,id|x,y}, "
                "hover {...}, input {body of /api/input/inject}, wait {get,path,equals|not_equals|contains|gte|lte|"
                "len|exists,timeout}, assert {same, no waiting}, events {types:[...],ordered,timeout}, screenshot "
                "\"name\", sleep seconds. CI: python scripts/mcp/acceptance_runner.py scenario.json --url ... "
                "[--launch game.exe --test PORT]."),
            inputSchema={"type": "object", "properties": {
                "scenario": {"type": "object", "description": "{name, restart (default true), ready_timeout, "
                             "continue_on_failure, steps:[...]}"},
                "scenario_path": {"type": "string", "description": "A scenario JSON file instead of 'scenario'."},
                "restart": {"type": "boolean", "description": "Override the scenario's restart flag."},
                "out": {"type": "string", "description": "Artifact folder (default <project>/acceptance/...)."},
                "project": {"type": "string", "description": "Project dir (default: this session's)."},
            }, "required": []},
        ),
        Tool(
            name="reload_mcp_tools",
            description=(
                "Reload this MCP server's code in place and refresh the tool list, keeping the connection and "
                "the running engine. Use it after the engine repo was updated (a new promoted build added or "
                "changed tools / tool schemas): restarting the engine alone does not refresh them. Returns the "
                "tool count before and after and the names added / removed. Running jobs, the launched engine "
                "and the open-project state are kept. If a client does not refresh its tool list on the "
                "change notification, the owner can still use /mcp -> Reconnect."),
            inputSchema={"type": "object", "properties": {}, "required": []},
        ),
        Tool(
            name="engine_feedback_status",
            description=(
                "What happened to feedback filed with engine development: each entry's status - "
                "open (in the inbox), triaged (moved to the roadmap), resolved (with the engine "
                "session's resolution note) - plus `engine_status.requests`, the numbered list of what the "
                "engine session NEEDS FROM THIS SESSION (retests, questions), and each entry's "
                "`engine_notes` (the engine's replies). Read and answer those first. Defaults to this "
                "session's project."),
            inputSchema={"type": "object", "properties": {
                "project": {"type": "string", "description": "Project name (default: this one)."},
                "all_projects": {"type": "boolean", "description": "Every project's entries."},
                "status": {"type": "string", "enum": ["open", "triaged", "resolved"],
                           "description": "Only entries with this status."}
            }, "required": []}
        ),
        Tool(
            name="engine_identity",
            description=(
                "Report which project THIS MCP session belongs to, which engine port it targets, "
                "and which project the engine on that port has loaded. 'match': false means "
                "another project's engine holds this port - engine tools refuse until fixed "
                "(`phyxel doctor --fix`, then restart the session)."),
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="get_world_state",
            description="Get a full snapshot of the game world: all entities (with positions and types), camera position/orientation, and entity count.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="get_camera",
            description="Get the current camera position, orientation (yaw/pitch), and front direction vector.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Entity Management
        # ================================================================
        Tool(
            name="list_entities",
            description="List all registered entities in the world with their IDs, positions, and types.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="get_entity",
            description="Get detailed information about a specific entity: position, rotation, scale, debug color.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID to look up"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="spawn_entity",
            description="Spawn a new game entity (character) in the world. Types: 'physics' (humanoid with physics), 'spider' (spider enemy), 'animated' (animated voxel character), 'active' (kinematic capsule + procedural skeleton), 'hybrid' (keyframed animation + procedural IK corrections).",
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {
                        "type": "string",
                        "description": "Entity type to spawn",
                        "enum": ["physics", "spider", "animated", "active", "hybrid"]
                    },
                    "x": {"type": "number", "description": "Spawn X coordinate"},
                    "y": {"type": "number", "description": "Spawn Y coordinate"},
                    "z": {"type": "number", "description": "Spawn Z coordinate"},
                    "id": {"type": "string", "description": "Optional ID to assign (auto-generated if omitted)"},
                    "animFile": {"type": "string", "description": "Animation file for 'animated' type (default: resources/animated_characters/humanoid.anim)"}
                },
                "required": ["type", "x", "y", "z"]
            }
        ),
        Tool(
            name="move_entity",
            description="Teleport an entity to a new position instantly.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID to move"},
                    "x": {"type": "number", "description": "Target X coordinate"},
                    "y": {"type": "number", "description": "Target Y coordinate"},
                    "z": {"type": "number", "description": "Target Z coordinate"}
                },
                "required": ["id", "x", "y", "z"]
            }
        ),
        Tool(
            name="remove_entity",
            description="Remove an entity from the world.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID to remove"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # Voxel World Building
        # ================================================================
        Tool(
            name="place_voxel",
            description="Place a single voxel (cube) at world coordinates. Optionally specify a material. units=\"voxel\" places on the 1/8 m grid (size = brush edge in voxels).",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "X coordinate"},
                    "y": {"type": "integer", "description": "Y coordinate"},
                    "z": {"type": "integer", "description": "Z coordinate"},
                    "material": {"type": "string", "description": "Material name (e.g., 'stone', 'wood', 'dirt')"},
                    "units": {"type": "string", "enum": ["cube", "voxel"], "description": "Coordinate units: \"cube\" (default) = 1 m cubes; \"voxel\" = the canonical 1/8 m grid (8 per metre)"},
                    "size": {"type": "integer", "description": "With units=voxel: brush edge in voxels (default 1)"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="remove_voxel",
            description="Remove a voxel (cube) at world coordinates. units=\"voxel\" removes on the 1/8 m grid.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "X coordinate"},
                    "y": {"type": "integer", "description": "Y coordinate"},
                    "z": {"type": "integer", "description": "Z coordinate"},
                    "units": {"type": "string", "enum": ["cube", "voxel"], "description": "Coordinate units: \"cube\" (default) = 1 m cubes; \"voxel\" = the canonical 1/8 m grid (8 per metre)"},
                    "size": {"type": "integer", "description": "With units=voxel: brush edge in voxels (default 1)"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="query_voxel",
            description=(
                "Read the voxel at world (x,y,z): whether it exists, and its accumulated "
                "destruction damage. Returns {position, exists} plus, for a full cube: "
                "material, damage_tracked, damage_energy (apply_damage energy units), "
                "toughness (the denominator, echoed so you can reproduce the fraction), "
                "damage01 (damage_energy/toughness, 0-1; 1.0 = at break) and damage_stage "
                "(the quantized value the SHADER receives). A SUBDIVIDED cell (subcubes/"
                "microcubes -- every generated building wall) reports damage_tracked=false "
                "with the damage fields omitted: damage accumulation is cube-only by design, "
                "so such a cell is not pristine, it is untracked. Air reports exists=false "
                "and omits the damage fields entirely, so 'pristine' and 'not there' are "
                "never confused."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "X coordinate"},
                    "y": {"type": "integer", "description": "Y coordinate"},
                    "z": {"type": "integer", "description": "Z coordinate"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="place_voxels_batch",
            description="Place multiple voxels at once. More efficient than calling place_voxel repeatedly. Pass an array of voxel positions with optional materials. units=\"voxel\" = every position is on the 1/8 m grid (one undo entry). For authored terrain/roads that must rebuild from source, use a game.json \"heightfield\" structure instead (its schema: engine_guide {topic: \"terrain\"}).",
            inputSchema={
                "type": "object",
                "properties": {
                    "voxels": {
                        "type": "array",
                        "description": "Array of voxels to place",
                        "items": {
                            "type": "object",
                            "properties": {
                                "x": {"type": "integer"},
                                "y": {"type": "integer"},
                                "z": {"type": "integer"},
                                "material": {"type": "string"}
                            },
                            "required": ["x", "y", "z"]
                        }
                    },
                    "units": {"type": "string", "enum": ["cube", "voxel"], "description": "Coordinate units: \"cube\" (default) = 1 m cubes; \"voxel\" = the canonical 1/8 m grid (8 per metre)"}
                },
                "required": ["voxels"]
            }
        ),

        # ================================================================
        # Templates
        # ================================================================
        Tool(
            name="list_templates",
            description="List all available voxel object templates (e.g., 'castle', 'tree', 'sphere') that can be spawned in the world.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="spawn_template",
            description="Spawn a pre-built voxel object template at a world position. Use list_templates first to see available templates. Optionally rotate 0/90/180/270 degrees clockwise around Y axis.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Template name (e.g., 'castle', 'tree')"},
                    "x": {"type": "number", "description": "X position"},
                    "y": {"type": "number", "description": "Y position"},
                    "z": {"type": "number", "description": "Z position"},
                    "static": {"type": "boolean", "description": "If true, merges into terrain. If false, creates physics objects.", "default": True},
                    "rotation": {"type": "integer", "description": "Rotation in degrees: 0, 90, 180, or 270 (clockwise around Y)", "default": 0},
                    "parent_id": {"type": "string", "description": "Optional parent placed object ID (e.g. 'tavern_1') to establish ownership hierarchy"},
                    "snap": {"type": "boolean", "description": "Drop the template so its anchor (a '# anchor:' cell, else its lowest layer, e.g. a trunk base) rests on the ground below (default true). The result's 'grounding' reports the anchor's gap to the ground.", "default": True},
                    "strict_grounding": {"type": "boolean", "description": "Refuse when the anchor has no ground below it, or (unsnapped) is off the ground by more than grounding_tolerance", "default": False},
                    "grounding_tolerance": {"type": "number", "description": "Metres of anchor gap still counted as grounded (default 0.25)"},
                    "allow_floating": {"type": "boolean", "description": "Skip the grounding check: an intentional floating/hanging placement", "default": False},
                    "dry_run": {"type": "boolean", "description": "Resolve the placement and report origin + grounding without painting", "default": False}
                },
                "required": ["name", "x", "y", "z"]
            }
        ),

        # ================================================================
        # Camera Control
        # ================================================================
        Tool(
            name="build_structure",
            description="Build a procedural structure via the engine's generators. Buildings (house/tavern, "
                        "or any schema:'v2' BuildingProgram) run Structure Generation v2: typology room "
                        "programs, style-driven materials, engine-decided furniture, persisted assembly_plan "
                        "metadata. Primitives (wall/staircase/table/...) place deterministic shapes. The v1 "
                        "composites were removed ('tower' has no v2 typology yet and errors).",
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {"type": "string", "description": "Structure type. Buildings: house, tavern (aliased onto v2 typologies). Primitives: wall, room, box, staircase, subcube_staircase, table, chair, counter, bed, window_frame, door_frame, railing, half_wall, pitched_roof"},
                    "schema": {"type": "string", "description": "Set 'v2' to pass a full BuildingProgram (footprint/stories/typology/style/substructure...)"},
                    "position": {"type": "object", "properties": {"x": {"type": "integer"}, "y": {"type": "integer"}, "z": {"type": "integer"}}, "required": ["x", "y", "z"]},
                    "width": {"type": "integer", "description": "Width (X axis; buildings: footprint width)"},
                    "depth": {"type": "integer", "description": "Depth (Z axis; buildings: footprint depth)"},
                    "height": {"type": "integer", "description": "Height (Y axis; primitives)"},
                    "stories": {"type": "integer", "description": "Number of stories (house/tavern)"},
                    "typology": {"type": "string", "description": "v2 room-program typology override (croft, longhouse, hall_house, tavern, blacksmith, shop, bakery, apothecary, ...)"},
                    "style": {"type": "string", "description": "v2 style profile (timber_cottage, stone_manor, stone_keep)", "default": "timber_cottage"},
                    "length": {"type": "integer", "description": "Length (counter, railing, half_wall)"},
                    "material": {"type": "string", "description": "Single material name (primitives)"},
                    "facing": {"type": "string", "description": "Facing direction for primitives: north, east, south, west", "default": "south"},
                    "hollow": {"type": "boolean", "description": "Hollow box", "default": False},
                    "end": {"type": "object", "description": "End point for wall segment", "properties": {"x": {"type": "integer"}, "y": {"type": "integer"}, "z": {"type": "integer"}}},
                    "thickness": {"type": "integer", "description": "Wall thickness"},
                    "parent_id": {"type": "string", "description": "Optional parent placed object ID to establish ownership hierarchy"}
                },
                "required": ["type", "position"]
            }
        ),
        Tool(
            name="worldforge_plan",
            description="WorldForge: preview the world-scale settlement + road plan (pure bake, no world "
                        "mutation). With no params, returns the plan applied to the current world. Requires "
                        "a streaming world (game.json world.streaming: true). Returns sites (pos/tier/seed/"
                        "scores), road polylines with river crossings, clamped params echo, and plan_hash.",
            inputSchema={
                "type": "object",
                "properties": {
                    "siteCount": {"type": "integer", "description": "Settlements to site (clamped 3-8)"},
                    "regionRadius": {"type": "number", "description": "World units from the region centre (clamped 512-8192)"},
                    "minSpacing": {"type": "number", "description": "Hard minimum between site centres"},
                    "maxSpacing": {"type": "number", "description": "Soft cohesion distance (farther candidates score-halved)"},
                    "sitePins": {"type": "array", "description": "Pinned site centres, seated verbatim first",
                                 "items": {"type": "object", "properties": {"x": {"type": "integer"}, "z": {"type": "integer"}}}}
                }
            }
        ),
        Tool(
            name="worldforge_apply",
            description="WorldForge: persist plan params into the world recipe (world.db world_meta). "
                        "REFUSES on a world that already has saved chunks unless force:true (roads stamp at "
                        "generation time; enabling them mid-world seams old chunks against new). "
                        "restart_required: reload the project so streamed chunks pick up the plan.",
            inputSchema={
                "type": "object",
                "properties": {
                    "siteCount": {"type": "integer"},
                    "regionRadius": {"type": "number"},
                    "minSpacing": {"type": "number"},
                    "maxSpacing": {"type": "number"},
                    "sitePins": {"type": "array", "items": {"type": "object", "properties": {"x": {"type": "integer"}, "z": {"type": "integer"}}}},
                    "enabled": {"type": "boolean", "description": "Set false to disable worldforge for this world", "default": True},
                    "force": {"type": "boolean", "description": "Apply even though the world has saved chunks (accepts terrain seams)", "default": False}
                }
            }
        ),
        Tool(
            name="worldforge_build",
            description="WorldForge: realize the applied plan's settlements as an async job (returns job_id; "
                        "poll get_job_status). Per site: streaming-focus residency, SettlementBuildService with "
                        "the plan's derived seed, ledger checkpoint (world_meta worldforge_ledger). Refused "
                        "sites (grounding/residency_timeout) are recorded outcomes, surfaced in the result. "
                        "Idempotent: sites already 'built' in the ledger are skipped.",
            inputSchema={
                "type": "object",
                "properties": {
                    "sites": {"type": "array", "items": {"type": "integer"},
                              "description": "Restrict to these site ids (default: all pending)"},
                    "residency_timeout_s": {"type": "integer", "default": 120,
                                            "description": "Per-site bound on waiting for chunk residency"}
                }
            }
        ),
        Tool(
            name="worldforge_status",
            description="WorldForge: enabled/applied state, plan hash, and site/road counts for the current world.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="worldforge_map",
            description="WorldForge: ASCII overview map of the applied plan — '~' water, 'r' order>=3 river, "
                        "'=' road, T/V/H sites, '.' land. One char per `step` hydrology cells (128u each).",
            inputSchema={
                "type": "object",
                "properties": {
                    "step": {"type": "integer", "description": "Bake cells per character (default 4 = 512u/char)", "default": 4}
                }
            }
        ),
        Tool(
            name="worldforge_minimap",
            description="WorldForge: render a biome-colored PNG world map (hillshaded terrain, depth-shaded "
                        "water, roads, bridge decks, site markers, camera cross) pure from the generator — "
                        "shows the WHOLE planned world, chunk residency irrelevant. Returns the PNG path.",
            inputSchema={
                "type": "object",
                "properties": {
                    "px": {"type": "integer", "description": "Image size in pixels, 64-1024 (default 256)"},
                    "x": {"type": "number", "description": "Window centre world X (default: hydrology region centre)"},
                    "z": {"type": "number", "description": "Window centre world Z"},
                    "radius": {"type": "number", "description": "Window half-extent in world units (default: full region)"},
                    "filename": {"type": "string", "description": "Output PNG path (default worldforge_map.png)"}
                }
            }
        ),
        Tool(
            name="list_structure_types",
            description="List all available procedural structure types with their parameters and defaults.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Doors (Kinematic Voxel Objects)
        # ================================================================
        Tool(
            name="register_door",
            description="Register an animated door. SWING (default): a placed template object (spawn_template first) becomes a kinematic leaf rotating about a Y-axis hinge. SLIDE (motion=\"slide\"): a sliding / multi-leaf door built from 1/8 m templates (project resources/templates_g8 first, by name or path) - give origin {x,y,z} and leaves [{template, offset{x,y,z}, open{x,y,z}}] in metres in the door frame; a paired door is two leaves with opposite open vectors. No placed_object_id needed (one is created and returned). Refused with a reason when a leaf does not resolve.",
            inputSchema={
                "type": "object",
                "properties": {
                    "placed_object_id": {"type": "string", "description": "ID of the placed object (returned by spawn_template)"},
                    "template_name": {"type": "string", "description": "Template name used for voxel data (e.g. 'door_wood')"},
                    "base_rotation": {"type": "integer", "description": "Placement rotation 0/90/180/270 degrees", "default": 0},
                    "open_angle": {"type": "number", "description": "Degrees of Y-axis rotation when fully open", "default": 90.0},
                    "swing_speed": {"type": "number", "description": "Animation speed in degrees per second", "default": 120.0},
                    "hinge": {"type": "object", "description": "World position of hinge (defaults to placed object origin)", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                    }},
                    "thickness": {"type": "integer", "description": "Door thickness in microcubes (1-16, default 16 = full cube). 2 = thin door.", "default": 16},
                    "motion": {"type": "string", "enum": ["swing", "slide"], "description": "swing (default) or slide (sliding / multi-leaf)"},
                    "origin": {"type": "object", "description": "slide: world position (m) of the door origin", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                    }},
                    "leaves": {"type": "array", "description": "slide: [{template, offset{x,y,z}, open{x,y,z}}] metres, door frame", "items": {"type": "object"}},
                    "speed": {"type": "number", "description": "slide: metres per second along the longest leaf travel", "default": 1.0},
                    "id": {"type": "string", "description": "slide: optional name for the door record"}
                },
                "required": []
            }
        ),
        Tool(
            name="toggle_door",
            description="Toggle a registered door open or closed. The door will animate smoothly to the opposite state.",
            inputSchema={
                "type": "object",
                "properties": {
                    "placed_object_id": {"type": "string", "description": "ID of the door's placed object"}
                },
                "required": ["placed_object_id"]
            }
        ),
        Tool(
            name="open_door",
            description="Open a registered door (no effect if already open).",
            inputSchema={
                "type": "object",
                "properties": {
                    "placed_object_id": {"type": "string", "description": "ID of the door's placed object"}
                },
                "required": ["placed_object_id"]
            }
        ),
        Tool(
            name="close_door",
            description="Close a registered door (no effect if already closed).",
            inputSchema={
                "type": "object",
                "properties": {
                    "placed_object_id": {"type": "string", "description": "ID of the door's placed object"}
                },
                "required": ["placed_object_id"]
            }
        ),
        Tool(
            name="loot_containers",
            description="World containers from game.json \"containers\" (chests, lockers): list them (contents, locked, open, empty, position), or open / take_all / close one by its stable id. open takes the player's path (lock + key, first-open event, loot generation); open/empty events reach triggers as container_opened / container_emptied (or the container's own open_event / empty_event).",
            inputSchema={
                "type": "object",
                "properties": {
                    "action": {"type": "string", "enum": ["list", "open", "take_all", "close"], "default": "list"},
                    "id": {"type": "string", "description": "container id (open / take_all)"}
                },
                "required": []
            }
        ),
        Tool(
            name="ambient_emitters",
            description="Authored positional sound emitters from game.json \"ambient_emitters\" (humming consoles, drips, a distant alarm). action=list (default) reports each emitter's definition and live state: shots, played, skipped_out_of_range, next_in, last {sound, position, volume, pitch, time, played}, loop_playing (continuous), listener_distance. set_active {id, active} turns one on/off (trigger action set_ambient_emitter does the same). reset restarts every schedule and random sequence from its seed - after a reset the same definition plays the same sounds at the same positions, for cold-load verification.",
            inputSchema={
                "type": "object",
                "properties": {
                    "action": {"type": "string", "enum": ["list", "set_active", "reset"], "default": "list"},
                    "id": {"type": "string", "description": "set_active: the emitter id"},
                    "active": {"type": "boolean", "description": "set_active: on or off"}
                },
                "required": []
            }
        ),
        Tool(
            name="ambient_vfx",
            description="Authored persistent environmental effects from game.json \"ambient_vfx\" (docs/AmbientVfx.md): presets flame, embers, smoke, mist, steam, dust; each {id, preset, position [x,y,z], direction, scale, rate, lifetime, color, intensity, area (spawn half-extent m), seed, active, cull_distance (m, default 40), light (true | false | {color, intensity, radius, flicker})}. action=list (default) reports each emitter's definition and live state: in_range, emitted, budget_skipped, light_id, drawn, and blend: \"glow\" (flame, embers: additive, emissive) or \"veil\" (smoke, mist, steam, dust: lit by sun + sky and alpha-blended, so they darken what is behind them; their color is an albedo and intensity is unused). set_active {id, active} switches one (trigger action set_ambient_vfx does the same). reset restarts every emitter's sequence from its seed. All ambient emitters together keep <= 3000 live particles.",
            inputSchema={
                "type": "object",
                "properties": {
                    "action": {"type": "string", "enum": ["list", "set_active", "reset"], "default": "list"},
                    "id": {"type": "string", "description": "set_active: the emitter id"},
                    "active": {"type": "boolean", "description": "set_active: on or off"}
                },
                "required": []
            }
        ),
        Tool(
            name="decals",
            description="Render-only decals (core/Decals.h): one textured quad with continuous UVs and no collision - scorch, dirt, damage, signage. op=list | add | remove. add takes the game.json decal shape: id, material (its +Z face texture is the image), position {x,y,z} on the surface, normal {x,y,z} (default +Y), size {w,h} metres, spin degrees, uv {offset:[u,v], scale:[su,sv]}, tint \"#rrggbb\", depthBias metres (default 0.004). An opaque material is alpha-masked (texels under the cutout threshold are not drawn); a see-through material (materials.json alpha < 1, e.g. 0.01) gives a soft decal blended by the texture alpha. blend \"multiply\" (+ opacity 0..1) makes a multiply decal: it darkens/tints the surface under it, which keeps its own texture, light and shadow (wear, grime, scorch). A game.json load/reload replaces every decal.",
            inputSchema={
                "type": "object",
                "properties": {
                    "op": {"type": "string", "enum": ["list", "add", "remove"]},
                    "decal": {"type": "object", "description": "add: the decal entry"},
                    "id": {"type": "string", "description": "remove: the decal id"}
                },
                "required": ["op"]
            }
        ),
        Tool(
            name="path_control",
            description=(
                "Pause, resume or stop a RUNNING path (move_along_path / play_camera_track) without editing the "
                "definition. A paused path neither advances nor applies its poses, so its target and riders (the camera "
                "included) are free - inspect elsewhere, then resume to continue from where it paused. id \"*\" = every "
                "running path (pause/resume). Returns the ids changed and every path's state (paused flag). "
                "orbit_screenshots pauses running paths for its capture and resumes them itself."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "op": {"type": "string", "enum": ["pause", "resume", "stop"]},
                    "id": {"type": "string", "description": "Path id, or \"*\" for every running path (pause/resume)"},
                },
                "required": ["op", "id"],
            },
        ),
        Tool(
            name="validate_path_clearance",
            description=(
                "Check an authored path against the static world BEFORE running it: sweeps a body (vertical cylinder "
                "radius, min_y..max_y above the path point, optional offset in the target's frame, turned with the "
                "heading) along a move_along_path definition and returns the exact time ranges it is inside solid "
                "1/8 m voxels, the first/last hit point and the placed objects it hits (game.json templates / fills / "
                "heightfields by name). Nothing moves; the path is never altered. A move_along_path action that carries "
                "\"body\" is checked when it starts: a collision logs a warning and fires event path_clearance_warning "
                "(same report) - it still runs as authored."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {"type": "object", "description": "The move_along_path action (target, points, smooth, face_motion...)"},
                    "body": {"type": "object", "description": "{radius, min_y, max_y, offset?:{x,y,z}} metres"},
                    "sample_hz": {"type": "number", "description": "Samples per second of path time (default 2, max 120)"},
                },
                "required": ["path", "body"],
            },
        ),
        Tool(
            name="list_paths",
            description="List running timed paths (trigger action move_along_path: target, elapsed/duration, current position, riders, cues fired) and the game.json props (movable kinematic templates) with their current pose.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="list_doors",
            description="List all registered doors with their current state (open/closed, angle, locked, hinge position).",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="set_door_lock",
            description="Lock or unlock a door by its game.json door id (door_id) or its runtime placed_object_id. "
                        "Locked doors cannot be opened until unlocked. Optionally require a specific item key "
                        "(omitted = the door keeps its key). Fails with an error for an unknown door. Emits "
                        "door_locked / door_unlocked events (see poll_events). Triggers can do the same with the "
                        "lock_door / unlock_door actions.",
            inputSchema={
                "type": "object",
                "properties": {
                    "door_id": {"type": "string", "description": "The door's game.json id (or its placed object id)"},
                    "placed_object_id": {"type": "string", "description": "ID of the door's placed object (alternative to door_id)"},
                    "locked": {"type": "boolean", "description": "True to lock, false to unlock"},
                    "key_item_id": {"type": "string", "description": "Item ID required to unlock (empty = no key needed; omit to keep the door's key)"}
                },
                "required": ["locked"]
            }
        ),
        Tool(
            name="unregister_door",
            description="Unregister a door, destroying its kinematic object. The voxels are NOT restored to the chunk.",
            inputSchema={
                "type": "object",
                "properties": {
                    "placed_object_id": {"type": "string", "description": "ID of the door's placed object"}
                },
                "required": ["placed_object_id"]
            }
        ),

        # ================================================================
        # Camera Control
        # ================================================================
        Tool(
            name="set_camera",
            description="Move the camera to a specific position and/or orientation.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number", "description": "Camera X position"},
                    "y": {"type": "number", "description": "Camera Y position"},
                    "z": {"type": "number", "description": "Camera Z position"},
                    "yaw": {"type": "number", "description": "Camera yaw (horizontal rotation in degrees)"},
                    "pitch": {"type": "number", "description": "Camera pitch (vertical rotation in degrees)"},
                    "mode": {"type": "string", "enum": ["first_person", "third_person", "free", "overhead", "isometric"],
                             "description": "Camera mode (first_person follows the player's eyes, third_person trails the player, free is detached; overhead/isometric are orthographic gameplay rigs that follow the controlled character)"},
                    "control_scheme": {"type": "string", "enum": ["fps", "tank"],
                                       "description": "Gameplay control scheme (fps: mouse-look + WASD strafe; tank: A/D turn, RMB orbit)"}
                },
                "required": []
            }
        ),

        Tool(
            name="inject_input",
            description=(
                "Inject synthetic keyboard/mouse input into the running game so you can verify the "
                "player is actually CONTROLLABLE (moves, jumps, attacks) without a human at the keyboard. "
                "Each injected key/button is held for `hold` seconds then auto-releases, so a single call "
                "yields a clean press->release. To test movement: read the player position (get_player_state), "
                "inject the movement key with a hold (e.g. 1.0s), wait, then read the position again and "
                "confirm it changed. Key names use the settings vocabulary ('W','A','S','D','Space','LShift', "
                "'LCtrl',...); an action name like 'MoveForward'/'Jump' also works (resolved to its current "
                "binding, rebind-robust). Mouse buttons: 'LEFT','RIGHT','MIDDLE' (LEFT = attack in gameplay). "
                "Note: injected input obeys the same UI gating as real input — it is ignored while a menu/"
                "console is capturing the keyboard, so make sure the game is in the playing state first."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "keys": {"type": "array", "items": {"type": "string"},
                             "description": "Key/action names to hold, e.g. [\"W\",\"Space\"] or [\"MoveForward\",\"Jump\"]"},
                    "mouse": {"type": "array", "items": {"type": "string", "enum": ["LEFT", "RIGHT", "MIDDLE"]},
                              "description": "Mouse buttons to hold, e.g. [\"LEFT\"] for attack"},
                    "hold": {"type": "number", "description": "Seconds to hold before auto-release (default 0.1; use ~1.0 to walk a visible distance)"},
                    "release_all": {"type": "boolean", "description": "Immediately clear all active injections (ignores keys/mouse)"}
                },
                "required": []
            }
        ),

        # ================================================================
        # Scripting
        # ================================================================
        Tool(
            name="run_script",
            description="Execute Python code inside the running engine. Has access to the full phyxel Python API: phyxel.get_app(), phyxel.Logger, etc. Use this for operations not covered by other tools.",
            inputSchema={
                "type": "object",
                "properties": {
                    "code": {"type": "string", "description": "Python code to execute in the engine's embedded interpreter"}
                },
                "required": ["code"]
            }
        ),

        # ================================================================
        # Region Filling
        # ================================================================
        Tool(
            name="fill_region",
            description="Fill a 3D box region with voxels. Specify two opposite corners. Optionally make it hollow (shell only). Max 100,000 voxels per call. NOTE: by default voxels only land in EMPTY air — positions already occupied (terrain, earlier fills) count as 'failed' in the response; pass replace=true to overwrite them.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"},
                    "material": {"type": "string", "description": "Material name (e.g. 'Stone', 'Wood', 'Metal', 'Glass', 'glow'). Use list_materials to see all."},
                    "hollow": {"type": "boolean", "description": "If true, only fill the outer shell (walls/floor/ceiling)", "default": False},
                    "replace": {"type": "boolean", "description": "If true, overwrite voxels that are already occupied (default: skip them, counted as failed)", "default": False},
                    "units": {"type": "string", "enum": ["cube", "voxel"], "description": "Coordinate units: \"cube\" (default) = 1 m cubes; \"voxel\" = the canonical 1/8 m grid (8 per metre)"}
                },
                "required": ["x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),

        # ================================================================
        # Materials
        # ================================================================
        Tool(
            name="list_materials",
            description="List all available voxel materials with their physical properties (mass, friction, restitution, color tint, metallic, roughness).",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Material Management (runtime add/remove/save)
        # ================================================================
        Tool(
            name="add_material",
            description="Add a new material to the engine at runtime. Creates texture filename slots automatically. Use reload_atlas after adding to rebuild the texture atlas.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"description": "Unique material name (case-sensitive)", "type": "string"},
                    "emissive": {"description": "Whether the material glows (default false)", "type": "boolean"},
                    "physics": {
                        "description": "Physics properties (omit for system-only materials)",
                        "type": "object",
                        "properties": {
                            "mass": {"type": "number", "description": "Mass (default 1.0)"},
                            "friction": {"type": "number", "description": "Friction (default 0.5)"},
                            "restitution": {"type": "number", "description": "Bounciness (default 0.3)"}
                        }
                    }
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="remove_material",
            description="Remove a material from the engine. Does not delete texture files. Use reload_atlas after removing.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"description": "Material name to remove", "type": "string"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="save_materials",
            description="Save the current material definitions to materials.json on disk.",
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {"description": "Output path (default: resources/materials.json)", "type": "string"}
                },
                "required": []
            }
        ),
        Tool(
            name="reload_atlas",
            description="Hot-reload the texture atlas from source PNGs. Rebuilds the atlas, uploads to GPU, and updates shader UV data. Call after modifying textures or adding/removing materials.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Chunk Info
        # ================================================================
        Tool(
            name="get_chunk_info",
            description="Get information about loaded chunks: count, world origins, cube counts per chunk, and rendering statistics.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Entity Property Update
        # ================================================================
        Tool(
            name="update_entity",
            description="Update one or more properties of an entity: position, rotation (quaternion), scale, and debug color. Only provided fields are changed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "x": {"type": "number", "description": "New X position"},
                    "y": {"type": "number", "description": "New Y position"},
                    "z": {"type": "number", "description": "New Z position"},
                    "rotation_w": {"type": "number", "description": "Quaternion W"},
                    "rotation_x": {"type": "number", "description": "Quaternion X"},
                    "rotation_y": {"type": "number", "description": "Quaternion Y"},
                    "rotation_z": {"type": "number", "description": "Quaternion Z"},
                    "scale_x": {"type": "number", "description": "Scale X"},
                    "scale_y": {"type": "number", "description": "Scale Y"},
                    "scale_z": {"type": "number", "description": "Scale Z"},
                    "color_r": {"type": "number", "description": "Debug color red (0-1)"},
                    "color_g": {"type": "number", "description": "Debug color green (0-1)"},
                    "color_b": {"type": "number", "description": "Debug color blue (0-1)"},
                    "color_a": {"type": "number", "description": "Debug color alpha (0-1)"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # Screenshot / Observation
        # ================================================================
        Tool(
            name="screenshot",
            description="Capture a screenshot of the current game view. Returns the PNG image inline (Claude can see it directly) plus path and dimensions.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        Tool(
            name="get_visual_diagnostic",
            description=(
                "Capture a full visual diagnostic: screenshot (embedded for Claude to see), camera state, "
                "entity list, and optionally a debug overlay. Use this to diagnose visual bugs — "
                "rendering artifacts, lighting issues, wrong normals, reflection problems, animation pose errors. "
                "The 'overlays' parameter activates a specific debug visualization before capturing:\n"
                "  'normals'   — draws face normals as colored lines (diagnose winding order, flipped faces)\n"
                "  'wireframe' — wireframe rendering (diagnose geometry, culled faces)\n"
                "  'uv'        — UV coordinate visualization (diagnose texture mapping)\n"
                "  'emissive'  — emissive channel only (diagnose glow/emission)\n"
                "  'hierarchy' — chunk/object hierarchy coloring\n"
                "The overlay is automatically restored to its previous state after capture."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "overlay": {
                        "type": "string",
                        "enum": ["none", "normals", "wireframe", "uv", "emissive", "hierarchy"],
                        "description": "Debug overlay to activate before capturing (default: none)",
                        "default": "none"
                    }
                },
                "required": []
            }
        ),

        Tool(
            name="orbit_screenshots",
            description=(
                "Capture up to 6 screenshots orbiting a world position — north, south, east, west, top, and iso (diagonal). "
                "Use this to visually confirm a newly spawned asset looks correct from all angles. "
                "All images are embedded so Claude can see them directly. "
                "Pass the asset's world-space center (x, y, z) and its approximate radius in voxels. "
                "The camera is automatically positioned at each angle and the scene is rendered before capture. "
                "Optionally restrict to a subset of views with the 'views' parameter. "
                "Bounded: the whole orbit stops at timeout_ms (default 20000, max 60000) with success:false, "
                "the step that missed the deadline in 'error', any shots already taken, and the camera put back."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "x":      {"type": "number", "description": "World X of the asset center"},
                    "y":      {"type": "number", "description": "World Y of the asset center"},
                    "z":      {"type": "number", "description": "World Z of the asset center"},
                    "radius": {"type": "number", "description": "Approximate asset radius in voxels (default: 4)"},
                    "views":  {
                        "type": "array",
                        "items": {"type": "string", "enum": ["north", "south", "east", "west", "top", "iso"]},
                        "description": "Subset of views to capture (default: all 6)"
                    },
                    "timeout_ms": {"type": "integer", "description": "Deadline for the whole orbit in ms (default 20000, max 60000)"},
                    "port":   {"type": "integer", "description": "Engine API port (default: this session's engine; 8091 for the asset editor)"}
                },
                "required": ["x", "y", "z"]
            }
        ),

        Tool(
            name="set_debug_overlay",
            description=(
                "Enable or disable a debug visualization overlay on the rendered scene. "
                "Modes: normals (face normal vectors), wireframe (geometry edges), "
                "uv (texture coordinate visualization), emissive (emission channel), hierarchy (object tree). "
                "Use 'none' to turn off all overlays. Changes persist until changed again or engine restarts."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "overlay": {
                        "type": "string",
                        "enum": ["none", "normals", "wireframe", "uv", "emissive", "hierarchy"],
                        "description": "Overlay mode to activate, or 'none' to disable"
                    }
                },
                "required": ["overlay"]
            }
        ),

        Tool(
            name="get_engine_logs",
            description=(
                "Read recent lines from this engine's log file (phyxel.log on port 8090, phyxel_<port>.log on any other port, so engines never read each other's lines). "
                "Use after screenshots or after a visual bug appears to correlate what the engine was doing. "
                "Filter by module (e.g. 'RenderCoordinator', 'Vulkan', 'Physics') and/or level "
                "('trace','debug','info','warn','error') to focus on relevant output. "
                "Returns the most recent N lines matching the filter."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "lines":  {"type": "integer", "description": "Max lines to return (default 50)", "default": 50},
                    "module": {"type": "string",  "description": "Filter to lines containing this module name (case-insensitive)"},
                    "level":  {"type": "string",  "description": "Filter to lines at this level or above (trace/debug/info/warn/error)"}
                },
                "required": []
            }
        ),

        Tool(
            name="set_log_level",
            description=(
                "Set the runtime log level for a specific engine module or globally. "
                "Use 'debug' or 'trace' on a module to get verbose output for that system. "
                "Then call get_engine_logs to read the output. "
                "Key modules: RenderCoordinator, Vulkan, Physics, Application, ChunkManager, NPC. "
                "Use module='global' to change all modules at once."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "module": {"type": "string", "description": "Module name or 'global' for all modules"},
                    "level":  {"type": "string", "enum": ["trace", "debug", "info", "warn", "error", "off"],
                               "description": "Log level to set"}
                },
                "required": ["module", "level"]
            }
        ),

        Tool(
            name="engine_timing",
            description="Whole-frame timing of the running engine: FPS, CPU and GPU frame time, per-pass GPU times, physics time, draw calls, culling and body counts. Use it to find what a slow scene spends its frame on (pair with get_render_stats for face/light counts). FPS is only meaningful when no other engine shares the GPU.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="get_render_stats",
            description=(
                "Get last-frame rendering statistics. Shows whether each render pass ran, "
                "how many draw calls each pass made, and mirror-specific data (plane position, "
                "normal, reflected camera position). Use this to immediately answer questions like "
                "'did the reflection pass run?', 'how many chunks were visible?', "
                "'where is the reflected camera?'. Essential for debugging rendering bugs."
            ),
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # ================================================================
        # Region Scanning
        # ================================================================
        Tool(
            name="scan_region",
            description="Scan a 3D region and return all voxels within it. Returns position, material, and visibility for each occupied voxel. Max 100k volume. Use to understand what's in a region before modifying it.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"}
                },
                "required": ["x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),

        # ================================================================
        # Region Clearing
        # ================================================================
        Tool(
            name="clear_region",
            description="Remove all voxels in a 3D bounding box. Max 100k volume. Returns count of removed and skipped voxels.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"},
                    "units": {"type": "string", "enum": ["cube", "voxel"], "description": "Coordinate units: \"cube\" (default) = 1 m cubes; \"voxel\" = the canonical 1/8 m grid (8 per metre)"}
                },
                "required": ["x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),

        # ================================================================
        # World Persistence
        # ================================================================
        Tool(
            name="save_world",
            description="Save the current world state to the SQLite database. By default saves only modified (dirty) chunks. Set 'all' to true to force saving every chunk.",
            inputSchema={
                "type": "object",
                "properties": {
                    "all": {"type": "boolean", "description": "Save all chunks (true) or only dirty chunks (false, default)", "default": False}
                },
                "required": []
            }
        ),

        # ================================================================
        # Scene Management
        # ================================================================
        Tool(
            name="list_scenes",
            description="List all scenes in the loaded scene manifest. Returns scene IDs, names, active status, and whether a transition is in progress.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="get_active_scene",
            description="Get detailed information about the currently active scene including ID, name, world database, state, and re-entry data.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="transition_scene",
            description="Transition to a different scene. Unloads the current scene (saving dirty chunks, clearing entities/NPCs) and loads the target scene. Player health/inventory/story persist across transitions. By default WAITS until the load finishes and returns the real outcome: success only when the target scene is active, otherwise the loader's error (a failed load leaves the previous scene active and emits scene_transition_failed). get_active_scene / get_screen_state also carry last_transition {from,to,success,error,ms}.",
            inputSchema={
                "type": "object",
                "properties": {
                    "scene_id": {"type": "string", "description": "ID of the scene to transition to"},
                    "wait": {"type": "boolean", "description": "Wait for the load to finish and report its real outcome (default true)"},
                    "timeout": {"type": "number", "description": "Seconds to wait when wait is true (default 300)"}
                },
                "required": ["scene_id"]
            }
        ),
        Tool(
            name="add_scene",
            description="Add a new scene definition to the manifest at runtime. Use sceneType='menu' for 2D menu scenes (no world DB needed), 'world' for voxel world scenes, 'cutscene' for non-interactive cinematics.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Unique scene identifier"},
                    "name": {"type": "string", "description": "Display name for the scene"},
                    "sceneType": {"type": "string", "enum": ["world", "menu", "cutscene"], "description": "Type of scene (default: world)"},
                    "worldDatabase": {"type": "string", "description": "SQLite database filename (e.g. 'dungeon.db') — world scenes only"},
                    "menuLayout": {"type": "object", "description": "Menu layout JSON for menu-type scenes (title, anchor, size, children array)"},
                    "world": {"type": "object", "description": "World generation config (type, seed, etc.) — world scenes only"},
                    "structures": {"type": "array", "description": "Structure definitions to build"},
                    "npcs": {"type": "array", "description": "NPC definitions to spawn"},
                    "camera": {"type": "object", "description": "Camera position/orientation"},
                    "player": {"type": "object", "description": "Player spawn config"},
                    "transitionStyle": {"type": "string", "enum": ["cut", "fade", "loading_screen"], "description": "Transition animation style"},
                    "onEnterScript": {"type": "string", "description": "Python script path to run when entering this scene"},
                    "onExitScript": {"type": "string", "description": "Python script path to run when leaving this scene"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_scene",
            description="Get the full definition of a specific scene by ID, including menuLayout for menu scenes.",
            inputSchema={
                "type": "object",
                "properties": {
                    "scene_id": {"type": "string", "description": "ID of the scene to retrieve"}
                },
                "required": ["scene_id"]
            }
        ),
        Tool(
            name="update_scene",
            description="Update fields of an existing scene definition. Use this to rename a scene, change its type, set a menu layout, update scripts, or change its world database. Only provided fields are changed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "scene_id": {"type": "string", "description": "ID of the scene to update"},
                    "name": {"type": "string", "description": "New display name"},
                    "description": {"type": "string", "description": "Scene description"},
                    "sceneType": {"type": "string", "enum": ["world", "menu", "cutscene"], "description": "Change the scene type"},
                    "worldDatabase": {"type": "string", "description": "SQLite DB filename (world scenes)"},
                    "menuLayout": {"type": "object", "description": "Full menu layout JSON replacing any existing layout"},
                    "onEnterScript": {"type": "string", "description": "Python script path to run on scene enter"},
                    "onExitScript": {"type": "string", "description": "Python script path to run on scene exit"},
                    "transitionStyle": {"type": "string", "enum": ["cut", "fade", "loading_screen"]}
                },
                "required": ["scene_id"]
            }
        ),
        Tool(
            name="remove_scene",
            description="Remove a scene definition from the manifest. Cannot remove the currently active scene.",
            inputSchema={
                "type": "object",
                "properties": {
                    "scene_id": {"type": "string", "description": "ID of the scene to remove"}
                },
                "required": ["scene_id"]
            }
        ),
        Tool(
            name="save_scene_manifest",
            description="Save the current scene manifest (all scene definitions) to a JSON file. Defaults to 'game.json'.",
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {"type": "string", "description": "Output file path (default: 'game.json')"}
                },
                "required": []
            }
        ),

        # ================================================================
        # Game Menu Element Control
        # ================================================================
        Tool(
            name="get_menu_element",
            description="Get the JSON definition of a named element in the currently-active menu scene layout. Returns the element's type, position, size, text, color, and action.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Element ID to retrieve"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="set_menu_element",
            description="Override properties of a named element in the active game menu. You can change visibility, text, and background color. Changes are applied immediately on the next rendered frame.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Element ID to modify"},
                    "visible": {"type": "boolean", "description": "Show or hide the element"},
                    "text": {"type": "string", "description": "New text for labels or buttons"},
                    "color": {
                        "type": "array", "items": {"type": "number"},
                        "description": "RGBA [r, g, b, a] in 0..1: the BACKGROUND of a button or panel; the text of a label; the tint of an image",
                        "minItems": 4, "maxItems": 4
                    },
                    "color_hover": {
                        "type": "array", "items": {"type": "number"},
                        "description": "RGBA hover background of a button",
                        "minItems": 4, "maxItems": 4
                    },
                    "text_color": {
                        "type": "array", "items": {"type": "number"},
                        "description": "RGBA caption/text colour of a button or label",
                        "minItems": 4, "maxItems": 4
                    }
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="add_menu_element",
            description="Add a new element (button, label, image, panel) to a panel in the active game menu layout.",
            inputSchema={
                "type": "object",
                "properties": {
                    "element": {
                        "type": "object",
                        "description": "Element definition. Required: type (button/label/image/panel), id, position [x,y], size [w,h]. Optional: text, font, text_color, color, color_hover, image, tint, animation, animation_delay, action {type, target}."
                    },
                    "panel_id": {"type": "string", "description": "Panel key to add into (e.g. 'main', 'options'). Defaults to the current panel."}
                },
                "required": ["element"]
            }
        ),
        Tool(
            name="remove_menu_element",
            description="Remove a named element from the active game menu layout.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Element ID to remove"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="open_menu_submenu",
            description="Push a named panel onto the menu navigation stack, showing it as the active submenu. Animations reset.",
            inputSchema={
                "type": "object",
                "properties": {
                    "panel_id": {"type": "string", "description": "Key of the panel in the layout's 'panels' object to show"}
                },
                "required": ["panel_id"]
            }
        ),
        Tool(
            name="close_menu_submenu",
            description="Pop the current submenu from the navigation stack, returning to the previous panel.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="poll_events",
            description="Poll game events since a cursor. Returns entity spawned/removed/moved/updated, voxel placed/removed, region filled/cleared, and world save events. Pass the 'cursor' value from the previous response to get only new events. Start with cursor=0 to get all buffered events (up to 1000).",
            inputSchema={
                "type": "object",
                "properties": {
                    "cursor": {"type": "integer", "description": "Event cursor from last poll (0 for first poll)", "default": 0}
                },
                "required": []
            }
        ),

        # ================================================================
        # Snapshots (undo/redo)
        # ================================================================
        Tool(
            name="create_snapshot",
            description="Create a named snapshot of a voxel region for undo. Captures all voxels (with materials) in the bounding box. Use before making destructive changes. Restore with restore_snapshot. Max region 100k voxels, max 50 snapshots (oldest auto-evicted).",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Unique name for this snapshot (e.g. 'before_castle')"},
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"}
                },
                "required": ["name", "x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),
        Tool(
            name="restore_snapshot",
            description="Restore a previously created snapshot, undoing changes to that region. Clears the region first, then places all voxels from the snapshot with their original materials.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the snapshot to restore"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="list_snapshots",
            description="List all stored snapshots with metadata (name, region bounds, voxel count). Does not include voxel data.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="delete_snapshot",
            description="Delete a named snapshot to free memory.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the snapshot to delete"}
                },
                "required": ["name"]
            }
        ),

        # ================================================================
        # Undo / Redo
        # ================================================================
        Tool(
            name="undo",
            description="Undo the last destructive voxel operation (fill_region, clear_region, spawn_template, build_structure, place_voxels_batch). Automatically captures state before each operation. Supports up to 20 levels of undo. Each undo pushes the current state to the redo stack.",
            inputSchema={
                "type": "object",
                "properties": {},
            }
        ),
        Tool(
            name="redo",
            description="Redo the last undone operation. Only available after an undo. Any new destructive operation clears the redo stack.",
            inputSchema={
                "type": "object",
                "properties": {},
            }
        ),
        Tool(
            name="get_undo_status",
            description="Get the current undo/redo stack status: depth, whether undo/redo is available, and a list of operations in each stack.",
            inputSchema={
                "type": "object",
                "properties": {},
            }
        ),

        # ================================================================
        # Placed Objects (furniture / structure tracking)
        # ================================================================
        Tool(
            name="list_placed_objects",
            description="List all placed objects (furniture, structures) tracked by the PlacedObjectManager. Returns id, template name, category, position, rotation, and bounding box for each.",
            inputSchema={
                "type": "object",
                "properties": {},
            }
        ),
        Tool(
            name="get_placed_object",
            description="Get detailed info about a specific placed object by its ID.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID (e.g. 'test_chair_3')"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="remove_placed_object",
            description="Remove a placed object from the world. Clears all voxels in its bounding box and deletes the registry entry. Supports undo.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to remove"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="validate_placed_objects",
            description="Ghost detection for placed-structure records: flags structure records whose "
                        "bounding box holds ZERO voxels (a record persisted without its voxels — the old "
                        "eager-save bug). Records in non-resident chunks are reported 'unverifiable', "
                        "never treated as ghosts. Pass repair=true to delete the ghost records.",
            inputSchema={
                "type": "object",
                "properties": {
                    "repair": {"type": "boolean", "description": "Remove detected ghost records", "default": False}
                }
            }
        ),
        Tool(
            name="move_placed_object",
            description="Move a placed object to a new position. Clears voxels at old location and re-places the template at the new position. Only works for template-based objects (not structures).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to move"},
                    "position": {
                        "type": "object",
                        "description": "New world position",
                        "properties": {
                            "x": {"type": "integer"},
                            "y": {"type": "integer"},
                            "z": {"type": "integer"}
                        },
                        "required": ["x", "y", "z"]
                    }
                },
                "required": ["id", "position"]
            }
        ),
        Tool(
            name="rotate_placed_object",
            description="Rotate a placed object to a new rotation. Clears voxels and re-places with new rotation. Only works for template-based objects. Rotation: 0, 90, 180, 270 degrees.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to rotate"},
                    "rotation": {"type": "integer", "description": "New rotation in degrees (0, 90, 180, 270)"}
                },
                "required": ["id", "rotation"]
            }
        ),
        Tool(
            name="get_objects_at",
            description="Find all placed objects whose bounding box contains a given world position.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "World X coordinate"},
                    "y": {"type": "integer", "description": "World Y coordinate"},
                    "z": {"type": "integer", "description": "World Z coordinate"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="set_object_parent",
            description="Set or change the parent of a placed object, establishing an ownership hierarchy (e.g. chair belongs to tavern). Set parent_id to empty string to make it a root object. Prevents circular references.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to re-parent"},
                    "parent_id": {"type": "string", "description": "New parent object ID, or empty string to make root-level"}
                },
                "required": ["id", "parent_id"]
            }
        ),
        Tool(
            name="get_object_children",
            description="Get all direct children of a placed object. Pass empty id to get all root-level objects (objects with no parent).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Parent object ID (empty string for root-level objects)", "default": ""}
                },
            }
        ),
        Tool(
            name="get_object_tree",
            description="Get the full ownership tree rooted at an object, including all nested descendants. Returns a JSON tree with 'children' arrays at each level.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Root object ID for the tree"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # Dynamic Furniture
        # ================================================================
        Tool(
            name="activate_furniture",
            description="Activate a placed object as dynamic furniture. Removes static voxels from chunks and creates a physics-driven compound rigid body that can slide, tumble, and be knocked around. Optionally apply an impulse.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to activate"},
                    "impulse_x": {"type": "number", "description": "Impulse X component (default 0)"},
                    "impulse_y": {"type": "number", "description": "Impulse Y component (default 0)"},
                    "impulse_z": {"type": "number", "description": "Impulse Z component (default 0)"},
                    "contact_x": {"type": "number", "description": "Contact point X (default 0)"},
                    "contact_y": {"type": "number", "description": "Contact point Y (default 0)"},
                    "contact_z": {"type": "number", "description": "Contact point Z (default 0)"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="deactivate_furniture",
            description="Deactivate dynamic furniture back to static voxels. Places the template back into chunks at the current physics position (quantized to grid), or at the original position if restore_original is true.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID to deactivate"},
                    "restore_original": {"type": "boolean", "description": "If true, restore at original position instead of current (default false)"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="list_dynamic_furniture",
            description="List all currently active dynamic furniture objects with their physics state (position, mass, sleep timer, grab state).",
            inputSchema={
                "type": "object",
                "properties": {},
            }
        ),
        Tool(
            name="shatter_furniture",
            description="Shatter an active dynamic furniture object into fragments. Large fragments (>= 4 voxels) become new compound rigid bodies; small fragments become GPU particle debris. Requires the object to be active (use activate_furniture first).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Placed object ID of active dynamic furniture"},
                    "force": {"type": "number", "description": "Impact force magnitude (default 100.0, must exceed bondStrength * 50)"},
                    "contact_x": {"type": "number", "description": "Contact point X (world space)"},
                    "contact_y": {"type": "number", "description": "Contact point Y (world space)"},
                    "contact_z": {"type": "number", "description": "Contact point Z (world space)"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # Clipboard (copy / paste regions)
        # ================================================================
        Tool(
            name="copy_region",
            description="Copy a voxel region into the clipboard. Captures all voxels with their materials as relative offsets from the min corner. Use paste_region to place the copied data at a new location. Max region 100k voxels.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"}
                },
                "required": ["x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),
        Tool(
            name="paste_region",
            description="Paste the clipboard contents at a new world position. Optionally rotate by 0/90/180/270 degrees clockwise around the Y axis. The clipboard min corner maps to the given position. Does NOT clear the destination first — use clear_region beforehand if needed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "Destination X (maps to clipboard min corner)"},
                    "y": {"type": "integer", "description": "Destination Y"},
                    "z": {"type": "integer", "description": "Destination Z"},
                    "rotate": {"type": "integer", "description": "Rotation in degrees: 0, 90, 180, or 270 (clockwise around Y)", "default": 0}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="get_clipboard",
            description="Check the clipboard status: whether it has data, its size, and voxel count.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="move_region",
            description="Move a voxel region to a new position. Captures all cubes/subcubes/microcubes, clears the source, optionally rotates, then places at the destination. Max 100k voxels. Great for moving furniture or objects.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x1": {"type": "integer", "description": "Source region first corner X"},
                    "y1": {"type": "integer", "description": "Source region first corner Y"},
                    "z1": {"type": "integer", "description": "Source region first corner Z"},
                    "x2": {"type": "integer", "description": "Source region opposite corner X"},
                    "y2": {"type": "integer", "description": "Source region opposite corner Y"},
                    "z2": {"type": "integer", "description": "Source region opposite corner Z"},
                    "dx": {"type": "integer", "description": "Destination X (new min corner)"},
                    "dy": {"type": "integer", "description": "Destination Y (new min corner)"},
                    "dz": {"type": "integer", "description": "Destination Z (new min corner)"},
                    "rotate": {"type": "integer", "description": "Rotation in degrees: 0, 90, 180, or 270 (clockwise around Y)", "default": 0}
                },
                "required": ["x1", "y1", "z1", "x2", "y2", "z2", "dx", "dy", "dz"]
            }
        ),

        # ================================================================
        # World Generation
        # ================================================================
        Tool(
            name="generate_world",
            description="Generate procedural terrain for one or more chunks. Types: Random (70% fill), Perlin (height-map, base Y=16), Flat (solid below Y=16), Mountains (multi-octave, peaks ~60), Caves (Perlin + cave carving), City (flat ground + buildings). Specify chunks as a list of chunk coordinates OR a from/to range. Max 64 chunks per call. Chunk coordinates are world_pos/32 (e.g., chunk {0,0,0} covers world 0-31, chunk {1,0,0} covers 32-63).",
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {"type": "string", "description": "Generation type: Random, Perlin, Flat, Mountains, Caves, or City", "enum": ["Random", "Perlin", "Flat", "Mountains", "Caves", "City"]},
                    "seed": {"type": "integer", "description": "Random seed (0 for default)", "default": 0},
                    "chunks": {"type": "array", "description": "List of chunk coordinates [{x,y,z}, ...]", "items": {"type": "object", "properties": {"x": {"type": "integer"}, "y": {"type": "integer"}, "z": {"type": "integer"}}}},
                    "from": {"type": "object", "description": "Range start chunk coord {x,y,z} (use with 'to')", "properties": {"x": {"type": "integer"}, "y": {"type": "integer"}, "z": {"type": "integer"}}},
                    "to": {"type": "object", "description": "Range end chunk coord {x,y,z} (use with 'from')", "properties": {"x": {"type": "integer"}, "y": {"type": "integer"}, "z": {"type": "integer"}}},
                    "params": {"type": "object", "description": "Optional terrain parameters", "properties": {
                        "heightScale": {"type": "number", "description": "Max terrain height (default 16)"},
                        "frequency": {"type": "number", "description": "Noise frequency (default 0.05)"},
                        "octaves": {"type": "integer", "description": "Noise octaves (default 4)"},
                        "persistence": {"type": "number", "description": "Octave contribution (default 0.5)"},
                        "lacunarity": {"type": "number", "description": "Frequency multiplier per octave (default 2.0)"},
                        "caveThreshold": {"type": "number", "description": "Cave threshold (default 0.3)"},
                        "stoneLevel": {"type": "number", "description": "Stone level Y (default 8)"}
                    }}
                },
                "required": ["type"]
            }
        ),

        # ================================================================
        # Template Generation (BlockSmith AI)
        # ================================================================
        Tool(
            name="generate_template",
            description="Generate a voxel template from a text description using BlockSmith (LLM-powered). Creates a .voxel template file that can be spawned with spawn_template. If the template already exists, returns the cached version (use force=true to regenerate). Requires ANTHROPIC_API_KEY or PHYXEL_AI_API_KEY.",
            inputSchema={
                "type": "object",
                "properties": {
                    "prompt": {"type": "string", "description": "Text description of the object to generate (e.g., 'a wooden chair', 'medieval torch', 'tavern bar counter')"},
                    "name": {"type": "string", "description": "Template name (used as filename, no extension)"},
                    "material": {"type": "string", "description": "Default material for the model", "default": "Wood"},
                    "size": {"type": "number", "description": "Target size in world cubes (1.0 = one block)", "default": 3.0},
                    "force": {"type": "boolean", "description": "Force regeneration even if template already exists", "default": False},
                    "native": {"type": "boolean", "description": "Use native Phyxel C/S/M generation (no bbmodel/trimesh pipeline). Enables per-part materials and subcube detail.", "default": False},
                    "image": {"type": "string", "description": "Reference image (local path or URL). Enables prompt enhancement automatically."},
                    "enhance_prompt": {"type": "boolean", "description": "Run a pre-pass LLM call to expand the prompt into a detailed spatial breakdown before generation.", "default": False},
                    "auto_inspect": {"type": "boolean", "description": "After generation, automatically take multi-angle screenshots with the asset editor and return them inline.", "default": False}
                },
                "required": ["prompt", "name"]
            }
        ),
        Tool(
            name="search_templates",
            description="Search the generated template catalog by name or prompt keyword. Returns matching templates with their metadata (prompt, material, size, primitive counts). Only searches AI-generated templates, not hand-crafted ones.",
            inputSchema={
                "type": "object",
                "properties": {
                    "query": {"type": "string", "description": "Search term to match against template names and generation prompts"}
                },
                "required": ["query"]
            }
        ),
        Tool(
            name="list_generated_templates",
            description="List all AI-generated templates from the catalog with their prompts, materials, sizes, and primitive counts.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),

        # build_building (BlockSmith LLM-designed buildings) was REMOVED — generated
        # structures must come from the engine's procedural pipeline (build_structure
        # schema v2 / build_settlement), never from an LLM. See docs/ForgePattern.md.

        # ================================================================
        # Template Creation
        # ================================================================
        Tool(
            name="save_template",
            description="Save a voxel region as a reusable .voxel template file. Scans all cubes in the bounding box, converts to relative coordinates, and writes to resources/templates/<name>.voxel. The template is immediately available for spawn_template. Max 100k voxels.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Template name (becomes filename, no extension)"},
                    "x1": {"type": "integer", "description": "First corner X"},
                    "y1": {"type": "integer", "description": "First corner Y"},
                    "z1": {"type": "integer", "description": "First corner Z"},
                    "x2": {"type": "integer", "description": "Opposite corner X"},
                    "y2": {"type": "integer", "description": "Opposite corner Y"},
                    "z2": {"type": "integer", "description": "Opposite corner Z"}
                },
                "required": ["name", "x1", "y1", "z1", "x2", "y2", "z2"]
            }
        ),

        # ================================================================
        # NPC Management
        # ================================================================
        Tool(
            name="spawn_npc",
            description="Spawn an NPC with an animated voxel character. NPCs can have idle or patrol behaviors and can be interacted with using the E key. Supports dialogue trees via set_npc_dialogue. Pass 'race' (e.g. dwarf_mountain, halfling_lightfoot, goliath — ids from resources/races/) to get that race's body proportions, skin tone, and model automatically.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Unique NPC name/identifier"},
                    "race": {"type": "string", "description": "Race id from resources/races/ (human, elf_high, dwarf_mountain, halfling_lightfoot, half_orc, tiefling, gnome_rock, goliath, dragonborn). Applies the race's appearance preset, palette, and model."},
                    "animFile": {"type": "string", "description": "Animation file (default: resources/animated_characters/humanoid.anim, or the race's model if 'race' is given)", "default": "resources/animated_characters/humanoid.anim"},
                    "appearance": {"type": "object", "description": "Explicit CharacterAppearance JSON (proportion scales + colors). May include 'preset' naming an appearance preset (dwarf, halfling, giant, ...). Overrides race defaults field-by-field."},
                    "animationMapping": {"type": "object", "description": "FSM state -> clip overrides for gait flavor, e.g. {\"Walk\":\"ogre_walk\",\"Idle\":\"ogre_idle\"}. Merged over the race's own mapping."},
                    "position": {"type": "object", "description": "Spawn position {x,y,z}", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                    }},
                    "behavior": {"type": "string", "description": "Behavior type. 'combat' (alias 'aggressive') = real-time hostile melee (seeks + attacks the player and differing-faction NPCs).", "enum": ["idle", "patrol", "wander", "combat", "aggressive", "behavior_tree", "scheduled"], "default": "idle"},
                    "waypoints": {"type": "array", "description": "Patrol waypoints [{x,y,z}, ...] (required for patrol)", "items": {
                        "type": "object", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    }},
                    "walkSpeed": {"type": "number", "description": "Walk speed for patrol (default 2.0)", "default": 2.0},
                    "waitTime": {"type": "number", "description": "Wait time at waypoints (default 2.0)", "default": 2.0},
                    "weapon": {"type": "string", "description": "Weapon item id to equip (combat behavior only)"},
                    "faction": {"type": "string", "description": "Combat faction tag. Combat NPCs only target entities of a DIFFERENT faction; empty = hostile to everyone (including each other). Always set a shared faction when spawning a group."},
                    "monsterId": {"type": "string", "description": "resources/monsters stat-block id (e.g. 'goblin') — links this NPC to its D&D stats for turn-based combat."},
                    "role": {"type": "string", "description": "Role tag used for seeded appearance (e.g. guard, merchant)"},
                    "driveMode": {"type": "string", "description": "'animated' (default: an animation-driven capsule that still has GRAVITY and stands on the ground) or 'physics'. For a body held in place use pinned.", "enum": ["animated", "physics"]},
                    "pinned": {"type": "boolean", "description": "Hold the NPC where it spawns: no gravity, no ground snap; its clip still plays (cinematic actors). set_npc_pinned toggles it later."}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="bestiary_stage",
            description="Stage the Bestiary Hall: spawn EVERY distinct creature rig in the bestiary (~46) at once on a labeled grid, grouped by category and spaced by each rig's measured bind-pose size. Idempotent -- re-staging despawns the previous hall first. Use this to review the whole creature library in one view.",
            inputSchema={
                "type": "object",
                "properties": {
                    "origin": {"type": "object", "description": "Hall center {x,y,z} (default 0,0,0)", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                    }},
                    "groundFromTerrain": {"type": "boolean", "description": "Sample the real surface height under the origin (default true). Set false to trust groundY.", "default": True},
                    "groundY": {"type": "number", "description": "Floor height used when groundFromTerrain is false", "default": 0}
                }
            }
        ),
        Tool(
            name="bestiary_list",
            description="List the Bestiary Hall roster: every creature rig with its display name, category, measured size, box/bone counts, how many SRD stat blocks ride it, its staged world position, and which of Idle/Walk/Attack/Death it can actually play (an empty clip means the rig genuinely lacks that animation).",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="bestiary_select",
            description="Select one creature in the Bestiary Hall by rig id (e.g. forge_hydra). The selected creature stays fully opaque while EVERY OTHER creature drops to ~22% alpha, so the selection is unmistakable. Pass an empty rig to clear the selection and make the whole hall solid again.",
            inputSchema={
                "type": "object",
                "properties": {
                    "rig": {"type": "string", "description": "Rig id from bestiary_list; empty string clears the selection"},
                    "focus": {"type": "boolean", "description": "Also fly the camera to frame this creature (default false)", "default": False}
                },
                "required": ["rig"]
            }
        ),
        Tool(
            name="bestiary_play",
            description="Play an animation state on the Bestiary Hall. Rigs that lack the requested clip are SKIPPED rather than forced into a T-pose, and the response reports how many actually played.",
            inputSchema={
                "type": "object",
                "properties": {
                    "state": {"type": "string", "description": "Idle | Walk | Attack | Death", "enum": ["Idle", "Walk", "Attack", "Death"]},
                    "all": {"type": "boolean", "description": "Play on every staged rig (default true); false plays only on the current selection", "default": True}
                },
                "required": ["state"]
            }
        ),
        Tool(
            name="spawn_encounter",
            description="Spawn a D&D encounter: a list of monster stat-block ids (resources/monsters/, e.g. goblin, dire-wolf, brown-bear, giant_spider) each resolved to its visual binding (resources/monsters/visuals/bindings.json) and spawned as a hostile Combat NPC. All members share one faction so the pack fights the player, not itself. Each NPC carries its monsterId so turn-based combat resolves the real stat block.",
            inputSchema={
                "type": "object",
                "properties": {
                    "monsters": {"type": "array", "description": "Monsters to spawn: [{id, count}]", "items": {
                        "type": "object",
                        "properties": {
                            "id": {"type": "string", "description": "Monster stat-block id"},
                            "count": {"type": "integer", "description": "How many (default 1)", "default": 1}
                        },
                        "required": ["id"]
                    }},
                    "position": {"type": "object", "description": "Encounter center {x,y,z}", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                    }},
                    "radius": {"type": "number", "description": "Scatter radius around the center (default 4)", "default": 4},
                    "faction": {"type": "string", "description": "Override the shared faction (default: each monster's binding faction)"}
                },
                "required": ["monsters", "position"]
            }
        ),
        Tool(
            name="remove_npc",
            description="Remove an NPC from the world by name.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name to remove"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="list_npcs",
            description="List all NPCs in the world with their positions, behaviors, and interaction radii.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="set_npc_behavior",
            description="Change a live NPC's behavior. combat/aggressive (melee; a weapon with a ranged block makes it ranged), ranged, caster use the NPC's game.json loadout (faction, weapon, ranges) unless given here. Fails with a reason on an unknown behavior or a ranged NPC without a ranged weapon. The same change is the trigger action {type:set_npc_behavior, npc, behavior}.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "behavior": {"type": "string", "description": "Behavior type", "enum": ["idle", "patrol", "wander", "follow", "combat", "aggressive", "ranged", "caster", "behavior_tree", "scheduled"]},
                    "faction": {"type": "string", "description": "Faction (default: the NPC's own)"},
                    "weapon": {"type": "string", "description": "Weapon item id (default: the NPC's game.json weapon)"},
                    "aggro_range": {"type": "number"},
                    "preferred_range": {"type": "number", "description": "ranged/caster stand-off distance"},
                    "fire_cooldown": {"type": "number", "description": "ranged seconds between shots"},
                    "waypoints": {"type": "array", "description": "Patrol waypoints (for patrol behavior)", "items": {
                        "type": "object", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    }},
                    "walkSpeed": {"type": "number", "description": "Walk speed", "default": 2.0},
                    "waitTime": {"type": "number", "description": "Wait time at waypoints", "default": 2.0}
                },
                "required": ["name", "behavior"]
            }
        ),
        Tool(
            name="get_npc_appearance",
            description="Get the current appearance (colors and proportions) of an NPC. Returns heightScale, bulkScale, headScale, armLengthScale, legLengthScale, torsoLengthScale, shoulderWidthScale, and color values.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="set_npc_appearance",
            description=(
                "Set or update appearance (colors and proportions) of an existing NPC. "
                "Only provided fields are changed; others keep their current values. "
                "Proportion changes rebuild the character's skeleton in real-time. "
                "Pass 'preset' (dwarf, halfling, gnome, elf, giant, goliath, half_orc, "
                "tiefling, dragonborn, child, standard) to apply a full proportion set; "
                "other given fields then override it. "
                "Fields: heightScale (0.4-1.6), bulkScale (0.5-1.8), headScale (0.6-1.6), "
                "armLengthScale (0.5-1.5), legLengthScale (0.5-1.5), torsoLengthScale (0.6-1.5), "
                "shoulderWidthScale (0.5-1.6), tailLengthScale/wingSpanScale/neckLengthScale "
                "(creature rigs), "
                "skinColor/torsoColor/armColor/legColor ({r,g,b,a} 0.0-1.0)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "appearance": {
                        "type": "object",
                        "description": "Partial appearance object — only include fields you want to change",
                        "properties": {
                            "preset": {"type": "string", "description": "Appearance preset id from resources/appearance_presets.json — applies its full proportion set first"},
                            "heightScale": {"type": "number"},
                            "bulkScale": {"type": "number"},
                            "headScale": {"type": "number"},
                            "armLengthScale": {"type": "number"},
                            "legLengthScale": {"type": "number"},
                            "torsoLengthScale": {"type": "number"},
                            "shoulderWidthScale": {"type": "number"},
                            "tailLengthScale": {"type": "number"},
                            "wingSpanScale": {"type": "number"},
                            "neckLengthScale": {"type": "number"},
                            "bellyScale": {"type": "number", "description": "Lower-torso depth (gut) — 1.0 none, ~1.45 ogre pot belly"},
                            "postureLeanDeg": {"type": "number", "description": "Forward spine hunch in degrees — 0 upright, ~12 ogre"},
                            "skinColor": {"type": "object", "properties": {"r": {"type": "number"}, "g": {"type": "number"}, "b": {"type": "number"}, "a": {"type": "number"}}},
                            "torsoColor": {"type": "object", "properties": {"r": {"type": "number"}, "g": {"type": "number"}, "b": {"type": "number"}, "a": {"type": "number"}}},
                            "armColor": {"type": "object", "properties": {"r": {"type": "number"}, "g": {"type": "number"}, "b": {"type": "number"}, "a": {"type": "number"}}},
                            "legColor": {"type": "object", "properties": {"r": {"type": "number"}, "g": {"type": "number"}, "b": {"type": "number"}, "a": {"type": "number"}}}
                        }
                    }
                },
                "required": ["name", "appearance"]
            }
        ),

        # ================================================================
        # Dialogue & Speech Bubbles
        # ================================================================
        Tool(
            name="set_npc_dialogue",
            description="Assign a dialogue tree (JSON) to an NPC. When a player presses E near this NPC, the dialogue will play in the RPG dialogue box at the bottom of the screen. Dialogue trees have nodes with speaker, text, optional choices, and navigation.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name to assign dialogue to"},
                    "tree": {
                        "type": "object",
                        "description": "Dialogue tree JSON: {id, startNodeId, nodes: [{id, speaker, text, emotion?, nextNodeId?, choices?: [{text, targetNodeId}]}]}",
                        "properties": {
                            "id": {"type": "string"},
                            "startNodeId": {"type": "string"},
                            "nodes": {"type": "array", "items": {"type": "object"}}
                        },
                        "required": ["id", "startNodeId", "nodes"]
                    }
                },
                "required": ["name", "tree"]
            }
        ),
        Tool(
            name="start_dialogue",
            description="Immediately start a dialogue conversation. If the named NPC exists, their dialogue tree is used. Otherwise a standalone dialogue is started with the provided tree. The RPG dialogue box appears at the bottom of the screen with typewriter text reveal. Player uses Enter to advance, 1-4 for choices, Esc to end.",
            inputSchema={
                "type": "object",
                "properties": {
                    "npc": {"type": "string", "description": "Speaker name (or NPC name if NPC exists)"},
                    "tree": {
                        "type": "object",
                        "description": "Dialogue tree JSON",
                        "properties": {
                            "id": {"type": "string"},
                            "startNodeId": {"type": "string"},
                            "nodes": {"type": "array", "items": {"type": "object"}}
                        },
                        "required": ["id", "startNodeId", "nodes"]
                    }
                },
                "required": ["npc", "tree"]
            }
        ),
        Tool(
            name="end_dialogue",
            description="End the currently active dialogue conversation.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="say_bubble",
            description="Show a floating speech bubble above an entity. The bubble fades out after the specified duration. Great for ambient NPC chatter or quick messages.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entityId": {"type": "string", "description": "Entity registry ID (e.g. 'npc_Guard')"},
                    "text": {"type": "string", "description": "Text to display in the bubble"},
                    "duration": {"type": "number", "description": "How long the bubble lasts in seconds (default 3.0)", "default": 3.0}
                },
                "required": ["entityId", "text"]
            }
        ),
        Tool(
            name="get_dialogue_state",
            description="Get the current state of the dialogue system. Returns whether a conversation is active, current speaker, text, revealed text (typewriter progress), emotion, and available choices.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="advance_dialogue",
            description="Advance the active dialogue: skip the typewriter effect or move to the next node. Equivalent to pressing Enter.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="select_dialogue_choice",
            description="Select a dialogue choice by index (0-based) during choice selection state.",
            inputSchema={
                "type": "object",
                "properties": {
                    "index": {"type": "integer", "description": "Choice index (0-based)"}
                },
                "required": ["index"]
            }
        ),
        Tool(
            name="load_dialogue_file",
            description="Load a dialogue tree from a JSON file in resources/dialogues/. Optionally assign it to an NPC. If no NPC is specified, returns the parsed tree.",
            inputSchema={
                "type": "object",
                "properties": {
                    "filename": {"type": "string", "description": "JSON filename (e.g. 'guard_intro.json')"},
                    "npc": {"type": "string", "description": "Optional NPC name to assign the dialogue to"}
                },
                "required": ["filename"]
            }
        ),
        Tool(
            name="list_dialogue_files",
            description="List all available dialogue JSON files in resources/dialogues/.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),

        # ================================================================
        # Story System
        # ================================================================
        Tool(
            name="story_get_state",
            description="Get the full story engine state including all characters, arcs, world state, and memories.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="story_list_characters",
            description="List all story characters with their IDs, names, and factions.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="story_get_character",
            description="Get detailed info about a specific story character including profile, memory, and emotional state.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Character ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="story_list_arcs",
            description="List all story arcs with their current status.',",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="story_get_arc",
            description="Get detailed info about a specific story arc including beats and tension.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Arc ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="story_get_world",
            description="Get the story world state: factions, locations, and variables.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="story_load_world",
            description="Load a full world definition from JSON. Defines factions, characters, story arcs, and world variables in one call.",
            inputSchema={
                "type": "object",
                "properties": {
                    "definition": {"type": "object", "description": "Full world definition JSON object with world, characters, and storyArcs sections"}
                },
                "required": ["definition"]
            }
        ),
        Tool(
            name="story_add_character",
            description="Add a single character to the story engine.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Unique character ID"},
                    "name": {"type": "string", "description": "Character display name"},
                    "faction": {"type": "string", "description": "Faction ID (optional)"},
                    "agencyLevel": {"type": "integer", "description": "0=Scripted, 1=Templated, 2=Guided, 3=Autonomous"},
                    "traits": {"type": "object", "description": "Big Five personality traits (openness, conscientiousness, extraversion, agreeableness, neuroticism) from 0.0-1.0"},
                    "goals": {"type": "array", "items": {"type": "object"}, "description": "Character goals with id, description, priority"}
                },
                "required": ["id", "name"]
            }
        ),
        Tool(
            name="story_remove_character",
            description="Remove a character from the story engine.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Character ID to remove"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="story_trigger_event",
            description="Trigger a world event in the story engine. Events propagate to characters and can advance story beats.",
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {"type": "string", "description": "Event type name"},
                    "data": {"type": "object", "description": "Event data as key-value pairs"},
                    "location": {"type": "string", "description": "Location ID where event occurs (optional)"},
                    "participants": {"type": "array", "items": {"type": "string"}, "description": "Character IDs involved (optional)"}
                },
                "required": ["type"]
            }
        ),
        Tool(
            name="story_add_arc",
            description="Add a story arc with beats and constraint mode.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Unique arc ID"},
                    "name": {"type": "string", "description": "Arc display name"},
                    "constraintMode": {"type": "string", "description": "Scripted, Guided, Emergent, or Freeform"},
                    "beats": {"type": "array", "items": {"type": "object"}, "description": "Story beats with id, type, conditions"},
                    "tensionCurve": {"type": "array", "items": {"type": "number"}, "description": "Tension values over arc progress (optional)"}
                },
                "required": ["id", "name"]
            }
        ),
        Tool(
            name="story_set_variable",
            description="Set a world variable in the story engine.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Variable name"},
                    "value": {"description": "Variable value (bool, int, float, or string)"}
                },
                "required": ["name", "value"]
            }
        ),
        Tool(
            name="story_set_agency",
            description="Set a character's agency level (how autonomous their behavior is).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Character ID"},
                    "level": {"type": "integer", "description": "0=Scripted, 1=Templated, 2=Guided, 3=Autonomous"}
                },
                "required": ["id", "level"]
            }
        ),
        Tool(
            name="story_add_knowledge",
            description="Add a piece of knowledge to a character's memory.",
            inputSchema={
                "type": "object",
                "properties": {
                    "characterId": {"type": "string", "description": "Character ID"},
                    "fact": {"type": "string", "description": "Knowledge fact text"},
                    "category": {"type": "string", "description": "Knowledge category (optional)"}
                },
                "required": ["characterId", "fact"]
            }
        ),

        # ================================================================
        # GAME DEFINITION (AI Game Development)
        # ================================================================

        Tool(
            name="load_game_definition",
            description=(
                "Load a complete game from a JSON definition. Supports two formats:\n\n"
                "SINGLE-SCENE: Provide world, structures, player, npcs, camera, story keys directly. "
                "Immediately generates and populates the world.\n\n"
                "MULTI-SCENE: Provide a 'scenes' array. Each scene has: id, name, sceneType "
                "(world|menu|cutscene), worldDatabase, menuLayout (for menu scenes), and a definition "
                "object (same format as single-scene). The engine loads the scene manifest and transitions "
                "to the startScene (or first scene). Menu-type scenes display the GameMenuRenderer. "
                "Use transition_scene to move between scenes. "
                "See samples/game_definitions/menu_demo.json for a complete example.\n\n"
                "REPLY: success, status 'complete', multi_scene (bool) and reloaded_active_scene (bool, always "
                "present): true when the start scene was already active and was rebuilt from this definition; "
                "false for a first load, a load into another scene, or any single-scene load. Multi-scene "
                "replies also carry scene_count and start_scene; a failed transition carries error."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Game name"},
                    "description": {"type": "string", "description": "Game description"},
                    "version": {"type": "string", "description": "Version string"},
                    "world": {
                        "type": "object",
                        "description": "World generation config. type: Perlin|Flat|Mountains|Caves|City|Random|Empty "
                                       "(Empty = authored interior, no terrain; case-insensitive). "
                                       "Specify chunks as array of {x,y,z} or from/to range. Max 64 chunks.",
                        "properties": {
                            "type": {"type": "string", "enum": ["Perlin", "Flat", "Mountains", "Caves", "City", "Random", "Empty"]},
                            "seed": {"type": "integer"},
                            "chunks": {"type": "array", "items": {"type": "object"}},
                            "from": {"type": "object"},
                            "to": {"type": "object"},
                            "params": {"type": "object", "description": "heightScale, frequency, octaves, persistence, lacunarity, caveThreshold, stoneLevel"}
                        }
                    },
                    "structures": {
                        "type": "array",
                        "description": "Array of structures to place. Each has type='fill' (from/to/material/hollow) or type='template' (template/position/dynamic).",
                        "items": {"type": "object"}
                    },
                    "player": {
                        "type": "object",
                        "description": "Player entity. type: physics|spider|animated|active|hybrid. position: {x,y,z}. Optional: id, animFile.",
                        "properties": {
                            "type": {"type": "string", "enum": ["physics", "spider", "animated", "active", "hybrid"]},
                            "position": {"type": "object"},
                            "id": {"type": "string"},
                            "animFile": {"type": "string"}
                        }
                    },
                    "camera": {
                        "type": "object",
                        "description": "Camera position and orientation.",
                        "properties": {
                            "position": {"type": "object"},
                            "yaw": {"type": "number"},
                            "pitch": {"type": "number"}
                        }
                    },
                    "npcs": {
                        "type": "array",
                        "description": "Array of NPCs. Each has: name, animFile, position, behavior (idle|patrol), "
                                       "waypoints, walkSpeed, waitTime, dialogue (DialogueTree JSON), "
                                       "storyCharacter (id, faction, agencyLevel, traits, goals, roles).",
                        "items": {"type": "object"}
                    },
                    "story": {
                        "type": "object",
                        "description": "Story engine setup. world: {factions, locations, variables}. arcs: [{id, name, constraintMode, beats}]."
                    },
                    "triggers": {
                        "type": "array",
                        "description": "Declarative when/then gameplay triggers (win conditions). Each: "
                                       "{id?, when: {event, id?, seconds?, entity?, region?}, then: [{type, ...}], once?}. "
                                       "Also valid inside a multi-scene scene's definition.",
                        "items": {"type": "object"}
                    },
                    "scenes": {
                        "type": "array",
                        "description": "MULTI-SCENE: array of scenes. Each: {id, name?, sceneType: world|menu|cutscene, "
                                       "worldDatabase?, transitionStyle?, menuLayout? (menu scenes), definition? "
                                       "(same schema as a single-scene game: world/structures/player/npcs/story/triggers)}.",
                        "items": {"type": "object"}
                    },
                    "startScene": {"type": "string", "description": "MULTI-SCENE: scene id to load first (default: first scene)"},
                    "playerDefaults": {
                        "type": "object",
                        "description": "MULTI-SCENE: default player block merged into scenes that don't specify their own."
                    },
                    "globalStory": {
                        "type": "object",
                        "description": "MULTI-SCENE: story arcs that persist across scene transitions."
                    },
                    "transitionStyle": {"type": "string", "description": "MULTI-SCENE: default transition style (cut|fade|loading_screen)"}
                }
            }
        ),
        Tool(
            name="export_game_definition",
            description="Export the current game state as a game definition JSON. Returns camera, NPCs, and story state.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="validate_game_definition",
            description="Validate a game definition JSON without loading it. Returns {valid: bool, error?: string}.",
            inputSchema={
                "type": "object",
                "properties": {
                    "definition": {"type": "object", "description": "The game definition to validate"}
                },
                "required": ["definition"]
            }
        ),
        Tool(
            name="create_game_npc",
            description=(
                "Create a complete NPC in one call: spawn animated character + set dialogue tree + "
                "register story character with personality, goals, and faction. More convenient than "
                "calling spawn_npc + set_npc_dialogue + story_add_character separately."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name (unique identifier)"},
                    "race": {"type": "string", "description": "Race id from resources/races/ (human, elf_high, dwarf_mountain, halfling_lightfoot, half_orc, tiefling, gnome_rock, goliath, dragonborn). Applies the race's appearance preset, palette, and model."},
                    "animFile": {"type": "string", "description": "Animation file (default: resources/animated_characters/humanoid.anim, or the race's model if 'race' is given)"},
                    "appearance": {"type": "object", "description": "Explicit CharacterAppearance JSON (proportion scales + colors). May include 'preset' naming an appearance preset. Overrides race defaults field-by-field."},
                    "position": {"type": "object", "description": "{x, y, z} world coordinates",
                                 "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
                    "behavior": {"type": "string", "enum": ["idle", "patrol", "wander"], "description": "NPC behavior type"},
                    "waypoints": {"type": "array", "description": "Patrol waypoints [{x,y,z}]", "items": {"type": "object"}},
                    "walkSpeed": {"type": "number"},
                    "waitTime": {"type": "number"},
                    "dialogue": {
                        "type": "object",
                        "description": "Dialogue tree: {id, startNodeId, nodes: [{id, speaker, text, emotion?, nextNodeId?, choices?: [{text, targetNodeId}]}]}"
                    },
                    "storyCharacter": {
                        "type": "object",
                        "description": "Story character profile: {id, faction, agencyLevel (0-3), traits: {openness, conscientiousness, extraversion, agreeableness, neuroticism}, goals: [{id, description, priority}], roles: [string]}"
                    }
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="define_character",
            description=(
                "Define a rich NPC from a short prompt (e.g. 'grumpy store clerk', 'boisterous "
                "clergyman'). Authors a full CharacterProfile — Big Five traits, backstory, drives, "
                "likes/dislikes/prejudices, speech style, goals, and a personality-matched voice — "
                "then spawns the NPC (name == profile id) and registers it in the story engine. "
                "Provide 'prompt' to auto-author via LLM, OR pass an explicit 'profile' dict (the "
                "agent can author the personality directly). The character is AI-conversational; "
                "talk to it via start_ai_conversation."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name (also the character id)"},
                    "prompt": {"type": "string", "description": "Character-type description, e.g. 'grumpy store clerk'"},
                    "profile": {"type": "object", "description": (
                        "Explicit CharacterProfile dict (overrides prompt). Fields: description, backstory, "
                        "factionId, agencyLevel (scripted|templated|guided|autonomous), "
                        "traits{openness,conscientiousness,extraversion,agreeableness,neuroticism} each 0..1, "
                        "drives[], likes[], dislikes[], prejudices[], speechStyle, "
                        "voice{gender,age,pitch,rate,gruffness,accent}, goals[{id,description,priority}], roles[]")},
                    "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"},
                    "position": {"type": "object", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
                    "role": {"type": "string", "description": "Primary role tag, e.g. 'merchant', 'guard'"},
                    "agency": {"type": "string", "enum": ["scripted", "templated", "guided", "autonomous"],
                               "description": "How much the AI drives the character (default: guided)"},
                    "race": {"type": "string", "description": "Race id from resources/races/ — applies the race's body proportions, skin tone, and model"},
                    "appearance": {"type": "object", "description": "Explicit CharacterAppearance JSON; may include 'preset'. Overrides race defaults field-by-field."},
                    "animFile": {"type": "string"},
                    "behavior": {"type": "string", "enum": ["idle", "patrol", "wander"]},
                    "waypoints": {"type": "array", "items": {"type": "object"}}
                },
                "required": ["name"]
            }
        ),

        # ================================================================
        # GAME STATE (Pause, Health, Respawn, Music, Save/Load, Objectives)
        # ================================================================

        Tool(
            name="toggle_pause",
            description="Toggle or set the game pause state. When paused, simulation freezes but API commands still work.",
            inputSchema={
                "type": "object",
                "properties": {
                    "paused": {"type": "boolean", "description": "Set pause state explicitly (omit to toggle)"}
                }
            }
        ),
        Tool(
            name="get_pause_state",
            description=("Get the current pause state of the game. `last_escape` says what the last Escape press "
                         "did: paused / resumed / ended_dialogue (Escape ends a live dialogue INSTEAD of pausing) / "
                         "skipped_video."),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="localization",
            description=("Project localization (docs/Localization.md). With no arguments: the current locale, default and "
                         "fallback, every catalog (<project>/resources/locale/<id>.json) with its key count and the keys "
                         "it lacks against the default, \"@key\" strings drawn this session that resolved nowhere, and "
                         "codepoints the font lacks. With `locale`: switch the game's language live. \"pseudo\" pads every "
                         "catalog string to 135% (brackets + ~) to check layouts against long translations through the real UI."),
            inputSchema={"type": "object", "properties": {
                "locale": {"type": "string", "description": "Locale id to switch to (a catalog file stem, or \"pseudo\")"}}}
        ),
        Tool(
            name="ui_widgets",
            description=("List the UISystem widgets drawn on screen right now (pause overlay, inventory/loot windows, "
                         "menus, HUD, custom screens): screen, id, type, text, enabled and the pixel rect ui_click "
                         "takes. Use it to find what can be clicked, then ui_click by id."),
            inputSchema={"type": "object", "properties": {
                "interactive_only": {"type": "boolean", "description": "Only buttons/sliders/checkboxes/dropdowns/text inputs (default false)"}}}
        ),
        Tool(
            name="ui_click",
            description=("Click a UISystem widget the way a player's mouse would: by `id` (its centre, from "
                         "ui_widgets; optional `screen` narrows it) or at pixel `x`,`y`. Returns consumed:true when a "
                         "handler ran; an unknown id lists the visible interactive ids. With `value` (and an id): set a "
                         "slider (its value), checkbox (0/1) or dropdown (option index) as a player would - its setting "
                         "applies and saves; ui_widgets reads each one's value back."),
            inputSchema={"type": "object", "properties": {
                "id": {"type": "string"}, "screen": {"type": "string"},
                "index": {"type": "integer", "description": "Nth drawn widget with this id (repeater rows such as inventory slots share one id; ui_widgets gives each its index). Default 0"},
                "x": {"type": "number"}, "y": {"type": "number"},
                "value": {"type": "number", "description": "Set a slider / checkbox (0|1) / dropdown (index) instead of clicking"}}}
        ),
        Tool(
            name="get_player_health",
            description="Get the player's current health, max health, and respawn state.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="get_player_state",
            description="Get the player's kinematic state for gameplay/win-condition detection: "
                        "position, velocity, grounded flag, and animation FSM state name. Pairs "
                        "with the player_jumped/player_landed events in poll_events.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="add_trigger",
            description="Add a declarative when/then gameplay trigger. "
                        "Example: {when: {event: 'player_jumped'}, then: [{type: 'transition_scene', "
                        "target: 'credits'}]}. Events: game_started, player_jumped, player_landed, "
                        "objective_complete (optional when.id), timer (when.seconds), "
                        "entity_reached_region (when.entity + when.region {from,to}), or any engine event "
                        "name (door_unlocked, dialogue_cost_paid, path_complete, ...). "
                        "Actions (the same in the editor and standalone games unless noted): "
                        "objectives - complete_objective {id}, fail_objective {id}; "
                        "flow - transition_scene {target}, quit_game, show_victory / show_credits / show_game_over (the same data-driven end screens in the editor and the standalone); show_narrative {title, text, button?, after?} / show_tutorial {id, title?, text, button?} (a blocking card in both hosts; events narrative_closed / tutorial_closed {id}); show_menu / hide_menu {name} (a registered project menu; events menu_shown / menu_hidden); show_equipment {id, character? (player or an NPC id), title?, portrait?, slots?} (the equipment screen in both hosts; events equipment_shown, item_equipped, item_unequipped, equipment_closed); ragdoll {npc|\"player\", impulse?, point?} / ragdoll_recover {npc} / set_ragdoll {npc, enabled, ...} (physics ragdolls; events ragdolled / ragdoll_recovered); show_party_selection {id, title?, members? (entity ids, default the whole party, max 8), allowCancel?, cancel?, setLeader?} (a blocking party roster in both hosts; a row or keys 1-8 confirm; events party_selection_confirmed {id, member, name, index} / party_selection_cancelled {id}); "
                        "story - set_story_variable {name, value}; "
                        "dialogue - start_dialogue {npc, tree?} (tree may be an inline tree object: an "
                        "off-screen / radio conversation with no NPC needed), show_subtitle {speaker?, text, "
                        "duration}, clear_subtitle; "
                        "video - play_video {file (resources/videos/*.mpg, made by convert_video), skippable?=true, "
                        "volume?, on_complete?: [actions], id?} (full-screen, holds the controls; Space/Enter/click/ESC "
                        "skip; events video_started / video_finished {skipped}), stop_video; "
                        "NPCs - walk_npc_to {npc, to | entity, speed, radius, timeout, after, on_arrive, on_fail} (walks there; events npc_arrived / npc_move_failed), stop_npc_walk, set_spawn_point {x,y,z} (checkpoint), respawn_player {x,y,z}? (revive now), spawn_npc, remove_npc, set_npc_pinned {npc, pinned} (no gravity / ground snap - a cinematic actor; NPCs may also author pinned: true), set_player_pinned {pinned, position?} (park the player during a cutscene; never hide it under a floor - it falls), set_npc_position (alias move_npc) {npc, position {x,y,z}, yaw? (body facing in degrees, set with the position in one step), suspend_behavior?} (teleports), "
                        "set_npc_behavior, play_npc_animation, look_npc (head-only turn), equip_npc_item, unequip_npc_item, set_npc_dead, "
                        "start_combat; "
                        "player - set_player_position, seat_player, play_player_animation; "
                        "camera - set_camera_pose, release_camera, set_world_overlays_visible "
                        "(alias set_nameplates_visible); "
                        "world - open_door / close_door / toggle_door / lock_door / unlock_door {door}, "
                        "set_fixture_enabled, set_ambient_emitter {id, active}, move_along_path (riders: seat / lead / clip), stop_path, "
                        "take_seat {name, prop, seat} / leave_seat {name, position?} (props' seats; held until leave), "
                        "spawn_effect {effect, position, scale?, duration?}, set_hud_visible {visible, keep? [hud screen ids] (default keeps captions; modals still show)}, clear_region {from, to, units? cube|voxel} / fill_region {from, to, material, replace?, units?} (authored destruction/repair; collision + NPC nav follow; event region_edited), camera_shake {intensity 0-1, duration, frequency?, rumble? {low, high} (recorded only - no gamepad output)}, attach_effect {effect, to: player|npc|entity id, offset?, duration, scale?, interval?} (follows the actor), play_sound {event | file, channel? (sfx|voice|music|ambience|master, case-insensitive), volume?, position?}. "
                        "Any action may carry delay (seconds). A failed action is reported in fire_trigger's "
                        "'failed' list and as a trigger_action_failed event. Field details: "
                        "docs/GameCreationGuide.md. 'once' defaults true. Triggers can also be authored in "
                        "game.json via a top-level 'triggers' array (or inside a scene's definition).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id":   {"type": "string", "description": "Trigger id (auto-assigned if omitted; same id replaces)"},
                    "when": {"type": "object", "description": "Condition: {event, id?, seconds?, entity?, region?}"},
                    "then": {"type": "array",  "description": "Actions: [{type, ...params}]"},
                    "once": {"type": "boolean", "description": "Fire once (default true)"}
                },
                "required": ["when", "then"]
            }
        ),
        Tool(
            name="list_triggers",
            description="List all declarative gameplay triggers (id, when, then, once, fired).",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="remove_trigger",
            description="Remove a gameplay trigger by id.",
            inputSchema={
                "type": "object",
                "properties": {"id": {"type": "string"}},
                "required": ["id"]
            }
        ),
        Tool(
            name="fire_trigger",
            description="Fire a gameplay trigger ON DEMAND to test win/lose wiring without playing to the "
                        "condition. Two modes: pass `id` to run THAT trigger's `then` actions immediately "
                        "(synchronous — effects like transition_scene / complete_objective / set_story_variable "
                        "are observable in the very next state query; the response lists what `executed` and what "
                        "`failed` with its error, and success is false if any action failed); "
                        "OR pass `event` (+ optional `data`) to replay the real when->then path (matching "
                        "triggers fire, actions drain next frame). show_victory / show_credits / show_game_over "
                        "put up their end screen in the editor too; confirm with get_screen_state (screen "
                        "'victory' / 'credits' / 'game_over'). An unknown action type fails naming the closest "
                        "real one ('did you mean ...').",
            inputSchema={
                "type": "object",
                "properties": {
                    "id":    {"type": "string", "description": "Fire this trigger's then-actions immediately"},
                    "event": {"type": "string", "description": "Or replay a when-event name (e.g. 'player_jumped')"},
                    "data":  {"type": "object", "description": "Event payload for the `event` mode"}
                }
            }
        ),
        Tool(
            name="get_screen_state",
            description="Query the current game screen state: 'playing' | 'paused' | 'menu' | 'cutscene' | "
                        "'loading' | 'menu_overlay' | 'victory' | 'credits' | 'game_over', plus the active scene id/type and any visible overlay "
                        "menus. Use after fire_trigger to confirm a win/lose terminal actually changed the "
                        "screen (e.g. transition_scene to a menu scene -> screen 'menu'). NOTE: in the editor "
                        "this is synthesized from scene-type + pause + menu visibility + the end screen a "
                        "show_victory / show_credits / show_game_over action put up (game_screen); a packaged "
                        "game exposes a richer state.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="damage_player",
            description="Deal damage to the player. If health reaches 0, triggers death sequence.",
            inputSchema={
                "type": "object",
                "properties": {
                    "amount": {"type": "number", "description": "Damage amount (default: 10)"}
                }
            }
        ),
        Tool(
            name="heal_player",
            description="Heal the player by a specified amount.",
            inputSchema={
                "type": "object",
                "properties": {
                    "amount": {"type": "number", "description": "Heal amount (default: 10)"}
                }
            }
        ),
        Tool(
            name="kill_player",
            description="Instantly kill the player, triggering death sequence and respawn timer.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="revive_player",
            description="Revive the player from death and respawn at spawn point.",
            inputSchema={
                "type": "object",
                "properties": {
                    "healthPercent": {"type": "number", "description": "Health percentage to revive with (0.0-1.0, default: 1.0)"}
                }
            }
        ),
        Tool(
            name="get_respawn_state",
            description="Get respawn system state: spawn point, respawn delay, death count, death timer.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="set_spawn_point",
            description="Set the player's respawn point.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number", "description": "Spawn X coordinate"},
                    "y": {"type": "number", "description": "Spawn Y coordinate"},
                    "z": {"type": "number", "description": "Spawn Z coordinate"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="force_respawn",
            description="Force an immediate respawn, reviving the player at full health at the spawn point.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="get_music_state",
            description="Get the current music playlist state: tracks, current track, playing status, volume, mode.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="control_music",
            description="Control the background music playlist.",
            inputSchema={
                "type": "object",
                "properties": {
                    "action": {
                        "type": "string",
                        "enum": ["play", "stop", "next", "add_track", "remove_track", "clear", "set_volume", "set_mode"],
                        "description": "Music control action"
                    },
                    "path": {"type": "string", "description": "Track file path (for add_track/remove_track)"},
                    "volume": {"type": "number", "description": "Volume 0.0-1.0 (for set_volume)"},
                    "mode": {"type": "string", "enum": ["sequential", "shuffle"], "description": "Playlist mode (for set_mode)"}
                },
                "required": ["action"]
            }
        ),
        Tool(
            name="save_player",
            description="Checkpoint save to the world database: player transform, camera, health, spawn point, inventory, containers, fixtures, story state (typed variables), objectives and the active scene id. With slot (a name of letters/digits/_/-), the checkpoint is ALSO written as a named save slot <project>/saves/<slot>.json with meta {name, scene, scene_name, playtime_s, saved_at, screenshot?} (event save_slot_written). World voxel edits are not part of a slot. See save_slots.",
            inputSchema={"type": "object", "properties": {
                "slot": {"type": "string", "description": "save-slot name (optional)"},
                "name": {"type": "string", "description": "display name for the slot (default: the slot name)"},
                "screenshot": {"type": "string", "description": "image path stored in the slot meta (optional)"}}}
        ),
        Tool(
            name="load_player",
            description="Load the checkpoint saved by save_player (same fields). The reply lists restored and not_restored fields with reasons; a save made in another scene than the active one is applied to the active scene and reported under not_restored.scene. With slot (a name, or a list index from save_slots), loads that save slot: a slot saved in another scene changes to that scene first and loads when it is ready (reply pending:true; event save_loaded {slot, scene})."
            ,inputSchema={"type": "object", "properties": {
                "slot": {"type": "string", "description": "save-slot name or list index (optional)"}}}
        ),
        Tool(
            name="save_slots",
            description=("Named save slots (<project>/saves/<slot>.json, written by save_player {slot}). action list "
                         "(default): every slot's meta {slot, name, scene, scene_name, playtime_s, saved_at, screenshot?}, "
                         "newest first - the order menu tokens {{save.<n>.name}} and button actions "
                         "{\"type\":\"load_slot\",\"index\":n} use. action delete + slot: remove one. "
                         "An in-game Save button: {\"type\":\"save_game\",\"slot\":\"selected\"} overwrites the "
                         "highlighted save (a new one when there are none), \"slot\":\"new\" writes the first unused "
                         "save_<n>; \"nameVar\":\"<story variable>\" takes the display name from it (a text input's "
                         "bound variable). The written slot becomes the selected row."),
            inputSchema={"type": "object", "properties": {
                "action": {"type": "string", "enum": ["list", "delete"]},
                "slot": {"type": "string", "description": "slot name or list index (delete)"}}}
        ),
        Tool(
            name="get_objectives",
            description="Get all objectives (quests/tasks) with their status.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="add_objective",
            description="Add a new objective/quest to the tracker. Shows in the HUD.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Unique objective ID"},
                    "title": {"type": "string", "description": "Short title displayed in HUD"},
                    "description": {"type": "string", "description": "Longer description"},
                    "category": {"type": "string", "description": "Category: main, side, exploration (default: main)"},
                    "priority": {"type": "integer", "description": "Priority (higher = more important, default: 0)"},
                    "hidden": {"type": "boolean", "description": "If true, not shown in HUD (default: false)"}
                },
                "required": ["id", "title"]
            }
        ),
        Tool(
            name="complete_objective",
            description="Mark an objective as completed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Objective ID to complete"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="fail_objective",
            description="Mark an objective as failed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Objective ID to fail"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="remove_objective",
            description="Remove an objective from the tracker entirely.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Objective ID to remove"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # PROJECT LIFECYCLE
        # ================================================================

        Tool(
            name="build_project",
            description=(
                "Build the Phyxel engine project using CMake (cmake -B build -S . then "
                "cmake --build build --config <config>). The build runs OFF the server's event "
                "loop, so the MCP connection stays responsive during long builds. "
                "Default (background=false) waits for the build and returns the result. "
                "For long/interactive builds, pass background=true to return immediately and "
                "poll build_status (avoids tying up a single tool call for many minutes)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Build configuration (default: Debug)"},
                    "reconfigure": {"type": "boolean", "description": "Run cmake configure before build (default: false)"},
                    "background": {"type": "boolean", "description": "Start the build and return immediately; poll build_status for progress/result (default: false)"},
                    "timeout": {"type": "integer", "description": "Max seconds for a foreground build before the process tree is killed (default: 1800)"},
                    "targets": {"type": "array", "items": {"type": "string"}, "description": "Build only these CMake targets (e.g. [\"phyxel_tests\"] or [\"phyxel\"]); default: everything"}
                }
            }
        ),
        Tool(
            name="build_status",
            description=(
                "Report the status of the most recent background build started by "
                "build_project(background=true): whether it is still running, its exit code, "
                "success, and the tail of the build log. Call this before launch_engine when "
                "you started a background build."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="launch_engine",
            description=(
                "Launch the Phyxel engine executable as a background process. "
                "The engine must be built first. Once running, all other tools become available. "
                "Returns the process ID."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Which build config to launch (default: Debug)"},
                    "args": {"type": "array", "items": {"type": "string"}, "description": "Additional command-line arguments"},
                    "skip_videos": {"type": "boolean", "description": "Development relaunch: end every skippable movie on its first frame (adds --skip-videos; on_complete actions still run). Default false."},
                    "mute": {"type": "boolean", "description": "Silence all engine audio output for this run (adds --mute). Default false."}
                }
            }
        ),
        Tool(
            name="engine_running",
            description=(
                "Check if the engine process is currently running and responsive. Also reports "
                "`window` (title, handle, visible, minimized, foreground) for the engine on this "
                "MCP's port, or null when it has no window."),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="show_engine_window",
            description=(
                "Restore the engine's window if it is minimized and ask Windows to bring it to "
                "the front, so the user can see and play it. Sends no input. Windows may keep "
                "another window in front (focus-stealing rules); the result says so."),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="stop_engine",
            description=(
                "Stop the running engine process. Sends SIGTERM and waits up to 5 seconds "
                "for graceful shutdown; force-kills if it does not exit. "
                "Use before rebuild-and-relaunch cycles or to clean up after a test run."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "grace_seconds": {"type": "number", "description": "Seconds to wait for graceful exit before force-kill (default: 5)"}
                }
            }
        ),
        Tool(
            name="restart_engine",
            description=(
                "Stop the running engine then launch it again. "
                "Replays the same command-line args as the previous launch unless overridden. "
                "Useful after a build to pick up new binaries without manually stopping and starting. "
                "Always clears phyxel.log before relaunching so the new session starts with a clean log."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Build config to launch (default: same as previous launch, or Debug)"},
                    "args": {"type": "array", "items": {"type": "string"}, "description": "Command-line args (default: same as previous launch)"},
                    "skip_videos": {"type": "boolean", "description": "Development relaunch: end every skippable movie on its first frame (adds --skip-videos; on_complete actions still run). Default: same as previous launch."}
                }
            }
        ),
        Tool(
            name="clear_engine_logs",
            description=(
                "Truncate phyxel.log to empty. Call this before a test run or after stop_engine "
                "to prevent the log file from growing too large for get_engine_logs to process. "
                "restart_engine does this automatically; use clear_engine_logs when you want to "
                "reset logs without restarting."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="launch_asset_editor",
            description=(
                "Launch the engine in asset-editor mode to inspect a .voxel template on a clean "
                "Stone floor. The asset editor runs on a separate port (default 8091) so it "
                "can coexist with a running game engine on port 8090. "
                "Use inspect_template or critique_template afterwards to take screenshots and "
                "evaluate the model visually."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "template_path": {
                        "type": "string",
                        "description": "Relative or absolute path to the .voxel file to inspect"
                    },
                    "port": {
                        "type": "integer",
                        "description": "HTTP API port for the asset editor instance (default: 8091)"
                    },
                    "config": {
                        "type": "string",
                        "enum": ["Debug", "Release"],
                        "description": "Build configuration (default: Debug)"
                    },
                    "interaction_editor": {
                        "type": "boolean",
                        "description": "Launch in --interaction-editor mode instead of --asset-editor. Spawns a standing character next to the asset for sit/stand animation preview and calibration."
                    }
                },
                "required": ["template_path"]
            }
        ),
        Tool(
            name="close_asset_editor",
            description="Stop the asset editor process launched by launch_asset_editor.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="reload_asset_editor",
            description=(
                "Hot-reload the current .voxel template in the running asset editor without "
                "stopping/restarting the process. Useful after writing a new version of the "
                "template file to disk. Optionally supply a new path to switch templates."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {
                        "type": "string",
                        "description": "Optional new .voxel file path. Omit to reload the current template."
                    },
                    "port": {
                        "type": "integer",
                        "description": "Asset editor port (default 8091).",
                        "default": 8091
                    }
                }
            }
        ),
        Tool(
            name="inspect_template",
            description=(
                "Take multi-angle screenshots of a .voxel template in the asset editor and return "
                "them inline. Launches the asset editor automatically if needed. "
                "Returns screenshots from front, right, back-left, and top-down viewpoints, "
                "plus primitive counts from the template file header."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "template_name": {
                        "type": "string",
                        "description": "Template name (without extension) in resources/templates/"
                    },
                    "template_path": {
                        "type": "string",
                        "description": "Explicit path to .voxel file (overrides template_name)"
                    },
                    "angles": {
                        "type": "integer",
                        "description": "Number of viewpoints: 2 (front+right), 3 (+back-left), 4 (+top). Default: 4"
                    },
                    "port": {
                        "type": "integer",
                        "description": "Asset editor API port (default: 8091)"
                    },
                    "config": {
                        "type": "string",
                        "enum": ["Debug", "Release"],
                        "description": "Build config for auto-launch (default: Release when built, else Debug)"
                    },
                    "show_reference_character": {
                        "type": "boolean",
                        "description": "Show a humanoid reference character beside the asset for scale comparison (default: true)"
                    }
                }
            }
        ),
        Tool(
            name="critique_template",
            description=(
                "Visually inspect a .voxel template and return an AI critique. "
                "Takes multi-angle screenshots, then asks a vision-capable model to evaluate "
                "how well it matches the original prompt. Returns critique JSON plus all screenshots. "
                "Use refine_template to act on the critique automatically."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "template_name": {
                        "type": "string",
                        "description": "Template name (without extension) in resources/templates/"
                    },
                    "original_prompt": {
                        "type": "string",
                        "description": "The original generation prompt — used to evaluate match quality"
                    },
                    "critique_model": {
                        "type": "string",
                        "description": "Vision-capable model for critique (default: anthropic/claude-opus-4-5)"
                    },
                    "port": {
                        "type": "integer",
                        "description": "Asset editor API port (default: 8091)"
                    },
                    "config": {
                        "type": "string",
                        "enum": ["Debug", "Release"],
                        "description": "Build config for auto-launch (default: Release when built, else Debug)"
                    },
                    "show_reference_character": {
                        "type": "boolean",
                        "description": "Show a humanoid reference character beside the asset for scale comparison (default: true)"
                    }
                },
                "required": ["template_name", "original_prompt"]
            }
        ),
        Tool(
            name="refine_template",
            description=(
                "Iterative refinement loop: critique → regenerate → repeat until quality threshold "
                "is met or max rounds exhausted. Each round saves <name>_round_N.voxel; the best "
                "round is promoted to <name>.voxel. Uses native Phyxel C/S/M generation."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "template_name": {"type": "string", "description": "Template name (without .voxel extension)"},
                    "original_prompt": {"type": "string", "description": "Original generation prompt"},
                    "image": {"type": "string", "description": "Optional reference image (file path or URL) threaded through all rounds"},
                    "max_rounds": {"type": "integer", "description": "Maximum refinement rounds (default: 3)"},
                    "quality_threshold": {"type": "number", "description": "Stop when critique score >= this value 0-10 (default: 7)"},
                    "critique_model": {"type": "string", "description": "Vision model for critique (default: anthropic/claude-sonnet-4-6)"},
                    "generation_model": {"type": "string", "description": "Model for generation (default: anthropic/claude-sonnet-4-20250514)"},
                    "port": {"type": "integer", "description": "Asset editor API port (default: 8091)"},
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Build config for asset editor (default: Release when built, else Debug)"},
                    "show_reference_character": {
                        "type": "boolean",
                        "description": "Show a humanoid reference character beside the asset for scale comparison during each round (default: true)"
                    }
                },
                "required": ["template_name", "original_prompt"]
            }
        ),
        Tool(
            name="generate_asset",
            description=(
                "Full asset generation pipeline for game development: enhance prompt → generate → "
                "critique → refine loop → final verification. Produces a game-ready .voxel template "
                "with metadata (facing direction, bounding box, interaction points). "
                "Accepts an optional reference image for higher accuracy. "
                "Saves round snapshots and automatically promotes the best result. "
                "Use this as the single command to go from a description to a verified asset. "
                "It takes minutes, longer than a tool call may wait: by default (background=true) it returns "
                "a job_id at once -- poll generate_asset_status with it for progress and the result."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Output template name (no extension)"},
                    "prompt": {"type": "string", "description": "Description of the object to generate"},
                    "image": {"type": "string", "description": "Optional reference image (file path or HTTP/HTTPS URL) — dramatically improves quality for complex assets"},
                    "max_rounds": {"type": "integer", "description": "Max refinement rounds after initial generation (default: 3)"},
                    "quality_threshold": {"type": "number", "description": "Accept result when critique score >= this (0-10, default: 7)"},
                    "generation_model": {"type": "string", "description": "LLM for generation (default: anthropic/claude-sonnet-4-20250514)"},
                    "critique_model": {"type": "string", "description": "Vision LLM for critique (default: anthropic/claude-sonnet-4-6)"},
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Engine build config (default: Release when built, else Debug)"},
                    "port": {"type": "integer", "description": "Asset editor port (default: 8091)"},
                    "background": {"type": "boolean", "description": "Run as a background job and return a job_id at once (default: true). false waits in the call, which the client may time out."}
                },
                "required": ["name", "prompt"]
            }
        ),
        Tool(
            name="meshy_import",
            description=(
                "Voxelize a mesh file already on disk (GLB/GLTF/OBJ/STL/PLY; convert FBX to GLB first) into a "
                "PROJECT-LOCAL .voxel template: scaled to an exact size, colours/textures clustered to engine "
                "materials, solid or shell. Default tier g8 writes <project>/resources/templates_g8/imported/<stem>.voxel "
                "(placeable from game.json structures by stem); provenance, preview and the source copy go to "
                "<project>/resources/meshy/<stem>/. glTF alpha: MASK/BLEND texels below the cutoff make no cells; emissive "
                "surfaces map to glow materials. kind item returns grip {point_m, held}. No network, no credits. Look at the "
                "result with inspect_template."
            ),
            inputSchema={"type": "object", "properties": {
                    "path": {"type": "string", "description": "Mesh file path"},
                    "name": {"type": "string", "description": "Template stem (default: the file name)"},
                    "size": {"type": "number", "description": "REQUIRED. Metres along size_axis (1 engine cube = 1 m); the scale is never guessed"},
                    "size_axis": {"type": "string", "enum": ["y", "x", "z", "longest"], "description": "Axis 'size' measures (default y = height)"},
                    "kind": {"type": "string", "enum": ["prop", "building", "item"], "description": "prop (default, solid fill), building (shell fill, construction materials, stray pieces dropped), item (fine 1/81 m grid, spawn_item)"},
                    "tier": {"type": "string", "enum": ["g8", "micro", "subcube", "fine"], "description": "Voxel grid: g8 = the 1/8 m world grid game.json places (default; item -> fine)"},
                    "fill": {"type": "string", "enum": ["solid", "shell"], "description": "Interior: solid flood fill or surface shell (default by kind)"},
                    "up": {"type": "string", "enum": ["y", "z", "x", "-y", "-z", "-x"], "description": "The mesh's up axis (default y; many exports are z-up)"},
                    "clusters": {"type": "integer", "description": "Colour clusters -> materials (default 6)"},
                    "map": {"description": "Override cluster materials: '0=Stone,2=Wood' or {'0': 'Stone'}"},
                    "only_materials": {"type": "array", "items": {"type": "string"}, "description": "Restrict nearest-colour matching to these materials"},
                    "default_material": {"type": "string", "description": "Material for untextured / uncoloured surfaces"},
                    "preview": {"type": "boolean", "description": "Write preview PNG + ASCII views into the work dir (default true)"},
                    "size_basis": {"type": "string", "description": "Where the size came from (recorded in provenance)"},
                    "grip": {"description": "kind item: where the hand holds it - \"auto\" (default: the handle end, away from glowing cells, else the min end of the longest axis) or [x, y, z] metres in the template frame. The result's grip.held is the items.json \"held\" block; the template records # grip_point_m"},
                    "project": {"type": "string", "description": "Project dir (default: PHYXEL_PROJECT or the engine's loaded project)"}
                }, "required": ["path", "size"]}
        ),
        Tool(
            name="import_character",
            description=(
                "Convert a RIGGED, ANIMATED model (glTF/GLB; FBX via FBX2glTF or assimp on PATH) into a PROJECT-LOCAL "
                "voxel character rig: <project>/resources/animated_characters/<name>.anim. Keeps the skeleton "
                "hierarchy (bone names), skinning (each voxel follows the joint that skins it most), every named clip "
                "(rename with 'clips'; merge more files with 'animations'), root motion (stripped and recorded as the "
                "clip's speed) and material colours/textures. Use the result as an NPC's or the player's "
                "\"animFile\": \"resources/animated_characters/<name>.anim\" (the project's file is found first). "
                "Nothing is written unless the conversion, a height check and the .anim lint pass. No engine needed."
            ),
            inputSchema={"type": "object", "properties": {
                    "path": {"type": "string", "description": "Rigged model file (.glb / .gltf / .fbx)"},
                    "name": {"type": "string", "description": "Rig name = file stem (default: the file name)"},
                    "target_height": {"type": "number", "description": "Standing height in metres (one of target_height / target_length / scale is REQUIRED): the scale is never guessed"},
                    "target_length": {"type": "number", "description": "Largest dimension in metres, for creatures longer than they are tall (a dragon, a horse): sizes the length; the height follows from the model. The reply's bind_size_m gives x / y_height / z"},
                    "scale": {"type": "number", "description": "Explicit scale factor instead of target_height"},
                    "voxel_size": {"type": "number", "description": "Voxel edge in metres (default 0.05)"},
                    "clips": {"type": "object", "description": "Rename clips: {\"Armature|Walk\": \"walk\"}. The engine's state machine looks for idle / walk / run / jump / death ..."},
                    "animations": {"type": "array", "items": {"type": "string"}, "description": "More model files whose clips merge into this rig (same skeleton, or mapped with bone_map). Re-run with overwrite: true to add clips to an imported rig. The engine does not read Havok .hkx: convert clips to glTF/FBX first"},
                    "bone_map": {"type": "object", "description": "{\"source bone\": \"rig bone\"} for clip files whose bones are named differently. The result's clip_report lists, per clip, the source bones that mapped nowhere (dropped) and the rig bones the clip never moves"},
                    "rotate_x": {"type": "number", "description": "Degrees; -90 for a z-up export"},
                    "rotate_y": {"type": "number"}, "rotate_z": {"type": "number"},
                    "overwrite": {"type": "boolean", "description": "Replace an existing rig of that name (restart the engine after: the parse cache keeps the old one)"},
                    "dry_run": {"type": "boolean", "description": "Convert and report (bones, clips, root motion, height) without writing"},
                    "project": {"type": "string", "description": "Project dir (default: PHYXEL_PROJECT or the engine's loaded project)"}
                }, "required": ["path"]}
        ),
        Tool(
            name="convert_video",
            description=(
                "Convert any video file ffmpeg reads (mp4, mov, webm, avi...) into the engine's movie format for the "
                "play_video trigger action: MPEG-1 video + MP2 stereo audio, written to the PROJECT's "
                "resources/videos/<name>.mpg. Width is capped (never upscaled, default 1280), the frame rate snaps to "
                "the nearest MPEG-1 rate. Returns the file, size, duration and a ready play_video action "
                "({type:'play_video', file:'<name>.mpg'}). Needs ffmpeg (PATH, PHYXEL_FFMPEG, or winget Gyan.FFmpeg). "
                "No engine needed."
            ),
            inputSchema={"type": "object", "properties": {
                "path": {"type": "string", "description": "Source video file (absolute path)"},
                "name": {"type": "string", "description": "Output name (letters, digits, _ -): resources/videos/<name>.mpg"},
                "project": {"type": "string", "description": "Project folder (default: the loaded project)"},
                "max_width": {"type": "integer", "description": "Cap the width (64..4096, default 1280)"},
                "fps": {"type": "number", "description": "Target fps (snapped to 23.976/24/25/29.97/30/50/59.94/60; default: the source's)"},
                "quality": {"type": "integer", "description": "1 (best, largest) .. 31; default 3"},
                "audio": {"type": "boolean", "description": "Keep the soundtrack (default true)"},
                "overwrite": {"type": "boolean", "description": "Replace an existing <name>.mpg (default false)"},
            }, "required": ["path", "name"]},
        ),
        Tool(
            name="meshy_generate",
            description=(
                "Generate a model with Meshy.ai (text-to-3D from 'prompt', or image-to-3D from 'image') and import "
                "it like meshy_import. SPENDS MESHY CREDITS: the balance is checked first and the call is refused "
                "if it would drop below the budget floor; every paid call is one line in "
                "<project>/.phyxel/meshy_ledger.jsonl (task ids, credits before/after). A name generated before is "
                "re-imported from its saved model instead of paying again (regenerate:true to pay anyway). Runs "
                "as a background job: returns a job_id at once, poll meshy_job_status. The API key comes from "
                "MESHY_API_KEY, the repo .env or tools/meshy.local.json and is never echoed. A started job "
                "cannot be cancelled (Meshy charges at submission)."
            ),
            inputSchema={"type": "object", "properties": {
                    "prompt": {"type": "string", "description": "Text-to-3D description (give prompt OR image)"},
                    "image": {"type": "string", "description": "Image-to-3D reference: file path or http(s) URL"},
                    "name": {"type": "string", "description": "REQUIRED. Template stem"},
                    "size": {"type": "number", "description": "REQUIRED. Metres along size_axis (1 engine cube = 1 m); the scale is never guessed"},
                    "size_axis": {"type": "string", "enum": ["y", "x", "z", "longest"], "description": "Axis 'size' measures (default y = height)"},
                    "kind": {"type": "string", "enum": ["prop", "building", "item"], "description": "prop (default, solid fill), building (shell fill, construction materials, stray pieces dropped), item (fine 1/81 m grid, spawn_item)"},
                    "tier": {"type": "string", "enum": ["g8", "micro", "subcube", "fine"], "description": "Voxel grid: g8 = the 1/8 m world grid game.json places (default; item -> fine)"},
                    "fill": {"type": "string", "enum": ["solid", "shell"], "description": "Interior: solid flood fill or surface shell (default by kind)"},
                    "up": {"type": "string", "enum": ["y", "z", "x", "-y", "-z", "-x"], "description": "The mesh's up axis (default y; many exports are z-up)"},
                    "clusters": {"type": "integer", "description": "Colour clusters -> materials (default 6)"},
                    "map": {"description": "Override cluster materials: '0=Stone,2=Wood' or {'0': 'Stone'}"},
                    "only_materials": {"type": "array", "items": {"type": "string"}, "description": "Restrict nearest-colour matching to these materials"},
                    "default_material": {"type": "string", "description": "Material for untextured / uncoloured surfaces"},
                    "preview": {"type": "boolean", "description": "Write preview PNG + ASCII views into the work dir (default true)"},
                    "size_basis": {"type": "string", "description": "Where the size came from (recorded in provenance)"},
                    "project": {"type": "string", "description": "Project dir (default: PHYXEL_PROJECT or the engine's loaded project)"},
                    "art_style": {"type": "string", "description": "Meshy art style (text-to-3D), e.g. realistic"},
                    "ai_model": {"type": "string", "description": "Meshy model id (default the importer's)"},
                    "texture": {"type": "boolean", "description": "Text-to-3D: run the texturing refine pass (default true)"},
                    "target_polycount": {"type": "integer", "description": "Meshy remesh target"},
                    "budget_floor": {"type": "integer", "description": "Refuse if the balance would drop below this (default ~10 % of the allotment)"},
                    "regenerate": {"type": "boolean", "description": "Pay for a new model even if this name was generated before"}
                }, "required": ["name", "size"]}
        ),
        Tool(
            name="meshy_job_status",
            description="Progress and result of a meshy_generate job (running / done / failed, progress lines, the import report). Without job_id, lists jobs.",
            inputSchema={"type": "object", "properties": {"job_id": {"type": "string"}}}
        ),
        Tool(
            name="meshy_balance",
            description="Meshy credits left and the budget floor paid calls keep (warns below it). Free.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="generate_asset_status",
            description=(
                "Progress and result of a background generate_asset job: state (running / done / failed), "
                "elapsed seconds, every progress line so far, and on completion the full report. "
                "Without job_id, lists the jobs this MCP server has run."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "job_id": {"type": "string", "description": "The job_id generate_asset returned"}
                }
            }
        ),
        Tool(
            name="package_game",
            description=(
                "Package a game into a standalone distributable directory. "
                "Creates a self-contained folder with game executable, shaders, "
                "resources, and game definition — no source code, build system, or dev tools. "
                "Use projectDir to package from a scaffolded game project (own C++ exe). "
                "An editor project (game.json, no CMakeLists.txt) - the loaded one by default - is PRODUCED: copied "
                "into a staging build project (engine build/games/<name>; the project itself is only read), its game "
                "exe built, packaged to `output` (default <project>/dist/<name>) and smoke-launched. That takes "
                "many minutes, longer than a tool call may wait: by default (background=true) it returns a job_id at "
                "once -- poll package_game_status {job_id} for progress and the per-stage result (also written to "
                "build/games/<name>/package_job.json, so it survives an MCP restart). `name` must be a C++ identifier. "
                "Use prebakeWorld to save the engine's current world to SQLite for instant startup."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Game name (used for exe and folder)"},
                    "definition": {"type": "object", "description": "Game definition JSON (optional — if omitted, exports current engine state)"},
                    "output": {"type": "string", "description": "Output directory path (default: Documents/PhyxelProjects/<name>)"},
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Build config binary to package (default: Debug)"},
                    "projectDir": {"type": "string", "description": "Path to a scaffolded game project directory (uses its own compiled exe)"},
                    "prebakeWorld": {"type": "boolean", "description": "Save the running engine's world to SQLite first (default: false)"},
                    "allResources": {"type": "boolean", "description": "Include all resources, not just those referenced (default: false)"},
                    "includeMcp": {"type": "boolean", "description": "Include MCP server for AI iteration (default: false)"},
                    "title": {"type": "string", "description": "Window title (default: game name)"},
                    "skipSmoke": {"type": "boolean", "description": "Producing an editor project: skip the launch check of the packaged game (default: false)"},
                    "background": {"type": "boolean", "description": "Producing an editor project: run as a background job and return a job_id at once (default: true). false waits in the call, which the client may time out."}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="package_game_status",
            description=(
                "Progress and result of a background package_game job: state (running / done / failed), elapsed "
                "seconds, the last lines of build output and, once finished, the full result with each stage "
                "(scaffold / configure / build / package / smoke). Without job_id lists this server's jobs. A job "
                "from before an MCP restart is read back from build/games/<name>/package_job.json: pass name."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "job_id": {"type": "string", "description": "The job_id package_game returned"},
                    "name": {"type": "string", "description": "Game name: reads the saved record when the job is not in this server"}
                }
            }
        ),

        # ================================================================
        # IN-ENGINE PROJECT BUILD / RUN
        # ================================================================

        Tool(
            name="project_info",
            description=(
                "Get info about the game project currently loaded in the engine "
                "(via --project flag). Returns project dir, whether game.json/CMakeLists.txt/exe exist."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="build_game",
            description=(
                "Build the game project from within the running engine. "
                "Requires the engine to be running with --project <dir>. "
                "Runs cmake configure (if needed) and cmake build on the project directory. "
                "Returns build output including any errors."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "config": {"type": "string", "enum": ["Debug", "Release"], "description": "Build configuration (default: Debug)"},
                    "reconfigure": {"type": "boolean", "description": "Force cmake reconfigure (default: false)"}
                }
            }
        ),
        Tool(
            name="run_game",
            description=(
                "Launch the built game executable from within the running engine. "
                "Requires the engine to be running with --project <dir> and the game to be built."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),

        # ================================================================
        # PROJECT MANAGEMENT (launcher / discovery)
        # ================================================================

        Tool(
            name="list_projects",
            description=(
                "List all game projects discovered in the PhyxelProjects directory "
                "(typically ~/Documents/PhyxelProjects). Returns project names, paths, "
                "last-opened timestamps, and metadata (has game.json, CMakeLists.txt, world DB)."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="create_project",
            description=(
                "Create a new empty game project in the PhyxelProjects directory and link it "
                "for Claude sessions: engine.json + resource folders, plus a per-project API "
                "port, .phyxel/config.json, .mcp.json, CLAUDE.md and the production tracker "
                "(same as `phyxel link`). The result's `linked.port` is the port a session "
                "opened in the project folder will use. Open it with open_project."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Project name (used as directory name and window title)"},
                    "genres": {"type": "array", "items": {"type": "string"},
                               "description": "Optional genre templates for the production tracker (core-only if omitted)"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="open_project",
            description=(
                "Open/switch to a game project in the running engine. "
                "Loads the project's world database and game definition. "
                "The engine must be running."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "path": {"type": "string", "description": "Absolute path to the project directory"}
                },
                "required": ["path"]
            }
        ),

        # ================================================================
        # ASYNC JOB SYSTEM
        # ================================================================

        Tool(
            name="submit_job",
            description=(
                "Submit a long-running operation as a background job. The engine continues "
                "running while the job executes. Returns a job_id to poll for status. "
                "Supported job types: fill_region, clear_region, generate_world, save_world, project_build."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {
                        "type": "string",
                        "enum": ["fill_region", "clear_region", "generate_world", "save_world", "project_build"],
                        "description": "The job type to submit"
                    },
                    "params": {
                        "type": "object",
                        "description": (
                            "Job-specific parameters. "
                            "fill_region: {x1,y1,z1,x2,y2,z2, material?, hollow?}. "
                            "clear_region: {x1,y1,z1,x2,y2,z2}. "
                            "generate_world: {type, from_x,from_y,from_z, to_x,to_y,to_z, seed?}. "
                            "save_world: {dirty_only?}. "
                            "project_build: {config?}."
                        )
                    }
                },
                "required": ["type", "params"]
            }
        ),
        Tool(
            name="get_job_status",
            description=(
                "Get the status of a background job by ID. Returns state (Pending/Running/"
                "Completing/Complete/Failed/Cancelled), progress (0.0-1.0), message, and "
                "result (when complete)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "job_id": {"type": "integer", "description": "The job ID returned by submit_job"}
                },
                "required": ["job_id"]
            }
        ),
        Tool(
            name="list_jobs",
            description="List all active and recent background jobs with their status.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="cancel_job",
            description="Cancel a running or pending background job.",
            inputSchema={
                "type": "object",
                "properties": {
                    "job_id": {"type": "integer", "description": "The job ID to cancel"}
                },
                "required": ["job_id"]
            }
        ),

        # ================================================================
        # LIGHTING CONTROL
        # ================================================================

        Tool(
            name="inventory_screen",
            description=(
                "Open, close or toggle the player inventory screen (the UISystem module gated by visibleWhen "
                "\"inventory.open\"; Tab / the ToggleInventory action does the same in play). Returns open, and "
                "whether a world container is open (the inventory screen hides while one is). Use ui_widgets after "
                "opening to check the authored inventory widgets and their Close action."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "open": {"type": "boolean", "description": "true = open, false = close"},
                    "toggle": {"type": "boolean", "description": "true = flip the current state"},
                },
            },
        ),
        Tool(
            name="ragdoll",
            description=(
                "Physics ragdolls for the player or an NPC (one jointed rigid body per bone group, built from the "
                "current animated pose, colliding with the voxel world). action: ragdoll (knock down now; optional "
                "impulse {x,y,z} in N*s at point {x,y,z}), ragdoll_recover (stand a living, knocked-down character "
                "back up where its body lies), set_ragdoll (enabled: true makes death go to physics instead of the "
                "death clip; optional density, jointLimitScale, linearDamping, angularDamping), status (default). "
                "Replies with ragdoll {active, enabled_on_death, settled, recoverable, bodies, joints, root, "
                "max_speed}; get_entity carries the same. Events ragdolled / ragdoll_recovered. Trigger actions of the "
                "same names take {npc: <name> | \"player\", ...}; game.json NPCs and the player take \"ragdoll\": "
                "true or {enabled, ...}."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "entity": {"type": "string", "description": "player (default) or an NPC name"},
                    "action": {"type": "string", "enum": ["status", "ragdoll", "ragdoll_recover", "set_ragdoll"]},
                    "impulse": {"type": "object", "description": "{x,y,z} N*s, with action ragdoll"},
                    "point": {"type": "object", "description": "{x,y,z} where the impulse lands"},
                    "enabled": {"type": "boolean", "description": "with set_ragdoll: death goes to physics"},
                    "density": {"type": "number"},
                    "jointLimitScale": {"type": "number"},
                    "linearDamping": {"type": "number"},
                    "angularDamping": {"type": "number"},
                },
            },
        ),
        Tool(
            name="equipment_screen",
            description=(
                "The equipment screen (UISystem module hud_equipment, gated by \"equipment.open\"; a project "
                "replaces that module in its own HUD to lay it out its own way). Open it with character "
                "(\"player\" or an NPC/party member id), optional title, portrait (image path) or portraits "
                "{character: image}, slots [head, chest, legs, feet, main_hand, off_hand]. On the open screen: "
                "pick (slot to choose for), equip (inventory index of a listed candidate), unequip (slot); "
                "open:false closes. The player's main hand is the selected hotbar slot and the off hand is the "
                "off-hand item; head/chest/legs/feet move the item out of the inventory and back, and are saved "
                "by save_player. Replies with slots {slot: item}, the active slot and its candidates. Events: "
                "equipment_shown, item_equipped {slot,item,previous}, item_unequipped, equipment_closed, "
                "equipment_action_failed {reason}. Trigger action: show_equipment with the same fields."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "open": {"type": "boolean", "description": "false closes the screen"},
                    "character": {"type": "string", "description": "player (default) or an NPC id"},
                    "id": {"type": "string", "description": "reported in the events"},
                    "title": {"type": "string"},
                    "portrait": {"type": "string", "description": "image path (project resources first)"},
                    "portraits": {"type": "object", "description": "{character id: image path}"},
                    "slots": {"type": "array", "items": {"type": "string"}},
                    "pick": {"type": "string", "description": "slot to list candidates for"},
                    "equip": {"type": "integer", "description": "inventory index of a candidate"},
                    "unequip": {"type": "string", "description": "slot to empty"},
                },
            },
        ),
        Tool(
            name="get_inventory",
            description=(
                "Get the player's inventory state: all slots, hotbar contents, selected slot, "
                "and creative mode status. Hotbar is slots 0-8."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="give_item",
            description="Give items to the player's inventory. Stacks automatically.",
            inputSchema={
                "type": "object",
                "properties": {
                    "material": {"type": "string", "description": "Material name (e.g. 'Stone', 'Wood', 'Metal')"},
                    "count": {"type": "integer", "description": "Number of items to give (default 1)", "default": 1}
                },
                "required": ["material"]
            }
        ),
        Tool(
            name="spawn_item",
            description=(
                "Spawn a holdable item (from resources/items.json, e.g. 'iron_sword', 'torch') as a "
                "world prop: a DYNAMIC rigid body (falls/tumbles/slides, settles, then freezes in "
                "place) rendered as a kinematic voxel model with a 'Take' [E] pickup interaction "
                "that follows it. Item props are never baked into terrain. Position defaults to just "
                "in front of the player. Optional velocity tosses the item on spawn. Picking it up "
                "adds the item to the inventory; selecting it on the hotbar shows it in the "
                "player's hand (grip tuned via the item's 'held' block)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "item": {"type": "string", "description": "Item id from items.json (e.g. 'iron_sword')"},
                    "x": {"type": "number", "description": "World X (optional; defaults in front of player)"},
                    "y": {"type": "number", "description": "World Y (snapped down to ground)"},
                    "z": {"type": "number", "description": "World Z"},
                    "yaw": {"type": "number", "description": "Y rotation in degrees", "default": 0},
                    "velocity": {"type": "array", "items": {"type": "number"},
                                 "minItems": 3, "maxItems": 3,
                                 "description": "Initial [vx,vy,vz] in units/s (toss)"}
                },
                "required": ["item"]
            }
        ),
        Tool(
            name="drop_item",
            description="Drop one of the currently selected hotbar item as a world prop in front of the player.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="take_item",
            description="Remove items from the player's inventory.",
            inputSchema={
                "type": "object",
                "properties": {
                    "material": {"type": "string", "description": "Material name to remove"},
                    "count": {"type": "integer", "description": "Number to remove (default 1)", "default": 1}
                },
                "required": ["material"]
            }
        ),
        Tool(
            name="use_item",
            description=("Use an item from the player's inventory exactly as the UseItem key (default U) does: drink a "
                         "potion etc. The item's items.json \"use\" block says what it does: {\"heal\": 20, "
                         "\"consume\": 1, \"cooldown\": 1.0, \"event\": \"...\"}. Omit item to use the selected "
                         "slot. Returns healed/consumed/remaining/health, or the refusal reason (no use block, full "
                         "health, cooldown, none left, dead). Fires item_used / item_use_refused events."),
            inputSchema={"type": "object", "properties": {
                "item": {"type": "string", "description": "Item id; omit = the selected inventory slot"}}}
        ),
        Tool(
            name="select_hotbar_slot",
            description="Set the currently selected hotbar slot (0-8). This determines which material is used when placing voxels.",
            inputSchema={
                "type": "object",
                "properties": {
                    "slot": {"type": "integer", "description": "Hotbar slot index (0-8)"}
                },
                "required": ["slot"]
            }
        ),
        Tool(
            name="socket_weapon",
            description=("Put a weapon upgrade into a socket of the weapon in an inventory slot, or take it out "
                         "(upgrade \"\"). docs/WeaponProperties.md W5: a weapon's \"weapon\" block lists sockets "
                         "([{\"type\":\"lens\"}]); an upgrade item has \"upgrade\": {\"socket\": \"lens\", ...the weapon "
                         "vocabulary: damage parts, attackBonus, damageBonus, bonuses, critical, onHit, regeneration, properties}. "
                         "Socketing takes the upgrade from the inventory and returns any it replaces; a socket of the wrong "
                         "type, a non-upgrade item or one the inventory lacks is refused with the reason. The reply carries "
                         "the weapon's resolved profile (\"weapon\", with \"socketed\"). NPCs get upgrades from "
                         "combat.weaponUpgrades in game.json."),
            inputSchema={
                "type": "object",
                "properties": {
                    "slot": {"type": "integer", "description": "Inventory slot holding the weapon"},
                    "socket": {"type": "integer", "description": "Socket index in the weapon block's sockets"},
                    "upgrade": {"type": "string", "description": "Upgrade item id, or \"\" to unsocket"}
                },
                "required": ["slot", "socket", "upgrade"]
            }
        ),
        Tool(
            name="set_inventory_slot",
            description="Set a specific inventory slot to a material and count. Omit 'material' to clear the slot.",
            inputSchema={
                "type": "object",
                "properties": {
                    "slot": {"type": "integer", "description": "Slot index (0-35)"},
                    "material": {"type": "string", "description": "Material name (omit to clear slot)"},
                    "count": {"type": "integer", "description": "Stack count (default 1)", "default": 1}
                },
                "required": ["slot"]
            }
        ),
        Tool(
            name="clear_inventory",
            description="Clear all items from the player's inventory.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="set_creative_mode",
            description="Toggle creative mode. In creative mode, items are never consumed when placing voxels.",
            inputSchema={
                "type": "object",
                "properties": {
                    "enabled": {"type": "boolean", "description": "True for creative mode, false for survival"}
                },
                "required": ["enabled"]
            }
        ),

        # ================================================================
        # HEALTH / DAMAGE
        # ================================================================

        Tool(
            name="damage_entity",
            description="Deal damage to an entity. Returns actual damage dealt and updated health state.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "amount": {"type": "number", "description": "Damage amount"},
                    "source": {"type": "string", "description": "Source entity ID (optional)", "default": ""}
                },
                "required": ["id", "amount"]
            }
        ),
        Tool(
            name="heal_entity",
            description="Heal an entity. Returns actual amount healed and updated health state.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "amount": {"type": "number", "description": "Heal amount"}
                },
                "required": ["id", "amount"]
            }
        ),
        Tool(
            name="set_entity_health",
            description="Set entity health properties directly (health, maxHealth, invulnerable).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "health": {"type": "number", "description": "Set current health"},
                    "maxHealth": {"type": "number", "description": "Set max health"},
                    "invulnerable": {"type": "boolean", "description": "Set invulnerability"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="kill_entity",
            description="Instantly kill an entity (set health to 0).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="revive_entity",
            description="Revive a dead entity with optional health percentage (default 100%).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "healthPercent": {"type": "number", "description": "Health percentage to revive with (0.01-1.0, default 1.0)", "default": 1.0}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # DAY/NIGHT CYCLE
        # ================================================================

        Tool(
            name="get_day_night",
            description=(
                "Get the current day/night cycle state: time of day (0-24h), sun direction/color, "
                "ambient strength, cycle enabled/paused, day length, and time scale."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="set_day_night",
            description=(
                "Configure the day/night cycle. Can set time of day, day number, enable/disable the cycle, "
                "pause it, adjust day length and time scale."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "timeOfDay": {"type": "number", "description": "Time of day in hours (0-24). 0=midnight, 6=dawn, 12=noon, 18=dusk"},
                    "dayNumber": {"type": "integer", "description": "Set the day counter (starts at 1)"},
                    "enabled": {"type": "boolean", "description": "Enable/disable the day/night cycle"},
                    "paused": {"type": "boolean", "description": "Pause/unpause the cycle"},
                    "dayLengthSeconds": {"type": "number", "description": "Real seconds for a full day cycle (default 600)"},
                    "timeScale": {"type": "number", "description": "Time speed multiplier (1.0 = normal)"}
                }
            }
        ),
        Tool(
            name="get_weather",
            description=(
                "Get the world's weather: preset, sky values (fog, rain, snowfall, wind, overcast), ground "
                "state (wetness, puddles, snowCover), any transition in progress, and the preset names."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="set_weather",
            description=(
                "Set the world's weather (docs/Weather.md). 'preset' is one of clear, overcast, mist, fog, drizzle, "
                "rain, storm, snow, blizzard; 'transitionSeconds' blends to it. Any sky value given beside a preset "
                "overrides that value. The ground state (wetness, puddles, snowCover) normally follows the sky "
                "over time; giving one sets it directly. 'reset': true returns to no weather."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "preset": {"type": "string"},
                    "transitionSeconds": {"type": "number"},
                    "fog": {"type": "number", "description": "Fog extinction per metre, 0-1 (mist is 0.03)"},
                    "rain": {"type": "number", "description": "0-1"},
                    "snowfall": {"type": "number", "description": "0-1"},
                    "wind": {"type": "number", "description": "m/s, 0-40"},
                    "overcast": {"type": "number", "description": "0-1, how much direct sun the cloud takes"},
                    "wetness": {"type": "number"}, "puddles": {"type": "number"}, "snowCover": {"type": "number"},
                    "accumulationScale": {"type": "number", "description": "Speeds up or slows the ground state"},
                    "paused": {"type": "boolean"},
                    "reset": {"type": "boolean"}
                }
            }
        ),

        # ================================================================
        # ITEM REGISTRY
        # ================================================================

        Tool(
            name="list_items",
            description=(
                "List all registered item definitions. Returns items with their type, stats, "
                "equipment slot, damage, durability, and other properties."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="get_item",
            description="Get detailed information about a specific item by its ID. Weapons include `weapon_profile`: the effective mechanics every combat path resolves from (the item's items.json `weapon` block, else its rpg_items entry, else its flat damage; docs/WeaponProperties.md), with `unsupported` = authored keys kept but not applied.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Item ID (e.g. 'iron_sword', 'Stone')"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="simulate_weapon_strike",
            description=(
                "Roll an item's weapon against a described target without a fight, through the one strike resolver "
                "every combat path uses (docs/WeaponProperties.md). Returns up to 5 full strikes (d20, hit, critical, "
                "each damage part with its dice/rolls/type/resistance, on-hit outcomes, reasons) plus hit_rate, "
                "crit_rate and mean_damage over `count` strikes. Use it to check a weapon block's mechanics."),
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Item ID"},
                    "context": {"type": "object", "description": (
                        "The strike: mode ('realtime' = the weapon's realTimeToHit decides | 'turn' = always roll), "
                        "attackBonus, damageBonus, wielderAlignment, twoHanded, advantage, disadvantage, targetAC, "
                        "targetTags, targetConditions, targetFaction, targetSpecies, resistances {resistant|vulnerable|"
                        "immune: [type names, custom types too]}, saves {CON: 2}. Unknown keys come back in "
                        "ignored_context_keys.")},
                    "count": {"type": "integer", "description": "Strikes to roll, 1-10000 (default 1)"},
                    "seed": {"type": "integer", "description": "Fixed dice seed for a repeatable result (0 = random)"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # EQUIPMENT & COMBAT
        # ================================================================

        Tool(
            name="get_equipment",
            description="Get the equipment loadout of an NPC entity. Shows all equipped slots, total damage, and reach.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entityId": {"type": "string", "description": "Entity ID of the NPC"}
                },
                "required": ["entityId"]
            }
        ),
        Tool(
            name="equip_item",
            description="Equip an item on an NPC entity. The item must be a Weapon, Tool, or Equippable type with a valid equipment slot. Automatically attaches weapon visual to the character's hand.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entityId": {"type": "string", "description": "Entity ID of the NPC"},
                    "itemId": {"type": "string", "description": "Item ID to equip (e.g. 'iron_sword')"},
                    "hand": {"type": "string", "enum": ["main", "off"],
                             "description": "'off' puts a one-hand item in the OFF hand (drawn on the rig's other hand; refused with the reason while the main item uses both hands - read get_equipment -> hands.off). Default: the item's own slot."}
                },
                "required": ["entityId", "itemId"]
            }
        ),
        Tool(
            name="equip_offhand",
            description="Put an item from the PLAYER's inventory in the player's off hand (docs/HandAttachments.md H2). It is drawn on the rig's other hand unless the main-hand item uses both hands, the off item needs both hands, or the only one carried is in the main hand - then it stays equipped and the reason comes back. item \"\" empties the off hand; omit item to read both hands.",
            inputSchema={
                "type": "object",
                "properties": {
                    "item": {"type": "string", "description": "Item id in the player's inventory, or \"\" to empty the off hand"}
                }
            }
        ),
        Tool(
            name="unequip_item",
            description="Unequip an item from a specific slot on an NPC entity. Removes the weapon visual attachment.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entityId": {"type": "string", "description": "Entity ID of the NPC"},
                    "slot": {"type": "string", "description": "Equipment slot to unequip (MainHand, OffHand, Head, Chest, Legs, Feet)"}
                },
                "required": ["entityId", "slot"]
            }
        ),
        Tool(
            name="attack",
            description="Make an entity perform a combat attack. Uses equipped weapon stats for damage/reach. Returns list of hit entities with damage dealt.",
            inputSchema={
                "type": "object",
                "properties": {
                    "attackerId": {"type": "string", "description": "Entity ID of the attacker"},
                    "forward": {
                        "type": "object",
                        "description": "Attack direction vector (default: the way the attacker faces -- the same direction a physical swing goes; get_entity reports it as facing / facing_yaw_deg, 0 = +Z). The result echoes the direction used.",
                        "properties": {
                            "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}
                        }
                    },
                    "coneAngle": {"type": "number", "description": "Attack cone angle in degrees (default 90)"},
                    "knockback": {"type": "number", "description": "Knockback force (default 2.0)"},
                    "item": {"type": "string", "description": "Strike with this item's weapon block (default: the player's held item)."},
                    "hand": {"type": "string", "enum": ["main", "off"],
                             "description": "\"off\" strikes with the item drawn in the attacker's off hand (dual wield, "
                                            "docs/HandAttachments.md H3); refused with the reason when none is drawn. "
                                            "Every hit reports its hand."}
                },
                "required": ["attackerId"]
            }
        ),

        Tool(
            name="spawn_vfx",
            description=(
                "Spawn a lightweight voxel particle VFX burst at a world position. "
                "Stylized chunky glowing cubes that fly outward and fade (additive glow, no physics). "
                "Standalone — not wired into the spell/combat system. "
                "Effects: fireball (orange), magic_missile (violet), eldritch_blast (green), "
                "shield (blue dome-ish), heal (golden rising), spark (generic fallback)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "effect": {
                        "type": "string",
                        "description": "Effect preset name",
                        "enum": ["fireball", "magic_missile", "eldritch_blast", "shield", "heal", "spark"],
                        "default": "fireball"
                    },
                    "x": {"type": "number", "description": "Burst X position"},
                    "y": {"type": "number", "description": "Burst Y position"},
                    "z": {"type": "number", "description": "Burst Z position"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="cast_vfx_projectile",
            description=(
                "Cast a travelling projectile VFX from one point to another (spell-style). "
                "The projectile flies from 'from' to 'to' with a glowing core and trail, then "
                "spawns a burst on arrival. 'fireball' = one fiery projectile that lights the room "
                "and explodes on impact; 'magic_missile' = a fan of homing violet darts. "
                "Standalone, not wired into combat."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "effect": {
                        "type": "string",
                        "description": "Projectile effect preset",
                        "enum": ["fireball", "magic_missile"],
                        "default": "fireball"
                    },
                    "from": {
                        "type": "object",
                        "description": "Origin (caster position)",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    },
                    "to": {
                        "type": "object",
                        "description": "Target position",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    }
                },
                "required": ["from", "to"]
            }
        ),
        Tool(
            name="cast_vfx_beam",
            description=(
                "Fire a sustained beam VFX from one point to another (spell-style). "
                "A flickering line of glowing cubes from 'from' to 'to' with a bright impact node "
                "and a transient light at the target, lasting a short duration. 'eldritch_blast' = "
                "warlock green beam. Standalone, not wired into combat."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "effect": {
                        "type": "string",
                        "description": "Beam effect preset",
                        "enum": ["eldritch_blast"],
                        "default": "eldritch_blast"
                    },
                    "from": {
                        "type": "object",
                        "description": "Origin (caster position)",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    },
                    "to": {
                        "type": "object",
                        "description": "Target position",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    }
                },
                "required": ["from", "to"]
            }
        ),
        Tool(
            name="apply_damage",
            description=(
                "Apply area destruction damage at a world point. Energy radiates from the "
                "center, attenuated by distance and by solid voxels in the way (shielding); "
                "voxels past their material toughness break, and the overkill ratio decides "
                "whether they pop off intact or shatter into subcubes/microcubes (debris spawns "
                "as GPU particles). Returns broken/grazed/debris counts, plus stage_changed: "
                "the grazed voxels whose damage crossed a VISIBLE damage-stage boundary. Assert "
                "on stage_changed, not grazed, when you need to know the surface actually "
                "changed -- grazed only says a hit landed. Read the resulting state back with "
                "query_voxel."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"},
                    "radius": {"type": "number", "description": "Blast radius in voxels", "default": 4.0},
                    "energy": {"type": "number", "description": "Total impact energy", "default": 400.0},
                    "type": {"type": "string", "description": "Damage type (informational)", "default": "force"},
                    "direction": {
                        "type": "object",
                        "description": "Optional debris bias direction",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    },
                    "support_y": {"type": "number", "description": "Optional extra anchor: solid voxels at/below this world-Y are always supported (designer pinning). Collapse is on by default via the connected-to-main-mass rule."},
                    "collapse": {"type": "boolean", "description": "Structural collapse of severed groups (default true). Set false for a pure blast.", "default": True},
                    "coherent": {"type": "boolean", "description": "Topple a severed component as ONE rigid body (a felled trunk/wall) instead of scattering it into loose debris. Default false.", "default": False},
                    "shape": {"type": "string", "enum": ["sphere", "disc", "wall", "line"], "description": "Blast shape (§15.6 B). 'disc' = thin horizontal slab (clean tree fell: severs the full trunk cross-section without vaporizing the canopy); 'wall' = thin in Z, tall in Y; 'line' = thin on both lateral axes. Uses `radius` for the wide axis and `thickness` for thin axes. Default 'sphere'."},
                    "thickness": {"type": "number", "description": "Thin-axis half-extent (voxels) for shaped blasts. Default 0.7 (~a 1.5-voxel-thick disc).", "default": 0.7},
                    "radii": {
                        "type": "object",
                        "description": "Explicit per-axis ellipsoid radii (overrides `shape`/`radius`). e.g. {x:4,y:0.7,z:4} = a thin horizontal disc.",
                        "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}
                    }
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="cast_spell",
            description=(
                "Cast a named spell's VFX from caster to target, scaled by gameplay modifiers "
                "(Layer 3). The spell maps to an archetype composition; power/tier/crit/range reshape "
                "size, particle count, color, and distance. When the spell is in the D&D registry "
                "(resources/spells/), the caster character first plays its casting animation (family "
                "resolved from the spell definition: bolt/thrust/call_down/touch/ward/ritual; speed "
                "from casting time + proficiency) and the VFX fires at the clip's release frame. "
                "Spells: fireball, fire_bolt, magic_missile, eldritch_blast, lightning_bolt, "
                "burning_hands, cone_of_cold, thunderwave, moonbeam, spirit_guardians, wall_of_fire, "
                "chain_lightning, cure_wounds, healing_word, shield."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "spell": {"type": "string", "description": "Spell id", "default": "fireball"},
                    "from": {"type": "object", "description": "VFX origin (optional; defaults to the caster character's chest)", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
                    "to":   {"type": "object", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
                    "power": {"type": "number", "description": "Magnitude (~damage/reference); 1.0 = baseline. Scales size/count/intensity.", "default": 1.0},
                    "tier":  {"type": "integer", "description": "Upcast slots above base / mastery; palette shift + extra particles.", "default": 0},
                    "crit":  {"type": "boolean", "description": "Critical hit: bigger + brighter.", "default": False},
                    "range": {"type": "number", "description": "Optional projectile travel distance override (world units).", "default": 0},
                    "caster": {"type": "string", "description": "Casting character: 'player' (default) or an NPC id like 'npc_Guard'.", "default": "player"},
                    "animate": {"type": "boolean", "description": "Play the casting animation and defer VFX to its release frame (default true). False = immediate VFX only.", "default": True},
                    "proficiency": {"type": "integer", "description": "Caster proficiency bonus (2-6); higher = slightly faster casting.", "default": 2}
                },
                "required": ["spell", "to"]
            }
        ),
        Tool(
            name="cast_test_spell",
            description=(
                "Cast a composed multi-archetype TEST SPELL via the VfxDirector, from a caster "
                "point to a target point. Exercises the composition/sequencing engine (shape, "
                "anchor, lifetime, count/multi-target, triggers). Spells: t_firebolt (projectile->burst), "
                "t_conecold (cone), t_thunderwave (cube), t_magicmissile (homing fan, multi-target), "
                "t_lightningbolt (line beam), t_walloffire (wall, persistent), t_moonbeam (cylinder + tick), "
                "t_spiritguardians (aura follows player, persistent), t_delayedblast (charge -> delayed boom), "
                "t_chainlightning (multi-hop beams), t_thunderstep (two-point teleport)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {
                        "type": "string",
                        "enum": ["t_firebolt", "t_conecold", "t_thunderwave", "t_magicmissile",
                                  "t_lightningbolt", "t_walloffire", "t_moonbeam", "t_spiritguardians",
                                  "t_delayedblast", "t_chainlightning", "t_thunderstep"],
                        "default": "t_firebolt"
                    },
                    "from": {"type": "object", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
                    "to":   {"type": "object", "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}}
                },
                "required": ["name", "from", "to"]
            }
        ),
        Tool(
            name="cast_vfx_field",
            description=(
                "Raise a sustained field/shell VFX at a center position (spell-style). "
                "A shimmering shell of glowing cubes on a sphere around the point, persisting "
                "for a few seconds with a transient light. 'shield' = protective blue energy bubble. "
                "Standalone, not wired into combat."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "effect": {
                        "type": "string",
                        "description": "Field effect preset",
                        "enum": ["shield"],
                        "default": "shield"
                    },
                    "x": {"type": "number", "description": "Center X"},
                    "y": {"type": "number", "description": "Center Y"},
                    "z": {"type": "number", "description": "Center Z"},
                    "shape": {
                        "type": "string",
                        "description": "Optional shell shape override",
                        "enum": ["sphere", "dome", "cylinder", "wall", "line", "cube"]
                    }
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="list_lights",
            description=(
                "List all lights in the scene (point lights, spot lights) and the ambient light strength. "
                "Returns light IDs, positions, colors, intensities, radii, enabled state, and uploaded (drawn this "
                "frame: the 32 point lights most relevant to the camera; storage is unbounded)."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="add_point_light",
            description=("Add a point light to the scene. Returns the light ID. There is no cap on how many lights a scene "
                         "holds: each frame the renderer draws the 32 most relevant to the camera (with hysteresis), so a "
                         "many-room interior keeps every light. list_lights shows which are drawn (uploaded). For persistent "
                         "lights author them in game.json \"lights\"."),
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number", "description": "Light X position"},
                    "y": {"type": "number", "description": "Light Y position"},
                    "z": {"type": "number", "description": "Light Z position"},
                    "color": {
                        "type": "object",
                        "description": "Light color (default white)",
                        "properties": {
                            "r": {"type": "number", "default": 1.0},
                            "g": {"type": "number", "default": 1.0},
                            "b": {"type": "number", "default": 1.0}
                        }
                    },
                    "intensity": {"type": "number", "description": "Light intensity (default 1.0)"},
                    "radius": {"type": "number", "description": "Light radius in voxel units (default 10.0)"},
                    "enabled": {"type": "boolean", "description": "Whether the light is enabled (default true)"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="add_spot_light",
            description=(
                "Add a spot light to the scene. Returns the light ID. Max 16 spot lights. "
                "Direction (dx, dy, dz) is a normalized vector. Cone angles are cosine values "
                "(inner_cone=0.9 ≈ 25° half-angle, outer_cone=0.8 ≈ 37° half-angle)."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number", "description": "Light X position"},
                    "y": {"type": "number", "description": "Light Y position"},
                    "z": {"type": "number", "description": "Light Z position"},
                    "dx": {"type": "number", "description": "Direction X (default 0)", "default": 0},
                    "dy": {"type": "number", "description": "Direction Y (default -1, pointing down)", "default": -1},
                    "dz": {"type": "number", "description": "Direction Z (default 0)", "default": 0},
                    "color": {
                        "type": "object",
                        "description": "Light color (default white)",
                        "properties": {
                            "r": {"type": "number", "default": 1.0},
                            "g": {"type": "number", "default": 1.0},
                            "b": {"type": "number", "default": 1.0}
                        }
                    },
                    "intensity": {"type": "number", "description": "Light intensity (default 1.0)"},
                    "radius": {"type": "number", "description": "Light radius (default 20.0)"},
                    "inner_cone": {"type": "number", "description": "Inner cone cosine (default 0.9)"},
                    "outer_cone": {"type": "number", "description": "Outer cone cosine (default 0.8)"},
                    "enabled": {"type": "boolean", "description": "Whether enabled (default true)"}
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="remove_light",
            description="Remove a point or spot light by its ID.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "integer", "description": "The light ID to remove"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="update_light",
            description=(
                "Update properties of an existing light (point or spot). "
                "Only specify the fields you want to change. The light type is auto-detected by ID."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "integer", "description": "The light ID to update"},
                    "x": {"type": "number", "description": "New X position"},
                    "y": {"type": "number", "description": "New Y position"},
                    "z": {"type": "number", "description": "New Z position"},
                    "dx": {"type": "number", "description": "New direction X (spot lights only)"},
                    "dy": {"type": "number", "description": "New direction Y (spot lights only)"},
                    "dz": {"type": "number", "description": "New direction Z (spot lights only)"},
                    "color": {
                        "type": "object",
                        "properties": {
                            "r": {"type": "number"},
                            "g": {"type": "number"},
                            "b": {"type": "number"}
                        }
                    },
                    "intensity": {"type": "number"},
                    "radius": {"type": "number"},
                    "inner_cone": {"type": "number", "description": "Spot light inner cone cosine"},
                    "outer_cone": {"type": "number", "description": "Spot light outer cone cosine"},
                    "enabled": {"type": "boolean"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="set_ambient_light",
            description="Set the global ambient light strength (0.0 = pitch black, 1.0 = normal, 2.0 = maximum).",
            inputSchema={
                "type": "object",
                "properties": {
                    "strength": {"type": "number", "description": "Ambient light strength (0.0 to 2.0)"}
                },
                "required": ["strength"]
            }
        ),

        # ================================================================
        # AUDIO CONTROL
        # ================================================================

        Tool(
            name="list_sounds",
            description="List available sound files and audio channels.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="play_sound",
            description=(
                "Play a sound effect. Specify just the filename (e.g. 'click.wav'). "
                "For 3D positional audio, include x/y/z coordinates. "
                "Channels: Master, SFX (default), Music, Voice."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "file": {"type": "string", "description": "Sound filename (e.g. 'click.wav', 'whoosh.wav')"},
                    "volume": {"type": "number", "description": "Volume 0.0 to 1.0 (default 1.0)"},
                    "channel": {
                        "type": "string",
                        "description": "Audio channel",
                        "enum": ["Master", "SFX", "Music", "Voice"]
                    },
                    "x": {"type": "number", "description": "3D position X (omit for 2D sound)"},
                    "y": {"type": "number", "description": "3D position Y"},
                    "z": {"type": "number", "description": "3D position Z"}
                },
                "required": ["file"]
            }
        ),
        Tool(
            name="set_volume",
            description="Set the volume for an audio channel (Master, SFX, Music, Voice).",
            inputSchema={
                "type": "object",
                "properties": {
                    "channel": {
                        "type": "string",
                        "description": "Audio channel to adjust",
                        "enum": ["Master", "SFX", "Music", "Voice"]
                    },
                    "volume": {"type": "number", "description": "Volume level (0.0 to 1.0)"}
                },
                "required": ["channel", "volume"]
            }
        ),

        # ================================================================
        # Custom UI Menu Management
        # ================================================================
        Tool(
            name="list_menus",
            description="List all registered custom UI menu screens and their visibility state.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="create_menu",
            description=(
                "Create a custom UI menu from a JSON definition. The menu is added as a named screen. "
                "Definition format: {\"id\": \"menu_id\", \"title\": \"Title\", \"anchor\": \"Center\", "
                "\"size\": [400, 500], \"children\": [{\"type\": \"label\", \"id\": \"lbl\", \"text\": \"Hello\", \"isTitle\": true}, "
                "{\"type\": \"slider\", \"id\": \"fov\", \"label\": \"FOV \", \"value\": 70, \"min\": 30, \"max\": 120, \"size\": [380, 32]}, "
                "{\"type\": \"checkbox\", \"id\": \"vsync\", \"label\": \"VSync\", \"checked\": false, \"size\": [380, 32]}, "
                "{\"type\": \"dropdown\", \"id\": \"quality\", \"label\": \"Quality \", \"options\": [\"Low\",\"Medium\",\"High\"], \"selected\": 1, \"size\": [380, 40]}, "
                "{\"type\": \"button\", \"id\": \"back\", \"text\": \"Close\", \"size\": [380, 40]}]}"
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Unique name for the menu screen (e.g. 'game_menu')"},
                    "definition": {
                        "type": "object",
                        "description": "Menu definition JSON with id, title, anchor, size, children array of widgets"
                    }
                },
                "required": ["name", "definition"]
            }
        ),
        Tool(
            name="show_menu",
            description="Show (make visible) a previously created custom UI menu screen.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the menu screen to show"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="hide_menu",
            description="Hide a custom UI menu screen.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the menu screen to hide"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="toggle_menu",
            description="Toggle the visibility of a custom UI menu screen.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the menu screen to toggle"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="remove_menu",
            description="Remove a custom UI menu screen entirely.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "Name of the menu screen to remove"}
                },
                "required": ["name"]
            }
        ),

        # ================================================================
        # Bulk Operations (fast chunk-level ops)
        # ================================================================
        Tool(
            name="clear_chunk",
            description="Instantly clear ALL voxels in a chunk. Much faster than clear_region for whole chunks. Takes chunk coordinates (not world coordinates).",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "integer", "description": "Chunk X coordinate (world_x / 32)"},
                    "y": {"type": "integer", "description": "Chunk Y coordinate (world_y / 32)"},
                    "z": {"type": "integer", "description": "Chunk Z coordinate (world_z / 32)"},
                },
                "required": ["x", "y", "z"]
            }
        ),
        Tool(
            name="rebuild_physics",
            description="Force rebuild physics collision shapes. Optionally target a specific chunk. Useful after bulk modifications.",
            inputSchema={
                "type": "object",
                "properties": {
                    "chunk": {
                        "type": "object",
                        "description": "Optional: rebuild only this chunk (chunk coordinates)",
                        "properties": {
                            "x": {"type": "integer"},
                            "y": {"type": "integer"},
                            "z": {"type": "integer"},
                        }
                    }
                },
                "required": []
            }
        ),
        Tool(
            name="clear_all_entities",
            description="Remove ALL entities from the world (player, NPCs, all characters). Use before reload_game_definition to start fresh.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="reload_game_definition",
            description="Destructively reload a game definition: clears all entities, NPCs, dialogue, and story, then loads the provided definition fresh. Unlike load_game_definition which is additive, this replaces everything.",
            inputSchema={
                "type": "object",
                "properties": {
                    "definition": {
                        "type": "string",
                        "description": "Complete game definition as a JSON string"
                    }
                },
                "required": ["definition"]
            }
        ),
        Tool(
            name="island_check",
            description="Read the last game-definition load's island check: every template piece that touches nothing solid (floating), with its cells, templates, position and gap below. This is the full list the load log only summarises ('Full list in island_check'). Read-only; ran:false if no load has placed grid-8 templates since the engine started.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="get_terrain_height",
            description="Query the terrain top at a world (x, z) in metres (fractional values read the 1/8 m voxel column that contains them). Returns top_y (exact top of the highest solid voxel, metres), top_voxel, column_voxel, spawn_y (= top_y) and surface_y (the whole metre holding that voxel). Useful for placing entities on terrain.",
            inputSchema={
                "type": "object",
                "properties": {
                    "x": {"type": "number", "description": "World X in metres (fractional OK)"},
                    "z": {"type": "number", "description": "World Z in metres (fractional OK)"},
                    "max_y": {"type": "number", "description": "Highest Y to search, metres (default 255; pass more on Mountains worlds)"},
                    "min_y": {"type": "number", "description": "Lowest Y to search, metres (default 0)"},
                },
                "required": ["x", "z"]
            }
        ),

        # ================================================================
        # Water (docs/archive/WaterRethink.md WP0 — the debug routes, exposed; none were before 2026-10-08)
        # ================================================================
        Tool(
            name="water_stats",
            description="Sea plane on/off, render sea level, and the camera's water: submergence 0-1 and depth below the surface (m), read from the new water (the volumes, else the record). The new water's mass: water_ledger.",
            inputSchema={"type": "object", "properties": {
                "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}},
        ),
        Tool(
            name="water_spans_stored",
            description="Chunk-resident water spans (world data) over an optional world-XZ rect: count, chunks, min/max top, total depth. Counts only RESIDENT chunks, so pose the camera at the rect first and confirm water_validate.unloaded == 0 before trusting a count.",
            inputSchema={"type": "object", "properties": {
                "x1": {"type": "integer"}, "z1": {"type": "integer"}, "x2": {"type": "integer"}, "z2": {"type": "integer"}}},
        ),
        # docs/TreeSystemPlan.md §4 (phase 3.5): the flora API (fields and returns: the §4 table)
        Tool(
            name="flora_preview",
            description="Flora model preview (no world change): height, crown radius, trunk diameter (m), node + voxel count, stage, life state, decay stage, generator version for {species, seed, age (years), state alive|dead, years_dead}.",
            inputSchema={"type": "object", "properties": {
                "species": {"type": "string"}, "seed": {"type": "integer"}, "age": {"type": "number"},
                "state": {"type": "string"}, "years_dead": {"type": "number"}}, "required": ["species"]},
        ),
        Tool(
            name="flora_state",
            description="The plant at world (x, z) m (nearest stem within 2 m): form, species, seed, generation, age0, g0, rate, pinned, tOffset, T, age, stage, life state, decay stage, cause, felled, cut height, severed count, stunted stage, noRegrow, recorded, placed.",
            inputSchema={"type": "object", "properties": {"x": {"type": "number"}, "z": {"type": "number"}}, "required": ["x", "z"]},
        ),
        Tool(
            name="flora_damage",
            description="Damage the plant at (x, z) through its record: kind stunt|kill|notch|sever|fell|leaf, cause, notch_fraction (0-1), height (m), dir (rad), node (sever / leaf). Returns life state before -> after, the record, decay stage. Resident chunks re-stamp in phase 4.",
            inputSchema={"type": "object", "properties": {
                "x": {"type": "number"}, "z": {"type": "number"}, "kind": {"type": "string"}, "cause": {"type": "string"},
                "notch_fraction": {"type": "number"}, "height": {"type": "number"}, "dir": {"type": "number"},
                "node": {"type": "integer"}}, "required": ["x", "z", "kind"]},
        ),
        Tool(
            name="flora_plant",
            description="Edit the plant at (x, z): set_age (years; refused for damaged / non-alive plants), rate (0-100), pinned. Returns the record after.",
            inputSchema={"type": "object", "properties": {
                "x": {"type": "number"}, "z": {"type": "number"}, "set_age": {"type": "number"},
                "rate": {"type": "number"}, "pinned": {"type": "boolean"}}, "required": ["x", "z"]},
        ),
        Tool(
            name="flora_growth",
            description="Growth counter G: mode frozen|clock|scripted, years_per_day, max_days_per_step, advance_years (0-10000; with x0,z0,x1,z1 a REGIONAL advance via tOffset). Returns mode, rate, G, plants advanced.",
            inputSchema={"type": "object", "properties": {
                "mode": {"type": "string"}, "years_per_day": {"type": "number"}, "max_days_per_step": {"type": "integer"},
                "advance_years": {"type": "number"}, "x0": {"type": "integer"}, "z0": {"type": "integer"},
                "x1": {"type": "integer"}, "z1": {"type": "integer"}}},
        ),
        Tool(
            name="flora_place_plant",
            description="Place a plant (forge-v2 worlds): species, age (years), x, z (m), seed, rate, pinned, force. Refused within the species' spacing of another plant in its layer (the blocking plant is returned) unless force.",
            inputSchema={"type": "object", "properties": {
                "species": {"type": "string"}, "age": {"type": "number"}, "x": {"type": "number"}, "z": {"type": "number"},
                "seed": {"type": "integer"}, "rate": {"type": "number"}, "pinned": {"type": "boolean"},
                "force": {"type": "boolean"}}, "required": ["species", "x", "z"]},
        ),
        Tool(
            name="flora_species",
            description="The world's flora species table (forge-v2 worlds): every species' id, growth form and maximum lifespan (years) -- the editor's species list and age-slider range.",
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="flora_stand_age",
            description="Paint stand age: rectangle x0,z0,x1,z1 (m), age_min, age_max (years); implicit plants inside re-derive their age, recorded plants only with include_recorded. Stored in the world recipe.",
            inputSchema={"type": "object", "properties": {
                "x0": {"type": "integer"}, "z0": {"type": "integer"}, "x1": {"type": "integer"}, "z1": {"type": "integer"},
                "age_min": {"type": "number"}, "age_max": {"type": "number"}, "include_recorded": {"type": "boolean"}},
                "required": ["x0", "z0", "x1", "z1", "age_min", "age_max"]},
        ),
        Tool(
            name="water_validate",
            description="L2 bake-vs-terrain rim-leak check over a world-XZ rect: rim, rim_leaks, worst leak, wet, unloaded. A zero is NOT a pass unless unloaded == 0 and wet > 0.",
            inputSchema={"type": "object", "properties": {
                "x1": {"type": "integer"}, "z1": {"type": "integer"}, "x2": {"type": "integer"}, "z2": {"type": "integer"},
                "maxY": {"type": "integer", "description": "Highest Y to scan (default 200; raise on Mountains worlds)"}},
                "required": ["x1", "z1", "x2", "z2"]},
        ),
        Tool(
            name="water_find_river",
            description="Locate procedural rivers: ring search from (x,z) out to radius for river columns of Strahler order >= min_order; returns sites sorted by order then distance with surface_y, width, carve_depth, wet. Rivers are procedural — never guess their coordinates. Needs a streaming world (hydrology bake).",
            inputSchema={"type": "object", "properties": {
                "x": {"type": "number"}, "z": {"type": "number"},
                "radius": {"type": "number", "description": "Search radius in world units (default 3000)"},
                "step": {"type": "integer", "description": "Sample spacing (default 64)"},
                "min_order": {"type": "integer", "description": "Minimum Strahler order (default 3; 5 = trunk rivers)"},
                "count": {"type": "integer", "description": "Max sites returned (default 5)"}}, "required": ["x", "z"]},
        ),
        Tool(
            name="water_table_level",
            description="Baked hydrology table at world column (x,z): level, wet, river_order (the 128 m CELL's label), river_channel (whether the meandered channel line actually passes here).",
            inputSchema={"type": "object", "properties": {"x": {"type": "number"}, "z": {"type": "number"}}, "required": ["x", "z"]},
        ),
        Tool(
            name="water_bake_info",
            description="Hydrology bake summary: generator vs bake sea level, has_outlet, drainage_complete, max_order, cell grid, min terrain. WARNs when the world has no outlet.",
            inputSchema={"type": "object", "properties": {}},
        ),
        Tool(
            name="water_waves",
            description="Sea-state knobs: Gerstner amplitude (u), wavelength (u), wind direction (radians) and wind speed (m/s). Omitted fields are unchanged; echoes the resulting state. amplitude 0 = flat sheet (the A/B control).",
            inputSchema={"type": "object", "properties": {
                "amplitude": {"type": "number"}, "wavelength": {"type": "number"},
                "wind": {"type": "number", "description": "direction, radians"}, "speed": {"type": "number", "description": "wind speed m/s"}}},
        ),
        Tool(
            name="water_look",
            description="Force a water appearance profile (turbidity 0..1, roughness) onto every wet column as a positive control, or probe the derived profile at (x,z). WARNING: activating it resets the level-grid upload memo — in a baked world the next frame re-uploads the coarse bake as placement (the camera-walk probe's injectable violation).",
            inputSchema={"type": "object", "properties": {
                "active": {"type": "boolean"}, "turbidity": {"type": "number"}, "roughness": {"type": "number"},
                "x": {"type": "number"}, "z": {"type": "number"}}},
        ),

        # ================================================================
        # Animation Control
        # ================================================================
        Tool(
            name="list_entity_animations",
            description="List all animation clips available on an animated entity. Returns clip names, durations, and speeds.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID (e.g. 'npc_Guard', 'player')"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="play_entity_animation",
            description=("Play a named animation clip on an animated entity. Puts the entity into Preview mode and plays the clip; "
                         "it STAYS in Preview (gameplay input, attacks included, is ignored until the next movement/jump/attack "
                         "input) unless you pass then='gameplay' (a one-shot that hands back to the state machine when it ends) "
                         "or end it with stop=true. Moving the entity or inject_input release_all does not end a Preview."),
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "animation": {"type": "string", "description": "Animation clip name (e.g. 'walk', 'run', 'idle'); not needed with stop"},
                    "then": {"type": "string", "enum": ["gameplay", "hold"], "description": "'gameplay' = play once, then return to the gameplay state machine; 'hold' (default) = stay in Preview"},
                    "stop": {"type": "boolean", "description": "Leave Preview now and return to gameplay (Idle). Returns stopped:false if the entity was not in Preview."}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="animation_record",
            description="Arm the MotionOracle ring buffer on an animated entity: the next N frames of its full skeleton (local rotations, world joint positions, capsule + root velocity, segment boxes) are captured on the main thread. Follow with animation_validate. (A1, docs/AnimationSystemV3Plan.md)",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID (e.g. 'npc_Guard', 'player')"},
                    "frames": {"type": "integer", "description": "Minimum frames to capture (default 120, cap 1800)"},
                    "seconds": {"type": "number", "description": "Minimum window length in frame time (default 2.0). A frame count is not a duration: at 270 fps 120 frames is 0.44 s, shorter than one stride, and world_skate reads SHORT_WINDOW. Recording stops when both minimums are met."}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="animation_validate",
            description="Evaluate the frames captured by animation_record with the MotionOracle: stance-feet body speed vs the clip's Speed (skate), stance residual, foot penetration/float vs the real ground, knee inversion, chain-length drift, pose pops, segment-box overlap. Returns metrics + thresholds + per-metric verdicts + frames sampled.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "authored_speed": {"type": "number", "description": "Override the Speed line the estimate is compared with (default: current clip's Speed)"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_animation_state",
            description="Get the current animation state of an entity: FSM state, current clip, progress, duration, and blend duration.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="set_animation_factors",
            description="A3 composition factors for an animated entity: grip (empty|1h|1h_shield|2h_light|2h_heavy|bow|staff|torch), load (none|light|heavy|bulky), condition (fresh|tired|limp|encumbered), mood (neutral|alert|hostile|sneak). Omitted = unchanged. Matching role=layer clips compose over the base pose on their mask; the response echoes the factors and the active layers.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "grip": {"type": "string"}, "load": {"type": "string"},
                    "condition": {"type": "string"}, "mood": {"type": "string"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="set_foot_ik",
            description="A5 grounding (terrain foot IK) knobs for an animated entity. enabled toggles the solve; max_corr_u (<= step height), probe_half_width_u (0.02-0.15), body_range_u (<= 0.4 x leg) in world units. Omitted = unchanged; the response echoes the knobs in force and the per-frame grounding readback (corrections, pelvis shift, locks, probe_ok, ankle pitch).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "enabled": {"type": "boolean"},
                    "max_corr_u": {"type": "number"}, "probe_half_width_u": {"type": "number"}, "body_range_u": {"type": "number"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_animation_grounding",
            description="A5 grounding readback for an animated entity: blend, per-foot corrections and pelvis shift (world units), foot locks, probe_ok per foot, ankle pitch (deg), and the knobs in force.",
            inputSchema={
                "type": "object",
                "properties": {"id": {"type": "string", "description": "Entity ID"}},
                "required": ["id"]
            }
        ),
        Tool(
            name="get_animation_transitions",
            description="A3 transition graph readback for an animated entity: the body plan's edges (from, to, blend seconds, phase_sync), the default blend, the character's blend override, and the crossfade in flight (from_state, clip, blend_seconds).",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="set_animation_state",
            description="Set the FSM state of an animated entity (e.g. 'Idle', 'Walk', 'Run', 'Jump', 'Attack', 'Crouch', 'Preview').",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "state": {"type": "string", "description": "State name: Idle, Walk, Run, Jump, Fall, Land, Crouch, CrouchIdle, CrouchWalk, StandUp, Attack, TurnLeft, TurnRight, StrafeLeft, StrafeRight, Preview, etc."}
                },
                "required": ["id", "state"]
            }
        ),
        Tool(
            name="set_blend_duration",
            description="Set the crossfade blend duration (seconds) for animation transitions on an entity.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "duration": {"type": "number", "description": "Blend duration in seconds (default is 0.2)"}
                },
                "required": ["id", "duration"]
            }
        ),
        Tool(
            name="reload_entity_animation",
            description="Hot-reload animation clips from a .anim file on an entity. Preserves skeleton and model, replaces all animation data.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"},
                    "animFile": {"type": "string", "description": "Path to .anim file (relative to engine root or absolute)"}
                },
                "required": ["id", "animFile"]
            }
        ),
        Tool(
            name="seek_animation",
            description="Pause an entity's animation and scrub to a specific normalised time [0.0–1.0] within the current clip. Use for storyboard-style visual review: 0.0=start, 0.5=midpoint, 1.0=end. Call resume_animation to unpause.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id":   {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"},
                    "time": {"type": "number", "description": "Normalised time within the current clip [0.0, 1.0]"}
                },
                "required": ["id", "time"]
            }
        ),
        Tool(
            name="resume_animation",
            description="Unpause an entity's animation after seek_animation. The clip resumes from the scrubbed position.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_bone_positions",
            description="Get world-space bone AABBs for an animated character. Returns center position and half-extents for each named bone. Use during SittingIdle to check pelvis height vs seat surface and foot height vs floor.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_character_design_constraints",
            description="Return pre-measured furniture sizing targets for a character archetype. Includes popliteal height (ideal seat top), achievable subcube seat height, seat depth/width minimums, and backrest height ranges. Use this BEFORE designing any seating asset to ensure correct scale.",
            inputSchema={
                "type": "object",
                "properties": {
                    "archetype": {"type": "string", "description": "Character archetype key (default: 'humanoid_normal')"}
                }
            }
        ),
        Tool(
            name="sit_character",
            description="Sit an animated entity at a placed object's named interaction point. HARD-GATED on fit: refuses (success:false + nearest_fitting_seat redirect) when the character does not fit the seat (SEAT_TOO_NARROW/SHALLOW/TALL/LOW) or the seat has no metrics sidecar (accuracy over coverage — characterize with tools/characterize_asset.py). Use find_fitting_seat or can_interact to pick a legal seat first.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"},
                    "object_id": {"type": "string", "description": "Placed object ID (e.g. 'chair_wood_1')"},
                    "point_id":  {"type": "string", "description": "Interaction point ID on the object (default: 'seat_0')"}
                },
                "required": ["entity_id", "object_id"]
            }
        ),
        Tool(
            name="can_interact",
            description="Read-only fit check: would this character be allowed to use this interaction point? Runs the same compatibility rules as sit_character without executing anything. Returns can_interact plus the rule-level issues (SEAT_TOO_NARROW/SHALLOW/TALL/LOW, BACKREST_BLOCKS_VIEW). Seats without metrics sidecars report can_interact=false (deny-on-missing).",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"},
                    "object_id": {"type": "string", "description": "Placed object ID"},
                    "point_id":  {"type": "string", "description": "Interaction point ID (default: 'seat_0')"},
                    "kind":      {"type": "string", "description": "Interaction kind (default: 'sit')"}
                },
                "required": ["entity_id", "object_id"]
            }
        ),
        Tool(
            name="find_fitting_seat",
            description="Find free seats the character actually FITS, nearest first. Runs the full fit gate per candidate, so any returned seat is one sit_character will allow. Excludes occupied seats and seats without metrics sidecars. Use this for seat selection instead of guessing.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"},
                    "radius": {"type": "number", "description": "Search radius in voxels (default 30)"},
                    "position": {"type": "object", "description": "Optional search origin {x,y,z} (default: the character's position)", "properties": {
                        "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"}}}
                },
                "required": ["entity_id"]
            }
        ),
        Tool(
            name="stand_up_character",
            description="Stand an entity up from a seated state, driving the sit_to_stand → idle animation sequence.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID (e.g. 'player', 'npc_Guard')"}
                },
                "required": ["entity_id"]
            }
        ),
        Tool(
            name="set_interaction_profile",
            description="Create or update a calibration profile for a specific (archetype, template, interaction point) combination. Offsets are in template-local space — the engine rotates them automatically at runtime. Saved to resources/interactions/<archetype>.json.",
            inputSchema={
                "type": "object",
                "properties": {
                    "archetype":            {"type": "string", "description": "Character archetype (e.g. 'humanoid_normal')"},
                    "template_name":        {"type": "string", "description": "Template name (e.g. 'chair_wood', 'wooden_throne')"},
                    "point_id":             {"type": "string", "description": "Interaction point ID (e.g. 'seat_0')"},
                    "sit_down_offset":      {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "[x, y, z] foot-snap offset for the stand_to_sit transition (template-local)"},
                    "sitting_idle_offset":  {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "[x, y, z] foot-snap offset for the seated idle loop (template-local)"},
                    "sit_stand_up_offset":  {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "[x, y, z] foot-snap offset for the sit_to_stand transition (template-local)"},
                    "sit_blend_duration":   {"type": "number", "description": "Animation crossfade duration in seconds (0 = instant)"},
                    "seat_height_offset":   {"type": "number", "description": "Additional Y offset on the seat anchor position"}
                },
                "required": ["template_name"]
            }
        ),
        Tool(
            name="get_interaction_profile",
            description="Retrieve the current calibration profile for a (archetype, template, interaction point) combination. Returns found=false if no profile exists yet.",
            inputSchema={
                "type": "object",
                "properties": {
                    "archetype":     {"type": "string", "description": "Character archetype (default: 'humanoid_normal')"},
                    "template_name": {"type": "string", "description": "Template name (e.g. 'chair_wood')"},
                    "point_id":      {"type": "string", "description": "Interaction point ID (default: 'seat_0')"}
                },
                "required": ["template_name"]
            }
        ),
        Tool(
            name="ie_sit_preview",
            description="Trigger the 'Sit Down' preview in the interaction editor (--interaction-editor mode only). Drives the character through the stand_to_sit → sitting_idle animation sequence using the current seat anchor and profile offsets.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="ie_stand_preview",
            description="Reset the interaction editor preview — stands the character back up and returns to the standing idle state. Use after ie_sit_preview to prepare for another sit cycle.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="ie_preview_state",
            description="Get the current interaction editor preview state: 'standing', 'sitting_down', 'sitting_idle', or 'standing_up'. Also returns the character's world position.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="validate_ie_pose",
            description=(
                "Run a bone-vs-voxel AABB intersection check for the character's current pose in the "
                "interaction editor. Tests every character bone against every voxel in the asset and "
                "reports any penetrations. Returns valid=true only when no 'error'-severity violations "
                "exist. Severity: 'error' for trunk/core bones (Hips, Spine, UpLeg, Leg, Neck, Head), "
                "'warning' for extremities (arms, hands, feet). MUST be called after ie_sit_preview "
                "before accepting a calibration as correct — visual inspection alone cannot catch "
                "axis-parallel penetrations."
            ),
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="seek_ie_animation",
            description=(
                "Pause the interaction editor character at a specific point in a sitting animation clip. "
                "After calling this, the character is frozen at that exact pose and orbit_screenshots can "
                "capture it visually. Call ie_resume_animation to resume playback. "
                "clip_name: 'stand_to_sit', 'sitting_idle', or 'sit_to_stand'. "
                "normalized_time: 0.0 = start of clip, 1.0 = end of clip."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "clip_name": {"type": "string", "description": "Animation clip name"},
                    "normalized_time": {"type": "number", "description": "0.0 to 1.0"}
                },
                "required": ["clip_name", "normalized_time"]
            }
        ),
        Tool(
            name="ie_resume_animation",
            description="Resume animation playback in the interaction editor after a seek_ie_animation pause.",
            inputSchema={"type": "object", "properties": {}}
        ),
        Tool(
            name="validate_ie_animation",
            description=(
                "Run a multi-frame bone-vs-voxel AABB intersection check across all three sitting "
                "animation clips (stand_to_sit, sitting_idle, sit_to_stand). Samples bone positions "
                "at N evenly-spaced time steps per clip and tests each against every voxel in the "
                "asset. Returns per-clip summaries (error/warning counts, worst penetration depth) "
                "and a full violation list tagged with clip name, normalized time, bone name, and "
                "penetration vector. Use this after validate_ie_pose to catch transient violations "
                "that only occur mid-animation. A clean result requires has_errors=false across all "
                "clips."
            ),
            inputSchema={
                "type": "object",
                "properties": {
                    "samples": {
                        "type": "integer",
                        "description": "Number of time samples per clip (default: 30). More samples = finer coverage but slower."
                    }
                }
            }
        ),
        Tool(
            name="get_npc_blackboard",
            description="Get the AI blackboard state of a BehaviorTree-driven NPC. Shows all key-value pairs used by the behavior tree for decision-making.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="get_npc_perception",
            description="Get the perception state of a BehaviorTree-driven NPC. Shows visible entities, heard entities, threats, and memory entries.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="set_npc_blackboard",
            description="Set a key-value pair on a BehaviorTree-driven NPC's blackboard. Supports bool, int, float, string, and vec3 ({x,y,z}) values.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "key": {"type": "string", "description": "Blackboard key"},
                    "value": {"description": "Value to set (bool, number, string, or {x,y,z} object)"}
                },
                "required": ["name", "key", "value"]
            }
        ),
        Tool(
            name="get_locations",
            description="Get all registered world locations (taverns, guard posts, homes, etc.). Each location has an id, name, position, radius, and type.",
            inputSchema={
                "type": "object",
                "properties": {}
            }
        ),
        Tool(
            name="add_location",
            description="Register a named world location for NPC navigation. Types: Home, Work, Tavern, Market, Temple, Farm, GuardPost, Wilderness, Custom.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Unique location ID"},
                    "name": {"type": "string", "description": "Display name"},
                    "x": {"type": "number", "description": "World X position"},
                    "y": {"type": "number", "description": "World Y position"},
                    "z": {"type": "number", "description": "World Z position"},
                    "radius": {"type": "number", "description": "Arrival radius (default 3.0)"},
                    "type": {"type": "string", "description": "Location type (Home, Work, Tavern, Market, Temple, Farm, GuardPost, Wilderness, Custom)"}
                },
                "required": ["id", "name", "x", "y", "z"]
            }
        ),
        Tool(
            name="remove_location",
            description="Remove a registered world location by its ID.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "string", "description": "Location ID to remove"}
                },
                "required": ["id"]
            }
        ),
        Tool(
            name="get_npc_schedule",
            description="Get the daily schedule of a Scheduled-behavior NPC. Shows time slots, activities, and target locations.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="set_npc_schedule",
            description="Set or replace the daily schedule of a Scheduled-behavior NPC. Provide a schedule JSON with entries, or a role name to use a built-in default (guard, merchant, farmer, innkeeper).",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "role": {"type": "string", "description": "Use a built-in schedule (guard, merchant, farmer, innkeeper)"},
                    "schedule": {"type": "object", "description": "Custom schedule JSON with 'entries' array"}
                },
                "required": ["name"]
            }
        ),
        # --- Social Simulation ---
        Tool(
            name="get_npc_needs",
            description="Get an NPC's current needs (Hunger, Rest, Social, Safety, Entertainment, Comfort). Each need has a value (0-100), decay rate, and urgency threshold.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="set_npc_needs",
            description="Set an NPC's needs. Provide either a full needs JSON or a single type+value pair.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "type": {"type": "string", "description": "Need type: Hunger, Rest, Social, Safety, Entertainment, Comfort"},
                    "value": {"type": "number", "description": "Need value (0-100)"},
                    "needs": {"type": "array", "description": "Full needs array to replace all needs"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="get_npc_relationships",
            description="Get an NPC's relationships with other NPCs (trust, affection, respect, fear, disposition). If no name given, returns all relationships.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name (omit for all relationships)"}
                }
            }
        ),
        Tool(
            name="set_npc_relationship",
            description="Set a directed relationship from one NPC to another. Trust/affection/respect range -1 to 1, fear 0 to 1.",
            inputSchema={
                "type": "object",
                "properties": {
                    "from": {"type": "string", "description": "Source NPC name"},
                    "to": {"type": "string", "description": "Target NPC name"},
                    "trust": {"type": "number", "description": "Trust level (-1 to 1)"},
                    "affection": {"type": "number", "description": "Affection level (-1 to 1)"},
                    "respect": {"type": "number", "description": "Respect level (-1 to 1)"},
                    "fear": {"type": "number", "description": "Fear level (0 to 1)"},
                    "label": {"type": "string", "description": "Label (friend, rival, mentor, etc.)"}
                },
                "required": ["from", "to"]
            }
        ),
        Tool(
            name="apply_npc_interaction",
            description="Apply a social interaction between two NPCs. Modifies their relationship based on interaction type and intensity. Types: Greeting, Conversation, Trade, Gift, Insult, Attack, Help, Betray, Gossip, Witnessed.",
            inputSchema={
                "type": "object",
                "properties": {
                    "from": {"type": "string", "description": "Initiating NPC name"},
                    "to": {"type": "string", "description": "Target NPC name"},
                    "type": {"type": "string", "description": "Interaction type"},
                    "intensity": {"type": "number", "description": "Intensity multiplier (default 1.0, max 2.0)"}
                },
                "required": ["from", "to", "type"]
            }
        ),
        Tool(
            name="get_npc_worldview",
            description="Get an NPC's subjective worldview: beliefs, opinions, and observations. Also returns a context summary string useful for LLM prompts.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="set_npc_belief",
            description="Set a belief in an NPC's worldview. Beliefs are key-value pairs with confidence levels. Different NPCs can hold contradictory beliefs.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "key": {"type": "string", "description": "Belief key (e.g. 'blacksmith_location', 'king_is_alive')"},
                    "value": {"type": "string", "description": "Belief value"},
                    "confidence": {"type": "number", "description": "Confidence 0.0-1.0 (default 1.0)"}
                },
                "required": ["name", "key", "value"]
            }
        ),
        Tool(
            name="set_npc_opinion",
            description="Set an NPC's opinion about a subject (entity, faction, concept). Sentiment ranges from -1 (hate) to 1 (love).",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name"},
                    "subject": {"type": "string", "description": "What the opinion is about"},
                    "sentiment": {"type": "number", "description": "Sentiment -1.0 to 1.0"},
                    "reason": {"type": "string", "description": "Why the NPC holds this opinion"}
                },
                "required": ["name", "subject", "sentiment"]
            }
        ),

        # --- AI / LLM ---
        Tool(
            name="get_ai_status",
            description="Get AI/LLM configuration status, provider, model, and token usage statistics.",
            inputSchema={
                "type": "object",
                "properties": {},
                "required": []
            }
        ),
        Tool(
            name="configure_ai",
            description="Update AI/LLM configuration (provider, model, API key). Changes take effect immediately.",
            inputSchema={
                "type": "object",
                "properties": {
                    "provider": {"type": "string", "description": "LLM provider: anthropic, openai, or ollama"},
                    "model": {"type": "string", "description": "Model name (empty for provider default)"},
                    "api_key": {"type": "string", "description": "API key for cloud providers"},
                    "max_tokens": {"type": "integer", "description": "Max response tokens (default 1024)"},
                    "temperature": {"type": "number", "description": "Temperature 0.0-2.0 (default 0.8)"}
                },
                "required": []
            }
        ),
        Tool(
            name="start_ai_conversation",
            description="Start an AI-driven conversation with an NPC using the LLM. The NPC will greet the player automatically.",
            inputSchema={
                "type": "object",
                "properties": {
                    "name": {"type": "string", "description": "NPC name to start conversation with"}
                },
                "required": ["name"]
            }
        ),
        Tool(
            name="send_ai_message",
            description="Send a player message to the active AI conversation. The NPC will respond via LLM.",
            inputSchema={
                "type": "object",
                "properties": {
                    "message": {"type": "string", "description": "Player's message text"}
                },
                "required": ["message"]
            }
        ),

        # ================================================================
        # D&D RPG — Stateless dice / lookup tools (no engine required)
        # ================================================================
        Tool(
            name="roll_dice",
            description="Roll dice using D&D notation (e.g. '2d6+3', '1d20', '4d6kh3'). Supports advantage/disadvantage. Returns roll results with breakdown.",
            inputSchema={
                "type": "object",
                "properties": {
                    "expression": {"type": "string", "description": "Dice expression e.g. '2d6+3', '1d20', '1d8'"},
                    "advantage": {"type": "boolean", "description": "Roll with advantage (roll twice, take higher)"},
                    "disadvantage": {"type": "boolean", "description": "Roll with disadvantage (roll twice, take lower)"},
                    "count": {"type": "integer", "description": "Number of independent rolls (default 1)"}
                },
                "required": ["expression"]
            }
        ),
        Tool(
            name="check_dc",
            description="Check if a D20 roll meets a Difficulty Class (DC). Returns pass/fail with roll details.",
            inputSchema={
                "type": "object",
                "properties": {
                    "dc": {"type": "integer", "description": "Difficulty Class to beat"},
                    "bonus": {"type": "integer", "description": "Bonus to add to the d20 roll (ability mod + proficiency, etc.)"},
                    "advantage": {"type": "boolean", "description": "Roll with advantage"},
                    "disadvantage": {"type": "boolean", "description": "Roll with disadvantage"}
                },
                "required": ["dc"]
            }
        ),

        # ================================================================
        # D&D RPG — Party management (engine required)
        # ================================================================
        Tool(
            name="get_party",
            description="Get the current D&D party state: members, levels, alive status, leader, total/average level.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="add_party_member",
            description="Add an entity to the D&D party.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID to add"},
                    "name": {"type": "string", "description": "Display name (defaults to entity_id)"},
                    "level": {"type": "integer", "description": "Character level 1-20 (default 1)"}
                },
                "required": ["entity_id"]
            }
        ),
        Tool(
            name="remove_party_member",
            description="Remove an entity from the D&D party.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID to remove"}
                },
                "required": ["entity_id"]
            }
        ),

        # ================================================================
        # D&D RPG — Combat / Initiative (engine required)
        # ================================================================
        Tool(
            name="get_combat_state",
            description="Get D&D initiative tracker state: whether combat is active, current round, whose turn it is, full turn order.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="start_combat",
            description="Start D&D combat. Rolls initiative for all participants and sorts turn order.",
            inputSchema={
                "type": "object",
                "properties": {
                    "participants": {
                        "type": "array",
                        "description": "List of combatants with initiative bonuses",
                        "items": {
                            "type": "object",
                            "properties": {
                                "entity_id": {"type": "string"},
                                "initiative_bonus": {"type": "integer"}
                            },
                            "required": ["entity_id"]
                        }
                    }
                },
                "required": []
            }
        ),
        Tool(
            name="next_combat_turn",
            description="Advance to the next turn in D&D combat. Returns who goes next and the current round number.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="end_combat",
            description="End D&D combat and reset the initiative tracker.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="set_initiative",
            description="Manually set an entity's initiative value in the turn order.",
            inputSchema={
                "type": "object",
                "properties": {
                    "entity_id": {"type": "string", "description": "Entity ID"},
                    "value": {"type": "integer", "description": "Initiative value"}
                },
                "required": ["entity_id", "value"]
            }
        ),

        # ================================================================
        # D&D RPG — World Calendar (engine required)
        # ================================================================
        Tool(
            name="get_world_date",
            description="Get the current in-game calendar date: day, month, year, season, moon phase, day of week, holidays.",
            inputSchema={"type": "object", "properties": {}, "required": []}
        ),
        Tool(
            name="advance_world_date",
            description="Advance the in-game calendar by a number of days.",
            inputSchema={
                "type": "object",
                "properties": {
                    "days": {"type": "integer", "description": "Number of days to advance (default 1)"}
                },
                "required": []
            }
        ),
        Tool(
            name="set_world_date",
            description="Set the in-game calendar to a specific total day number (day 1 = 1st Deepwinter, Year 1).",
            inputSchema={
                "type": "object",
                "properties": {
                    "total_days": {"type": "integer", "description": "Total elapsed days from epoch"}
                },
                "required": ["total_days"]
            }
        ),

        # ================================================================
        # D&D RPG — Campaign Journal (engine required)
        # ================================================================
        Tool(
            name="add_journal_entry",
            description="Add an entry to the campaign journal. Useful for recording session notes, world events, quest updates, and discoveries.",
            inputSchema={
                "type": "object",
                "properties": {
                    "title": {"type": "string", "description": "Entry title"},
                    "content": {"type": "string", "description": "Entry body text"},
                    "type": {
                        "type": "string",
                        "description": "Entry type: SessionNote, WorldEvent, CharacterEvent, QuestUpdate, Discovery",
                        "enum": ["SessionNote", "WorldEvent", "CharacterEvent", "QuestUpdate", "Discovery"]
                    },
                    "day": {"type": "integer", "description": "In-game day number (defaults to current world date)"},
                    "tags": {"type": "array", "items": {"type": "string"}, "description": "Searchable tags"}
                },
                "required": ["title"]
            }
        ),
        Tool(
            name="get_journal_entries",
            description="Query campaign journal entries. Filter by type, tag, day, or full-text search.",
            inputSchema={
                "type": "object",
                "properties": {
                    "type": {"type": "string", "description": "Filter by entry type: SessionNote, WorldEvent, CharacterEvent, QuestUpdate, Discovery"},
                    "tag": {"type": "string", "description": "Filter by tag"},
                    "day": {"type": "integer", "description": "Filter by in-game day number"},
                    "search": {"type": "string", "description": "Full-text search across title and content"}
                },
                "required": []
            }
        ),
        Tool(
            name="remove_journal_entry",
            description="Remove a campaign journal entry by ID.",
            inputSchema={
                "type": "object",
                "properties": {
                    "id": {"type": "integer", "description": "Journal entry ID"}
                },
                "required": ["id"]
            }
        ),

        # ================================================================
        # Game-production tracker (.phyxel/production.json) — no engine needed
        # ================================================================
        Tool(
            name="production",
            description=(
                "Read/update the game-production milestone tracker (.phyxel/production.json) — the "
                "checklist that carries a game to shippable. Ops: 'status' (the stale-first digest: "
                "stage, done/total, NEXT, ordering-critical, focus), 'report' (full ledger + which "
                "required milestones are incomplete), 'set' (update a milestone's status/validated/"
                "feel/note/reason, and/or the project focus/stage), 'validate' (run static L1/L2 "
                "checks on game.json/GAMEPLAN.md — win-trigger wired, world/player present, design "
                "filled — and auto-write validated+status; omit 'milestone' to validate all; ALSO "
                "runs runtime L3/L4 checks — e.g. the world actually renders + player present — when "
                "the engine is running with this project), "
                "'sweep' (durability/regression: re-hash every done milestone's inputs — a changed "
                "game.json/GAMEPLAN self-heals if still valid, else flips to STALE), "
                "'add_milestone'/'remove_milestone' (project-specific milestones), 'advance_stage' "
                "(move to the next production stage). "
                "A milestone is complete when status=done AND validated>=required AND feel in {n/a,"
                "passed}. status: todo|in_progress|done|n/a|blocked|stale (n/a needs a reason). "
                "validated: L0..L4. Project = the loaded project by default; override with 'project'."),
            inputSchema={
                "type": "object",
                "properties": {
                    "op": {"type": "string",
                            "enum": ["status", "report", "set", "validate", "sweep",
                                     "add_milestone", "remove_milestone", "advance_stage"],
                            "description": "The operation to perform."},
                    "milestone": {"type": "string", "description": "Milestone name (set/add/remove)."},
                    "status": {"type": "string",
                               "enum": ["todo", "in_progress", "done", "n/a", "blocked", "stale"],
                               "description": "New milestone status (set)."},
                    "validated": {"type": "string", "enum": ["L0", "L1", "L2", "L3", "L4"],
                                  "description": "Achieved validation depth (set)."},
                    "feel": {"type": "string", "enum": ["n/a", "pending", "passed"],
                             "description": "Axis-C juice-pass state (set), for interactive milestones."},
                    "required": {"type": "string", "enum": ["L0", "L1", "L2", "L3", "L4"],
                                 "description": "Target validation depth (add_milestone; default L1)."},
                    "note": {"type": "string", "description": "Free-form note (set/add_milestone)."},
                    "reason": {"type": "string",
                               "description": "Why a milestone is n/a (required when status=n/a)."},
                    "evidence": {"type": "string", "description": "Proof of validation (set)."},
                    "focus": {"type": "string", "description": "Set the project's one-line focus (set)."},
                    "stage": {"type": "string",
                              "enum": ["concept", "vertical_slice", "feature_complete",
                                       "content_complete", "shippable"],
                              "description": "Set/advance the production stage (set/advance_stage)."},
                    "optional": {"type": "boolean",
                                 "description": "Mark an added milestone optional (excluded from %)."},
                    "project": {"type": "string",
                                "description": "Project dir (default: the loaded project / PHYXEL_PROJECT)."}
                },
                "required": ["op"]
            }
        ),
    ]


_VISUAL_TOOLS   = {"screenshot", "get_visual_diagnostic"}
_ORBIT_TOOLS    = {"orbit_screenshots"}
# Tools that build and return list[TextContent] directly (skip json.dumps wrapping)
_CONTENT_TOOLS  = {"inspect_template", "critique_template", "refine_template", "generate_asset", "generate_asset_status"}


@server.call_tool()
async def call_tool(name: str, arguments: dict) -> list:
    """Route tool calls to the engine HTTP API."""
    logger.info(f"Tool call: {name}({json.dumps(arguments, default=str)[:200]})")

    result = await _dispatch_tool(name, arguments)

    if name in _VISUAL_TOOLS:
        return _build_visual_response(result)

    if name in _ORBIT_TOOLS:
        return _build_orbit_response(result)

    if name in _CONTENT_TOOLS:
        return result  # already list[TextContent | ImageContent]

    return [TextContent(type="text", text=json.dumps(result, indent=2))]


# Tools that are safe to call without a project loaded
_NO_PROJECT_TOOLS = {
    "engine_status", "engine_running", "show_engine_window", "build_project", "build_status", "launch_engine",
    "stop_engine", "restart_engine", "clear_engine_logs",
    "project_info", "list_projects", "create_project", "open_project",
    "package_game", "package_game_status",
    # Diagnostics — work in any engine mode (asset editor, anim editor, no project)
    "screenshot", "get_visual_diagnostic", "get_engine_logs",
    "get_render_stats", "engine_timing", "set_log_level", "set_debug_overlay", "orbit_screenshots",
    # Asset generation pipeline — purely Python-side or uses asset editor (port 8091), no project needed
    "generate_template", "generate_asset",
    "launch_asset_editor", "close_asset_editor", "reload_asset_editor",
    "inspect_template", "critique_template", "refine_template",
    "list_generated_templates", "search_templates",
    # Mesh import / Meshy: Python-side, writes into the resolved project dir
    "meshy_import", "meshy_generate", "meshy_job_status", "meshy_balance", "import_character", "convert_video",
    # Catalog browsing is static — must work during menu scenes / before a world loads
    "list_templates",
    # D&D stateless tools — no engine needed
    "roll_dice", "check_dc",
    # Game-production tracker — pure file ops on .phyxel/production.json (resolves its own project)
    "production",
    # Engine guidance + the feedback loop - engine-repo files, no engine needed
    "engine_guide", "engine_feedback", "engine_feedback_status", "reload_mcp_tools",
}


# open_project in flight: tools that need a project wait for it instead of racing the switch
# (a call sent in parallel with open_project used to see "no project" - EndarSpire2 2026-12-22).
_project_open_count = 0
_project_open_idle: asyncio.Event | None = None


def _open_idle_event() -> asyncio.Event:
    global _project_open_idle
    if _project_open_idle is None:
        _project_open_idle = asyncio.Event()
        _project_open_idle.set()
    return _project_open_idle


async def _open_project_guarded(path: str) -> dict:
    global _project_open_count
    ev = _open_idle_event()
    _project_open_count += 1
    ev.clear()
    try:
        return await api_post("/api/projects/open", {"path": path})
    finally:
        _project_open_count -= 1
        if _project_open_count == 0:
            ev.set()


async def _wait_for_project_open(timeout_s: float = 130.0) -> bool:
    """True when no open_project is in flight (waiting up to timeout_s for one to finish)."""
    ev = _open_idle_event()
    if ev.is_set():
        return True
    try:
        await asyncio.wait_for(ev.wait(), timeout_s)
        return True
    except asyncio.TimeoutError:
        return False


def _is_no_project_error(err: str) -> bool:
    """True only for the engine's own answer that no project is open (not timeouts/transients)."""
    return "no project loaded" in err.lower()


async def _check_project_loaded() -> dict | None:
    """Check if a game project is loaded. Returns None if OK, or an error dict."""
    if not await _wait_for_project_open():
        return {"error": "open_project is still running after 130 s; retry when it returns."}
    try:
        result = await api_get("/api/project/info")
        err = str(result.get("error", "")) if isinstance(result, dict) else ""
        if err and not _is_no_project_error(err):
            # project_info runs on the game loop; a busy frame (cinematic, load, long dialogue
            # step) times it out. That is not "no project": retry once, then let the tool run
            # and report its own error instead of a false "No game project is loaded".
            await asyncio.sleep(0.5)
            result = await api_get("/api/project/info")
            err = str(result.get("error", "")) if isinstance(result, dict) else ""
            if err and not _is_no_project_error(err):
                return None
        if err:
            # Confirm before refusing: /api/engine/status (answered off the game loop) names the project the
            # engine holds. EndarSpire2 2026-12-27: tools were refused in a multi-scene world whose project
            # engine_identity matched.
            try:
                es = await api_get("/api/engine/status")
                if isinstance(es, dict) and es.get("loaded_project"):
                    return None
            except Exception:
                pass
            return {
                "error": "No game project is loaded.",
                "hint": (
                    "The engine is running but no project is open. "
                    "You must either:\n"
                    "  1. Launch the engine with --project flag: "
                    "phyxel.exe --project C:\\Users\\jack\\Documents\\PhyxelProjects\\YourProject\n"
                    "  2. Use the 'open_project' tool to open an existing project\n"
                    "  3. Use the 'create_project' tool to create a new project, then open it\n\n"
                    "Without a project loaded, most tools will not work (no world, no entities, no chunks)."
                ),
                "available_projects": "Use the 'list_projects' tool to see available projects."
            }
        return None
    except Exception:
        return None  # Can't reach engine — other errors will surface naturally


async def _resolve_project_dir(args: dict) -> str | None:
    """Resolve the project dir for the production tracker: explicit 'project' arg > PHYXEL_PROJECT
    env (set by phyxel-mcp per project) > the engine's loaded project. None if unresolvable."""
    if args.get("project"):
        return args["project"]
    env = os.environ.get("PHYXEL_PROJECT")
    if env:
        return env
    try:
        info = await api_get("/api/project/info")
        if "error" not in info and info.get("project_dir"):
            return info["project_dir"]
    except Exception:
        pass
    return None


async def _engine_status_for_identity() -> dict | None:
    """GET /api/engine/status with a short timeout; None if the engine is unreachable."""
    try:
        resp = await http_client.get("/api/engine/status", timeout=3.0)
        resp.raise_for_status()
        return resp.json()
    except Exception:
        return None


async def _identity_error() -> dict | None:
    if not EXPECTED_PROJECT or ALLOW_FOREIGN_ENGINE:
        return None
    return engine_identity.check_identity(
        EXPECTED_PROJECT, await _engine_status_for_identity(),
        engine_cwd=PROJECT_ROOT, api_url=ENGINE_API_URL)


def _feedback_home() -> Path:
    """Engine repo whose docs/feedback/ this server writes (PHYXEL_FEEDBACK_HOME: tests only)."""
    return Path(os.environ.get("PHYXEL_FEEDBACK_HOME") or PROJECT_ROOT)


async def _session_project_name() -> str | None:
    """This session's project name: the pinned project, else the engine's loaded project."""
    if EXPECTED_PROJECT:
        return Path(EXPECTED_PROJECT).name
    status = await _engine_status_for_identity()
    loaded = status.get("loaded_project") if isinstance(status, dict) else None
    return Path(loaded).name if loaded else None


async def _engine_identity_report() -> dict:
    status = await _engine_status_for_identity()
    err = engine_identity.check_identity(
        EXPECTED_PROJECT, status, engine_cwd=PROJECT_ROOT, api_url=ENGINE_API_URL)
    loaded = status.get("loaded_project") if isinstance(status, dict) else None
    return {
        "this_project": EXPECTED_PROJECT,
        "pinned": EXPECTED_PROJECT is not None,
        "api_url": ENGINE_API_URL,
        "engine_reachable": status is not None,
        "engine_project": loaded,
        "engine_pid": status.get("pid") if isinstance(status, dict) else None,
        "match": err is None and (EXPECTED_PROJECT is None or loaded is not None),
        "foreign_override": ALLOW_FOREIGN_ENGINE,
        "toolset": TOOLSET,
        **({"problem": err} if err else {}),
    }


async def _dispatch_tool(name: str, args: dict) -> dict:
    """Dispatch a tool call to the appropriate API endpoint."""

    if not toolsets.allowed(name, TOOLSET):
        return toolsets.refusal(name, TOOLSET)

    if name == "engine_identity":
        return await _engine_identity_report()

    if name == "engine_guide":
        return engine_guide.guide(PROJECT_ROOT, args.get("topic"))

    if name == "reload_mcp_tools":
        return await _reload_mcp_tools()

    if name == "run_acceptance":
        return await _run_acceptance(args)

    if name in ("engine_feedback", "engine_feedback_status"):
        project = args.get("project") or await _session_project_name()
        if name == "engine_feedback":
            try:
                entry = feedback_inbox.append(_feedback_home(), project or "unknown",
                                              str(args.get("type", "")), str(args.get("text", "")))
            except ValueError as e:
                return {"error": str(e)}
            return {"success": True, "project": project, **entry,
                    "next": "the engine-dev session triages the inbox; poll engine_feedback_status"}
        res = feedback_inbox.status(_feedback_home(), project,
                                    include_all=bool(args.get("all_projects")))
        if args.get("status"):
            res["entries"] = [e for e in res["entries"] if e["status"] == args["status"]]
        return res

    # A project-pinned session only drives its own engine (see engine_identity.py).
    if name not in engine_identity.LOCAL_TOOLS:
        ident_err = await _identity_error()
        if ident_err is not None:
            return ident_err

    # Check that a project is loaded for tools that need one
    if name not in _NO_PROJECT_TOOLS:
        project_err = await _check_project_loaded()
        if project_err is not None:
            return project_err

    # --- Game-production tracker (pure file ops on .phyxel/production.json; no engine) ---
    if name == "production":
        project_dir = await _resolve_project_dir(args)
        if not project_dir:
            return {"error": "no project resolved — pass 'project', set PHYXEL_PROJECT, or load a "
                             "project (open_project / launch_engine --project)"}
        try:
            res = production_tracker.handle(args.get("op"), project_dir, args)
        except (FileNotFoundError, ValueError) as e:
            return {"error": str(e)}
        # Runtime (L3/L4) validation pass: for op=validate, if the engine is running with THIS
        # project, drive it to confirm milestones functionally (e.g. the world actually renders)
        # and merge the upgrades into the response.
        if args.get("op") == "validate" and isinstance(res, dict):
            try:
                import production_runtime
                loop = asyncio.get_event_loop()
                rt = await loop.run_in_executor(
                    None, production_runtime.run, project_dir, ENGINE_API_URL, args.get("milestone"))
                res["runtime"] = rt
                if rt.get("ran") and rt.get("upgraded"):
                    fresh = production_tracker.load(project_dir)
                    res["digest"] = production_tracker.op_status(project_dir, fresh)["digest"]
            except Exception as e:
                res["runtime"] = {"ran": False, "error": str(e)}
        return res

    # --- Status & State ---
    if name == "engine_status":
        status = await api_get("/api/status")
        # Enrich with project info so the caller knows the full state
        project = await api_get("/api/project/info")
        _load = status.get("load") if isinstance(status, dict) else None
        _loading = isinstance(_load, dict) and bool(_load.get("active"))
        _perr = str(project.get("error", "")) if isinstance(project, dict) else ""
        # The game loop must also be servicing calls NOW (heartbeat from /api/status, off the loop): a load that has
        # ended can still leave multi-second frames, during which game-loop calls expire (feedback 2026-12-29 skytest).
        _gl = status.get("game_loop") if isinstance(status, dict) else None
        _gl_busy = isinstance(_gl, dict) and _gl.get("responsive") is False
        status["ready"] = "error" not in project and not _loading and not _gl_busy
        if _gl_busy and not _loading:
            status["not_ready_reason"] = (
                f"game loop busy: {_gl.get('ms_since_last_tick')} ms since it last took commands, last gap "
                f"{_gl.get('last_tick_gap_ms')} ms; calls through the game loop may expire. Re-check.")
        if "error" not in project:
            status["project"] = project
        elif _loading or _looks_like_busy(_perr):
            # The game loop is busy (a load holds it): the project state is UNKNOWN, not "none" (feedback 2026-12-29
            # skytest: "No game project is loaded" was printed mid-load, beside load.active:true).
            status["project"] = None
            status["project_warning"] = (
                "Project state UNKNOWN: the game loop is busy" +
                (f" loading '{_load.get('definition')}' ({_load.get('phase')} {_load.get('done')}/{_load.get('total')})"
                 if _loading else "") + ". Not ready; re-check until ready is true.")
        else:
            status["project"] = None
            status["project_warning"] = (
                "No game project is loaded. The engine is in project-selector mode. "
                "Use 'launch_engine' with args: [\"--project\", \"<path>\"] "
                "or call 'open_project' to load a project before using other tools."
            )
        return status

    elif name == "get_world_state":
        return await api_get("/api/state")

    elif name == "get_camera":
        return await api_get("/api/camera")

    # --- Entity Management ---
    elif name == "list_entities":
        return await api_get("/api/entities")

    elif name == "get_entity":
        return await api_get(f"/api/entity/{args['id']}")

    elif name == "spawn_entity":
        body: dict[str, Any] = {
            "type": args["type"],
            "position": {"x": args["x"], "y": args["y"], "z": args["z"]}
        }
        if "id" in args:
            body["id"] = args["id"]
        if "animFile" in args:
            body["animFile"] = args["animFile"]
        return await api_post("/api/entity/spawn", body)

    elif name == "move_entity":
        return await api_post("/api/entity/move", {
            "id": args["id"],
            "position": {"x": args["x"], "y": args["y"], "z": args["z"]}
        })

    elif name == "remove_entity":
        return await api_post("/api/entity/remove", {"id": args["id"]})

    # --- Voxel World ---
    elif name == "place_voxel":
        body = {"x": args["x"], "y": args["y"], "z": args["z"]}
        for k in ("material", "units", "size"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/world/voxel", body)

    elif name == "remove_voxel":
        body = {"x": args["x"], "y": args["y"], "z": args["z"]}
        for k in ("units", "size"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/world/voxel/remove", body)

    elif name == "query_voxel":
        return await api_get("/api/world/voxel", {
            "x": str(args["x"]), "y": str(args["y"]), "z": str(args["z"])
        })

    elif name == "place_voxels_batch":
        body = {"voxels": args["voxels"]}
        if "units" in args:
            body["units"] = args["units"]
        return await api_post("/api/world/voxel/batch", body)

    # --- Templates ---
    elif name == "list_templates":
        return await api_get("/api/templates")

    elif name == "spawn_template":
        body = {
            "name": args["name"],
            "position": {"x": args["x"], "y": args["y"], "z": args["z"]},
            "static": args.get("static", True)
        }
        if "rotation" in args:
            body["rotation"] = args["rotation"]
        if "parent_id" in args:
            body["parent_id"] = args["parent_id"]
        for k in ("snap", "strict_grounding", "grounding_tolerance", "allow_floating", "dry_run"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/world/template", body)

    # --- Structures ---
    elif name == "build_structure":
        return await api_post("/api/structure/build", args)

    # --- WorldForge (docs/WorldForge.md) ---
    elif name == "worldforge_plan":
        return await api_post("/api/worldforge/plan", args)

    elif name == "worldforge_apply":
        return await api_post("/api/worldforge/apply", args)

    elif name == "worldforge_build":
        return await api_post("/api/worldforge/build", args)

    elif name == "worldforge_status":
        return await api_get("/api/worldforge/status")

    elif name == "worldforge_map":
        step = args.get("step", 4)
        return await api_get(f"/api/worldforge/map?step={step}")

    elif name == "worldforge_minimap":
        from urllib.parse import urlencode
        q = urlencode({k: v for k, v in args.items()
                       if k in ("px", "x", "z", "radius", "filename")})
        return await api_get(f"/api/worldforge/minimap{'?' + q if q else ''}")

    elif name == "list_structure_types":
        return await api_get("/api/structure/types")

    # --- Doors ---
    elif name == "register_door":
        if args.get("motion") == "slide":
            body = {k: args[k] for k in ("motion", "origin", "leaves", "base_rotation", "speed", "id",
                                         "placed_object_id") if k in args}
            return await api_post("/api/door/register", body)
        body: dict[str, Any] = {
            "placed_object_id": args["placed_object_id"],
            "template_name": args["template_name"],
        }
        if "base_rotation" in args:
            body["base_rotation"] = args["base_rotation"]
        if "open_angle" in args:
            body["open_angle"] = args["open_angle"]
        if "swing_speed" in args:
            body["swing_speed"] = args["swing_speed"]
        if "hinge" in args:
            body["hinge"] = args["hinge"]
        if "thickness" in args:
            body["thickness"] = args["thickness"]
        return await api_post("/api/door/register", body)

    elif name == "toggle_door":
        return await api_post("/api/door/toggle", {"placed_object_id": args["placed_object_id"]})

    elif name == "open_door":
        return await api_post("/api/door/open", {"placed_object_id": args["placed_object_id"]})

    elif name == "close_door":
        return await api_post("/api/door/close", {"placed_object_id": args["placed_object_id"]})

    elif name == "list_paths":
        return await api_get("/api/paths")
    elif name == "validate_path_clearance":
        body = {"path": args.get("path", {}), "body": args.get("body", {})}
        if "sample_hz" in args:
            body["sample_hz"] = args["sample_hz"]
        return await api_post("/api/paths/clearance", body)
    elif name == "path_control":
        return await api_post("/api/paths/control", {"op": args.get("op", ""), "id": args.get("id", "")})

    elif name == "list_doors":
        return await api_get("/api/doors")

    elif name == "decals":
        op = args.get("op", "list")
        if op == "list":
            return await api_get("/api/decals")
        if op == "add":
            return await api_post("/api/decals/add", args.get("decal", {}))
        if op == "remove":
            return await api_post("/api/decals/remove", {"id": args.get("id", "")})
        return {"success": False, "error": "op must be list, add or remove"}

    elif name == "ambient_vfx":
        action = args.get("action", "list")
        if action == "list":
            return await api_post("/api/rpg/ambient_vfx", {})
        body = {k: args[k] for k in ("id", "active") if k in args}
        return await api_post(f"/api/rpg/ambient_vfx/{action}", body)

    elif name == "ambient_emitters":
        action = args.get("action", "list")
        if action == "list":
            return await api_post("/api/rpg/ambient_emitters", {})
        body = {k: args[k] for k in ("id", "active") if k in args}
        return await api_post(f"/api/rpg/ambient_emitters/{action}", body)

    elif name == "loot_containers":
        action = args.get("action", "list")
        if action == "list":
            return await api_post("/api/rpg/loot_containers", {})
        return await api_post(f"/api/rpg/loot_containers/{action}", {"id": args.get("id", "")})

    elif name == "set_door_lock":
        door = args.get("door_id") or args.get("placed_object_id")
        if not door:
            return {"error": "set_door_lock needs door_id (the game.json door id) or placed_object_id"}
        body = {
            "door_id": door,
            "locked": args["locked"],
        }
        if "key_item_id" in args:
            body["key_item_id"] = args["key_item_id"]
        return await api_post("/api/door/lock", body)

    elif name == "unregister_door":
        return await api_post("/api/door/unregister", {"placed_object_id": args["placed_object_id"]})

    # --- Camera ---
    elif name == "set_camera":
        body: dict[str, Any] = {}
        if "x" in args or "y" in args or "z" in args:
            body["position"] = {
                "x": args.get("x", 0),
                "y": args.get("y", 0),
                "z": args.get("z", 0)
            }
        if "yaw" in args:
            body["yaw"] = args["yaw"]
        if "pitch" in args:
            body["pitch"] = args["pitch"]
        if "mode" in args:
            body["mode"] = args["mode"]
        if "control_scheme" in args:
            body["control_scheme"] = args["control_scheme"]
        return await api_post("/api/camera", body)

    # --- Synthetic input injection ---
    elif name == "inject_input":
        body: dict[str, Any] = {}
        if args.get("release_all"):
            body["release_all"] = True
        else:
            if "keys" in args:
                body["keys"] = args["keys"]
            if "mouse" in args:
                body["mouse"] = args["mouse"]
            if "hold" in args:
                body["hold"] = args["hold"]
        return await api_post("/api/input/inject", body)

    # --- Scripting ---
    elif name == "run_script":
        return await api_post("/api/script", {"code": args["code"]})

    # --- Region Fill ---
    elif name == "fill_region":
        body: dict[str, Any] = {
            "x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
            "x2": args["x2"], "y2": args["y2"], "z2": args["z2"]
        }
        if "material" in args:
            body["material"] = args["material"]
        if "hollow" in args:
            body["hollow"] = args["hollow"]
        if "replace" in args:
            body["replace"] = args["replace"]
        if "units" in args:
            body["units"] = args["units"]
        # Route through the JobSystem worker thread so the engine keeps rendering.
        return await submit_job_and_wait("fill_region", body)

    # --- Materials ---
    elif name == "list_materials":
        return await api_get("/api/materials")

    elif name == "add_material":
        body = {"name": args["name"]}
        if "emissive" in args:
            body["emissive"] = args["emissive"]
        if "physics" in args:
            body["physics"] = args["physics"]
        return await api_post("/api/materials/add", body)

    elif name == "remove_material":
        return await api_post("/api/materials/remove", {"name": args["name"]})

    elif name == "save_materials":
        body = {}
        if "path" in args:
            body["path"] = args["path"]
        return await api_post("/api/materials/save", body)

    elif name == "reload_atlas":
        return await api_post("/api/atlas/reload", {})

    # --- Chunk Info ---
    elif name == "get_chunk_info":
        return await api_get("/api/world/chunks")

    # --- Entity Update ---
    elif name == "update_entity":
        body: dict[str, Any] = {"id": args["id"]}
        # Build position if any coord given
        if any(k in args for k in ("x", "y", "z")):
            body["position"] = {
                "x": args.get("x", 0), "y": args.get("y", 0), "z": args.get("z", 0)
            }
        # Build rotation if any quat component given
        if any(k in args for k in ("rotation_w", "rotation_x", "rotation_y", "rotation_z")):
            body["rotation"] = {
                "w": args.get("rotation_w", 1), "x": args.get("rotation_x", 0),
                "y": args.get("rotation_y", 0), "z": args.get("rotation_z", 0)
            }
        # Build scale if any component given
        if any(k in args for k in ("scale_x", "scale_y", "scale_z")):
            body["scale"] = {
                "x": args.get("scale_x", 1), "y": args.get("scale_y", 1), "z": args.get("scale_z", 1)
            }
        # Build debugColor if any component given
        if any(k in args for k in ("color_r", "color_g", "color_b", "color_a")):
            body["debugColor"] = {
                "r": args.get("color_r", 1), "g": args.get("color_g", 1),
                "b": args.get("color_b", 1), "a": args.get("color_a", 1)
            }
        return await api_post("/api/entity/update", body)

    # --- Screenshot / Visual Diagnostics ---
    elif name == "screenshot":
        return await api_get("/api/screenshot")

    elif name == "get_visual_diagnostic":
        return await _get_visual_diagnostic(args)

    elif name == "orbit_screenshots":
        return await _orbit_screenshots(args)

    elif name == "set_debug_overlay":
        overlay = args.get("overlay", "none")
        return await _set_overlay(overlay)

    elif name == "get_engine_logs":
        return _read_engine_logs(
            lines=args.get("lines", 50),
            module=args.get("module"),
            level=args.get("level")
        )

    elif name == "set_log_level":
        return await api_post("/api/logs/level", {
            "module": args.get("module", "global"),
            "level":  args.get("level", "info")
        })

    elif name == "get_render_stats":
        return await api_get("/api/render/stats")

    elif name == "engine_timing":
        return await api_get("/api/debug/engine_timing")

    # --- Region Scan ---
    elif name == "scan_region":
        return await api_get("/api/world/scan", {
            "x1": str(args["x1"]), "y1": str(args["y1"]), "z1": str(args["z1"]),
            "x2": str(args["x2"]), "y2": str(args["y2"]), "z2": str(args["z2"])
        })

    # --- Region Clear ---
    elif name == "clear_region":
        # Route through the JobSystem worker thread so the engine keeps rendering.
        body = {"x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
                "x2": args["x2"], "y2": args["y2"], "z2": args["z2"]}
        if "units" in args:
            body["units"] = args["units"]
        return await submit_job_and_wait("clear_region", body)

    # --- World Save ---
    elif name == "save_world":
        body: dict[str, Any] = {}
        if "all" in args:
            body["all"] = args["all"]
        return await api_post("/api/world/save", body)

    # --- Scene Management ---
    elif name == "list_scenes":
        return await api_get("/api/scenes")

    elif name == "get_active_scene":
        return await api_get("/api/scene/active")

    elif name == "transition_scene":
        target = args["scene_id"]
        started = await api_post("/api/scene/transition", {"scene_id": target})
        if not isinstance(started, dict) or not started.get("success") or not args.get("wait", True):
            return started
        # The transition is asynchronous and a failed load used to leave the old scene active behind a "success"
        # (EndarSpire2 2026-12-27). Wait for it to settle and report what actually happened. While the target loads,
        # the game loop is busy and status requests expire: keep polling.
        import time, asyncio as _aio
        deadline = time.monotonic() + float(args.get("timeout", 300))
        last = None
        while time.monotonic() < deadline:
            await _aio.sleep(1.0)
            st = await api_get("/api/scene/active")
            if not isinstance(st, dict) or st.get("expired") or "error" in st and "id" not in st:
                continue
            last = st
            if st.get("transitioning"):
                continue
            lt = st.get("last_transition") or {}
            if lt.get("to") == target:
                ok = bool(lt.get("success")) and st.get("id") == target
                out = {"success": ok, "scene_id": target, "active_scene": st.get("id"), "load_ms": lt.get("ms")}
                if not ok:
                    out["error"] = lt.get("error") or "the transition ended without activating the target scene"
                return out
            if st.get("id") == target:
                return {"success": True, "scene_id": target, "active_scene": target}
        return {"success": False, "scene_id": target, "error": "timed out waiting for the transition to finish",
                "active_scene": (last or {}).get("id")}

    elif name == "add_scene":
        return await api_post("/api/scene/add", args)

    elif name == "get_scene":
        return await api_get(f"/api/scene/{args['scene_id']}")

    elif name == "update_scene":
        return await api_post("/api/scene/update", args)

    elif name == "remove_scene":
        return await api_post("/api/scene/remove", {
            "scene_id": args["scene_id"]
        })

    elif name == "save_scene_manifest":
        body: dict[str, Any] = {}
        if "path" in args:
            body["path"] = args["path"]
        return await api_post("/api/scene/manifest/save", body)

    # --- Game Menu Element Control ---
    elif name == "get_menu_element":
        return await api_get(f"/api/menu/element/{args['id']}")

    elif name == "set_menu_element":
        return await api_post("/api/menu/element/set", args)

    elif name == "add_menu_element":
        return await api_post("/api/menu/element/add", args)

    elif name == "remove_menu_element":
        return await api_post("/api/menu/element/remove", args)

    elif name == "open_menu_submenu":
        return await api_post("/api/menu/submenu/open", args)

    elif name == "close_menu_submenu":
        return await api_post("/api/menu/submenu/close", {})

    # --- Event Polling ---
    elif name == "poll_events":
        params = {}
        if "cursor" in args:
            params["since"] = str(args["cursor"])
        return await api_get("/api/events", params)

    # --- Snapshots ---
    elif name == "create_snapshot":
        return await api_post("/api/snapshot/create", {
            "name": args["name"],
            "x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
            "x2": args["x2"], "y2": args["y2"], "z2": args["z2"]
        })

    elif name == "restore_snapshot":
        return await api_post("/api/snapshot/restore", {"name": args["name"]})

    elif name == "list_snapshots":
        return await api_get("/api/snapshots")

    elif name == "delete_snapshot":
        return await api_post("/api/snapshot/delete", {"name": args["name"]})

    # --- Undo / Redo ---
    elif name == "undo":
        return await api_post("/api/undo", {})

    elif name == "redo":
        return await api_post("/api/redo", {})

    elif name == "get_undo_status":
        return await api_get("/api/undo/status")

    # --- Placed Objects ---
    elif name == "list_placed_objects":
        return await api_get("/api/placed_objects")

    elif name == "get_placed_object":
        return await api_get("/api/placed_object", {"id": args["id"]})

    elif name == "remove_placed_object":
        return await api_post("/api/placed_object/remove", {"id": args["id"]})

    elif name == "validate_placed_objects":
        return await api_post("/api/placed_objects/validate", {"repair": args.get("repair", False)})

    elif name == "move_placed_object":
        return await api_post("/api/placed_object/move", {
            "id": args["id"],
            "position": args["position"]
        })

    elif name == "rotate_placed_object":
        return await api_post("/api/placed_object/rotate", {
            "id": args["id"],
            "rotation": args["rotation"]
        })

    elif name == "get_objects_at":
        return await api_get("/api/placed_objects/at", {
            "x": str(args["x"]), "y": str(args["y"]), "z": str(args["z"])
        })

    elif name == "set_object_parent":
        return await api_post("/api/placed_object/set_parent", {
            "id": args["id"],
            "parent_id": args["parent_id"]
        })

    elif name == "get_object_children":
        return await api_get("/api/placed_object/children", {
            "id": args.get("id", "")
        })

    elif name == "get_object_tree":
        return await api_get("/api/placed_object/tree", {
            "id": args["id"]
        })

    # --- Dynamic Furniture ---
    elif name == "activate_furniture":
        body = {"id": args["id"]}
        for key in ("impulse_x", "impulse_y", "impulse_z",
                     "contact_x", "contact_y", "contact_z"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/furniture/activate", body)

    elif name == "deactivate_furniture":
        body = {"id": args["id"]}
        if "restore_original" in args:
            body["restore_original"] = args["restore_original"]
        return await api_post("/api/furniture/deactivate", body)

    elif name == "list_dynamic_furniture":
        return await api_get("/api/furniture/list")

    elif name == "shatter_furniture":
        body = {"id": args["id"]}
        if "force" in args:
            body["force"] = args["force"]
        if "contact_x" in args:
            body["contact_x"] = args["contact_x"]
        if "contact_y" in args:
            body["contact_y"] = args["contact_y"]
        if "contact_z" in args:
            body["contact_z"] = args["contact_z"]
        return await api_post("/api/furniture/shatter", body)

    # --- Clipboard ---
    elif name == "copy_region":
        return await api_post("/api/clipboard/copy", {
            "x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
            "x2": args["x2"], "y2": args["y2"], "z2": args["z2"]
        })

    elif name == "paste_region":
        body = {"x": args["x"], "y": args["y"], "z": args["z"]}
        if "rotate" in args:
            body["rotate"] = args["rotate"]
        return await api_post("/api/clipboard/paste", body)

    elif name == "get_clipboard":
        return await api_get("/api/clipboard")

    elif name == "move_region":
        body = {
            "x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
            "x2": args["x2"], "y2": args["y2"], "z2": args["z2"],
            "dx": args["dx"], "dy": args["dy"], "dz": args["dz"]
        }
        if "rotate" in args:
            body["rotate"] = args["rotate"]
        return await api_post("/api/world/move_region", body)

    # --- World Generation ---
    elif name == "generate_world":
        body: dict[str, Any] = {"type": args["type"]}
        if "seed" in args:
            body["seed"] = args["seed"]
        if "chunks" in args:
            body["chunks"] = args["chunks"]
        if "from" in args:
            body["from"] = args["from"]
        if "to" in args:
            body["to"] = args["to"]
        if "params" in args:
            body["params"] = args["params"]
        # Route through the JobSystem worker thread so the engine keeps rendering.
        return await submit_job_and_wait("generate_world", body)

    # --- Template Generation (BlockSmith) ---
    elif name == "generate_template":
        import subprocess as _sp
        # Enhance prompt in-process (avoids litellm hanging in child process)
        gen_prompt = args["prompt"]
        if args.get("enhance_prompt", False) or args.get("image"):
            _ep_prompt = gen_prompt
            _ep_model  = args.get("model", "anthropic/claude-sonnet-4-20250514")
            _ep_image  = args.get("image")
            gen_prompt = await asyncio.get_event_loop().run_in_executor(
                None, lambda: _enhance_prompt_inprocess(_ep_prompt, _ep_model, _ep_image)
            )
        cmd = [
            sys.executable,
            os.path.join(os.path.dirname(os.path.dirname(__file__)), "..", "tools", "blocksmith_generate.py"),
            gen_prompt,
            "--name", args["name"],
            "--material", args.get("material", "Wood"),
            "--size", str(args.get("size", 3.0)),
            "--json",
        ]
        if args.get("force", False):
            cmd.append("--force")
        if args.get("native", False):
            cmd.append("--native")
        if args.get("image"):
            cmd += ["--image", args["image"]]
        # Note: --enhance-prompt NOT passed — already enhanced above
        result = _sp.run(cmd, capture_output=True, text=True, timeout=180)
        if result.returncode != 0:
            return {"success": False, "error": result.stderr.strip() or "Generation failed"}
        try:
            gen_result = json.loads(result.stdout.strip().split("\n")[-1])
        except json.JSONDecodeError:
            return {"success": False, "error": f"Failed to parse output: {result.stdout}"}

        if args.get("auto_inspect", False) and gen_result.get("success"):
            inspect_content = await _inspect_template({
                "template_name": args["name"],
            })
            return [TextContent(type="text", text=json.dumps(gen_result))] + inspect_content

        return gen_result

    elif name == "search_templates":
        catalog_path = os.path.join(os.path.dirname(os.path.dirname(__file__)), "..", "resources", "templates", "template_catalog.json")
        if not os.path.exists(catalog_path):
            return {"results": [], "message": "No catalog found"}
        with open(catalog_path, "r", encoding="utf-8") as f:
            catalog = json.load(f)
        query = str(args.get("query") or "").lower()
        results = []
        # Catalog fields can be null (feedback 2026-12-17: '"NoneType" object has no attribute lower' on every
        # query); match the name and every text field that is present.
        for name_key, info in catalog.items():
            if not isinstance(info, dict):
                continue
            hay = [name_key] + [info.get(k) for k in ("display_name", "description", "prompt", "category", "file")]
            if any(query in str(h).lower() for h in hay if h):
                results.append({"name": name_key, **info})
        return {"results": results, "count": len(results)}

    elif name == "list_generated_templates":
        catalog_path = os.path.join(os.path.dirname(os.path.dirname(__file__)), "..", "resources", "templates", "template_catalog.json")
        if not os.path.exists(catalog_path):
            return {"templates": [], "count": 0}
        with open(catalog_path, "r", encoding="utf-8") as f:
            catalog = json.load(f)
        templates = [{"name": k, **v} for k, v in catalog.items()]
        return {"templates": templates, "count": len(templates)}

    # build_building (BlockSmith LLM buildings) was REMOVED — use build_structure
    # (schema v2) / build_settlement: the engine's procedural generators, not an LLM.

    # --- Template Save ---
    elif name == "save_template":
        return await api_post("/api/template/save", {
            "name": args["name"],
            "x1": args["x1"], "y1": args["y1"], "z1": args["z1"],
            "x2": args["x2"], "y2": args["y2"], "z2": args["z2"]
        })

    # --- NPC Management ---
    elif name == "spawn_npc":
        body: dict[str, Any] = {"name": args["name"]}
        if "pinned" in args:
            body["pinned"] = args["pinned"]
        if "race" in args:
            body["race"] = args["race"]
        if "appearance" in args:
            body["appearance"] = args["appearance"]
        if "animationMapping" in args:
            body["animationMapping"] = args["animationMapping"]
        if "animFile" in args:
            body["animFile"] = args["animFile"]
        if "position" in args:
            body["position"] = args["position"]
        if "behavior" in args:
            body["behavior"] = args["behavior"]
        if "waypoints" in args:
            body["waypoints"] = args["waypoints"]
        if "walkSpeed" in args:
            body["walkSpeed"] = args["walkSpeed"]
        if "waitTime" in args:
            body["waitTime"] = args["waitTime"]
        for key in ("weapon", "faction", "monsterId", "role", "driveMode"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/npc/spawn", body)

    elif name == "spawn_encounter":
        body = {"monsters": args["monsters"], "position": args["position"]}
        if "radius" in args:
            body["radius"] = args["radius"]
        if "faction" in args:
            body["faction"] = args["faction"]
        return await api_post("/api/encounter/spawn", body)

    elif name == "remove_npc":
        return await api_post("/api/npc/remove", {"name": args["name"]})

    elif name == "list_npcs":
        return await api_get("/api/npcs")

    elif name == "set_npc_behavior":
        body = {"name": args["name"], "behavior": args["behavior"]}
        for k in ("waypoints", "walkSpeed", "waitTime", "faction", "weapon", "aggro_range",
                  "preferred_range", "fire_cooldown"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/npc/behavior", body)

    elif name == "get_npc_appearance":
        return await api_get(f"/api/npc/appearance?name={args['name']}")

    elif name == "set_npc_appearance":
        return await api_post("/api/npc/appearance", {
            "name": args["name"], "appearance": args["appearance"]
        })

    # --- Dialogue & Speech Bubbles ---
    elif name == "set_npc_dialogue":
        return await api_post("/api/npc/dialogue", {
            "name": args["name"], "tree": args["tree"]
        })

    elif name == "start_dialogue":
        return await api_post("/api/dialogue/start", {
            "npc": args["npc"], "tree": args["tree"]
        })

    elif name == "end_dialogue":
        return await api_post("/api/dialogue/end", {})

    elif name == "say_bubble":
        body = {"entityId": args["entityId"], "text": args["text"]}
        if "duration" in args:
            body["duration"] = args["duration"]
        return await api_post("/api/speech/say", body)

    elif name == "get_dialogue_state":
        return await api_get("/api/dialogue/state")

    elif name == "advance_dialogue":
        return await api_post("/api/dialogue/advance", {})

    elif name == "select_dialogue_choice":
        return await api_post("/api/dialogue/choice", {"index": args["index"]})

    elif name == "load_dialogue_file":
        body: dict[str, Any] = {"filename": args["filename"]}
        if "npc" in args:
            body["npc"] = args["npc"]
        return await api_post("/api/dialogue/load", body)

    elif name == "list_dialogue_files":
        return await api_get("/api/dialogue/files")

    # --- Story System ---
    elif name == "story_get_state":
        return await api_get("/api/story/state")

    elif name == "story_list_characters":
        return await api_get("/api/story/characters")

    elif name == "story_get_character":
        return await api_get(f"/api/story/character/{args['id']}")

    elif name == "story_list_arcs":
        return await api_get("/api/story/arcs")

    elif name == "story_get_arc":
        return await api_get(f"/api/story/arc/{args['id']}")

    elif name == "story_get_world":
        return await api_get("/api/story/world")

    elif name == "story_load_world":
        return await api_post("/api/story/load", {"definition": args["definition"]})

    elif name == "story_add_character":
        return await api_post("/api/story/character/add", args)

    elif name == "story_remove_character":
        return await api_post("/api/story/character/remove", {"id": args["id"]})

    elif name == "story_trigger_event":
        body: dict[str, Any] = {"type": args["type"]}
        if "data" in args:
            body["data"] = args["data"]
        if "location" in args:
            body["location"] = args["location"]
        if "participants" in args:
            body["participants"] = args["participants"]
        return await api_post("/api/story/event", body)

    elif name == "story_add_arc":
        return await api_post("/api/story/arc/add", args)

    elif name == "story_set_variable":
        return await api_post("/api/story/variable", {
            "name": args["name"], "value": args["value"]
        })

    elif name == "story_set_agency":
        return await api_post("/api/story/agency", {
            "id": args["id"], "level": args["level"]
        })

    elif name == "story_add_knowledge":
        body = {"characterId": args["characterId"], "fact": args["fact"]}
        if "category" in args:
            body["category"] = args["category"]
        return await api_post("/api/story/knowledge", body)

    # --- Game Definition (AI Game Development) ---

    elif name == "load_game_definition":
        return await api_post_async("/api/game/load_definition", args)

    elif name == "export_game_definition":
        return await api_get("/api/game/export_definition")

    elif name == "validate_game_definition":
        definition = args.get("definition", args)
        return await api_post("/api/game/validate_definition", definition)

    elif name == "create_game_npc":
        return await api_post("/api/game/create_npc", args)

    elif name == "define_character":
        profile = args.get("profile")
        if not profile:
            prompt = (args.get("prompt") or "").strip()
            if not prompt:
                return {"error": "define_character needs either 'profile' (a CharacterProfile dict) "
                                 "or 'prompt' (a natural-language character description)."}
            profile = await _generate_character_profile(
                args["name"], prompt, args.get("role", ""), args.get("agency", "guided"))
            if "error" in profile:
                return profile
        npc_def = _build_character_npc_def(args, profile)
        created = await api_post("/api/game/create_npc", npc_def)
        return {"created": created, "profile": profile, "npc_definition": npc_def}

    # --- Game State (Pause, Health, Respawn, Music, Save/Load, Objectives) ---

    elif name == "toggle_pause":
        body = {}
        if "paused" in args:
            body["paused"] = args["paused"]
        return await api_post("/api/game/pause", body)

    elif name == "get_pause_state":
        return await api_get("/api/game/pause")

    elif name == "localization":
        if args.get("locale"):
            return await api_post("/api/localization", {"locale": args["locale"]})
        return await api_get("/api/localization")

    elif name == "ui_widgets":
        return await api_get("/api/ui/widgets", {"interactive_only": "1"} if args.get("interactive_only") else None)

    elif name == "ui_click":
        body = {k: args[k] for k in ("id", "screen", "index", "x", "y", "value") if k in args}
        if "id" not in body and not ("x" in body and "y" in body):
            return {"error": "ui_click needs 'id' (see ui_widgets) or both 'x' and 'y'"}
        return await api_post("/api/ui/click", body)

    elif name == "get_player_health":
        return await api_get("/api/game/health")

    elif name == "get_player_state":
        return await api_post("/api/character/player_state", {})

    elif name == "add_trigger":
        return await api_post("/api/triggers/add", args)

    elif name == "list_triggers":
        return await api_get("/api/triggers")

    elif name == "remove_trigger":
        return await api_post("/api/triggers/remove", {"id": args.get("id", "")})

    elif name == "fire_trigger":
        body: dict[str, Any] = {}
        if "id" in args:
            body["id"] = args["id"]
        if "event" in args:
            body["event"] = args["event"]
        if "data" in args:
            body["data"] = args["data"]
        return await api_post("/api/triggers/fire", body)

    elif name == "get_screen_state":
        return await api_get("/api/screen/state")

    elif name == "damage_player":
        return await api_post("/api/game/health", {
            "action": "damage", "amount": args.get("amount", 10)
        })

    elif name == "heal_player":
        return await api_post("/api/game/health", {
            "action": "heal", "amount": args.get("amount", 10)
        })

    elif name == "kill_player":
        return await api_post("/api/game/health", {"action": "kill"})

    elif name == "revive_player":
        body: dict[str, Any] = {"action": "revive"}
        if "healthPercent" in args:
            body["healthPercent"] = args["healthPercent"]
        return await api_post("/api/game/health", body)

    elif name == "get_respawn_state":
        return await api_get("/api/game/respawn")

    elif name == "set_spawn_point":
        return await api_post("/api/game/respawn", {
            "spawn_point": {"x": args["x"], "y": args["y"], "z": args["z"]}
        })

    elif name == "force_respawn":
        return await api_post("/api/game/respawn", {"force_respawn": True})

    elif name == "get_music_state":
        return await api_get("/api/game/music")

    elif name == "control_music":
        body = {"action": args["action"]}
        if "path" in args:
            body["path"] = args["path"]
        if "volume" in args:
            body["volume"] = args["volume"]
        if "mode" in args:
            body["mode"] = args["mode"]
        return await api_post("/api/game/music", body)

    elif name == "save_player":
        return await api_post("/api/game/save", {k: args[k] for k in ("slot", "name", "screenshot") if k in args})

    elif name == "load_player":
        return await api_post("/api/game/load", {k: args[k] for k in ("slot",) if k in args})

    elif name == "save_slots":
        return await api_post("/api/game/save_slots", {k: args[k] for k in ("action", "slot") if k in args})

    elif name == "get_objectives":
        return await api_get("/api/game/objectives")

    elif name == "add_objective":
        body = {"action": "add", "id": args["id"], "title": args["title"]}
        if "description" in args:
            body["description"] = args["description"]
        if "category" in args:
            body["category"] = args["category"]
        if "priority" in args:
            body["priority"] = args["priority"]
        if "hidden" in args:
            body["hidden"] = args["hidden"]
        return await api_post("/api/game/objectives", body)

    elif name == "complete_objective":
        return await api_post("/api/game/objectives", {
            "action": "complete", "id": args["id"]
        })

    elif name == "fail_objective":
        return await api_post("/api/game/objectives", {
            "action": "fail", "id": args["id"]
        })

    elif name == "remove_objective":
        return await api_post("/api/game/objectives", {
            "action": "remove", "id": args["id"]
        })

    # --- Project Lifecycle ---

    elif name == "build_project":
        return await _build_project(args)

    elif name == "build_status":
        return await _build_status(args)

    elif name == "launch_engine":
        return await _launch_engine(args)

    elif name == "stop_engine":
        return await _stop_engine(float(args.get("grace_seconds", 5.0)))

    elif name == "restart_engine":
        return await _restart_engine(args)

    elif name == "clear_engine_logs":
        return _clear_engine_logs()

    elif name == "launch_asset_editor":
        return await _launch_asset_editor(args)

    elif name == "close_asset_editor":
        return await _close_asset_editor()

    elif name == "reload_asset_editor":
        return await _reload_asset_editor(args)

    elif name == "inspect_template":
        return await _inspect_template(args)

    elif name == "critique_template":
        return await _critique_template(args)

    elif name == "refine_template":
        return await _refine_template(args)

    elif name == "generate_asset":
        if args.get("background", True):
            return _start_generate_asset_job(args)
        return await _generate_asset(args)

    elif name == "generate_asset_status":
        return _generate_asset_status(args.get("job_id"))

    elif name in ("meshy_import", "meshy_generate", "meshy_job_status", "meshy_balance"):
        return await _meshy_tool(name, args)
    elif name == "convert_video":
        project_dir = args.get("project") or await _resolve_project_dir(args)
        if not project_dir:
            return {"error": "no project resolved -- pass 'project', set PHYXEL_PROJECT, or load a project"}
        sys.path.insert(0, str(PROJECT_ROOT / "tools"))
        import convert_video as _cv
        return await asyncio.get_event_loop().run_in_executor(None, lambda: _cv.convert(
            args.get("path", ""), str(project_dir), args.get("name", ""),
            int(args.get("max_width", 1280)), args.get("fps"), int(args.get("quality", 3)),
            bool(args.get("audio", True)), bool(args.get("overwrite", False))))
    elif name == "import_character":
        project_dir = await _resolve_project_dir(args)
        if not project_dir:
            return {"error": "no project resolved -- pass 'project', set PHYXEL_PROJECT, or load a project"}
        try:
            import character_mcp
        except Exception as e:
            return {"error": f"character import unavailable: {type(e).__name__}: {e} (pip install pygltflib numpy pillow)"}
        lines: list = []
        try:
            return await asyncio.get_event_loop().run_in_executor(
                None, lambda: character_mcp.import_character(project_dir, args, log=lines.append))
        except Exception as e:
            return {"error": f"{type(e).__name__}: {e}", "progress": lines[-20:]}

    elif name == "engine_running":
        return await _check_engine_running()

    elif name == "show_engine_window":
        st = await _check_engine_running()
        return engine_spawn.show_window(st.get("pid") or st.get("engine_pid_on_port"))

    elif name == "package_game":
        return await _package_game(args)

    elif name == "package_game_status":
        return _package_game_status(args.get("job_id"), args.get("name"))

    # --- In-Engine Project Build / Run ---

    elif name == "project_info":
        return await api_get("/api/project/info")

    elif name == "build_game":
        return await api_post("/api/project/build", args)

    elif name == "run_game":
        return await api_post("/api/project/run", args)

    # --- Project Management ---

    elif name == "list_projects":
        return await api_get("/api/projects/list")

    elif name == "create_project":
        result = await api_post("/api/projects/create", {"name": args["name"]})
        if "error" in result or not result.get("path"):
            return result
        # The engine only writes engine.json + folders. Link the project too (per-project
        # API port, .phyxel/config.json, .mcp.json, CLAUDE.md, production tracker) so a
        # new Claude session opened in the project folder can drive it straight away.
        try:
            sys.path.insert(0, str(PROJECT_ROOT / "tools" / "phyxel-cli"))
            from phyxel_cli import scaffold as _scaffold
            link = _scaffold.link(Path(result["path"]), genres=args.get("genres") or [])
            result["linked"] = {"port": link["port"], "wrote": link["wrote"]}
        except Exception as e:  # report, never hide: the bare folder still exists
            result["link_error"] = f"{type(e).__name__}: {e} (run `phyxel link` in the project)"
        return result

    elif name == "open_project":
        # Calls that need a project wait for this to return (see _open_project_guarded), so a
        # successful reply means the project answers queries.
        return await _open_project_guarded(args["path"])

    # --- Async Job System ---

    elif name == "submit_job":
        return await api_post("/api/job/submit", {
            "type": args["type"],
            "params": args.get("params", {})
        })

    elif name == "get_job_status":
        job_id = args["job_id"]
        return await api_get(f"/api/job/{job_id}")

    elif name == "list_jobs":
        return await api_get("/api/jobs")

    elif name == "cancel_job":
        job_id = args["job_id"]
        return await api_post(f"/api/job/{job_id}/cancel", {})

    # --- Inventory ---
    elif name == "inventory_screen":
        return await api_post("/api/inventory/screen", {k: args[k] for k in ("open", "toggle") if k in args})
    elif name == "ragdoll":
        return await api_post("/api/entity/ragdoll", dict(args))
    elif name == "equipment_screen":
        return await api_post("/api/equipment/screen", dict(args))
    elif name == "get_inventory":
        return await api_get("/api/inventory")

    elif name == "give_item":
        body = {"material": args["material"], "count": args.get("count", 1)}
        return await api_post("/api/inventory/give", body)

    elif name == "spawn_item":
        body = {"item": args["item"]}
        for k in ("x", "y", "z", "yaw", "velocity"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/items/spawn", body)

    elif name == "drop_item":
        return await api_post("/api/items/drop", {})

    elif name == "take_item":
        body = {"material": args["material"], "count": args.get("count", 1)}
        return await api_post("/api/inventory/take", body)

    elif name == "socket_weapon":
        return await api_post("/api/inventory/socket", {"slot": args["slot"], "socket": args["socket"], "upgrade": args.get("upgrade", "")})
    elif name == "use_item":
        return await api_post("/api/inventory/use", {k: args[k] for k in ("item",) if k in args})

    elif name == "select_hotbar_slot":
        return await api_post("/api/inventory/select", {"slot": args["slot"]})

    elif name == "set_inventory_slot":
        body: dict[str, Any] = {"slot": args["slot"]}
        if "material" in args:
            body["material"] = args["material"]
            body["count"] = args.get("count", 1)
        return await api_post("/api/inventory/set_slot", body)

    elif name == "clear_inventory":
        return await api_post("/api/inventory/clear", {})

    elif name == "set_creative_mode":
        return await api_post("/api/inventory/creative", {"enabled": args["enabled"]})

    # --- Health / Damage ---
    elif name == "damage_entity":
        body = {"id": args["id"], "amount": args["amount"]}
        if "source" in args:
            body["source"] = args["source"]
        return await api_post("/api/entity/damage", body)

    elif name == "heal_entity":
        return await api_post("/api/entity/heal", {"id": args["id"], "amount": args["amount"]})

    elif name == "set_entity_health":
        body: dict[str, Any] = {"id": args["id"]}
        if "health" in args:
            body["health"] = args["health"]
        if "maxHealth" in args:
            body["maxHealth"] = args["maxHealth"]
        if "invulnerable" in args:
            body["invulnerable"] = args["invulnerable"]
        return await api_post("/api/entity/set_health", body)

    elif name == "kill_entity":
        return await api_post("/api/entity/kill", {"id": args["id"]})

    elif name == "revive_entity":
        body = {"id": args["id"]}
        if "healthPercent" in args:
            body["healthPercent"] = args["healthPercent"]
        return await api_post("/api/entity/revive", body)

    # --- Day/Night Cycle ---
    elif name == "get_day_night":
        return await api_get("/api/daynight")

    elif name == "set_day_night":
        body: dict[str, Any] = {}
        for key in ("timeOfDay", "dayNumber", "enabled", "paused", "dayLengthSeconds", "timeScale"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/daynight/set", body)

    elif name == "get_weather":
        return await api_get("/api/weather")

    elif name == "set_weather":
        return await api_post("/api/weather", dict(args))

    # --- Item Registry ---
    elif name == "list_items":
        return await api_get("/api/items")

    elif name == "get_item":
        item_id = args["id"]
        return await api_get(f"/api/items/{item_id}")

    elif name == "simulate_weapon_strike":
        body = {k: args[k] for k in ("context", "count", "seed") if k in args}
        return await api_post(f"/api/items/{args['id']}/strike", body)

    # --- Equipment & Combat ---
    elif name == "get_equipment":
        entity_id = args["entityId"]
        return await api_get(f"/api/entity/{entity_id}/equipment")

    elif name == "equip_item":
        entity_id = args["entityId"]
        body = {"itemId": args["itemId"]}
        if args.get("hand"):
            body["hand"] = args["hand"]
        return await api_post(f"/api/entity/{entity_id}/equip", body)

    elif name == "equip_offhand":
        if "item" in args:
            return await api_post("/api/inventory/offhand", {"item": args["item"]})
        return await api_get("/api/inventory/offhand")

    elif name == "unequip_item":
        entity_id = args["entityId"]
        return await api_post(f"/api/entity/{entity_id}/unequip", {"slot": args["slot"]})

    elif name == "attack":
        body: dict[str, Any] = {"attackerId": args["attackerId"]}
        if "forward" in args:
            body["forward"] = args["forward"]
        if "coneAngle" in args:
            body["coneAngle"] = args["coneAngle"]
        if "knockback" in args:
            body["knockback"] = args["knockback"]
        for key in ("item", "hand"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/combat/attack", body)

    # --- Lighting ---
    elif name == "list_lights":
        return await api_get("/api/lights")

    elif name == "add_point_light":
        body: dict[str, Any] = {"x": args["x"], "y": args["y"], "z": args["z"]}
        if "color" in args:
            body["color"] = args["color"]
        if "intensity" in args:
            body["intensity"] = args["intensity"]
        if "radius" in args:
            body["radius"] = args["radius"]
        if "enabled" in args:
            body["enabled"] = args["enabled"]
        return await api_post("/api/light/point/add", body)

    elif name == "add_spot_light":
        body: dict[str, Any] = {"x": args["x"], "y": args["y"], "z": args["z"]}
        for key in ("dx", "dy", "dz", "intensity", "radius", "inner_cone", "outer_cone", "enabled"):
            if key in args:
                body[key] = args[key]
        if "color" in args:
            body["color"] = args["color"]
        return await api_post("/api/light/spot/add", body)

    elif name == "remove_light":
        return await api_post("/api/light/remove", {"id": args["id"]})

    elif name == "update_light":
        body: dict[str, Any] = {"id": args["id"]}
        for key in ("x", "y", "z", "dx", "dy", "dz", "intensity", "radius",
                     "inner_cone", "outer_cone", "enabled", "color"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/light/update", body)

    elif name == "set_ambient_light":
        return await api_post("/api/ambient", {"strength": args["strength"]})

    # --- VFX ---
    elif name == "spawn_vfx":
        body: dict[str, Any] = {
            "effect": args.get("effect", "fireball"),
            "x": args["x"], "y": args["y"], "z": args["z"],
        }
        return await api_post("/api/vfx/spawn", body)

    elif name == "cast_vfx_projectile":
        body: dict[str, Any] = {
            "effect": args.get("effect", "fireball"),
            "from": args["from"],
            "to": args["to"],
        }
        return await api_post("/api/vfx/projectile", body)

    elif name == "cast_vfx_beam":
        body: dict[str, Any] = {
            "effect": args.get("effect", "eldritch_blast"),
            "from": args["from"],
            "to": args["to"],
        }
        return await api_post("/api/vfx/beam", body)

    elif name == "cast_vfx_field":
        body: dict[str, Any] = {
            "effect": args.get("effect", "shield"),
            "x": args["x"], "y": args["y"], "z": args["z"],
        }
        if "shape" in args:
            body["shape"] = args["shape"]
        return await api_post("/api/vfx/field", body)

    elif name == "cast_test_spell":
        body: dict[str, Any] = {
            "name": args.get("name", "t_firebolt"),
            "from": args["from"],
            "to": args["to"],
        }
        return await api_post("/api/vfx/test_spell", body)

    elif name == "cast_spell":
        body: dict[str, Any] = {
            "spell": args.get("spell", "fireball"),
            "from": args["from"],
            "to": args["to"],
        }
        for k in ("power", "tier", "crit", "range", "destroy", "damage", "damage_radius"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/spell/cast", body)

    elif name == "apply_damage":
        body: dict[str, Any] = {"x": args["x"], "y": args["y"], "z": args["z"]}
        for k in ("radius", "energy", "type", "direction", "support_y", "collapse", "coherent",
                  "shape", "thickness", "radii"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/damage/apply", body)

    # --- Audio ---
    elif name == "list_sounds":
        return await api_get("/api/audio/sounds")

    elif name == "play_sound":
        body: dict[str, Any] = {"file": args["file"]}
        for key in ("volume", "channel", "x", "y", "z"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/audio/play", body)

    elif name == "set_volume":
        return await api_post("/api/audio/volume", {
            "channel": args["channel"],
            "volume": args["volume"]
        })

    # --- Custom UI Menu Management ---
    elif name == "list_menus":
        return await api_get("/api/ui/menus")

    elif name == "create_menu":
        return await api_post("/api/ui/menu", {
            "name": args["name"],
            "definition": args["definition"]
        })

    elif name == "show_menu":
        return await api_post("/api/ui/menu/show", {"name": args["name"]})

    elif name == "hide_menu":
        return await api_post("/api/ui/menu/hide", {"name": args["name"]})

    elif name == "toggle_menu":
        return await api_post("/api/ui/menu/toggle", {"name": args["name"]})

    elif name == "remove_menu":
        return await api_post("/api/ui/menu/remove", {"name": args["name"]})

    # --- Bulk Operations ---
    elif name == "clear_chunk":
        return await api_post("/api/world/clear_chunk", {
            "x": args["x"], "y": args["y"], "z": args["z"]
        })

    elif name == "rebuild_physics":
        body = {}
        if "chunk" in args:
            body["chunk"] = args["chunk"]
        return await api_post("/api/world/rebuild_physics", body)

    elif name == "clear_all_entities":
        return await api_post("/api/entities/clear", {})

    elif name == "reload_game_definition":
        return await api_post("/api/game/reload", {
            "definition": args["definition"]
        })

    elif name == "island_check":
        return await api_get("/api/world/island_check")

    elif name == "get_terrain_height":
        params = {"x": str(args["x"]), "z": str(args["z"])}
        if "max_y" in args:
            params["max_y"] = str(args["max_y"])
        if "min_y" in args:
            params["min_y"] = str(args["min_y"])
        return await api_get("/api/world/terrain_height", params)

    # --- Flora (docs/TreeSystemPlan.md §4): POST /api/flora/<action> with the args as the body ---
    elif name in ("flora_preview", "flora_state", "flora_damage", "flora_plant", "flora_growth",
                  "flora_place_plant", "flora_stand_age", "flora_species"):
        return await api_post("/api/flora/" + name[len("flora_"):], dict(args), timeout=120)

    # --- Water (every water debug route is POST /api/debug/<name> with the args as the body) ---
    elif name in ("water_stats", "water_spans_stored",
                  "water_validate", "water_find_river", "water_table_level", "water_bake_info",
                  "water_waves", "water_look"):
        return await api_post(f"/api/debug/{name}", dict(args), timeout=300)

    # --- Animation Control ---
    elif name == "list_entity_animations":
        return await api_get("/api/animation/list", {"id": args["id"]})

    elif name == "play_entity_animation":
        body = {"id": args["id"]}
        for k in ("animation", "then", "stop"):
            if k in args:
                body[k] = args[k]
        return await api_post("/api/animation/play", body)

    elif name == "animation_record":
        return await api_post("/api/animation/record", {
            "id": args["id"],
            "frames": args.get("frames", 120),
            "seconds": args.get("seconds", 2.0)
        })

    elif name == "animation_validate":
        body = {"id": args["id"]}
        if "authored_speed" in args:
            body["authored_speed"] = args["authored_speed"]
        return await api_post("/api/animation/validate", body)

    elif name == "get_animation_state":
        return await api_get("/api/animation/state", {"id": args["id"]})

    elif name == "get_animation_transitions":
        return await api_get("/api/animation/transitions", {"id": args["id"]})

    elif name == "set_foot_ik":
        return await api_post("/api/debug/foot_ik", {k: v for k, v in args.items() if k in ("id", "enabled", "max_corr_u", "probe_half_width_u", "body_range_u")})

    elif name == "get_animation_grounding":
        return await api_get(f"/api/animation/grounding?id={args['id']}")

    elif name == "set_animation_factors":
        return await api_post("/api/animation/factors", {k: v for k, v in args.items() if k in ("id", "grip", "load", "condition", "mood")})

    elif name == "set_animation_state":
        return await api_post("/api/animation/state", {
            "id": args["id"],
            "state": args["state"]
        })

    elif name == "set_blend_duration":
        return await api_post("/api/animation/blend", {
            "id": args["id"],
            "duration": args["duration"]
        })

    elif name == "reload_entity_animation":
        return await api_post("/api/animation/reload", {
            "id": args["id"],
            "animFile": args["animFile"]
        })

    elif name == "seek_animation":
        return await api_post("/api/animation/seek", {
            "id": args["id"],
            "time": args["time"]
        })

    elif name == "resume_animation":
        return await api_post("/api/animation/resume", {"id": args["id"]})

    elif name == "bestiary_stage":
        return await api_post("/api/bestiary/stage", args)

    elif name == "bestiary_list":
        return await api_get("/api/bestiary/list")

    elif name == "bestiary_select":
        return await api_post("/api/bestiary/select", args)

    elif name == "bestiary_play":
        return await api_post("/api/bestiary/play", args)

    elif name == "get_bone_positions":
        return await api_get(f"/api/entity/{args['id']}/bones")

    elif name == "get_character_design_constraints":
        archetype = args.get("archetype", "humanoid_normal")
        return await api_get(f"/api/character/design_constraints?archetype={archetype}")

    elif name == "sit_character":
        body = {"entity_id": args["entity_id"], "object_id": args["object_id"]}
        if "point_id" in args:
            body["point_id"] = args["point_id"]
        return await api_post("/api/interaction/sit", body)

    elif name == "can_interact":
        body = {"entity_id": args["entity_id"], "object_id": args["object_id"]}
        if "point_id" in args:
            body["point_id"] = args["point_id"]
        if "kind" in args:
            body["kind"] = args["kind"]
        return await api_post("/api/interaction/can_interact", body)

    elif name == "find_fitting_seat":
        body = {"entity_id": args["entity_id"]}
        if "radius" in args:
            body["radius"] = args["radius"]
        if "position" in args:
            body["position"] = args["position"]
        return await api_post("/api/interaction/find_seat", body)

    elif name == "stand_up_character":
        return await api_post("/api/interaction/stand_up", {"entity_id": args["entity_id"]})

    elif name == "set_interaction_profile":
        body = {
            "archetype":    args.get("archetype", "humanoid_normal"),
            "template_name": args["template_name"],
            "point_id":     args.get("point_id", "seat_0"),
        }
        for key in ("sit_down_offset", "sitting_idle_offset", "sit_stand_up_offset",
                    "sit_blend_duration", "seat_height_offset"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/interaction/profile", body)

    elif name == "get_interaction_profile":
        return await api_get("/api/interaction/profile", {
            "archetype":     args.get("archetype", "humanoid_normal"),
            "template_name": args["template_name"],
            "point_id":      args.get("point_id", "seat_0"),
        })

    elif name == "ie_sit_preview":
        return await api_post("/api/interaction/ie/sit", {})

    elif name == "ie_stand_preview":
        return await api_post("/api/interaction/ie/stand", {})

    elif name == "ie_preview_state":
        return await api_get("/api/interaction/ie/state")

    elif name == "seek_ie_animation":
        return await api_post("/api/interaction/ie/seek", {
            "clip_name": args["clip_name"],
            "normalized_time": args["normalized_time"]
        })

    elif name == "ie_resume_animation":
        return await api_post("/api/interaction/ie/resume", {})

    elif name == "validate_ie_pose":
        return await api_get("/api/interaction/ie/validate")

    elif name == "validate_ie_animation":
        samples = args.get("samples", 30)
        return await api_get(f"/api/interaction/ie/validate_animation?samples={samples}")

    elif name == "get_npc_blackboard":
        return await api_get(f"/api/npc/{args['name']}/blackboard")

    elif name == "get_npc_perception":
        return await api_get(f"/api/npc/{args['name']}/perception")

    elif name == "set_npc_blackboard":
        return await api_post(f"/api/npc/{args['name']}/blackboard", {
            "key": args["key"],
            "value": args["value"]
        })

    elif name == "get_locations":
        return await api_get("/api/locations")

    elif name == "add_location":
        return await api_post("/api/locations", args)

    elif name == "remove_location":
        return await api_post("/api/locations/remove", args)

    elif name == "get_npc_schedule":
        return await api_get(f"/api/npc/{args['name']}/schedule")

    elif name == "set_npc_schedule":
        payload = {}
        if "role" in args:
            payload["role"] = args["role"]
        if "schedule" in args:
            payload["schedule"] = args["schedule"]
        return await api_post(f"/api/npc/{args['name']}/schedule", payload)

    # --- Social Simulation ---
    elif name == "get_npc_needs":
        return await api_get(f"/api/npc/{args['name']}/needs")

    elif name == "set_npc_needs":
        payload = {}
        if "type" in args:
            payload["type"] = args["type"]
        if "value" in args:
            payload["value"] = args["value"]
        if "needs" in args:
            payload["needs"] = args["needs"]
        return await api_post(f"/api/npc/{args['name']}/needs", payload)

    elif name == "get_npc_relationships":
        npc_name = args.get("name", "")
        if npc_name:
            return await api_get(f"/api/npc/{npc_name}/relationships")
        else:
            return await api_get("/api/relationships")

    elif name == "set_npc_relationship":
        return await api_post("/api/npc/relationship", args)

    elif name == "apply_npc_interaction":
        return await api_post("/api/npc/interaction", args)

    elif name == "get_npc_worldview":
        return await api_get(f"/api/npc/{args['name']}/worldview")

    elif name == "set_npc_belief":
        payload = {"key": args["key"], "value": args["value"]}
        if "confidence" in args:
            payload["confidence"] = args["confidence"]
        return await api_post(f"/api/npc/{args['name']}/belief", payload)

    elif name == "set_npc_opinion":
        payload = {"subject": args["subject"], "sentiment": args["sentiment"]}
        if "reason" in args:
            payload["reason"] = args["reason"]
        return await api_post(f"/api/npc/{args['name']}/opinion", payload)

    # --- AI / LLM ---
    elif name == "get_ai_status":
        return await api_get("/api/ai/status")

    elif name == "configure_ai":
        return await api_post("/api/ai/configure", args)

    elif name == "start_ai_conversation":
        return await api_post("/api/ai/conversation/start", args)

    elif name == "send_ai_message":
        return await api_post("/api/ai/conversation/send", args)

    # -----------------------------------------------------------------------
    # D&D RPG — Stateless dice tools (no engine required)
    # -----------------------------------------------------------------------
    elif name == "roll_dice":
        return _rpg_roll_dice(args)

    elif name == "check_dc":
        return _rpg_check_dc(args)

    # -----------------------------------------------------------------------
    # D&D RPG — Party
    # -----------------------------------------------------------------------
    elif name == "get_party":
        return await api_get("/api/rpg/party")

    elif name == "add_party_member":
        body: dict[str, Any] = {"entity_id": args["entity_id"]}
        if "name" in args:
            body["name"] = args["name"]
        if "level" in args:
            body["level"] = args["level"]
        return await api_post("/api/rpg/party/add", body)

    elif name == "remove_party_member":
        return await api_post("/api/rpg/party/remove", {"entity_id": args["entity_id"]})

    # -----------------------------------------------------------------------
    # D&D RPG — Combat / Initiative
    # -----------------------------------------------------------------------
    elif name == "get_combat_state":
        return await api_get("/api/rpg/combat/state")

    elif name == "start_combat":
        body = {}
        if "participants" in args:
            body["participants"] = args["participants"]
        return await api_post("/api/rpg/combat/start", body)

    elif name == "next_combat_turn":
        return await api_post("/api/rpg/combat/next_turn", {})

    elif name == "end_combat":
        return await api_post("/api/rpg/combat/end", {})

    elif name == "set_initiative":
        return await api_post("/api/rpg/combat/set_initiative", {
            "entity_id": args["entity_id"],
            "value": args["value"]
        })

    # -----------------------------------------------------------------------
    # D&D RPG — World Calendar
    # -----------------------------------------------------------------------
    elif name == "get_world_date":
        return await api_get("/api/rpg/world/date")

    elif name == "advance_world_date":
        return await api_post("/api/rpg/world/advance_date", {"days": args.get("days", 1)})

    elif name == "set_world_date":
        return await api_post("/api/rpg/world/set_date", {"total_days": args["total_days"]})

    # -----------------------------------------------------------------------
    # D&D RPG — Campaign Journal
    # -----------------------------------------------------------------------
    elif name == "add_journal_entry":
        body = {
            "title":   args["title"],
            "content": args.get("content", ""),
            "type":    args.get("type", "WorldEvent"),
        }
        if "day" in args:
            body["day"] = args["day"]
        if "tags" in args:
            body["tags"] = args["tags"]
        return await api_post("/api/rpg/journal/add", body)

    elif name == "get_journal_entries":
        body: dict[str, Any] = {}
        for key in ("type", "tag", "day", "search"):
            if key in args:
                body[key] = args[key]
        return await api_post("/api/rpg/journal/entries", body)

    elif name == "remove_journal_entry":
        return await api_post("/api/rpg/journal/remove", {"id": args["id"]})

    else:
        return {"error": f"Unknown tool: {name}"}


# ============================================================================
# D&D RPG — Stateless Python helpers (no engine required)
# ============================================================================

def _roll_die(sides: int) -> int:
    """Roll a single die with the given number of sides."""
    return random.randint(1, sides)


def _parse_and_roll(expression: str) -> dict:
    """
    Parse a dice expression like '2d6+3' or '1d20' and roll it.
    Returns {"dice": [...], "modifier": int, "total": int, "expression": str}.
    Supports basic NdS[+/-M] format only.
    """
    import re
    expr = expression.strip().lower().replace(" ", "")
    m = re.fullmatch(r"(\d+)d(\d+)([+-]\d+)?", expr)
    if not m:
        # Try bare die like 'd20'
        m2 = re.fullmatch(r"d(\d+)([+-]\d+)?", expr)
        if m2:
            count, sides, mod_str = 1, int(m2.group(1)), m2.group(2) or "+0"
        else:
            return {"error": f"Cannot parse dice expression: {expression}"}
    else:
        count, sides, mod_str = int(m.group(1)), int(m.group(2)), m.group(3) or "+0"

    if sides < 2 or count < 1 or count > 100:
        return {"error": "Invalid dice parameters"}

    modifier = int(mod_str)
    rolls = [_roll_die(sides) for _ in range(count)]
    total = sum(rolls) + modifier
    return {
        "expression": expression,
        "dice":       rolls,
        "modifier":   modifier,
        "total":      total,
        "die_type":   f"d{sides}",
        "count":      count
    }


def _rpg_roll_dice(args: dict) -> dict:
    """Stateless dice roller — implements the roll_dice MCP tool."""
    expression  = args.get("expression", "1d20")
    advantage   = args.get("advantage", False)
    disadvantage = args.get("disadvantage", False)
    count       = max(1, int(args.get("count", 1)))

    if count > 1:
        results = [_parse_and_roll(expression) for _ in range(count)]
        if any("error" in r for r in results):
            return results[0]  # return first error
        return {"rolls": results, "expression": expression, "count": count}

    if advantage and not disadvantage:
        r1 = _parse_and_roll(expression)
        r2 = _parse_and_roll(expression)
        if "error" in r1:
            return r1
        chosen = r1 if r1["total"] >= r2["total"] else r2
        return {**chosen, "advantage": True, "other_roll": r1["total"] if chosen is r2 else r2["total"]}

    if disadvantage and not advantage:
        r1 = _parse_and_roll(expression)
        r2 = _parse_and_roll(expression)
        if "error" in r1:
            return r1
        chosen = r1 if r1["total"] <= r2["total"] else r2
        return {**chosen, "disadvantage": True, "other_roll": r1["total"] if chosen is r2 else r2["total"]}

    return _parse_and_roll(expression)


def _rpg_check_dc(args: dict) -> dict:
    """Stateless DC check — implements the check_dc MCP tool."""
    dc          = int(args.get("dc", 10))
    bonus       = int(args.get("bonus", 0))
    advantage   = args.get("advantage", False)
    disadvantage = args.get("disadvantage", False)

    roll_args = {"expression": "1d20", "advantage": advantage, "disadvantage": disadvantage}
    roll = _rpg_roll_dice(roll_args)
    if "error" in roll:
        return roll

    d20 = roll["dice"][0]
    total = d20 + bonus
    passed = total >= dc
    is_nat20 = d20 == 20
    is_nat1  = d20 == 1

    return {
        "passed":       passed,
        "d20_roll":     d20,
        "bonus":        bonus,
        "total":        total,
        "dc":           dc,
        "margin":       total - dc,
        "natural_20":   is_nat20,
        "natural_1":    is_nat1,
        "advantage":    advantage,
        "disadvantage": disadvantage,
    }


# ============================================================================
# Project Lifecycle Helpers
# ============================================================================

# Resolve project root (parent of scripts/mcp/)
PROJECT_ROOT = Path(__file__).resolve().parent.parent.parent

# Load .env from repo root (gitignored local config)
_env_file = PROJECT_ROOT / ".env"
if _env_file.exists():
    for _line in _env_file.read_text().splitlines():
        _line = _line.strip()
        if _line and not _line.startswith("#") and "=" in _line:
            _k, _, _v = _line.partition("=")
            os.environ.setdefault(_k.strip(), _v.strip())

# Propagate PHYXEL_AI_API_KEY → ANTHROPIC_API_KEY (blocksmith alias)
if os.environ.get("PHYXEL_AI_API_KEY") and not os.environ.get("ANTHROPIC_API_KEY"):
    os.environ["ANTHROPIC_API_KEY"] = os.environ["PHYXEL_AI_API_KEY"]


def _embed_screenshot(path_str: str) -> ImageContent | None:
    """Read a screenshot PNG from disk and return an MCP ImageContent block.

    The engine writes screenshots relative to PROJECT_ROOT (e.g. "screenshots/foo.png").
    Tries the path as-is first, then relative to PROJECT_ROOT.
    """
    candidates = [Path(path_str), PROJECT_ROOT / path_str]
    for p in candidates:
        if p.exists():
            try:
                data = base64.standard_b64encode(p.read_bytes()).decode("ascii")
                return ImageContent(type="image", data=data, mimeType="image/png")
            except Exception as e:
                logger.warning(f"Failed to embed screenshot {p}: {e}")
                return None
    logger.warning(f"Screenshot file not found: {path_str}")
    return None


def _build_visual_response(result: dict) -> list:
    """Build MCP content list for a result that may contain a screenshot path."""
    content: list = [TextContent(type="text", text=json.dumps(result, indent=2))]
    path_str = (
        result.get("path")
        or (result.get("screenshot") or {}).get("path")
    )
    if path_str:
        img = _embed_screenshot(path_str)
        if img:
            content.append(img)
    return content


def _build_orbit_response(result: dict) -> list:
    """Build MCP content list for orbit_screenshots — one ImageContent per view."""
    # Summary text first (strip the bulky base64 blobs from the text block)
    summary = {k: v for k, v in result.items() if k != "screenshots"}
    summary["views_captured"] = [s["view"] for s in result.get("screenshots", [])]
    content: list = [TextContent(type="text", text=json.dumps(summary, indent=2))]
    for shot in result.get("screenshots", []):
        path_str = shot.get("path", "")
        if path_str:
            img = _embed_screenshot(path_str)
            if img:
                # Prepend a label so Claude knows which angle each image is
                content.append(TextContent(type="text", text=f"[{shot['view'].upper()} view]"))
                content.append(img)
    return content

# CMake path (MSVC 2022)
CMAKE_PATH = r"C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"


def _get_cmake():
    """Return cmake executable path."""
    if os.path.exists(CMAKE_PATH):
        return CMAKE_PATH
    # Fallback to PATH
    return "cmake"


# --- Build state (for non-blocking background builds) -----------------------
_BUILD_PROC = None      # subprocess.Popen of the most recent background build
_BUILD_META: dict = {}  # {config, log_path, pid}
_DEFAULT_BUILD_TIMEOUT = 1800  # 30 min; a full reconfigure+build can exceed the old 300s cap


_TARGET_RE = re.compile(r"^[A-Za-z0-9_.-]+$")


def _build_command(config: str, reconfigure: bool, build_exists: bool, targets=None) -> str:
    """Compose the configure(+)build command line, run via `cmd /c`. targets (optional): build only these CMake
    targets (e.g. ["phyxel_tests"] for unit tests, ["phyxel"] for the editor exe) -- a full build also links the
    integration / stress / e2e / sample-game executables. --parallel: MSBuild builds projects concurrently."""
    cmake = _get_cmake()
    steps = []
    if reconfigure or not build_exists:
        steps.append(f'"{cmake}" -B build -S .')
    tgt = ""
    if targets:
        names = [str(x) for x in targets if _TARGET_RE.match(str(x))]
        if names:
            tgt = " --target " + " ".join(names)
    steps.append(f'"{cmake}" --build build --config {config}{tgt} --parallel')
    return " && ".join(steps)


def _tail_file(path: str, max_chars: int = 3500) -> str:
    try:
        return Path(path).read_text(encoding="utf-8", errors="replace")[-max_chars:]
    except Exception:
        return ""


def _run_build_blocking(cmdline: str, timeout: int) -> tuple:
    """Run a build to completion in a worker thread (called via asyncio.to_thread so the
    event loop stays free). Returns (returncode|None, combined_output). On timeout, kills the
    WHOLE process tree (cmd -> cmake -> msbuild -> cl.exe) — otherwise inherited stdout pipes
    keep communicate() blocked far past the timeout (the original hang)."""
    # Pass as a STRING (not a list): on Windows, a list arg gets list2cmdline-escaped,
    # which turns the quotes around the cmake path into \" and breaks `cmd` parsing
    # ("'\"C:\...cmake.exe\"' is not recognized"). As a string, Popen hands it to
    # CreateProcess verbatim; the outer quotes let `cmd /c` strip exactly one layer,
    # leaving the inner quoted cmake path intact.
    proc = subprocess.Popen(
        f'cmd /c "{cmdline}"',
        cwd=str(PROJECT_ROOT),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        out, _ = proc.communicate(timeout=timeout)
        return proc.returncode, out or ""
    except subprocess.TimeoutExpired:
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
        try:
            out, _ = proc.communicate(timeout=15)
        except Exception:
            out = ""
        return None, (out or "") + f"\n[build exceeded {timeout}s — process tree killed]"


async def _build_project(args: dict) -> dict:
    """Build the project using CMake.

    Default: runs to completion OFF the asyncio event loop (the MCP server keeps answering
    other calls / keepalives) and returns the result. With background=true, starts a detached
    build, returns immediately, and the caller polls build_status.
    """
    global _BUILD_PROC, _BUILD_META
    config = args.get("config", "Debug")
    reconfigure = bool(args.get("reconfigure", False))
    background = bool(args.get("background", False))
    timeout = int(args.get("timeout", _DEFAULT_BUILD_TIMEOUT))
    build_dir = PROJECT_ROOT / "build"
    cmdline = _build_command(config, reconfigure, build_dir.exists(), args.get("targets"))

    if background:
        if _BUILD_PROC is not None and _BUILD_PROC.poll() is None:
            return {"success": True, "status": "already_running",
                    "message": "A background build is already running. Poll build_status.",
                    "log_path": _BUILD_META.get("log_path")}
        build_dir.mkdir(parents=True, exist_ok=True)
        log_path = build_dir / "mcp_build.log"
        logf = open(log_path, "wb")  # child writes raw bytes via the file descriptor
        # String (not list) — see _run_build_blocking: a list re-escapes the quoted
        # cmake path and breaks `cmd` parsing.
        proc = subprocess.Popen(
            f'cmd /c "{cmdline}"',
            cwd=str(PROJECT_ROOT),
            stdin=subprocess.DEVNULL,
            stdout=logf,
            stderr=subprocess.STDOUT,
        )
        _BUILD_PROC = proc
        _BUILD_META = {"config": config, "log_path": str(log_path), "pid": proc.pid}
        return {"success": True, "status": "started", "pid": proc.pid,
                "log_path": str(log_path),
                "message": ("Build running in background. Call build_status to check "
                            "progress/result before launch_engine.")}

    # Foreground (default): off the event loop, with a tree-killing timeout.
    rc, out = await asyncio.to_thread(_run_build_blocking, cmdline, timeout)
    out_trimmed = (out or "")[-3500:]
    if rc is None:
        return {"success": False, "timed_out": True, "output": out_trimmed}
    if rc != 0:
        return {"success": False, "output": f"Build failed (exit {rc})\n{out_trimmed}"}
    return {"success": True, "output": out_trimmed}


async def _build_status(args: dict) -> dict:
    """Report the status of the most recent background build."""
    proc = _BUILD_PROC
    if proc is None:
        return {"running": False,
                "message": "No background build has been started this session."}
    rc = proc.poll()
    return {
        "running": rc is None,
        "returncode": rc,
        "success": (rc == 0) if rc is not None else None,
        "config": _BUILD_META.get("config"),
        "pid": _BUILD_META.get("pid"),
        "log_path": _BUILD_META.get("log_path"),
        "log_tail": _tail_file(_BUILD_META.get("log_path", "")),
    }


_LEVEL_ORDER = {"trace": 0, "debug": 1, "info": 2, "warn": 3, "error": 4, "fatal": 5}
_LEVEL_ALIASES = {"warning": "warn", "err": "error", "critical": "fatal", "crit": "fatal"}
_LOG_LEVEL_RE = re.compile(r"^\[[^\]]*\]\s*\[([A-Za-z]+)\]")


def _log_line_level(line: str) -> int:
    """The level of a log record, read from its own level field (the second bracket:
    "[time] [LEVEL] [Module] ..."), never from text elsewhere in the line. -1 = no level."""
    m = _LOG_LEVEL_RE.match(line)
    if not m:
        return -1
    tok = m.group(1).lower()
    return _LEVEL_ORDER.get(_LEVEL_ALIASES.get(tok, tok), -1)


def _read_engine_logs(lines: int = 50, module: str | None = None, level: str | None = None) -> dict:
    """Read tail of phyxel.log, optionally filtered by module name and minimum log level."""
    log_path = _engine_log_path()
    if not log_path.exists():
        return {"error": "phyxel.log not found", "searched": str(log_path)}

    lvl = (level or "").strip().lower()
    lvl = _LEVEL_ALIASES.get(lvl, lvl)
    if lvl and lvl not in _LEVEL_ORDER:
        return {"error": f"unknown level '{level}'",
                "valid_levels": list(_LEVEL_ORDER) + list(_LEVEL_ALIASES)}
    min_level = _LEVEL_ORDER.get(lvl, -1)

    try:
        content = log_path.read_text(encoding="utf-8", errors="replace")
        all_lines = content.splitlines()
        total = len(all_lines)

        filtered = []
        for line in all_lines:
            if module and module.lower() not in line.lower():
                continue
            if min_level >= 0 and _log_line_level(line) < min_level:
                continue
            filtered.append(line)

        result_lines = filtered[-lines:]
        return {
            "log_file":      str(log_path),
            "total_lines":   total,
            "matched_lines": len(filtered),
            "returned":      len(result_lines),
            "filters":       {"module": module, "level": lvl or None},
            "content":       "\n".join(result_lines)
        }
    except Exception as e:
        return {"error": f"Failed to read log: {e}"}


_OVERLAY_MODES = {
    "none":      (-1, False),
    "wireframe": (0,  True),
    "normals":   (1,  True),
    "hierarchy": (2,  True),
    "uv":        (3,  True),
    "emissive":  (4,  True),
}


async def _set_overlay(overlay: str) -> dict:
    mode, enabled = _OVERLAY_MODES.get(overlay, (-1, False))
    return await api_post("/api/debug/overlay", {"enabled": enabled, "mode": mode})


async def _orbit_screenshots(args: dict) -> dict:
    """Capture 6-angle orbit screenshots around a world position."""
    payload: dict = {
        "x":      float(args.get("x", 0)),
        "y":      float(args.get("y", 16)),
        "z":      float(args.get("z", 0)),
        "radius": float(args.get("radius", 4)),
    }
    if "views" in args:
        payload["views"] = args["views"]

    if "timeout_ms" in args:
        payload["timeout_ms"] = int(args["timeout_ms"])
    # The engine bounds the whole orbit (default 20 s, max 60 s); wait a little longer than that.
    wait_s = min(60.0, payload.get("timeout_ms", 20000) / 1000.0) + 10.0
    if "port" in args:
        result = await _api_post_port("/api/orbit-screenshots", payload, int(args["port"]), timeout=wait_s)
    else:
        # This session's engine (PHYXEL_API_PORT / PHYXEL_API_URL), never a hard-coded 8090: a game session on
        # another port used to orbit whatever engine happened to be on 8090 (feedback 2026-12-18).
        result = await api_post("/api/orbit-screenshots", payload, timeout=wait_s)

    if "error" in result:
        return result

    return {
        "success":     result.get("success", False),
        "target":      result.get("target", {}),
        "radius":      result.get("radius", 4),
        "screenshots": result.get("screenshots", []),
        "count":       len(result.get("screenshots", [])),
        "camera_restored": result.get("camera_restored"),
        "paths_paused": result.get("paths_paused", []),
    }


async def _get_visual_diagnostic(args: dict) -> dict:
    """Capture screenshot + world state + render stats + recent logs in one call."""
    overlay = args.get("overlay", "none")
    log_module = args.get("log_module")   # optional module filter for logs
    log_lines  = args.get("log_lines", 40)

    # Save current overlay state so we can restore it
    prev = await api_get("/api/debug/overlay")

    # Activate requested overlay
    if overlay != "none":
        await _set_overlay(overlay)
    elif prev.get("enabled"):
        await api_post("/api/debug/overlay", {"enabled": False, "mode": 0})

    # Capture screenshot, camera, state, and render stats in parallel
    shot, camera, state, render_stats = await asyncio.gather(
        api_get("/api/screenshot"),
        api_get("/api/camera"),
        api_get("/api/state"),
        api_get("/api/render/stats"),
    )

    # Restore overlay state
    await api_post("/api/debug/overlay", {
        "enabled": prev.get("enabled", False),
        "mode":    prev.get("mode", 0),
    })

    # Read logs synchronously (local file read, no await needed)
    logs = _read_engine_logs(lines=log_lines, module=log_module, level="debug")

    return {
        "screenshot":    shot,
        "camera":        camera,
        "world":         state,
        "render_stats":  render_stats,
        "recent_logs":   logs,
        "overlay_used":  overlay,
        "path":          shot.get("path"),
    }


_engine_process = None
_engine_launch_args: dict = {}  # remembered so restart can replay them
_asset_editor_process = None
_asset_editor_port: int = 8091


def _asset_editor_default_config() -> str:
    """Release when it is built (feedback 2026-12-20: the Debug default launched a weeks-old Debug editor that took over
    120 s to answer under load at 4 GB); Debug only when no Release editor exists."""
    rel = PROJECT_ROOT / "build" / "editor" / "Release" / "phyxel.exe"
    return "Release" if rel.exists() else "Debug"


async def _launch_asset_editor(args: dict) -> dict:
    """Launch the engine in asset-editor mode on a separate port."""
    global _asset_editor_process, _asset_editor_port

    template_path = args.get("template_path", "")
    port = int(args.get("port", 8091))
    config = args.get("config") or _asset_editor_default_config()
    interaction_editor = bool(args.get("interaction_editor", False))

    # Resolve template path
    abs_path = Path(template_path)
    if not abs_path.is_absolute():
        abs_path = PROJECT_ROOT / template_path
    if not abs_path.exists():
        # Try resources/templates/ — including the category taxonomy dirs
        # (furniture/, nature/, items/...; library reorg 2026-08-07).
        tpl_root = PROJECT_ROOT / "resources" / "templates"
        candidate = tpl_root / template_path
        if candidate.exists():
            abs_path = candidate
        elif candidate.with_suffix(".voxel").exists():
            abs_path = candidate.with_suffix(".voxel")
        else:
            stem = Path(template_path).stem
            matches = list(tpl_root.glob(f"*/{stem}.voxel"))
            if matches:
                abs_path = matches[0]
            else:
                return {"error": f"Template not found: {template_path}"}

    # Kill any existing asset editor — tracked or orphaned from a previous MCP session
    await _kill_process_on_port(port)

    exe_path = PROJECT_ROOT / "build" / "editor" / config / "phyxel.exe"
    promoted = _promoted_binary()
    if EXPECTED_PROJECT and promoted is not None and "config" not in args:
        # Game sessions run the PROMOTED engine, as launch_engine does: an asset editor started from the build
        # output locked phyxel.exe and broke the engine's next link (2026-12-27).
        exe_path = promoted
    if not exe_path.exists():
        exe_path = PROJECT_ROOT / "build" / "game" / config / "phyxel.exe"
    if not exe_path.exists():
        return {"error": "Engine executable not found. Build the project first."}
    if exe_path.parent.parent == PROJECT_ROOT / "build" / "editor":
        exe_path = _shadow_copy(exe_path)   # never lock the build output

    editor_flag = "--interaction-editor" if interaction_editor else "--asset-editor"
    cmd = [str(exe_path), editor_flag, str(abs_path), "--port", str(port)]
    try:
        # see _launch_engine: DEVNULL stdio + out of this server's job object
        _asset_editor_process, _ = engine_spawn.spawn_detached(cmd, cwd=str(PROJECT_ROOT))
        _asset_editor_port = port
    except Exception as e:
        return {"error": f"Failed to launch asset editor: {e}"}

    # Poll /api/status until ready. Startup is ~30 s on an idle machine and longer while other engines share it
    # (feedback 2026-12-18: the old 45 s deadline ran out under load and the error claimed 15 s).
    import time
    _wait_s = float(args.get("startup_timeout", 120.0))
    deadline = time.monotonic() + _wait_s
    while time.monotonic() < deadline:
        await asyncio.sleep(1.0)
        if _asset_editor_process.poll() is not None:
            return {"error": "Asset editor process exited unexpectedly"}
        try:
            async with httpx.AsyncClient(base_url=f"http://127.0.0.1:{port}", timeout=2.0) as c:
                resp = await c.get("/api/status")
                if resp.status_code == 200:
                    return {
                        "success": True,
                        "pid": _asset_editor_process.pid,
                        "port": port,
                        "template": str(abs_path),
                    }
        except Exception:
            pass

    return {"error": f"Asset editor did not become responsive within {_wait_s:.0f}s (process still running, pid "
                     f"{_asset_editor_process.pid}; other engines on this machine slow startup - retry, or pass "
                     f"startup_timeout)"}


async def _kill_process_on_port(port: int) -> None:
    """Kill any process (tracked or orphaned) listening on the given TCP port."""
    # Kill the tracked process if it's on this port
    global _asset_editor_process
    if _asset_editor_process and _asset_editor_process.poll() is None:
        _asset_editor_process.terminate()
        await asyncio.sleep(1.0)
        if _asset_editor_process.poll() is None:
            _asset_editor_process.kill()
        _asset_editor_process = None

    # Also kill any orphaned process on this port (survives MCP server restarts)
    try:
        result = subprocess.run(
            ["netstat", "-ano", "-p", "TCP"],
            capture_output=True, text=True, timeout=5,
        )
        for line in result.stdout.splitlines():
            if f":{port} " in line and "LISTENING" in line:
                parts = line.split()
                pid = int(parts[-1])
                if pid > 0:
                    subprocess.run(["taskkill", "/F", "/PID", str(pid)],
                                   capture_output=True, timeout=5)
                    await asyncio.sleep(2.0)  # Let the OS release the port
                break
    except Exception:
        pass


async def _close_asset_editor() -> dict:
    """Stop the asset editor process (tracked or orphaned on the known port)."""
    global _asset_editor_process
    if _asset_editor_process is None or _asset_editor_process.poll() is not None:
        _asset_editor_process = None
        # Still try to kill any orphaned process on the default port
        await _kill_process_on_port(_asset_editor_port)
        return {"success": True, "message": "Asset editor was not running (checked for orphans)"}
    pid = _asset_editor_process.pid
    await _kill_process_on_port(_asset_editor_port)
    return {"success": True, "message": f"Asset editor (pid {pid}) stopped"}


async def _reload_asset_editor(args: dict) -> dict:
    """Hot-reload the template in the running asset editor (no process restart)."""
    port = int(args.get("port", 8091))
    body: dict = {}
    if "path" in args:
        body["path"] = args["path"]
    result = await _api_post_port("/api/asset-editor/reload", body, port, timeout=30.0)
    return result


async def _api_get_port(path: str, port: int) -> dict:
    """api_get but targets the given port instead of the default 8090."""
    try:
        async with httpx.AsyncClient(base_url=f"http://127.0.0.1:{port}", timeout=10.0) as c:
            resp = await c.get(path)
            resp.raise_for_status()
            return resp.json()
    except Exception as e:
        return {"error": str(e)}


async def _api_post_port(path: str, body: dict, port: int, timeout: float = 10.0) -> dict:
    """api_post but targets the given port."""
    try:
        async with httpx.AsyncClient(base_url=f"http://127.0.0.1:{port}", timeout=timeout) as c:
            resp = await c.post(path, json=body)
            resp.raise_for_status()
            return resp.json()
    except Exception as e:
        return {"error": str(e)}


def _template_camera_views(info, include_ref: bool) -> list:
    """Four views (front, right, back-left, top) that fit the painted template box. The editor camera takes yaw/pitch
    in degrees: yaw 0 looks along +X, -90 along -Z, 180 along -X (memory reference_editor_camera_yaw)."""
    import math
    bounds = ((info or {}).get("spawn") or {}).get("bounds") if isinstance(info, dict) else None
    if not bounds:
        return [
            {"pos": [13, 20, 28], "yaw": 180, "pitch": -25, "label": "front"},
            {"pos": [28, 20, 13], "yaw": 90, "pitch": -25, "label": "right"},
            {"pos": [2, 22, 2],   "yaw": -45, "pitch": -30, "label": "back-left"},
            {"pos": [13, 35, 13], "yaw": 180, "pitch": -75, "label": "top"},
        ]
    lo = [float(v) for v in bounds["min"]]
    hi = [float(v) for v in bounds["max"]]
    if include_ref and info.get("ref_character_position"):
        r = [float(v) for v in info["ref_character_position"]]
        lo = [min(lo[0], r[0] - 0.4), min(lo[1], r[1]), min(lo[2], r[2] - 0.4)]
        hi = [max(hi[0], r[0] + 0.4), max(hi[1], r[1] + 1.9), max(hi[2], r[2] + 0.4)]
    c = [(lo[i] + hi[i]) / 2 for i in range(3)]
    radius = max(0.5, 0.5 * math.sqrt(sum((hi[i] - lo[i]) ** 2 for i in range(3))))
    # Distance that fits a sphere of `radius` in a ~60 deg vertical field of view, with margin.
    dist = radius / math.sin(math.radians(30)) * 1.15

    def view(label, yaw_deg, pitch_deg):
        yaw, pitch = math.radians(yaw_deg), math.radians(pitch_deg)
        fwd = (math.cos(pitch) * math.cos(yaw), math.sin(pitch), math.cos(pitch) * math.sin(yaw))
        pos = [round(c[i] - fwd[i] * dist, 3) for i in range(3)]
        return {"pos": pos, "yaw": yaw_deg, "pitch": pitch_deg, "label": label}

    return [view("front", -90, -20), view("right", 180, -20), view("back-left", 45, -30), view("top", -90, -75)]


async def _inspect_template(args: dict) -> list:
    """Take multi-angle screenshots in the asset editor and return them inline."""
    global _asset_editor_process, _asset_editor_port

    port   = int(args.get("port", _asset_editor_port or 8091))
    angles = int(args.get("angles", 4))
    config = args.get("config") or _asset_editor_default_config()
    show_reference_character = args.get("show_reference_character", True)

    # Resolve template path
    template_path = None
    if args.get("template_path"):
        template_path = args["template_path"]
    elif args.get("template_name"):
        name = args["template_name"]
        p = PROJECT_ROOT / "resources" / "templates" / (name + ".voxel")
        template_path = str(p) if p.exists() else name

    if template_path is None:
        return [TextContent(type="text", text="ERROR: provide template_name or template_path")]

    # Ensure the asset editor is running WITH THIS template. Feedback 2026-12-18: a running editor was reused as-is,
    # so the views showed whatever file it had open before ("stale/wrong assets").
    editor_ready = (
        _asset_editor_process is not None and _asset_editor_process.poll() is None
    )
    if not editor_ready:
        launch_result = await _launch_asset_editor({
            "template_path": template_path, "port": port, "config": config
        })
        if "error" in launch_result:
            return [TextContent(type="text", text=f"ERROR: {launch_result['error']}")]
        template_path = launch_result.get("template", template_path)
    else:
        _want = Path(template_path)
        if not _want.is_absolute():
            _want = PROJECT_ROOT / template_path
        _have = ((await _api_get_port("/api/asset-editor/info", port)).get("spawn") or {}).get("template", "")
        if not _have or Path(_have).resolve() != _want.resolve():
            rl = await _reload_asset_editor({"port": port, "path": str(_want)})
            if not isinstance(rl, dict) or rl.get("error"):
                return [TextContent(type="text", text=f"ERROR: could not load {_want} into the running asset "
                                                      f"editor: {rl}")]

    # Frame the views from what the editor actually PAINTED (every record type - C, S, M and V - lands in the
    # world as cells; /api/asset-editor/info reports their box). Feedback 2026-12-18: fixed views around (13,16,13)
    # cropped a V-only horse almost entirely off the frame. The reference character (origin + 4 m on x) is
    # included in the box when shown, so both are in view. Falls back to the old fixed views if the info is absent.
    # Wait for the PAINT, not just the editor: right after a launch the info has no spawn yet, the views fell back to
    # fixed poses around (13,16,13) and showed bare ground beside a large template (feedback 2026-12-28 LOTR_FOFTR).
    info = await _api_get_port("/api/asset-editor/info", port)
    for _ in range(60):
        _sp = info.get("spawn") if isinstance(info, dict) else None
        if isinstance(_sp, dict) and (_sp.get("bounds") or _sp.get("success") is False):
            break
        await asyncio.sleep(0.5)
        info = await _api_get_port("/api/asset-editor/info", port)
    _spawn = info.get("spawn") if isinstance(info, dict) else None
    if isinstance(_spawn, dict) and _spawn and not _spawn.get("success", True):
        # Feedback 2026-12-18: a template with an unknown material painted NOTHING and the tool still returned
        # screenshots of an empty floor. Say why instead.
        return [TextContent(type="text", text=f"ERROR: the engine could not paint {template_path}: "
                                              f"{_spawn.get('error') or _spawn}")]
    camera_views = _template_camera_views(info, show_reference_character)[:angles]

    if show_reference_character:
        await _set_ref_character(True, port)

    screenshots = []
    for view in camera_views:
        cam_body = {
            # free: in the asset editor the camera otherwise FOLLOWS the reference character, so every view framed
            # the humanoid whatever pose was asked for (feedback 2026-12-18).
            "mode": "free",
            "position": {"x": view["pos"][0], "y": view["pos"][1], "z": view["pos"][2]},
            "yaw": view["yaw"],
            "pitch": view["pitch"],
        }
        await _api_post_port("/api/camera", cam_body, port)
        await asyncio.sleep(0.4)  # let render settle
        shot = await _api_get_port("/api/screenshot", port)
        shot_path = shot.get("path") if isinstance(shot, dict) else None
        img = _embed_screenshot(shot_path) if shot_path else None
        screenshots.append((view["label"], img))

    if show_reference_character:
        await _set_ref_character(False, port)

    # Read metadata from the .voxel file via blocksmith parser
    abs_voxel = Path(template_path)
    if not abs_voxel.is_absolute():
        abs_voxel = PROJECT_ROOT / template_path
    if not abs_voxel.exists():
        abs_voxel = PROJECT_ROOT / "resources" / "templates" / (args.get("template_name", "") + ".voxel")

    meta: dict = {}
    if abs_voxel.exists():
        try:
            import sys as _sys
            _bs_path = str(PROJECT_ROOT / "external" / "blocksmith")
            if _bs_path not in _sys.path:
                _sys.path.insert(0, _bs_path)
            from blocksmith.generators.phyxel_parser import read_voxel_metadata
            meta = read_voxel_metadata(str(abs_voxel))
        except Exception:
            # Fallback: count manually without metadata
            for line in abs_voxel.read_text().splitlines():
                s = line.strip()
                if s.startswith("C "):
                    meta.setdefault("primitive_counts", {}).setdefault("cubes", 0)
                    meta["primitive_counts"]["cubes"] += 1
                elif s.startswith("S "):
                    meta.setdefault("primitive_counts", {}).setdefault("subcubes", 0)
                    meta["primitive_counts"]["subcubes"] += 1
                elif s.startswith("M "):
                    meta.setdefault("primitive_counts", {}).setdefault("microcubes", 0)
                    meta["primitive_counts"]["microcubes"] += 1
                elif s.startswith("V "):
                    meta.setdefault("primitive_counts", {}).setdefault("fine_voxels", 0)
                    meta["primitive_counts"]["fine_voxels"] += 1
                elif s.startswith("# grid:"):
                    try:
                        meta["fine_grid"] = int(s.split(":", 1)[1].strip())
                    except ValueError:
                        pass

    # Fine-grid tier (`# grid: N` + V lines) may be missed by the blocksmith
    # parser — recount directly so a fine template never reads as empty.
    _boxes = _box_cells = 0
    if abs_voxel.exists():
        _fine = 0
        for line in abs_voxel.read_text(encoding="utf-8", errors="replace").splitlines():
            s = line.strip()
            if s.startswith("V "):
                _fine += 1
            elif s.startswith("B "):
                # B x y z sx sy sz Mat: one box of sx*sy*sz cells (tools/voxgrid.py)
                _boxes += 1
                try:
                    _sx, _sy, _sz = (int(v) for v in s.split()[4:7])
                    _box_cells += _sx * _sy * _sz
                except ValueError:
                    pass
            elif s.startswith("# grid:"):
                try:
                    meta["fine_grid"] = int(s.split(":", 1)[1].strip())
                except ValueError:
                    pass
        if _fine or _boxes:
            meta.setdefault("primitive_counts", {})["fine_voxels"] = _fine

    counts = meta.get("primitive_counts", {})
    cubes      = counts.get("cubes", 0)
    subcubes   = counts.get("subcubes", 0)
    microcubes = counts.get("microcubes", 0)
    fine_voxels = counts.get("fine_voxels", 0)
    fine_grid  = meta.get("fine_grid")
    bounds     = meta.get("bounds", {})
    facing_yaw = meta.get("facing_yaw", None)
    ipoints    = meta.get("interaction_points", [])

    summary_lines = [
        f"Template: {abs_voxel.name}",
        f"Primitives: {cubes}C + {subcubes}S + {microcubes}M = {cubes + subcubes + microcubes} total",
    ]
    if fine_voxels or _boxes:
        summary_lines[-1] = (
            f"Primitives: {cubes}C + {subcubes}S + {microcubes}M + {fine_voxels}V + {_boxes}B "
            f"= {cubes + subcubes + microcubes + fine_voxels + _boxes} total"
        )
        summary_lines.append(f"File cells: {fine_voxels + _box_cells} ({fine_voxels} from V + {_box_cells} from "
                             f"{_boxes} B boxes)")
    if isinstance(_spawn, dict) and "template_cells" in _spawn:
        summary_lines.append(f"Engine painted: {_spawn.get('cells', 0)} of {_spawn.get('template_cells', 0)} "
                             f"template cells (clipped outside the stage: {_spawn.get('clipped_outside_region', 0)})")
    _wb = _spawn.get("bounds") if isinstance(_spawn, dict) else None
    if isinstance(_wb, dict) and _wb.get("min") and _wb.get("max"):
        _mn, _mx = _wb["min"], _wb["max"]
        summary_lines.append(
            f"World bounds (m): min ({_mn[0]:g}, {_mn[1]:g}, {_mn[2]:g}) max ({_mx[0]:g}, {_mx[1]:g}, {_mx[2]:g}); "
            f"size {_mx[0] - _mn[0]:g} x {_mx[1] - _mn[1]:g} x {_mx[2] - _mn[2]:g} m; views framed on this box")
    else:
        summary_lines.append("World bounds: NOT REPORTED by the editor - the views are fixed fallback poses and may "
                             "miss the asset")
    if fine_grid:
        summary_lines.append(
            f"Grid: {fine_grid} cells/m (1 cell = {1.0/fine_grid:.4f} m)" +
            (" — fine item tier, kinematic-only" if fine_grid > 8 else " — the world grid"))
    if bounds:
        summary_lines.append(f"Bounds: {bounds.get('w',0)}W × {bounds.get('h',0)}H × {bounds.get('d',0)}D cubes")
    if facing_yaw is not None:
        import math as _math
        facing_deg = _math.degrees(facing_yaw)
        summary_lines.append(f"Facing: {facing_yaw:.4f} rad ({facing_deg:.1f}°)  [0=+Z front, π=−Z back]")
    if ipoints:
        summary_lines.append(f"Interaction points ({len(ipoints)}):")
        for ip in ipoints:
            loc = ip.get("local", [0, 0, 0])
            summary_lines.append(
                f"  • {ip['point_id']} ({ip['type']})  "
                f"local=[{loc[0]:.2f}, {loc[1]:.2f}, {loc[2]:.2f}]  "
                f"yaw={ip['facing_yaw']:.4f}  groups={','.join(ip.get('groups', ['*']))}"
            )
    else:
        summary_lines.append("Interaction points: none")
    summary_lines.append(f"Screenshots ({len(screenshots)} angles):")

    content = [TextContent(type="text", text="\n".join(summary_lines))]
    for label, img in screenshots:
        content.append(TextContent(type="text", text=f"\n--- {label} ---"))
        if img:
            content.append(img)
        else:
            content.append(TextContent(type="text", text="(screenshot unavailable)"))
    return content


def _enhance_prompt_inprocess(prompt: str, model: str, image: str | None = None) -> str:
    """Run prompt enhancement directly (no subprocess) — avoids litellm hanging in child processes.

    Adds external/blocksmith and tools/ to sys.path so prompt_enhancer can import LLMClient.
    Falls back to original prompt on any error.
    """
    import sys as _sys
    bs_path  = str(PROJECT_ROOT / "external" / "blocksmith")
    tools_path = str(PROJECT_ROOT / "tools")
    for p in (bs_path, tools_path):
        if p not in _sys.path:
            _sys.path.insert(0, p)
    try:
        from asset_pipeline.prompt_enhancer import enhance_prompt as _ep
        return _ep(prompt, image=image, model=model)
    except Exception as e:
        return prompt  # non-fatal fallback


def _run_blocksmith_native(
    name: str,
    prompt: str,
    model: str,
    templates_dir,
    revision_notes: list | None = None,
    image: str | None = None,
    enhance_prompt: bool = False,
) -> dict:
    """Run blocksmith_generate.py --native in a subprocess.

    On refinement rounds, revision_notes are appended as a structured
    '## Revision Notes' block so the generator can address specific issues.
    The original prompt is always preserved as the base description.
    """
    import sys as _sys, json as _json

    # Append revision notes as a structured block the generator reads
    full_prompt = prompt
    if revision_notes:
        notes_block = "\n\n## Revision Notes\n" + "\n".join(f"- {n}" for n in revision_notes)
        full_prompt = prompt + notes_block

    script = PROJECT_ROOT / "tools" / "blocksmith_generate.py"
    cmd = [
        _sys.executable, str(script),
        full_prompt,
        "--name", name,
        "--model", model,
        "--native",
        "--force",
        "--output-dir", str(templates_dir),
        "--json",
    ]
    if image:
        cmd += ["--image", image]
    if enhance_prompt:
        cmd += ["--enhance-prompt"]

    try:
        result = subprocess.run(cmd, capture_output=True, text=True, cwd=str(PROJECT_ROOT), timeout=600)
    except subprocess.TimeoutExpired:
        return {"success": False, "error": "blocksmith generation timed out after 10 minutes"}
    if result.returncode != 0:
        return {"success": False, "error": result.stderr or result.stdout}
    try:
        return _json.loads(result.stdout.strip())
    except Exception:
        return {"success": False, "error": f"JSON parse error: {result.stdout}"}


async def _set_ref_character(visible: bool, port: int) -> None:
    """Show or hide the humanoid reference character in the asset editor."""
    try:
        await _api_post_port("/api/asset-editor/ref-character", {"visible": visible}, port)
        await asyncio.sleep(0.5)  # let the character spawn/despawn before capturing
    except Exception:
        pass  # non-fatal — orbit continues without the character


async def _orbit_for_critique(template_path: str, port: int, config: str, show_reference_character: bool = True) -> tuple[list, list]:
    """
    Ensure asset editor is running on `port` with `template_path`, then capture
    6-angle orbit screenshots.  Returns (mcp_content_list, image_parts_for_llm).
    """
    # Ensure the asset editor is up with this template
    editor_up = (
        _asset_editor_process is not None and _asset_editor_process.poll() is None
    )
    if not editor_up:
        launch = await _launch_asset_editor(
            {"template_path": template_path, "port": port, "config": config}
        )
        if "error" in launch:
            return [TextContent(type="text", text=f"ERROR launching asset editor: {launch['error']}")], []
        await asyncio.sleep(1.0)  # extra settle time after launch

    # Optionally show a humanoid reference character for scale context
    if show_reference_character:
        await _set_ref_character(True, port)

    # Use orbit_screenshots endpoint (same binary, available on any port)
    orbit_result = await _api_post_port(
        "/api/orbit-screenshots",
        {"x": 16, "y": 20, "z": 16, "radius": 6},
        port,
        timeout=120.0,
    )

    # Hide the reference character after capture so it doesn't persist
    if show_reference_character:
        await _set_ref_character(False, port)

    if "error" in orbit_result:
        return [TextContent(type="text", text=f"ERROR capturing orbit: {orbit_result['error']}")], []

    # Build content list and image parts for the LLM
    content: list = []
    image_parts: list = []
    for shot in orbit_result.get("screenshots", []):
        path_str = shot.get("path", "")
        label = shot.get("view", "").upper()
        img = _embed_screenshot(path_str) if path_str else None
        if img:
            content.append(TextContent(type="text", text=f"[{label}]"))
            content.append(img)
            image_parts.append({
                "type": "image_url",
                "image_url": {"url": f"data:{img.mimeType};base64,{img.data}"},
            })
    return content, image_parts


async def _critique_template(args: dict) -> list:
    """Visually critique a template: 6-angle orbit + vision LLM evaluation."""
    import json as _json

    template_name          = args.get("template_name", "")
    original_prompt        = args.get("original_prompt", "")
    critique_model         = args.get("critique_model", "anthropic/claude-sonnet-4-6")
    port                   = int(args.get("port", _asset_editor_port or 8091))
    config                 = args.get("config") or _asset_editor_default_config()
    show_reference_character = args.get("show_reference_character", True)

    # Resolve template path
    voxel_path = PROJECT_ROOT / "resources" / "templates" / f"{template_name}.voxel"
    if not voxel_path.exists():
        return [TextContent(type="text", text=f"ERROR: {voxel_path} not found")]

    # Read metadata for context
    meta_text = ""
    try:
        _bs_path = str(PROJECT_ROOT / "external" / "blocksmith")
        import sys as _sys
        if _bs_path not in _sys.path:
            _sys.path.insert(0, _bs_path)
        from blocksmith.generators.phyxel_parser import read_voxel_metadata
        import math as _math
        m = read_voxel_metadata(str(voxel_path))
        b = m.get("bounds", {})
        fy = m.get("facing_yaw", 0.0)
        ips = m.get("interaction_points", [])
        counts = m.get("primitive_counts", {})
        ip_lines = "\n".join(
            f"  {ip['point_id']} ({ip['type']}) at {ip['local']}, yaw={ip['facing_yaw']:.3f}"
            for ip in ips
        ) or "  none"
        meta_text = (
            f"\nTemplate metadata:\n"
            f"  Primitives: {counts.get('cubes',0)}C + {counts.get('subcubes',0)}S + {counts.get('microcubes',0)}M\n"
            f"  Bounds: {b.get('w',0)}W × {b.get('h',0)}H × {b.get('d',0)}D cubes\n"
            f"  Facing: {_math.degrees(fy):.1f}° (0°=front faces +Z)\n"
            f"  Interaction points:\n{ip_lines}"
        )
    except Exception:
        pass

    # Capture 6-angle orbit (with reference character for scale context)
    orbit_content, image_parts = await _orbit_for_critique(str(voxel_path), port, config, show_reference_character)
    if not image_parts:
        return orbit_content + [TextContent(type="text", text="ERROR: No screenshots for critique")]

    # Ask the vision LLM
    critique_text = ""
    try:
        import litellm
        user_text = (
            f'Original prompt: "{original_prompt}"\n'
            f"{meta_text}\n\n"
            "The 6 screenshots above show NORTH (front), SOUTH (back), EAST, WEST, TOP, and ISO views.\n\n"
            "SCALE REFERENCE: 1 cube = 1 meter. Standard humanoid character is ~2 cubes (2m) tall.\n"
            "Humanoid furniture proportions: chair seat at ~0.67m, throne seat at ~0.67-1.0m, \n"
            "chair total height ≤1.3m, throne total height ≤3m, table ≤1.0m tall.\n"
            "A throne with seat higher than 1.0 cube, or total height over 3 cubes, is too large.\n\n"
            "Evaluate the model against the prompt. Return ONLY valid JSON:\n"
            "{\n"
            '  "overall_quality": <0-10>,\n'
            '  "issues": ["specific visual problems — be precise about which part and what\'s wrong"],\n'
            '  "scale_issues": ["any parts that are too large or too small for a standard humanoid character"],\n'
            '  "interaction_point_issues": ["problems with interaction point placement or facing — or empty list if ok"],\n'
            '  "suggestions": ["actionable geometry/material/proportion changes for the next generation round"]\n'
            "}\n\n"
            "Scoring guide: 0-3 = unrecognisable, 4-5 = roughly correct shape but major issues, "
            "6-7 = recognisable with minor issues, 8-9 = good game asset, 10 = excellent. "
            "Deduct 2 points if furniture is badly out of scale for a humanoid character."
        )
        messages = [{
            "role": "user",
            "content": [{"type": "text", "text": user_text}, *image_parts],
        }]
        response = await asyncio.get_event_loop().run_in_executor(
            None,
            lambda: litellm.completion(
                model=critique_model, messages=messages, max_tokens=1000, temperature=0.2,
                timeout=120,
            )
        )
        critique_text = response.choices[0].message.content.strip()
    except Exception as e:
        critique_text = f'{{"overall_quality": 0, "issues": ["Critique failed: {e}"], "interaction_point_issues": [], "suggestions": []}}'

    return orbit_content + [TextContent(type="text", text=f"\n=== Critique ===\n{critique_text}")]


async def _refine_template(args: dict) -> list:
    """Iterative critique → regenerate loop with structured revision notes."""
    import json as _json, shutil

    template_name            = args.get("template_name", "")
    original_prompt          = args.get("original_prompt", "")
    image                    = args.get("image")
    max_rounds               = int(args.get("max_rounds", 3))
    quality_threshold        = float(args.get("quality_threshold", 7.0))
    critique_model           = args.get("critique_model", "anthropic/claude-sonnet-4-6")
    generation_model         = args.get("generation_model", "anthropic/claude-sonnet-4-20250514")
    port                     = int(args.get("port", _asset_editor_port or 8091))
    config                   = args.get("config") or _asset_editor_default_config()
    show_reference_character = args.get("show_reference_character", True)

    templates_dir = PROJECT_ROOT / "resources" / "templates"
    base_path     = templates_dir / f"{template_name}.voxel"

    best_quality    = 0.0
    best_round_path = base_path
    all_content     = []

    for round_num in range(1, max_rounds + 1):
        all_content.append(TextContent(
            type="text",
            text=f"\n{'='*44}\nRound {round_num}/{max_rounds}\n{'='*44}"
        ))

        # Critique current version
        critique_content = await _critique_template({
            "template_name":  template_name,
            "original_prompt": original_prompt,
            "critique_model": critique_model,
            "port": port, "config": config,
            "show_reference_character": show_reference_character,
        })
        all_content.extend(critique_content)

        # Parse quality + issues from the critique JSON block
        quality = 0.0
        issues: list[str] = []
        suggestions: list[str] = []
        ip_issues: list[str] = []
        scale_issues: list[str] = []
        for item in reversed(critique_content):
            if hasattr(item, "text") and "overall_quality" in item.text:
                try:
                    start = item.text.find("{")
                    end   = item.text.rfind("}") + 1
                    cj    = _json.loads(item.text[start:end])
                    quality      = float(cj.get("overall_quality", 0))
                    issues       = cj.get("issues", [])
                    suggestions  = cj.get("suggestions", [])
                    ip_issues    = cj.get("interaction_point_issues", [])
                    scale_issues = cj.get("scale_issues", [])
                except Exception:
                    pass
                break

        all_content.append(TextContent(type="text", text=f"Score: {quality}/10"))

        # Save round snapshot
        round_path = templates_dir / f"{template_name}_round_{round_num}.voxel"
        if base_path.exists():
            shutil.copy2(str(base_path), str(round_path))
            if quality > best_quality:
                best_quality    = quality
                best_round_path = round_path

        if quality >= quality_threshold:
            all_content.append(TextContent(
                type="text",
                text=f"Quality threshold met ({quality:.1f} >= {quality_threshold}). Done."
            ))
            break

        if round_num == max_rounds:
            all_content.append(TextContent(type="text", text="Max rounds reached."))
            break

        # Build revision notes from scale issues (highest priority) + issues + suggestions + IP issues
        revision_notes = []
        if scale_issues:
            revision_notes += [f"[Scale] {n}" for n in scale_issues]
        revision_notes += issues + suggestions
        if ip_issues:
            revision_notes += [f"[Interaction point] {n}" for n in ip_issues]

        all_content.append(TextContent(
            type="text",
            text=f"Regenerating with {len(revision_notes)} revision notes..."
        ))

        # Close and relaunch the asset editor after regeneration
        await _close_asset_editor()

        regen = await asyncio.get_event_loop().run_in_executor(
            None,
            lambda: _run_blocksmith_native(
                template_name, original_prompt, generation_model, templates_dir,
                revision_notes=revision_notes, image=image, enhance_prompt=False,
            )
        )
        if not regen.get("success"):
            all_content.append(TextContent(type="text", text=f"Regeneration failed: {regen.get('error')}"))
            break

        counts = f"{regen.get('cubes',0)}C + {regen.get('subcubes',0)}S + {regen.get('microcubes',0)}M"
        all_content.append(TextContent(type="text", text=f"Generated: {counts}"))

        await _launch_asset_editor({"template_path": str(base_path), "port": port, "config": config})

    # Promote best round to canonical path
    if best_round_path != base_path and best_round_path.exists():
        shutil.copy2(str(best_round_path), str(base_path))
        all_content.append(TextContent(
            type="text",
            text=f"Best result (score={best_quality:.1f}) promoted to {base_path.name}"
        ))

    return all_content


_MESHY_JOBS: dict = {}


async def _meshy_tool(name: str, args: dict) -> dict:
    """meshy_import / meshy_generate / meshy_job_status / meshy_balance (scripts/mcp/meshy_mcp.py)."""
    import time as _time, uuid as _uuid
    try:
        import meshy_mcp
    except Exception as e:  # trimesh / numpy missing
        return {"error": f"mesh import unavailable: {type(e).__name__}: {e} (pip install trimesh numpy pillow requests)"}
    loop = asyncio.get_event_loop()
    if name == "meshy_balance":
        try:
            return await loop.run_in_executor(None, meshy_mcp.balance)
        except Exception as e:
            return {"error": f"{type(e).__name__}: {e}"}
    if name == "meshy_job_status":
        jid = args.get("job_id")
        if not jid:
            return {"jobs": [{"job_id": k, "name": j["name"], "state": j["state"]} for k, j in _MESHY_JOBS.items()]}
        job = _MESHY_JOBS.get(jid)
        if not job:
            return {"error": f"no meshy job '{jid}' in this MCP server (jobs do not survive a restart; "
                             "the ledger and the work dir keep what a finished job made)"}
        end = job.get("finished", _time.time())
        return {"job_id": jid, "name": job["name"], "state": job["state"], "elapsed_s": round(end - job["started"], 1),
                "error": job["error"], "progress": job["lines"][-40:], "result": job.get("result")}
    project_dir = await _resolve_project_dir(args)
    if not project_dir:
        return {"error": "no project resolved -- pass 'project', set PHYXEL_PROJECT, or load a project"}
    if name == "meshy_import":
        lines: list = []
        try:
            return await loop.run_in_executor(None, lambda: meshy_mcp.import_local(project_dir, args, log=lines.append))
        except Exception as e:
            return {"error": f"{type(e).__name__}: {e}", "progress": lines[-20:]}
    # meshy_generate: validate synchronously (no credits spent on a bad request), then run in the background
    try:
        meshy_mcp._spec(args)
        if bool((args.get("prompt") or "").strip()) == bool((args.get("image") or "").strip()):
            return {"error": "give exactly one of prompt (text-to-3D) or image (image-to-3D)"}
        if not args.get("name"):
            return {"error": "name is required (the template stem)"}
    except Exception as e:
        return {"error": f"{type(e).__name__}: {e}"}
    jid = "meshy_" + _uuid.uuid4().hex[:8]
    job = {"name": args.get("name", ""), "state": "running", "started": _time.time(), "lines": [], "error": None}

    def _work():
        try:
            job["result"] = meshy_mcp.generate(project_dir, args, log=job["lines"].append)
            job["state"] = "done"
        except Exception as e:
            job["state"], job["error"] = "failed", f"{type(e).__name__}: {e}"
        job["finished"] = _time.time()

    job["future"] = loop.run_in_executor(None, _work)
    _MESHY_JOBS[jid] = job
    return {"job_id": jid, "state": "running", "name": job["name"], "project": project_dir,
            "note": "poll meshy_job_status {job_id}; a text-to-3D job with texturing takes several minutes"}


_GENERATE_ASSET_JOBS: dict = {}


def _start_generate_asset_job(args: dict) -> list:
    """Run _generate_asset as an asyncio task; the call returns at once (feedback 2026-12-17: a 2-round
    job outlived the client's 300 s tool timeout and left nothing to recover)."""
    import time as _time, uuid as _uuid
    job_id = "asset_" + _uuid.uuid4().hex[:8]
    job = {"name": args.get("name", ""), "state": "running", "started": _time.time(), "lines": [], "error": None}

    async def _run():
        try:
            await _generate_asset(args, sink=job["lines"])
            job["state"] = "done"
        except Exception as e:  # report, never lose the progress so far
            job["state"], job["error"] = "failed", f"{type(e).__name__}: {e}"
        job["finished"] = _time.time()

    job["task"] = asyncio.get_event_loop().create_task(_run())
    _GENERATE_ASSET_JOBS[job_id] = job
    return [TextContent(type="text", text=json.dumps({
        "job_id": job_id, "state": "running", "name": job["name"],
        "note": "poll generate_asset_status {job_id} for progress and the result"}))]


def _generate_asset_status(job_id) -> list:
    import time as _time
    if not job_id:
        return [TextContent(type="text", text=json.dumps({"jobs": [
            {"job_id": k, "name": j["name"], "state": j["state"]} for k, j in _GENERATE_ASSET_JOBS.items()]}))]
    job = _GENERATE_ASSET_JOBS.get(job_id)
    if not job:
        return [TextContent(type="text", text=json.dumps({"error": f"no generate_asset job '{job_id}' in this MCP server "
                                                                   "(jobs do not survive an MCP server restart)"}))]
    end = job.get("finished", _time.time())
    out = {"job_id": job_id, "name": job["name"], "state": job["state"],
           "elapsed_s": round(end - job["started"], 1), "error": job["error"],
           "progress": [getattr(c, "text", "") for c in job["lines"]]}
    return [TextContent(type="text", text=json.dumps(out, indent=1))]


async def _generate_asset(args: dict, sink: list = None) -> list:
    """Full pipeline: enhance → generate → refine loop → final orbit verification."""
    import json as _json, shutil

    name              = args.get("name", "")
    prompt            = args.get("prompt", "")
    image             = args.get("image")
    max_rounds        = int(args.get("max_rounds", 3))
    quality_threshold = float(args.get("quality_threshold", 7.0))
    generation_model  = args.get("generation_model", "anthropic/claude-sonnet-4-20250514")
    critique_model    = args.get("critique_model", "anthropic/claude-sonnet-4-6")
    config            = args.get("config") or _asset_editor_default_config()
    port              = int(args.get("port", 8091))

    templates_dir = PROJECT_ROOT / "resources" / "templates"
    all_content: list = sink if sink is not None else []

    # Close any lingering asset editor from a previous session before starting
    await _kill_process_on_port(port)

    # --- Step 1: Initial generation ---
    all_content.append(TextContent(type="text", text=(
        f"=== generate_asset: {name} ===\n"
        f"Prompt: {prompt}\n"
        f"Image: {image or 'none'}\n"
        f"Max rounds: {max_rounds}  Threshold: {quality_threshold}/10"
    )))

    # Enhance prompt in-process (litellm works in MCP server context; subprocess hangs)
    all_content.append(TextContent(type="text", text="Enhancing prompt..."))
    enhanced_prompt = await asyncio.get_event_loop().run_in_executor(
        None, lambda: _enhance_prompt_inprocess(prompt, generation_model, image)
    )
    if enhanced_prompt != prompt:
        all_content.append(TextContent(type="text", text=f"Enhanced ({len(enhanced_prompt)} chars)"))

    gen = await asyncio.get_event_loop().run_in_executor(
        None,
        lambda: _run_blocksmith_native(
            name, enhanced_prompt, generation_model, templates_dir,
            revision_notes=None, image=image, enhance_prompt=False,
        )
    )
    if not gen.get("success"):
        all_content.append(TextContent(type="text", text=f"ERROR: Initial generation failed: {gen.get('error')}"))
        return all_content

    counts = f"{gen.get('cubes',0)}C + {gen.get('subcubes',0)}S + {gen.get('microcubes',0)}M"
    all_content.append(TextContent(type="text", text=f"Initial generation: {counts}"))

    # --- Steps 2–4: Editor-dependent work — always close editor when done ---
    try:
        # Step 2: Refinement loop
        await _launch_asset_editor({
            "template_path": str(templates_dir / f"{name}.voxel"),
            "port": port, "config": config,
        })

        refine_content = await _refine_template({
            "template_name":          name,
            "original_prompt":        prompt,
            "image":                  image,
            "max_rounds":             max_rounds,
            "quality_threshold":      quality_threshold,
            "generation_model":       generation_model,
            "critique_model":         critique_model,
            "port":                   port,
            "config":                 config,
            "show_reference_character": True,
        })
        all_content.extend(refine_content)

        # Step 3: Final verification orbit (always with reference character)
        all_content.append(TextContent(type="text", text="\n=== Final verification ==="))
        final_orbit, _ = await _orbit_for_critique(
            str(templates_dir / f"{name}.voxel"), port, config, show_reference_character=True
        )
        all_content.extend(final_orbit)

        # Step 4: Metadata summary
        voxel_path = templates_dir / f"{name}.voxel"
        try:
            _bs_path = str(PROJECT_ROOT / "external" / "blocksmith")
            import sys as _sys, math as _math
            if _bs_path not in _sys.path:
                _sys.path.insert(0, _bs_path)
            from blocksmith.generators.phyxel_parser import read_voxel_metadata
            m = read_voxel_metadata(str(voxel_path))
            b  = m.get("bounds", {})
            fy = m.get("facing_yaw", 0.0)
            ips = m.get("interaction_points", [])
            c   = m.get("primitive_counts", {})
            ip_lines = "\n".join(
                f"  • {ip['point_id']} ({ip['type']}) at {ip['local']}, yaw={ip['facing_yaw']:.3f}"
                for ip in ips
            ) or "  none (add via asset editor if needed)"
            summary = (
                f"\n--- Asset ready: {name}.voxel ---\n"
                f"Primitives : {c.get('cubes',0)}C + {c.get('subcubes',0)}S + {c.get('microcubes',0)}M\n"
                f"Bounds     : {b.get('w',0)}W × {b.get('h',0)}H × {b.get('d',0)}D cubes\n"
                f"Facing     : {_math.degrees(fy):.1f}° (0°=+Z front)\n"
                f"Interaction points:\n{ip_lines}"
            )
            all_content.append(TextContent(type="text", text=summary))
        except Exception as e:
            all_content.append(TextContent(type="text", text=f"Metadata read error: {e}"))

    finally:
        # Always clean up the asset editor regardless of success or error
        await _close_asset_editor()

    return all_content


def _clear_engine_logs() -> dict:
    """Truncate phyxel.log to zero bytes."""
    log_path = _engine_log_path()
    try:
        if log_path.exists():
            log_path.write_text("", encoding="utf-8")
            return {"success": True, "cleared": str(log_path)}
        return {"success": True, "message": "phyxel.log did not exist — nothing to clear"}
    except Exception as e:
        return {"success": False, "error": str(e)}


def _target_port(extra_args: list | None = None) -> int | None:
    """The API port this MCP's engine uses: an explicit --port in the launch args, else ENGINE_API_URL's."""
    args = list(extra_args or [])
    if "--port" in args and args.index("--port") + 1 < len(args) and str(args[args.index("--port") + 1]).isdigit():
        return int(args[args.index("--port") + 1])
    tail = ENGINE_API_URL.rsplit(":", 1)[-1].strip("/")
    return int(tail) if tail.isdigit() else None


async def _wait_port_free(port: int, seconds: float = 8.0) -> bool:
    import time
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if engine_port.port_owner(port) is None:
            return True
        await asyncio.sleep(0.25)
    return engine_port.port_owner(port) is None


async def _stop_port_engine() -> dict | None:
    """Stop the Phyxel engine holding THIS MCP's port when this server did not launch it (a `phyxel up` engine).

    Without this, stop_engine said "not running" while that engine kept the port and restart_engine started a
    second engine that could not bind (feedback 2026-12-16). Only a phyxel.exe owner is stopped; anything else on
    the port is reported, never killed."""
    port = _target_port(list(_engine_launch_args.get("args", [])))
    if port is None:
        return None
    owner = engine_port.port_owner(port)
    if owner is None:
        return None
    if not owner["is_engine"]:
        # A just-stopped engine can still hold the port for a moment while it exits, under no readable image name
        # (feedback 2026-12-17: restart_engine called it "an unknown process" and refused). Give it time to go.
        if await _wait_port_free(port, 6.0):
            return None
        owner = engine_port.port_owner(port) or owner
    if not owner["is_engine"]:
        return {"success": False, "error": f"port {port} is held by {owner['image'] or 'an unknown process'} "
                                           f"(pid {owner['pid']}), not a Phyxel engine; not stopping it"}
    if not engine_port.stop_pid(owner["pid"]):
        return {"success": False, "error": f"could not stop the engine on port {port} (pid {owner['pid']})"}
    if not await _wait_port_free(port):
        return {"success": False, "error": f"stopped pid {owner['pid']} but port {port} is still in use"}
    return {"success": True, "message": f"Engine on port {port} (pid {owner['pid']}, not launched by this "
                                        f"session) stopped"}


async def _stop_engine(grace_seconds: float = 5.0) -> dict:
    """Terminate the engine process if it is running (this server's own launch, else the engine on its port)."""
    global _engine_process
    if _engine_process is None or _engine_process.poll() is not None:
        _engine_process = None
        other = await _stop_port_engine()
        return other if other is not None else {"success": True, "message": "Engine was not running"}

    pid = _engine_process.pid
    _engine_process.terminate()
    import time
    deadline = time.monotonic() + grace_seconds
    while time.monotonic() < deadline:
        if _engine_process.poll() is not None:
            _engine_process = None
            return {"success": True, "message": f"Engine (pid {pid}) stopped gracefully"}
        await asyncio.sleep(0.2)

    # Force-kill if still alive after grace period
    try:
        _engine_process.kill()
        _engine_process.wait(timeout=3)
    except Exception:
        pass
    _engine_process = None
    return {"success": True, "message": f"Engine (pid {pid}) force-killed after {grace_seconds}s"}


async def _restart_engine(args: dict) -> dict:
    """Stop the running engine then launch it again with the same (or new) args."""
    stop_result = await _stop_engine()
    if not stop_result.get("success"):
        return stop_result
    # The old engine may still be holding the port after our own process exited (or it was never ours).
    leftover = await _stop_port_engine()
    if leftover is not None and not leftover.get("success"):
        return leftover
    _clear_engine_logs()
    launch_args = {**_engine_launch_args, **args}  # caller can override any field
    port = _target_port(list(launch_args.get("args", [])))
    if port is not None and not await _wait_port_free(port):
        return {"success": False, "error": f"port {port} is still in use after stopping the engine; not relaunching"}
    return await _launch_engine(launch_args)


def _stale_binary_note(exe: Path) -> str | None:
    """A warning when the chosen engine binary is much older than another engine build on this machine
    (feedback 2026-12-19: restart_engine {config:'Debug'} ran a three-day-old Debug exe -- missing routes and
    fixes -- and nothing said so). Hours, so an incremental rebuild of the other config never trips it."""
    try:
        mine = exe.stat().st_mtime
    except OSError:
        return None
    others = [PROJECT_ROOT / "build" / "editor" / c / "phyxel.exe" for c in ("Debug", "Release", "RelWithDebInfo")]
    promoted = _promoted_binary()
    if promoted is not None:
        others.append(promoted)
    newest, newest_path = mine, None
    for o in others:
        try:
            if o.resolve() != exe.resolve() and o.stat().st_mtime > newest:
                newest, newest_path = o.stat().st_mtime, o
        except OSError:
            pass
    if newest_path is None or newest - mine < 6 * 3600:
        return None
    import datetime as _dt
    fmt = lambda t: _dt.datetime.fromtimestamp(t).strftime("%Y-%m-%d %H:%M")
    if promoted is not None and exe.resolve() == promoted.resolve():
        # The promoted runtime IS the supported engine for game sessions; a newer raw build is the engine
        # session's work in progress and may be unverified (feedback 2026-12-21 EndarSpire2). Say which build
        # this is so the session can compare it with the inbox status block, instead of suggesting a switch.
        rec = _promoted_record() or {}
        return (f"OLDER RUNTIME: this is the promoted engine runtime (git {rec.get('git_head', '?')}, promoted "
                f"{rec.get('promoted_at', '?')}), but {newest_path} was built {fmt(newest)} "
                f"({(newest - mine) / 3600:.0f} h newer) and is not promoted yet. Fixes listed in "
                f"docs/feedback/inbox.md's status block after git {rec.get('git_head', '?')} are not in this engine; "
                f"ask the engine session to promote, then restart.")
    return (f"STALE BINARY: {exe} was built {fmt(mine)}, but {newest_path} is from {fmt(newest)} "
            f"({(newest - mine) / 3600:.0f} h newer). This engine lacks every change since; recent routes may 404 "
            f"and fixed bugs may reappear. Launch without 'config' (the promoted runtime) or the newer config, "
            f"or rebuild this one.")


def _promoted_record() -> dict | None:
    """The promoted runtime's record (git_head, promoted_at, binary), if any."""
    try:
        return json.loads((PROJECT_ROOT / ".phyxel-runtime" / "current.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def _promoted_binary() -> Path | None:
    """The promoted engine runtime (tools/phyxel-cli/phyxel_cli/runtime.py), if any."""
    try:
        rec = json.loads((PROJECT_ROOT / ".phyxel-runtime" / "current.json").read_text(encoding="utf-8"))
        exe = Path(rec["binary"])
        return exe if exe.is_file() else None
    except (OSError, ValueError, KeyError):
        return None


_SHADOW_SUFFIXES = (".exe", ".dll", "._pth")


def _shadow_copy(exe_path: Path) -> Path:
    """Run a build output from a COPY, never in place.

    Windows locks a running exe, so an engine launched from build/editor/<cfg>/ made every later
    link of the editor fail with LNK1104 until that engine exited - including other sessions'
    engines (feedback / 2026-12-17: three renames in one evening). The copy lives in
    .phyxel-runtime/shadow/<cfg>-<exe mtime>/ (exe + DLLs + the Python ._pth), is reused while the
    build output is unchanged, and old copies are pruned when nothing runs them. The working
    directory stays the repo root, so shaders and resources are read exactly as before."""
    src_dir = exe_path.parent
    try:
        stamp = int(exe_path.stat().st_mtime)
    except OSError:
        return exe_path
    root = PROJECT_ROOT / ".phyxel-runtime" / "shadow"
    dest = root / f"{src_dir.name}-{stamp}"
    target = dest / exe_path.name
    if not target.is_file():
        try:
            tmp = root / f".tmp-{src_dir.name}-{stamp}-{os.getpid()}"
            if tmp.exists():
                shutil.rmtree(tmp, ignore_errors=True)
            tmp.mkdir(parents=True)
            for f in src_dir.iterdir():
                if f.is_file() and f.suffix.lower() in _SHADOW_SUFFIXES and ".inuse" not in f.name:
                    shutil.copy2(f, tmp / f.name)
            try:
                tmp.rename(dest)
            except OSError:
                shutil.rmtree(tmp, ignore_errors=True)  # another session made it first
        except OSError as e:
            logger.warning(f"shadow copy failed ({e}); launching the build output in place")
            return exe_path
    # Prune other copies of this config that nothing runs (a running exe's dir cannot be deleted).
    try:
        for d in root.iterdir():
            if d.is_dir() and d != dest and d.name.startswith(src_dir.name + "-"):
                shutil.rmtree(d, ignore_errors=True)
    except OSError:
        pass
    return target if target.is_file() else exe_path


async def _launch_engine(args: dict) -> dict:
    """Launch the engine executable as a background process.

    The engine is launched on THE PORT THIS MCP SERVER TARGETS (from
    ENGINE_API_URL / PHYXEL_API_PORT), so every subsequent tool call can reach
    it. Without this, a per-project MCP (e.g. port 8093) would spawn an engine
    on the 8090 default and then report it as "not running"."""
    global _engine_process, _engine_launch_args
    config = args.get("config", "Debug")
    extra_args = list(args.get("args", []))
    # Options the tool does not know are reported, never silently dropped: a caller's skip_videos used to
    # vanish and the movie played (feedback 2026-12-22).
    ignored = sorted(k for k in args if k not in ("config", "args", "skip_videos", "mute"))
    # An explicit false REMOVES the flag: restart_engine replays the last launch's args, so without this
    # `skip_videos:false` kept a replayed --skip-videos (feedback 2027-01-02).
    for key, flag in (("skip_videos", "--skip-videos"), ("mute", "--mute")):
        if args.get(key) and flag not in extra_args:
            extra_args.append(flag)
        elif key in args and args.get(key) is False:
            extra_args = [a for a in extra_args if a != flag]

    # Check if already running
    if _engine_process and _engine_process.poll() is None:
        return {"success": True, "message": "Engine already running", "pid": _engine_process.pid}

    exe_path = PROJECT_ROOT / "build" / "editor" / config / "phyxel.exe"
    promoted = _promoted_binary()
    if EXPECTED_PROJECT and promoted is not None and "config" not in args:
        # Game sessions run the PROMOTED engine (`phyxel promote`), so engine-dev rebuilds
        # never touch a running game's binary. Pass `config` to run a build output instead.
        exe_path = promoted
    if not exe_path.exists():
        # Try old path (pre-rename)
        exe_path = PROJECT_ROOT / "build" / "game" / config / "phyxel.exe"
    if not exe_path.exists():
        # Try root copy
        exe_path = PROJECT_ROOT / "phyxel.exe"
    if not exe_path.exists():
        return {"error": f"Engine executable not found. Build the project first."}
    stale_note = _stale_binary_note(exe_path)
    if exe_path.parent.parent == PROJECT_ROOT / "build" / "editor":
        exe_path = _shadow_copy(exe_path)

    warnings = []
    if stale_note:
        warnings.append(stale_note)
    if EXPECTED_PROJECT and "--project" not in extra_args and not any(
            a in extra_args for a in ("--asset-editor", "--anim-editor")):
        # A project-pinned session launches its own project unless told otherwise.
        extra_args += ["--project", EXPECTED_PROJECT]
    if "--port" not in extra_args:
        # Bind the engine to the port this MCP targets.
        my_port = ENGINE_API_URL.rsplit(":", 1)[-1].strip("/")
        if my_port.isdigit():
            extra_args += ["--port", my_port]
            # If launching a project whose .phyxel/config.json names a different
            # port, surface the mismatch (phyxel up would use the project port).
            if "--project" in extra_args:
                try:
                    proj = Path(extra_args[extra_args.index("--project") + 1])
                    cfg_path = proj / ".phyxel" / "config.json"
                    if cfg_path.is_file():
                        proj_port = str(json.loads(cfg_path.read_text(encoding="utf-8")).get("apiPort", ""))
                        if proj_port and proj_port != my_port:
                            warnings.append(
                                f"Project config names apiPort {proj_port}, but this MCP targets "
                                f"{my_port}; launching on {my_port} so MCP tools can reach it.")
                except Exception:
                    pass  # best-effort warning only

    # Refuse a taken port instead of starting an engine that cannot bind (and reporting success).
    port = _target_port(extra_args)
    owner = engine_port.port_owner(port) if port is not None else None
    if owner is not None:
        who = "a Phyxel engine" if owner["is_engine"] else (owner["image"] or "another process")
        return {"success": False,
                "error": f"port {port} is already held by {who} (pid {owner['pid']}); "
                         f"use stop_engine / restart_engine, or launch on another --port"}

    try:
        # DEVNULL stdio is CRITICAL: the engine's embedded Python Py_Initialize blocks for ~7
        # MINUTES on an inherited pipe stdin (measured 7 min -> 8 s boot). spawn_detached also
        # breaks the engine out of this MCP server's job object, so a client that closes or
        # restarts the server no longer kills the engine it just launched (skytest 2026-12-20).
        _engine_process, spawn_warnings = engine_spawn.spawn_detached(
            [str(exe_path)] + extra_args, cwd=str(PROJECT_ROOT))
        warnings += spawn_warnings
        _engine_launch_args = dict(args)  # remember for restart
        result = {"success": True, "pid": _engine_process.pid, "executable": str(exe_path),
                  "args": extra_args}
        if ignored:
            result["ignored_options"] = ignored
            result.setdefault("note", "ignored_options are not launch_engine options (known: config, args, skip_videos)")
        rec = _promoted_record()
        if rec and Path(rec.get("binary", "")).resolve() == exe_path.resolve():
            # Which engine build this is, to compare with docs/feedback/inbox.md's status block.
            result["runtime"] = {"promoted": True, "git_head": rec.get("git_head"),
                                 "promoted_at": rec.get("promoted_at")}
        if warnings:
            result["warnings"] = warnings
        return result
    except Exception as e:
        return {"error": f"Failed to launch engine: {e}"}


def _looks_like_busy(err: str) -> bool:
    """Does this api_get error mean 'could not reach the game loop' rather than a real answer?

    api_get flattens every failure to {"error": str(e)}, so transport failures and genuine engine
    replies arrive in the same shape. Anything here means the request never got an answer, so the
    caller must report UNKNOWN instead of inventing a state.
    """
    e = err.lower()
    return any(k in e for k in (
        "timeout", "timed out", "readtimeout", "connecttimeout", "pooltimeout",
        "waiting for game loop", "read error", "remoteprotocolerror", "connection reset",
        "server disconnected", "incomplete", "temporarily unavailable",
    ))


async def _check_engine_running() -> dict:
    """Check if the engine is running and responsive."""
    global _engine_process

    process_alive = _engine_process is not None and _engine_process.poll() is None

    try:
        result = await api_get("/api/status")
        api_ok = "error" not in result
    except Exception:
        api_ok = False

    info: dict[str, Any] = {
        "process_alive": process_alive,
        "api_responsive": api_ok,
        "pid": _engine_process.pid if process_alive else None,
    }
    # The window, found by pid: ours, or (after an MCP restart, or an engine started by
    # `phyxel up`) whatever engine owns this MCP's port.
    win_pid = info["pid"]
    if win_pid is None:
        try:
            owner = engine_port.port_owner(int(ENGINE_API_URL.rsplit(":", 1)[-1].strip("/")))
            if owner and owner.get("is_engine"):
                win_pid = owner["pid"]
                info["engine_pid_on_port"] = win_pid
        except Exception:
            pass
    info["window"] = engine_spawn.window_state(win_pid)

    # Check if a project is loaded.
    #
    # ⚑DO NOT COLLAPSE "REQUEST FAILED" INTO "NO PROJECT". /api/status is served off the HTTP
    # thread and answers even while the engine is busy, but /api/project/info needs the GAME LOOP.
    # During a long job (a 64-chunk generate, a big remesh, a world load) that request times out —
    # and this used to report, confidently, that the engine was "showing the project-selector
    # screen". It sent a session off fixing a project that was loaded and fine the whole time.
    #
    # A measurement that cannot reach its subject must report UNKNOWN, not a specific value.
    # A definition / scene load can span frames, so /api/project/info may answer between its steps: read the load
    # state FIRST and never call the engine ready while it is loading (feedback 2026-12-29 skytest: engine_running said
    # boot_phase "ready" while engine_status showed structures 47/179 and game-loop calls expired).
    active_load = None
    loop_busy = None
    if api_ok:
        try:
            _st = await api_get("/api/status")
            _ld = _st.get("load") if isinstance(_st, dict) else None
            if isinstance(_ld, dict) and _ld.get("active"):
                active_load = _ld
            _gl = _st.get("game_loop") if isinstance(_st, dict) else None
            if isinstance(_gl, dict):
                info["game_loop"] = _gl
                if _gl.get("responsive") is False:
                    loop_busy = _gl
        except Exception:
            pass
    if api_ok:
        project = await api_get("/api/project/info")
        err = str(project.get("error", "")) if isinstance(project, dict) else ""
        if not err:
            info["project_loaded"] = True
            info["project_dir"] = project.get("project_dir", "")
            if "world_booted" in project:
                info["world_booted"] = bool(project.get("world_booted"))
                info["boot_phase"] = project.get("boot_phase")
            if active_load:
                info["boot_phase"] = "loading"
                info["load_progress"] = active_load
                info["project_warning"] = (
                    f"LOADING '{active_load.get('definition')}': phase {active_load.get('phase')} "
                    f"{active_load.get('done')}/{active_load.get('total')}. Not ready: game-loop calls may expire "
                    "until the load ends. Re-check until ready is true.")
                if project.get("boot_phase") == "failed":
                    info["world_error"] = project.get("world_error", "world boot failed")
                    info["project_warning"] = (
                        "The project is open but its WORLD DID NOT LOAD: "
                        f"{info['world_error']}. Nothing authored is placed; fix game.json "
                        "(validate_game_definition names the cause) and restart the engine.")
        elif _looks_like_busy(err):
            # Engine alive, game loop not answering -> state genuinely unknown.
            info["project_loaded"] = None
            info["engine_busy"] = True
            info["project_warning"] = (
                "COULD NOT DETERMINE project state: the engine is alive (/api/status answered) "
                "but the GAME LOOP did not respond in time. That means the engine is BUSY — a "
                "world generation, chunk remesh or load is in progress. It does NOT mean no "
                f"project is loaded. Wait for the job to finish and re-check. (detail: {err})"
            )
            # A game-definition load reports its progress through /api/status (LoadProgress.h): name it.
            try:
                st = await api_get("/api/status")
                load = st.get("load") if isinstance(st, dict) else None
                if isinstance(load, dict) and load.get("active"):
                    info["load_progress"] = load
                    info["project_warning"] = (
                        f"The engine is LOADING the game definition '{load.get('definition')}': phase "
                        f"{load.get('phase')} {load.get('done')}/{load.get('total')}, now on "
                        f"'{load.get('item')}' ({load.get('item_ms', 0) / 1000:.1f} s on it, "
                        f"{load.get('elapsed_ms', 0) / 1000:.0f} s in all). The game loop answers when it "
                        "finishes; re-check. An item whose seconds keep rising without the count moving is "
                        "the stall to report.")
            except Exception:
                pass
        else:
            info["project_loaded"] = False
            info["project_warning"] = (
                "Engine is running but NO PROJECT is loaded (the engine answered and said so). "
                "Launch with --project <dir> or use 'open_project' to load a project."
            )

    # ONE readiness signal: true only when the engine answers, a project is loaded, no load is running and the world
    # did not fail. Everything else (fields above) explains why not.
    # ...and the game loop is taking commands now (a finished load can leave multi-second frames: feedback 2026-12-29
    # skytest, ready=true while island_check expired and screenshot returned 500).
    info["ready"] = bool(api_ok and info.get("project_loaded") is True and not active_load and not loop_busy
                         and info.get("boot_phase") not in ("failed", "loading"))
    if loop_busy and info.get("project_loaded") is True and not active_load:
        info["boot_phase"] = "busy"
        info["project_warning"] = (
            f"The game loop is BUSY: {loop_busy.get('ms_since_last_tick')} ms since it last took commands (last gap "
            f"{loop_busy.get('last_tick_gap_ms')} ms). Calls that go through it (screenshot, island_check, ...) may "
            "expire until it recovers. Re-check until ready is true.")
    if active_load and "load_progress" not in info:
        info["load_progress"] = active_load

    return info


# ============================================================================
# Game Packaging
# ============================================================================

async def _package_game(args: dict) -> dict:
    """Package a game into a standalone distributable directory."""
    name = args.get("name", "MyGame")
    definition = args.get("definition")
    output_path = args.get("output")
    config = args.get("config", "Debug")
    all_resources = args.get("allResources", False)
    include_mcp = args.get("includeMcp", False)
    title = args.get("title")
    project_dir_path = args.get("projectDir")
    prebake = args.get("prebakeWorld", False)

    # Feedback 2026-12-28 (EndarSpire2): an editor project has no C++ build of its own and the engine ships no
    # generic game binary, so this tool used to fail and point at an engine-repo command a game session may not
    # run. Such a project is now produced here: tools/produce_game.py --from-project copies it into a staging
    # build project (build/games/<name>), builds the game's own exe, packages it and smoke-launches it. The
    # editor project is only read.
    source_project = project_dir_path or (None if definition else await _resolve_project_dir({}))
    if source_project and not (Path(source_project) / "CMakeLists.txt").exists() \
            and (Path(source_project) / "game.json").is_file():
        produce = (name, Path(source_project), output_path, args.get("config", "Release"),
                   bool(args.get("skipSmoke", False)), bool(prebake), bool(all_resources))
        if args.get("background", True):
            return _start_package_job(*produce)
        return await _produce_from_project(*produce)

    # If no definition provided, export from running engine
    if not definition:
        try:
            result = await api_get("/api/game/export_definition")
            if "error" in result:
                return {"error": f"Cannot export from engine: {result['error']}"}
            definition = result
        except Exception as e:
            return {"error": f"Engine not running and no definition provided: {e}"}

    # Import the packaging tool
    import importlib.util
    pkg_script = PROJECT_ROOT / "tools" / "package_game.py"
    if not pkg_script.exists():
        return {"error": "tools/package_game.py not found"}

    spec = importlib.util.spec_from_file_location("package_game", str(pkg_script))
    pkg_mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pkg_mod)

    if output_path:
        output_dir = Path(output_path)
    else:
        docs = Path(os.environ.get("USERPROFILE", os.path.expanduser("~"))) / "Documents" / "PhyxelProjects" / name
        output_dir = docs
    output_dir = output_dir.resolve()

    # Pre-bake world if requested
    world_db_path = None
    if prebake:
        try:
            world_db_path = pkg_mod.prebake_world(ENGINE_API_URL)
        except Exception as e:
            return {"error": f"Failed to pre-bake world: {e}"}

    project_dir = Path(project_dir_path).resolve() if project_dir_path else None

    result = pkg_mod.package_game(
        name=name,
        output_dir=output_dir,
        definition=definition,
        config=config,
        include_all_resources=all_resources,
        include_mcp=include_mcp,
        window_title=title,
        project_dir=project_dir,
        world_db_path=world_db_path,
    )

    return result


_PACKAGE_JOBS: dict = {}


def _package_job_record_path(name: str) -> Path:
    return PROJECT_ROOT / "build" / "games" / name / "package_job.json"


def _write_package_job_record(job_id: str, job: dict) -> None:
    rec = {k: v for k, v in job.items() if k not in ("task", "lines")}
    rec["job_id"] = job_id
    rec["output_tail"] = job["lines"][-40:]
    rec["stage"] = _package_job_stage(job["lines"])
    try:
        path = _package_job_record_path(job["name"])
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(rec, indent=1), encoding="utf-8")
    except OSError:
        pass


def _start_package_job(name: str, project: Path, output_path, config: str, skip_smoke: bool,
                       prebake: bool, all_resources: bool = False) -> dict:
    """Feedback 2026-12-29 (EndarSpire2): producing an editor project outlived the client's 300 s tool timeout,
    the build finished orphaned and its stage results were lost. Run it as a job and keep the record."""
    import time as _time, uuid as _uuid
    job_id = "package_" + _uuid.uuid4().hex[:8]
    job = {"name": name, "state": "running", "started": _time.time(), "lines": [], "result": None, "error": None}

    async def _run():
        try:
            job["result"] = await _produce_from_project(name, project, output_path, config, skip_smoke, prebake,
                                                        all_resources, sink=job["lines"])
            job["state"] = "done" if job["result"].get("success") else "failed"
        except Exception as e:  # report, never lose the progress so far
            job["state"], job["error"] = "failed", f"{type(e).__name__}: {e}"
        job["finished"] = _time.time()
        _write_package_job_record(job_id, job)

    job["task"] = asyncio.get_event_loop().create_task(_run())
    _PACKAGE_JOBS[job_id] = job
    _write_package_job_record(job_id, job)
    return {"job_id": job_id, "state": "running", "name": name,
            "note": "poll package_game_status {job_id}; a first Release build of a game takes 5-15 minutes"}


def _package_game_status(job_id, name=None) -> dict:
    import time as _time
    job = _PACKAGE_JOBS.get(job_id) if job_id else None
    if job is None and (name or not job_id):
        if not name:
            return {"jobs": [{"job_id": k, "name": j["name"], "state": j["state"]} for k, j in _PACKAGE_JOBS.items()]}
        path = _package_job_record_path(name)
        if path.is_file():
            rec = json.loads(path.read_text(encoding="utf-8"))
            rec["note"] = "read from the saved record; a 'running' record from a stopped MCP server never finished"
            return rec
    if job is None:
        return {"error": f"no package_game job '{job_id}' in this MCP server; pass name to read its saved record"}
    end = job.get("finished", _time.time())
    return {"job_id": job_id, "name": job["name"], "state": job["state"], "stage": _package_job_stage(job["lines"]),
            "elapsed_s": round(end - job["started"], 1), "error": job["error"],
            "output_tail": job["lines"][-25:], "result": job["result"]}


def _package_job_stage(lines: list) -> str | None:
    """The latest "[stage] <name>" progress line produce_game printed: the stage running now (or last run)."""
    for line in reversed(lines):
        if line.startswith("[stage] "):
            return line[len("[stage] "):].strip()
    return None


async def _produce_from_project(name: str, project: Path, output_path: str | None, config: str,
                                skip_smoke: bool, prebake: bool, all_resources: bool = False,
                                sink: list | None = None) -> dict:
    """Run tools/produce_game.py --from-project (build + package + smoke) off the event loop."""
    if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name or ""):
        return {"success": False, "error": f"name '{name}' must be a C++ identifier (letters, digits, _) - it "
                                           f"names the game's executable and build target"}
    cmd = [sys.executable, str(PROJECT_ROOT / "tools" / "produce_game.py"), name,
           "--from-project", str(project.resolve()), "--config", config or "Release"]
    if output_path:
        cmd += ["--output", str(Path(output_path).resolve())]
    if skip_smoke:
        cmd.append("--skip-smoke")
    if prebake:
        cmd.append("--prebake-world")
    if all_resources:  # feedback 2026-12-31 (EndarSpire2): this flag was dropped on the way to the producer
        cmd.append("--all-resources")
    # limit: one output line can be very long (a shutil.Error lists every failed file); the 64 KiB default raised
    # "Separator is found, but chunk is longer than limit" and hid the real error (EndarSpire2 2026-12-31).
    proc = await asyncio.create_subprocess_exec(*cmd, cwd=str(PROJECT_ROOT), limit=64 * 1024 * 1024,
                                                stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
    chunks: list = []
    err_chunks: list = []

    async def _pump(stream, store):
        while True:
            line = await stream.readline()
            if not line:
                break
            store.append(line)
            if sink is not None:
                sink.append(line.decode("utf-8", "replace").rstrip()[:300])

    try:
        # stderr carries produce_game's live progress ("[stage] <name>" + each step's output, feedback 2026-12-30)
        await asyncio.wait_for(asyncio.gather(_pump(proc.stdout, chunks), _pump(proc.stderr, err_chunks)),
                               timeout=3600)
        err = b"".join(err_chunks)
        await proc.wait()
    except asyncio.TimeoutError:
        proc.kill()
        return {"success": False, "error": "produce_game ran over an hour and was stopped", "command": cmd}
    text = b"".join(chunks).decode("utf-8", "replace").replace("\r\n", "\n")
    # The launch check's game log shares stdout; the result is the last thing printed, an indented JSON object.
    start = 0 if text.startswith("{\n") else (text.rfind("\n{\n") + 1 if "\n{\n" in text else -1)
    try:
        result = json.loads(text[start:]) if start >= 0 else {}
    except json.JSONDecodeError:
        result = {}
    if not result:
        result = {"success": False, "output_tail": text[-3000:]}
    result["produced_from_project"] = str(project.resolve())
    result["command"] = " ".join(cmd)
    if proc.returncode != 0:
        result["success"] = False
        result["stderr_tail"] = err.decode("utf-8", "replace")[-3000:]
    return result


# ============================================================================
# Entry Point
# ============================================================================

def _private_transport_stdin():
    """Windows: read the client's stdin pipe through a PRIVATE duplicate and point fd 0 and the process
    STD_INPUT_HANDLE at NUL.

    The transport keeps a synchronous ReadFile pending on the stdin pipe for the whole session. On Windows any
    other thread that then queries that handle -- every C runtime a newly loaded native module brings up does
    (GetFileType on the std handles) -- blocks until the client writes again. A tool that lazily imports numpy /
    trimesh / scipy (meshy_import) therefore hung forever under a plain anonymous-pipe client (a Python
    subprocess.Popen batch driver), while Claude Code's overlapped pipes hid it (feedback 2026-12-22
    EndarSpire2). Returns None when nothing was changed (non-Windows, or the swap failed)."""
    if not sys.platform.startswith("win"):
        return None
    try:
        import ctypes
        import io
        import msvcrt
        import anyio
        private_fd = os.dup(0)
        nul_fd = os.open(os.devnull, os.O_RDONLY)
        os.dup2(nul_fd, 0)
        os.close(nul_fd)
        ctypes.windll.kernel32.SetStdHandle(-10, msvcrt.get_osfhandle(0))   # STD_INPUT_HANDLE -> NUL
        raw = io.open(private_fd, "rb", buffering=0, closefd=True)
        return anyio.wrap_file(io.TextIOWrapper(io.BufferedReader(raw), encoding="utf-8", errors="replace"))
    except Exception as e:  # keep the old behaviour rather than fail to start
        logger.warning(f"stdin isolation skipped: {e}")
        return None


async def _run_acceptance(args: dict) -> dict:
    """Feedback EndarSpire2 2026-12-31: a cold-start, player-route-only acceptance run with one artifact."""
    scenario = args.get("scenario")
    if not scenario and args.get("scenario_path"):
        try:
            scenario = json.loads(Path(args["scenario_path"]).read_text(encoding="utf-8-sig"))
        except Exception as e:
            return {"success": False, "error": f"cannot read scenario_path: {e}"}
    if not isinstance(scenario, dict) or not isinstance(scenario.get("steps"), list):
        return {"success": False, "error": "pass 'scenario' (or 'scenario_path') with a 'steps' list"}
    scenario = dict(scenario)
    if "restart" in args:
        scenario["restart"] = bool(args["restart"])
    project = await _resolve_project_dir(args)
    out = Path(args["out"]) if args.get("out") else acceptance_runner.default_out_dir(
        Path(project) if project else PROJECT_ROOT, scenario.get("name", "scenario"))

    async def restart():
        if not _engine_launch_args:
            return {"success": False, "error": "this MCP server did not launch the engine, so it cannot cold-restart "
                                               "it: launch_engine first, or pass restart:false"}
        return await _restart_engine({})

    runner = acceptance_runner.Runner(lambda p, q: api_get(p, q), lambda p, b: api_post(p, b), restart, out)
    result = await runner.run(scenario)
    return {"success": True, **acceptance_runner.summary(result)}


# Runtime state a reload must keep (the launched engine, background jobs, the HTTP client and the port it
# talks to, the open-project guard). Everything else - tool definitions, handlers, constants - is replaced.
_RELOAD_KEEP = (
    "server", "http_client", "ENGINE_API_URL", "TOOLSET", "_engine_process", "_engine_launch_args",
    "_asset_editor_process", "_asset_editor_port", "_BUILD_PROC", "_BUILD_META", "_project_open_count",
    "_project_open_idle", "_MESHY_JOBS", "_GENERATE_ASSET_JOBS", "_PACKAGE_JOBS", "_RELOAD_COUNT",
)
_RELOAD_COUNT = 0


async def _reload_mcp_tools() -> dict:
    """Feedback skytest 2026-12-31: a session could not pick up new tool schemas without the owner reconnecting
    its MCP server (killing the server also killed its engine). Re-run this file's code in this module's own
    namespace, keeping the runtime state above, reload the helper modules it imports, then tell the client
    the tool list changed."""
    import importlib
    g = globals()
    before = {t.name for t in _all_tools() if toolsets.allowed(t.name, TOOLSET)}
    kept = {k: g[k] for k in _RELOAD_KEEP if k in g}
    try:
        source = Path(__file__).read_text(encoding="utf-8")
        code = compile(source, __file__, "exec")
        for mod in (production_tracker, engine_identity, toolsets, feedback_inbox, engine_spawn, engine_guide,
                    engine_port, acceptance_runner):
            importlib.reload(mod)
        # Every other helper loaded from this folder too - the ones imported on first use (character_mcp behind
        # import_character, ...) stayed cached in sys.modules and kept their old code (EndarSpire2 2027-01-02:
        # import_character still had no rest_facing after a reload).
        import sys as _sys
        here = Path(__file__).resolve().parent
        fixed = {production_tracker, engine_identity, toolsets, feedback_inbox, engine_spawn, engine_guide,
                 engine_port, acceptance_runner}
        helpers = sorted(m.__name__ for m in fixed)
        for name, mod in list(_sys.modules.items()):
            f = getattr(mod, "__file__", None)
            if not f or mod in fixed or name in ("__main__", __name__):
                continue
            try:
                if Path(f).resolve().parent == here and Path(f).resolve() != Path(__file__).resolve():
                    importlib.reload(mod)
                    helpers.append(name)
            except Exception as e:
                raise RuntimeError(f"helper module '{name}' did not reload: {e}")
    except Exception as e:  # a broken file is refused before anything is replaced
        return {"success": False, "error": f"reload refused, nothing changed: {e}"}
    real_name = g.get("__name__")
    g["__name__"] = "phyxel_mcp_server_reload"   # never re-run main()
    try:
        exec(code, g)
    except Exception as e:
        g.update(kept)
        g["__name__"] = real_name
        return {"success": False, "error": f"reload failed part-way (state kept; reconnect if tools misbehave): {e}"}
    g["__name__"] = real_name
    g.update(kept)
    g["_RELOAD_COUNT"] = kept.get("_RELOAD_COUNT", 0) + 1
    after = {t.name for t in g["_all_tools"]() if g["toolsets"].allowed(t.name, g["TOOLSET"])}
    notified = False
    try:
        await server.request_context.session.send_tool_list_changed()
        notified = True
    except Exception as e:
        logger.warning(f"tool list change notification not sent: {e}")
    return {"success": True, "reloads": g["_RELOAD_COUNT"], "tools_before": len(before), "tools_after": len(after),
            "added": sorted(after - before), "removed": sorted(before - after), "client_notified": notified,
            "engine_kept_running": kept.get("_engine_process") is not None, "modules_reloaded": sorted(set(helpers))}


async def main():
    logger.info(f"Starting Phyxel MCP server (engine API: {ENGINE_API_URL})")
    async with stdio_server(stdin=_private_transport_stdin()) as (read_stream, write_stream):
        from mcp.server.lowlevel.server import NotificationOptions
        # tools_changed: reload_mcp_tools tells the client to fetch the new tool list.
        init_options = server.create_initialization_options(
            notification_options=NotificationOptions(tools_changed=True))
        await server.run(read_stream, write_stream, init_options)


if __name__ == "__main__":
    import asyncio
    asyncio.run(main())
