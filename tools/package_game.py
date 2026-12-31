#!/usr/bin/env python3
from __future__ import annotations

"""
package_game.py — Package a Phyxel game into a standalone distributable directory.

Creates a self-contained game directory with only the files needed to run:
  - Game executable (built from game project C++ source, or copied from engine)
  - Compiled shaders (.spv)
  - Texture atlas
  - Pre-baked world database (worlds/default.db)
  - Game definition JSON (for NPC/story loading at runtime)
  - Only the resources actually referenced by the game

The output directory can be zipped and distributed — no engine source,
build system, development tools, MCP server, or Python scripts included.

Usage:
  # Full workflow: scaffold → pre-bake → build → package
  python tools/package_game.py MyGame --from-engine --prebake-world

  # From a game project directory (has its own CMakeLists.txt)
  python tools/package_game.py MyGame --project-dir path/to/MyGame

  # Quick: use engine exe directly (legacy)
  python tools/package_game.py MyGame --definition game.json

Can also be invoked via MCP tool: package_game
"""

import argparse
import json
import os
import re
import shutil
import sys
from pathlib import Path


# ============================================================================
# Configuration
# ============================================================================

PHYXEL_ROOT = Path(__file__).resolve().parent.parent

# Compiled shaders required by the engine (SPIR-V only)
REQUIRED_SHADERS = [
    "static_voxel.vert.spv",
    "voxel.frag.spv",
    "dynamic_voxel.vert.spv",
    "debug_voxel.vert.spv",
    "debug_voxel.frag.spv",
    "debug_line.vert.spv",
    "debug_line.frag.spv",
    "character.vert.spv",
    "character.frag.spv",
    "character_instanced.vert.spv",
    "post_process.vert.spv",
    "post_process.frag.spv",
    "bloom.frag.spv",
    "shadow.vert.spv",
    "shadow.frag.spv",
]

# Always-required resource files. The texture atlas AND the boot-time JSONs the
# engine reads on startup (materials + sub-cube texture map). Without the JSONs
# the engine crashes during init — they are not optional. (cube_atlas.json is the
# legacy name; materials.json drives MaterialRegistry.)
# Also the engine default HUD definition: the data-driven game HUD is built from
# it at startup (see docs/HudSystem.md). The UISystem TTF font is bundled by the
# fonts step (§3b) below.
REQUIRED_RESOURCES = [
    "resources/textures/cube_atlas.png",
    "resources/textures/cube_atlas.json",
    "resources/materials.json",
    "resources/mc_texture_map.json",
    "resources/items.json",
    "resources/appearance_presets.json",
    "resources/character_parts.json",
    "resources/ui/default_hud.json",
    "resources/ui/pause_menu.json",
    "resources/ui/intro_screen.json",
    "resources/ui/victory_screen.json",
    "resources/ui/credits_screen.json",
    "resources/ui/settings_screen.json",
    "resources/ui/mainmenu_screen.json",
    "resources/ui/loading_screen.json",
    "resources/ui/narrative_screen.json",
    "resources/ui/game_over_screen.json",
]

# Small data registries loaded by the feature-complete generated GameShell.
# These are cheap to ship and must not depend on whether today's game.json
# happens to exercise the feature; agents can add spells/classes/AI content
# without changing native code or the packaging recipe.
REQUIRED_RESOURCE_DIRS = [
    "resources/anim",
    "resources/ai",
    "resources/behaviors",
    "resources/body_plans",
    "resources/classes",
    "resources/factions",
    "resources/interactions",
    "resources/loot_tables",
    "resources/monsters",
    "resources/races",
    "resources/rpg_items",
    "resources/spells",
]

# The default animation file an animated character/NPC falls back to when the
# definition does not name one (see GameDefinitionLoader). Must match the engine.
DEFAULT_ANIM_FILE = "resources/animated_characters/humanoid.anim"

# Animation files available to include (paths relative to engine root, as the
# engine resolves them at runtime). The legacy character*.anim live under
# resources/animated_characters/legacy/.
ALL_ANIM_FILES = [
    "resources/animated_characters/humanoid.anim",
    "resources/animated_characters/character_dragon.anim",
    "resources/animated_characters/character_female.anim",
    "resources/animated_characters/character_female2.anim",
    "resources/animated_characters/character_female3.anim",
    "resources/animated_characters/character_spider.anim",
    "resources/animated_characters/character_spider2.anim",
    "resources/animated_characters/character_spider3.anim",
    "resources/animated_characters/character_wolf.anim",
    "resources/animated_characters/legacy/character.anim",
    "resources/animated_characters/legacy/character_box.anim",
    "resources/animated_characters/legacy/character_complete.anim",
]


def find_engine_binary(config: str = "Debug") -> Path:
    """Locate the compiled engine executable."""
    candidates = [
        PHYXEL_ROOT / "build" / "game" / config / "phyxel.exe",
        PHYXEL_ROOT / "build" / "game" / "phyxel.exe",
        PHYXEL_ROOT / "build" / config / "phyxel.exe",
    ]
    for p in candidates:
        if p.exists():
            return p
    # The engine no longer builds a generic game binary (build/game was retired): the editor exe is not a game
    # (it would ship the editor's panels). A project without its own C++ build packages through produce_game.py,
    # which scaffolds the standalone exe from game.json, builds it and validates the package (feedback
    # 2026-12-27 EndarSpire2: this message used to say "build the engine first", which cannot help).
    raise FileNotFoundError(
        "No standalone game executable to package: this project has no game build of its own (no "
        "CMakeLists.txt in the project directory), and the engine ships no generic game binary. Run\n"
        "  python tools/produce_game.py <Name> --project-dir <project dir> --output <dist dir>\n"
        "from the engine repo: it scaffolds the game's C++ executable from game.json, builds Release, "
        "packages and launches it to validate. (Checked for a generic binary at: "
        + ", ".join(str(c) for c in candidates) + ")"
    )


def find_game_binary(project_dir: Path, name: str, config: str = "Debug") -> Path:
    """Locate a compiled game project executable."""
    candidates = [
        project_dir / "build" / config / f"{name}.exe",
        project_dir / "build" / f"{name}.exe",
    ]
    for p in candidates:
        if p.exists():
            return p
    raise FileNotFoundError(
        f"Game binary not found in {project_dir}/build/. "
        f"Build the game project first:\n"
        f"  cd {project_dir}\n"
        f"  cmake -B build -S .\n"
        f"  cmake --build build --config {config}"
    )


def prebake_world(engine_url: str = "http://localhost:8090") -> Path:
    """
    Save the current engine world to SQLite via the HTTP API.
    Returns the path to the saved database file.
    Requires the engine to be running with the game loaded.
    """
    import httpx

    # Save all chunks (not just dirty ones)
    resp = httpx.post(
        f"{engine_url}/api/world/save",
        json={"all": True},
        timeout=60,
    )
    resp.raise_for_status()
    result = resp.json()
    if not result.get("success"):
        raise RuntimeError(f"Failed to save world: {result}")

    # The engine saves to its configured worlds/default.db
    db_path = PHYXEL_ROOT / "worlds" / "default.db"
    if not db_path.exists():
        raise RuntimeError(f"World database not found after save: {db_path}")

    return db_path


def _item_needed_beyond_containers(item_id: str, definition) -> bool:
    """True when an item id is also equipped or wielded (anything but a
    container's contents): such a reference needs its template."""
    probe = json.loads(json.dumps(definition))
    def strip(v):
        if isinstance(v, dict):
            if isinstance(v.get("containers"), list):
                v["containers"] = []
            for c in v.values():
                strip(c)
        elif isinstance(v, list):
            for c in v:
                strip(c)
    strip(probe)
    return item_id in scan_game_definition(probe)["items"]


def scan_game_definition(definition: dict) -> dict:
    """Analyze a game definition to determine which resources are needed."""
    needs = {
        "templates": set(),
        "items": set(),
        "anim_files": set(),
        "dialogues": set(),
        "sounds": set(),
        "has_npcs": False,
        "has_player": False,
        "has_story": False,
        "has_audio": False,
        "is_multi_scene": False,
        "scene_databases": [],
        # Item definitions authored in the definition itself ("items": [...]),
        # top level or inside a scene's definition. The engine registers them
        # at load (ItemRegistry::applyProjectItems), so they are as real as the
        # packaged items.json entries.
        "authored_items": {},
        # Items only named as container contents. The engine accepts an
        # undefined one (a plain, non-stackable inventory entry), so a missing
        # definition is a warning, not a packaging failure.
        "container_items": set(),
        # Items that appear in the world or in a hand (pickups, spawn_item, equip_npc_item, NPC / player weapons):
        # these need their 3D template. Others (inventory / container / icon-only) may have none.
        "world_items": set(),
    }
    for authored in definition.get("items", []) if isinstance(definition.get("items"), list) else []:
        if isinstance(authored, dict) and authored.get("id"):
            needs["authored_items"][authored["id"]] = authored

    # Trigger/dialogue host actions can equip a registry item long after boot.
    # Its voxel template remains a hard package dependency even though no
    # structure directly names it. Walk all declarative action containers.
    def collect_action_items(value) -> None:
        if isinstance(value, dict):
            if value.get("type") in ("equip_npc_item", "spawn_item"):
                item_id = value.get("item") or value.get("item_id")
                if isinstance(item_id, str) and item_id:
                    needs["items"].add(item_id)
                    needs["world_items"].add(item_id)
            for child in value.values():
                collect_action_items(child)
        elif isinstance(value, list):
            for child in value:
                collect_action_items(child)

    collect_action_items(definition)

    # Multi-scene: recurse into each scene's definition
    if "scenes" in definition:
        needs["is_multi_scene"] = True
        for scene in definition["scenes"]:
            # A menu scene has no world: never demand a database for it.
            if scene.get("sceneType", scene.get("type")) != "menu":
                db = scene.get("worldDatabase", f"worlds/{scene.get('id', 'unknown')}.db")
                needs["scene_databases"].append(db)
            scene_def = scene.get("definition", {})
            sub = scan_game_definition(scene_def)
            needs["authored_items"].update(sub["authored_items"])
            needs["container_items"] |= sub["container_items"]
            needs["world_items"] |= sub["world_items"]
            needs["templates"] |= sub["templates"]
            needs["items"] |= sub["items"]
            needs["anim_files"] |= sub["anim_files"]
            needs["dialogues"] |= sub["dialogues"]
            needs["sounds"] |= sub["sounds"]
            needs["has_npcs"] = needs["has_npcs"] or sub["has_npcs"]
            needs["has_player"] = needs["has_player"] or sub["has_player"]
            needs["has_story"] = needs["has_story"] or sub["has_story"]
            needs["has_audio"] = needs["has_audio"] or sub["has_audio"]
        pdefaults = definition.get("playerDefaults")
        if pdefaults:
            needs["has_player"] = True
            anim = pdefaults.get("animFile", "")
            if anim:
                needs["anim_files"].add(anim)
            elif pdefaults.get("type", "animated") == "animated":
                needs["anim_files"].add(DEFAULT_ANIM_FILE)
        if definition.get("globalStory"):
            needs["has_story"] = True
        return needs

    # Check structures for template references
    for struct in definition.get("structures", []):
        if struct.get("type") == "template":
            # GameDefinitionLoader's authored structure schema calls this
            # field `template`; `name` remains accepted for older definitions.
            name = struct.get("template") or struct.get("name", "")
            if name:
                needs["templates"].add(name)

    # Kinematic authored doors are just as boot-critical as static template
    # structures. Omitting them produced a package that passed smoke while the
    # loader logged "template not found" and silently skipped every door.
    for door in definition.get("doors", []):
        if isinstance(door, dict):
            name = door.get("template", "")
            if name:
                needs["templates"].add(name)

    # game.json "pickups": item props lying in the world at boot - their item and its held template ship.
    for pickup in definition.get("pickups", []) if isinstance(definition.get("pickups"), list) else []:
        if isinstance(pickup, dict) and isinstance(pickup.get("item"), str) and pickup["item"]:
            needs["items"].add(pickup["item"])
            needs["world_items"].add(pickup["item"])

    # A container's contents can become equipped through the standard loot UI.
    # Their visual templates are therefore package dependencies even when the
    # player intentionally starts unarmed and no trigger names the item.
    for container in definition.get("containers", []):
        if not isinstance(container, dict):
            continue
        for stack in container.get("contents", []):
            if not isinstance(stack, dict):
                continue
            item_id = stack.get("item") or stack.get("id")
            if isinstance(item_id, str) and item_id:
                needs["items"].add(item_id)
                needs["container_items"].add(item_id)

    # Check NPCs
    npcs = definition.get("npcs", [])
    if npcs:
        needs["has_npcs"] = True
    for npc in npcs:
        anim = npc.get("animFile", "")
        if anim:
            needs["anim_files"].add(anim)
        # A behavior-owned weapon is equipped during NPC construction rather
        # than by an explicit trigger action.  It is still a boot-critical
        # item dependency: omitting its template leaves an armed NPC with an
        # invisible hand in an otherwise healthy package.
        weapon = npc.get("weapon", "")
        if isinstance(weapon, str) and weapon:
            needs["items"].add(weapon)
            needs["world_items"].add(weapon)
        if npc.get("storyCharacter"):
            needs["has_story"] = True

    # Check player
    player = definition.get("player", {})
    if player:
        needs["has_player"] = True
        ptype = player.get("type", "physics")
        anim = player.get("animFile", "")
        if anim:
            needs["anim_files"].add(anim)
        elif ptype == "animated":
            needs["anim_files"].add(DEFAULT_ANIM_FILE)
        # A declarative player weapon is rendered by CharacterHeldItem in the
        # standalone shell. Its fine-voxel template is boot-critical just like
        # an NPC behavior-owned weapon.
        weapon = player.get("weapon", "")
        if isinstance(weapon, str) and weapon:
            needs["items"].add(weapon)
            needs["world_items"].add(weapon)

    # Check story
    if definition.get("story"):
        needs["has_story"] = True

    return needs


def copy_file_safe(src: Path, dst: Path) -> bool:
    """Copy a file, creating parent directories as needed.  Skip if same file."""
    if not src.exists():
        return False
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists() and os.path.samefile(src, dst):
        return True
    shutil.copy2(src, dst)
    return True


def is_engine_texture_cache(path: Path) -> bool:
    """An engine BC7 array (voxel_bc7_<tag>_<size>.bin), not a per-project one (..._p<16 hex>.bin)."""
    return re.fullmatch(r"voxel_bc7_[a-z]+_\d+\.bin", path.name) is not None


def copy_tree_files(src_root: Path, dst_root: Path, keep=None) -> int:
    """Copy every regular file below a runtime directory, preserving layout.

    ``keep(path) -> bool``, when given, selects which files are copied."""
    copied = 0
    if not src_root.is_dir():
        return copied
    for src in src_root.rglob("*"):
        if src.is_file() and (keep is None or keep(src)):
            if copy_file_safe(src, dst_root / src.relative_to(src_root)):
                copied += 1
    return copied


# Project resource folders packaged by their own merge step (or never shipped: import sources).
_OVERLAY_HANDLED = {"sounds", "locale", "textures", "videos", "meshy"}
_OVERLAY_HANDLED_FILES = {"materials.json"}
_RESOURCE_EXTS = (".png", ".jpg", ".jpeg", ".txi", ".voxel", ".anim", ".json", ".wav", ".ogg", ".mp3",
                  ".mpg", ".mpeg", ".mp4", ".ttf", ".otf", ".py", ".txt", ".csv")


def overlay_project_resources(project_dir: Path, output_dir: Path) -> int:
    """Copy the project's whole resources/ tree over the engine's in the package.

    Feedback 2026-12-31 (EndarSpire2): only the folders the packager knew about were copied, so 75 of 181
    files the game used (project UI images, a bitmap font, door templates) were missing and the game fell
    back to engine assets. The editor resolves the project's resources first, then the engine's, so the
    package is the engine's resources with the project's laid over them. Folders that have their own merge
    (sounds, locale, materials/textures, videos) and import sources (meshy) are left to their own step."""
    source = project_dir / "resources"
    if not source.is_dir():
        return 0
    copied = 0
    for src in source.rglob("*"):
        if not src.is_file():
            continue
        rel = src.relative_to(source)
        if rel.parts[0] in _OVERLAY_HANDLED or (len(rel.parts) == 1 and rel.name in _OVERLAY_HANDLED_FILES):
            continue
        if "__pycache__" in rel.parts:
            continue
        if copy_file_safe(src, output_dir / "resources" / rel):
            copied += 1
    return copied


def missing_project_references(project_dir: Path, output_dir: Path) -> list[str]:
    """Every string in game.json that names an existing project file must name a packaged file too."""
    try:
        definition = json.loads((project_dir / "game.json").read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return []
    found: set[str] = set()

    def walk(node):
        if isinstance(node, dict):
            for v in node.values():
                walk(v)
        elif isinstance(node, list):
            for v in node:
                walk(v)
        elif isinstance(node, str) and node.lower().endswith(_RESOURCE_EXTS) and len(node) < 260:
            found.add(node.replace("\\", "/"))

    walk(definition)
    missing = []
    for ref in sorted(found):
        rel = ref.lstrip("/")
        for base in (project_dir, project_dir / "resources"):
            src = base / rel
            try:
                if src.is_file():
                    dst = output_dir / src.relative_to(project_dir)
                    if not dst.is_file():
                        missing.append(str(src.relative_to(project_dir)).replace("\\", "/"))
                    break
            except (OSError, ValueError):
                break
    return missing


def overlay_project_sounds(project_dir: Path, output_dir: Path) -> int:
    """Overlay a game's private/original audio without losing engine events.

    Project ``resources/sounds/sounds.json`` contributes event definitions to
    the engine catalog already copied into the package. Files and provenance
    rows are overlaid recursively. This keeps gameplay code on named events
    while allowing a local-only project to supply licensed/private recordings.
    """
    source = project_dir / "resources" / "sounds"
    if not source.is_dir():
        return 0
    target = output_dir / "resources" / "sounds"
    copied = 0
    for src in source.rglob("*"):
        if not src.is_file() or src.name in {"sounds.json", "SOURCES.json"}:
            continue
        if copy_file_safe(src, target / src.relative_to(source)):
            copied += 1

    def merge_object_file(name: str, member: str) -> None:
        nonlocal copied
        project_path = source / name
        if not project_path.is_file():
            return
        engine_path = target / name
        base = json.loads(engine_path.read_text(encoding="utf-8")) if engine_path.is_file() else {}
        overlay = json.loads(project_path.read_text(encoding="utf-8"))
        base.setdefault(member, {}).update(overlay.get(member, {}))
        if overlay.get("_comment"):
            base["_project_comment"] = overlay["_comment"]
        engine_path.parent.mkdir(parents=True, exist_ok=True)
        engine_path.write_text(json.dumps(base, indent=2) + "\n", encoding="utf-8", newline="\n")
        copied += 1

    merge_object_file("sounds.json", "events")
    merge_object_file("SOURCES.json", "files")
    return copied


def overlay_project_locales(project_dir: Path, output_dir: Path) -> int:
    """Ship the locale catalogs (docs/Localization.md): the engine's resources/locale, then the project's merged
    over them key by key (same locale id). A packaged game has no project dir at runtime, so its catalogs must
    live in the package's own resources/locale."""
    target = output_dir / "resources" / "locale"
    copied = 0
    engine_src = PHYXEL_ROOT / "resources" / "locale"
    if engine_src.is_dir():
        copied += copy_tree_files(engine_src, target)
    source = project_dir / "resources" / "locale"
    if not source.is_dir():
        return copied
    target.mkdir(parents=True, exist_ok=True)
    for src in sorted(source.glob("*.json")):
        overlay = json.loads(src.read_text(encoding="utf-8"))
        dst = target / src.name
        if dst.is_file():
            base = json.loads(dst.read_text(encoding="utf-8"))
            def strings(d):
                return d["strings"] if isinstance(d.get("strings"), dict) else {k: v for k, v in d.items() if k not in ("name", "fallback")}
            merged = {k: v for k, v in base.items() if k in ("name", "fallback")}
            merged.update({k: v for k, v in overlay.items() if k in ("name", "fallback")})
            merged["strings"] = {**strings(base), **strings(overlay)}
            overlay = merged
        dst.write_text(json.dumps(overlay, ensure_ascii=False, indent=1), encoding="utf-8")
        copied += 1
    return copied


def overlay_project_materials(project_dir: Path, output_dir: Path) -> tuple[int, list[str], str]:
    """Ship a project's own materials the way the editor loads them.

    The editor merges ``<project>/resources/materials.json`` over the engine's
    (MaterialRegistry::mergeFromJson): a same-name entry replaces the engine's
    at the SAME id, a new name is appended, in file order -- so ids stay
    deterministic. Textures resolve from ``<project>/resources/textures/source``
    first (AtlasManager::sourcePath), including ``<albedo>_nr.png``
    normal+roughness sidecars. A package that skipped this drew every project
    material as the missing-texture checker (feedback 2026-12-21, skytest).

    Returns (files copied, errors, summary). A project material naming a
    texture that neither the project nor the engine has is an error.
    """
    project_mats = project_dir / "resources" / "materials.json"
    project_src = project_dir / "resources" / "textures" / "source"
    copied = 0
    if project_src.is_dir():
        for src in project_src.rglob("*"):
            if src.is_file() and copy_file_safe(src, output_dir / "resources" / "textures" / "source" / src.relative_to(project_src)):
                copied += 1
    if not project_mats.is_file():
        return copied, [], ""
    overlay = json.loads(project_mats.read_text(encoding="utf-8"))
    if not isinstance(overlay.get("materials"), list):
        return copied, [f"{project_mats}: missing 'materials' array"], ""
    target = output_dir / "resources" / "materials.json"
    base = json.loads(target.read_text(encoding="utf-8")) if target.is_file() else {"materials": []}
    mats = base.setdefault("materials", [])
    index = {m.get("name"): i for i, m in enumerate(mats) if isinstance(m, dict)}
    added = replaced = 0
    errors: list[str] = []
    shipped_src = output_dir / "resources" / "textures" / "source"
    for m in overlay["materials"]:
        if not isinstance(m, dict) or not m.get("name"):
            errors.append(f"{project_mats}: a material entry has no name")
            continue
        for face, tex in (m.get("textures") or {}).items():
            if isinstance(tex, str) and not (shipped_src / tex).is_file():
                errors.append(f"project material '{m['name']}' face '{face}': texture '{tex}' is in neither "
                              f"{project_src} nor the engine's textures/source")
        if m["name"] in index:
            mats[index[m["name"]]] = m
            replaced += 1
        else:
            index[m["name"]] = len(mats)
            mats.append(m)
            added += 1
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(base, indent=2) + "\n", encoding="utf-8", newline="\n")
    return copied + 1, errors, f"project materials: {added} added, {replaced} replaced"


def find_template_asset(name: str, project_dir: Path | None,
                        preferred_library: str | None = None) -> tuple[Path, Path] | None:
    """Resolve one referenced template and its path relative to resources/.

    The runtime searches both the grid-8 structural library and the legacy
    C/S/M library recursively. Project-local assets take precedence over engine
    defaults so a packaged game matches the project that was built.
    """
    requested = Path(name)
    owners = [owner for owner in (project_dir, PHYXEL_ROOT) if owner is not None]
    libraries = ("templates_g8", "templates")
    if preferred_library in libraries:
        libraries = (preferred_library,) + tuple(
            library for library in libraries if library != preferred_library
        )
        # A preferred namespace is a runtime lookup contract, not merely a
        # quality preference. Search that namespace across project and engine
        # roots before accepting a same-named asset from the fallback library.
        roots = [
            (owner / "resources" / library, Path(library))
            for library in libraries
            for owner in owners
        ]
    else:
        roots = [
            (owner / "resources" / library, Path(library))
            for owner in owners
            for library in libraries
        ]

    for root, resource_root in roots:
        for relative in (requested, requested.with_suffix(".voxel") if not requested.suffix else requested):
            candidate = root / relative
            if candidate.is_file():
                return candidate, resource_root / candidate.relative_to(root)
        if root.is_dir():
            matches = sorted(
                path for path in root.rglob("*.voxel")
                if path.stem == requested.stem
            )
            if matches:
                return matches[0], resource_root / matches[0].relative_to(root)
    return None


def find_project_python_runtime(project_dir: Path) -> Path | None:
    """Resolve the Python DLL linked by a generated game's pybind11 runtime."""
    cache = project_dir / "build" / "CMakeCache.txt"
    if not cache.is_file():
        return None
    python_library = None
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("PYTHON_LIBRARIES:INTERNAL="):
            python_library = Path(line.split("=", 1)[1].replace("/", os.sep))
            break
    if not python_library:
        return None
    # <python-root>/libs/python312.lib -> <python-root>/python312.dll
    candidate = python_library.parent.parent / (python_library.stem + ".dll")
    return candidate if candidate.is_file() else None


def _check_production_completeness(project_dir, result, strict_cli: bool = False) -> None:
    """Soft-gate (docs/game-production/README.md §6.4): if the project has a production tracker,
    warn on incomplete or STALE required milestones — or BLOCK (errors) if strictPackaging/--strict.
    No tracker → skip. Read-only: recomputes staleness from input hashes WITHOUT mutating
    production.json (use `production(op=sweep)` for a persisted sweep)."""
    if project_dir is None:
        return
    if not (Path(project_dir) / ".phyxel" / "production.json").is_file():
        return
    mcp_dir = Path(__file__).resolve().parent.parent / "scripts" / "mcp"
    try:
        if str(mcp_dir) not in sys.path:
            sys.path.insert(0, str(mcp_dir))
        import production_tracker as pt
        import production_validators as pv
        prod = pt.load(project_dir)
        rep = pt.op_report(project_dir, prod)
    except Exception as e:
        result["warnings"].append(f"production tracker present but could not be read: {e}")
        return

    incomplete = list(rep["incomplete_required"])
    stale = list(rep["stale"])
    # Read-only fresh staleness: a done milestone whose validation inputs changed since validatedAt.
    for mname, m in prod.get("milestones", {}).items():
        if m.get("status") == "done" and m.get("hash") \
                and pv.input_digest(project_dir, mname) != m["hash"] and mname not in stale:
            stale.append(mname)

    strict = bool(prod.get("strictPackaging")) or strict_cli
    result["completeness"] = {
        "stage": rep["stage"], "pct_complete": rep["pct_complete"], "complete": rep["complete"],
        "total_required": rep["total_required"], "incomplete_required": incomplete,
        "stale": stale, "strict": strict,
    }
    header = (f"production completeness: stage={rep['stage']} "
              f"{rep['complete']}/{rep['total_required']} required ({rep['pct_complete']}%)")
    if not incomplete and not stale:
        result["warnings"].append(header + " — all required milestones complete, ready to ship")
        return
    result["warnings"].append(header)
    sink = result["errors"] if strict else result["warnings"]
    tag = "BLOCKING" if strict else "soft"
    if incomplete:
        sink.append(f"completeness [{tag}] {len(incomplete)} required milestone(s) incomplete: "
                    f"{', '.join(incomplete)}")
    if stale:
        sink.append(f"completeness [{tag}] {len(stale)} milestone(s) STALE (re-validate first): "
                    f"{', '.join(stale)}")
    if not strict:
        result["warnings"].append("(soft gate — packaging proceeds; set strictPackaging:true in "
                                  "production.json or pass --strict to block)")


def package_game(
    name: str,
    output_dir: Path,
    definition: dict | None = None,
    definition_path: Path | None = None,
    config: str = "Debug",
    include_all_resources: bool = False,
    include_mcp: bool = False,
    window_title: str | None = None,
    project_dir: Path | None = None,
    world_db_path: Path | None = None,
    strict: bool = False,
    motionbricks_runtime: Path | None = None,
    motionbricks_assets: Path | None = None,
    motionbricks_notices: Path | None = None,
) -> dict:
    """
    Package a complete standalone game directory.

    Args:
        project_dir: Path to a scaffolded game project (has its own CMakeLists.txt
                     and compiled executable). If None, uses the engine binary.
        world_db_path: Path to a pre-baked worlds/default.db. Copied into the package
                       so the game loads instantly without regenerating terrain.

    Returns a summary dict with counts and paths.
    """
    result = {
        "success": False,
        "output_dir": str(output_dir),
        "files_copied": 0,
        "errors": [],
        "warnings": [],
    }

    files_copied = 0
    is_game_project = project_dir is not None

    # Learned motion is an explicit, license-gated package feature. A partial
    # bundle is worse than no bundle because runtime fallback would conceal a
    # broken release, so require DLLs, models/styles, and reviewed notices.
    requested_motion = any((motionbricks_runtime, motionbricks_assets, motionbricks_notices))
    if requested_motion:
        missing = [label for label, path in (
            ("runtime", motionbricks_runtime), ("assets", motionbricks_assets),
            ("license notices", motionbricks_notices)) if path is None or not path.exists()]
        if missing:
            result["errors"].append(
                "MotionBricks packaging requires a complete reviewed bundle; missing: "
                + ", ".join(missing))
            return result

    # A distributable is a fresh artifact, not an overlay on a previous test
    # run. Overlay-copying left screenshots, logs, settings and (most seriously)
    # runtime-mutated world/player databases in the next release. Refuse any
    # target that contains a source tree, then replace the exact output folder.
    output_resolved = output_dir.resolve()
    protected_roots = [PHYXEL_ROOT.resolve()]
    if project_dir is not None:
        protected_roots.append(project_dir.resolve())
    if output_resolved == Path(output_resolved.anchor):
        result["errors"].append(
            f"Refusing to package into filesystem root: {output_resolved}"
        )
        return result
    for protected in protected_roots:
        try:
            protected.relative_to(output_resolved)
        except ValueError:
            continue
        result["errors"].append(
            f"Refusing to replace package output {output_resolved}; "
            f"it contains source tree {protected}"
        )
        return result
    try:
        if output_dir.exists():
            shutil.rmtree(output_dir)
        output_dir.mkdir(parents=True, exist_ok=False)
    except OSError as exc:
        result["errors"].append(
            f"Could not create clean package output {output_dir}: {exc}"
        )
        return result

    # ── 1. Game binary ──────────────────────────────────────────────────
    game_exe_name = f"{name}.exe"
    try:
        if is_game_project:
            src_bin = find_game_binary(project_dir, name, config)
        else:
            src_bin = find_engine_binary(config)
        dst = output_dir / game_exe_name
        shutil.copy2(src_bin, dst)
        files_copied += 1
    except FileNotFoundError as e:
        result["errors"].append(str(e))
        return result


    # phyxel_core embeds Python for game scripting. Static linking the engine
    # does not embed python3xx.dll itself, so a package that omits this runtime
    # exits at process load with Windows status 0xC0000135 before it can log.
    if is_game_project:
        python_runtime = find_project_python_runtime(project_dir)
        if python_runtime:
            shutil.copy2(python_runtime, output_dir / python_runtime.name)
            files_copied += 1
        else:
            result["errors"].append(
                "Python runtime DLL linked by phyxel_core was not found; "
                "reconfigure the project before packaging."
            )

    # Copy PDB if it exists (useful for debugging)
    pdb = src_bin.with_suffix(".pdb")
    if pdb.exists():
        shutil.copy2(pdb, output_dir / f"{name}.pdb")
        files_copied += 1

    if requested_motion:
        motion_root = output_dir / "motionbricks"
        for source, destination in (
            (motionbricks_runtime, motion_root / "runtime"),
            (motionbricks_assets, motion_root / "assets"),
            (motionbricks_notices, motion_root / "notices"),
        ):
            if source.is_dir():
                shutil.copytree(source, destination, dirs_exist_ok=True)
                files_copied += sum(1 for item in destination.rglob("*") if item.is_file())
            else:
                destination.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, destination / source.name)
                files_copied += 1

    # ── 2. Compiled shaders ─────────────────────────────────────────────
    shaders_dir = output_dir / "shaders"
    shaders_dir.mkdir(exist_ok=True)
    # RenderCoordinator initializes optional-looking pipelines (UI, water,
    # foliage, VFX, compute physics) eagerly. A hand-maintained subset made
    # packages abort later in initialization as features were added. Ship all
    # compiled runtime shaders and retain REQUIRED_SHADERS as the hard minimum.
    shader_names = set(REQUIRED_SHADERS)
    shader_names.update(p.name for p in (PHYXEL_ROOT / "shaders").glob("*.spv"))
    for shader in sorted(shader_names):
        src = PHYXEL_ROOT / "shaders" / shader
        if copy_file_safe(src, shaders_dir / shader):
            files_copied += 1
        elif shader in REQUIRED_SHADERS:
            result["errors"].append(f"Required shader not found: {shader}")
        else:
            result["warnings"].append(f"Shader not found: {shader}")

    # ── 3. Required resources (texture atlas + boot JSONs) ──────────────
    for res in REQUIRED_RESOURCES:
        src = PHYXEL_ROOT / res
        dst = output_dir / res
        if copy_file_safe(src, dst):
            files_copied += 1
        else:
            result["errors"].append(f"Required resource missing: {res}")

    for res_dir in REQUIRED_RESOURCE_DIRS:
        copied = copy_tree_files(PHYXEL_ROOT / res_dir, output_dir / res_dir)
        if copied:
            files_copied += copied
        else:
            result["errors"].append(f"Required runtime resource directory missing: {res_dir}")

    # AtlasManager constructs the runtime texture arrays from these source
    # images. cube_atlas.png is legacy metadata, not a substitute: omitting
    # source/ silently replaces every material with the fallback texture.
    texture_sources = PHYXEL_ROOT / "resources" / "textures" / "source"
    source_count = copy_tree_files(
        texture_sources, output_dir / "resources" / "textures" / "source"
    )
    if source_count:
        files_copied += source_count
    else:
        result["errors"].append(
            "Required runtime texture sources missing: resources/textures/source"
        )

    # ── 3b. Fonts ───────────────────────────────────────────────────────
    # The UISystem loads a TTF for all game UI (HUD, dialogue, menus — see
    # docs/HudSystem.md), and menu scenes may reference more via menuLayout.fonts[].
    # Copy the whole fonts dir (small) so text renders correctly.
    # Ship the source-derived BC7 arrays as an acceleration cache. Sources stay
    # authoritative (AtlasManager validates/rebuilds stale caches), but omitting
    # these files makes a clean first launch encode hundreds of layers and can
    # exceed the standalone smoke shutdown window by tens of seconds.
    # Only the engine's own arrays: a "_p<hash>" file is a per-project cache keyed by that project's absolute path
    # on this machine (AtlasManager bc7CachePath), so a package can never hit it -- and every project ever opened
    # here leaves one (~270 MB each; 48 of them made a 12 GB package, 2026-12-28).
    texture_cache_count = copy_tree_files(
        PHYXEL_ROOT / "cache" / "textures",
        output_dir / "cache" / "textures",
        keep=is_engine_texture_cache,
    )
    if texture_cache_count:
        files_copied += texture_cache_count
    else:
        result["warnings"].append(
            "Compiled texture cache not found; first launch will rebuild BC7 arrays."
        )

    fonts_src = PHYXEL_ROOT / "resources" / "fonts"
    if fonts_src.exists():
        for f in fonts_src.iterdir():
            if f.is_file():
                if copy_file_safe(f, output_dir / "resources" / "fonts" / f.name):
                    files_copied += 1
    else:
        result["warnings"].append("resources/fonts not found; menu text may be missing.")

    # ── 4. Game definition ──────────────────────────────────────────────
    # A game project ALWAYS needs game.json next to the exe: it drives world
    # regeneration, NPCs, story, scenes and triggers at runtime. If none was
    # passed explicitly, fall back to the project's own game.json so packaging
    # via --project-dir alone still produces a runnable build.
    if not definition and not definition_path and is_game_project:
        proj_def = project_dir / "game.json"
        if proj_def.exists():
            definition_path = proj_def
            result["warnings"].append(f"Using project game.json: {proj_def}")
        else:
            result["warnings"].append(
                f"No game.json found in {project_dir}; the packaged game may not load its world/NPCs.")

    if definition:
        game_def_path = output_dir / "game.json"
        game_def_path.write_text(json.dumps(definition, indent=2), encoding="utf-8")
        files_copied += 1
    elif definition_path and definition_path.exists():
        dst = output_dir / "game.json"
        shutil.copy2(definition_path, dst)
        # Load it so we can scan for dependencies (tolerate BOM)
        definition = json.loads(definition_path.read_text(encoding="utf-8-sig"))
        files_copied += 1

    # ── 5. Scan definition for resource dependencies ────────────────────
    needs = scan_game_definition(definition) if definition else {}

    # Resolve declaratively referenced items through the exact registry copied
    # into the package. Missing registry entries or visual templates are hard
    # failures; otherwise an authored equip action silently produces an empty
    # hand only after the player reaches that trigger.
    item_template_files: set[str] = set()
    if needs.get("items"):
        registry_path = output_dir / "resources" / "items.json"
        try:
            registry = json.loads(registry_path.read_text(encoding="utf-8-sig"))
            item_defs = {
                item.get("id"): item
                for item in registry.get("items", [])
                if isinstance(item, dict) and item.get("id")
            }
        except (OSError, json.JSONDecodeError) as exc:
            item_defs = {}
            result["errors"].append(
                f"Could not read packaged item registry {registry_path}: {exc}"
            )
        # Items the definition authors itself override registry entries, as
        # they do at runtime.
        item_defs.update(needs.get("authored_items", {}))
        for item_id in sorted(needs["items"]):
            item = item_defs.get(item_id)
            if item is None and item_id in needs.get("container_items", set()) \
                    and not _item_needed_beyond_containers(item_id, definition):
                result["warnings"].append(
                    f"Container item '{item_id}' is not defined in items.json or the "
                    "definition's \"items\"; it packs as a plain inventory entry"
                )
                continue
            if item is None:
                result["errors"].append(
                    f"Referenced item not found in registry: {item_id}"
                )
                continue
            template_file = item.get("templateFile", "")
            if not isinstance(template_file, str) or not template_file:
                if item_id in needs.get("world_items", set()):
                    result["errors"].append(
                        f"Referenced item has no templateFile: {item_id} (it is placed in the world or held, "
                        "which needs its 3D template)"
                    )
                else:
                    result["warnings"].append(
                        f"Item '{item_id}' has no templateFile: it packs as an icon-only inventory item "
                        "(it cannot be held or dropped into the world)"
                    )
                continue
            needs["templates"].add(template_file)
            item_template_files.add(template_file)

    # ── 6. Templates ────────────────────────────────────────────────────
    # The managers treat these as runtime library roots even when a game uses
    # only one format. Keep both present to distinguish an empty library from a
    # broken package.
    (output_dir / "resources" / "templates").mkdir(parents=True, exist_ok=True)
    (output_dir / "resources" / "templates_g8").mkdir(parents=True, exist_ok=True)
    templates_to_copy = set()
    if include_all_resources:
        templates_src = PHYXEL_ROOT / "resources" / "templates"
        if templates_src.exists():
            templates_to_copy = {f.name for f in templates_src.iterdir() if f.is_file()}
    elif needs.get("templates"):
        templates_to_copy = needs["templates"]

    for tpl in sorted(templates_to_copy):
        # ItemDefinition resolves templateFile below resources/templates.
        # Some fine items also have a resampled templates_g8 twin; selecting
        # that twin here makes the package look complete but leaves the hand
        # empty at runtime. Preserve the registry's actual namespace.
        found = find_template_asset(
            tpl, project_dir,
            preferred_library="templates" if tpl in item_template_files else None,
        )
        if found:
            src, resource_rel = found
            copied = copy_file_safe(src, output_dir / "resources" / resource_rel)
        else:
            copied = False
        if copied:
            files_copied += 1
        else:
            # Referenced content is boot-critical. A warning here creates a
            # package that starts but silently omits authored world geometry.
            result["errors"].append(f"Referenced template not found: {tpl}")

    # ── 7. Animation files ──────────────────────────────────────────────
    anim_files_to_copy = set()
    if include_all_resources:
        for af in ALL_ANIM_FILES:
            anim_files_to_copy.add(af)
    elif needs.get("anim_files"):
        anim_files_to_copy = needs["anim_files"]
    # Always include the default fallback anim if we have any animated entities
    # (NPCs default to animated; a player without an explicit animFile too).
    if needs.get("has_npcs") or needs.get("has_player"):
        anim_files_to_copy.add(DEFAULT_ANIM_FILE)

    for af in anim_files_to_copy:
        # Animation files can be at root or in resources/animated_characters/;
        # a project's own rigs take precedence over the engine's.
        src = PHYXEL_ROOT / af
        if is_game_project and project_dir:
            for candidate in (project_dir / af,
                              project_dir / "resources" / "animated_characters" / af):
                if candidate.is_file():
                    src = candidate
                    break
        if not src.exists():
            src = PHYXEL_ROOT / "resources" / "animated_characters" / af
        if not src.exists():
            src = PHYXEL_ROOT / af.replace("resources/animated_characters/", "")
        if not src.exists() and Path(af).name == af:
            # Definitions historically used a basename (for example
            # character.anim) while the shipped compatibility assets live in
            # animated_characters/legacy/.
            matches = [
                PHYXEL_ROOT / candidate
                for candidate in ALL_ANIM_FILES
                if Path(candidate).name == af
            ]
            src = next((candidate for candidate in matches if candidate.is_file()), src)
        dst = output_dir / af
        if copy_file_safe(src, dst):
            files_copied += 1
        else:
            result["errors"].append(f"Animation file not found: {af}")

    # ── 8. Dialogue files ───────────────────────────────────────────────
    if include_all_resources or needs.get("has_npcs"):
        dialogues_src = PHYXEL_ROOT / "resources" / "dialogues"
        if dialogues_src.exists():
            for f in dialogues_src.iterdir():
                if f.is_file() and f.suffix == ".json":
                    dst = output_dir / "resources" / "dialogues" / f.name
                    if copy_file_safe(f, dst):
                        files_copied += 1

    # ── 9. Sound files ──────────────────────────────────────────────────
    # ALWAYS shipped (like fonts), and recursively: engine-level gameplay SFX
    # (voxel place, furniture activate, chop) plus the sounds.json event
    # catalog, ambience.json, and the ambience/ + sfx/ subdirs all live here —
    # a game that ships without them plays silence for built-in interactions.
    sounds_src = PHYXEL_ROOT / "resources" / "sounds"
    if sounds_src.exists():
        for root, dirs, files_list in os.walk(sounds_src):
            for f in files_list:
                src = Path(root) / f
                rel = src.relative_to(PHYXEL_ROOT)
                dst = output_dir / rel
                if copy_file_safe(src, dst):
                    files_copied += 1

    # Project materials + textures: merged over the engine's exactly as the editor loads them.
    if is_game_project and project_dir:
        try:
            n, mat_errors, summary = overlay_project_materials(Path(project_dir), output_dir)
            files_copied += n
            result["errors"].extend(mat_errors)
            if summary:
                result.setdefault("notes", []).append(summary)
        except (OSError, UnicodeError, json.JSONDecodeError, TypeError) as exc:
            result["errors"].append(f"Invalid project materials: {exc}")

    # Project audio is an overlay, not a replacement: private recordings or
    # commissioned music add events while built-in interaction sounds survive.
    if is_game_project and project_dir:
        try:
            files_copied += overlay_project_sounds(project_dir, output_dir)
        except (OSError, UnicodeError, json.JSONDecodeError, TypeError) as exc:
            result["errors"].append(f"Invalid project sound overlay: {exc}")
        try:
            files_copied += overlay_project_locales(Path(project_dir), output_dir)
        except (OSError, UnicodeError, json.JSONDecodeError, TypeError, AttributeError) as exc:
            result["errors"].append(f"Invalid project locale catalog: {exc}")

    # Project movies (play_video, core/VideoPlayback.h; made by tools/convert_video.py) ship as they are.
    if is_game_project and project_dir:
        videos_src = Path(project_dir) / "resources" / "videos"
        if videos_src.is_dir():
            files_copied += copy_tree_files(videos_src, output_dir / "resources" / "videos")

    # Every other project resource (UI images, fonts, templates, rigs, dialogue...), laid over the engine's.
    if is_game_project and project_dir:
        files_copied += overlay_project_resources(Path(project_dir), output_dir)
        lost = missing_project_references(Path(project_dir), output_dir)
        if lost:
            result["errors"].append(
                f"{len(lost)} project file(s) named in game.json are not in the package: "
                + ", ".join(lost[:10]) + (" ..." if len(lost) > 10 else ""))

    # ── 10. Recipe files (story system) ─────────────────────────────────
    if include_all_resources or needs.get("has_story"):
        recipes_src = PHYXEL_ROOT / "resources" / "recipes"
        if recipes_src.exists():
            for root, dirs, files_list in os.walk(recipes_src):
                for f in files_list:
                    src = Path(root) / f
                    rel = src.relative_to(PHYXEL_ROOT)
                    dst = output_dir / rel
                    if copy_file_safe(src, dst):
                        files_copied += 1

    # ── 11. Pre-baked world database ───────────────────────────────────
    worlds_dir = output_dir / "worlds"
    worlds_dir.mkdir(exist_ok=True)

    if needs.get("is_multi_scene"):
        # Multi-scene: copy each scene's database
        for db_rel in needs.get("scene_databases", []):
            db_name = Path(db_rel).name
            # Try project dir first, then engine root. Tolerate both the correct
            # layout (worlds/<db>) and the historical double-nested one
            # (worlds/worlds/<db>) that older runtime saves produced.
            candidates = []
            if is_game_project and project_dir:
                candidates.append(project_dir / "worlds" / db_name)
                candidates.append(project_dir / "worlds" / "worlds" / db_name)
            candidates.append(PHYXEL_ROOT / "worlds" / db_name)
            candidates.append(PHYXEL_ROOT / "worlds" / "worlds" / db_name)
            copied = False
            for src in candidates:
                if src.exists():
                    dst = worlds_dir / db_name
                    if not (dst.exists() and os.path.samefile(src, dst)):
                        shutil.copy2(src, dst)
                    files_copied += 1
                    copied = True
                    break
            if not copied:
                result["warnings"].append(
                    f"Scene database '{db_name}' not found. "
                    "Run the engine and save each scene, or use --prebake-world."
                )
    elif world_db_path and world_db_path.exists():
        shutil.copy2(world_db_path, worlds_dir / "default.db")
        files_copied += 1
    elif is_game_project and (project_dir / "worlds" / "default.db").exists():
        # Game project may already have a pre-baked DB
        src_db = project_dir / "worlds" / "default.db"
        dst_db = worlds_dir / "default.db"
        if not (dst_db.exists() and os.path.samefile(src_db, dst_db)):
            shutil.copy2(src_db, dst_db)
        files_copied += 1
    else:
        result["warnings"].append(
            "No pre-baked world database. Game will start with empty world "
            "or regenerate from game.json (slow). Use --prebake-world to fix."
        )

    # ── 12. Engine config ───────────────────────────────────────────────
    # Prefer the project's own engine.json (it carries the authored window title
    # and rendering tweaks); otherwise synthesize a sensible default.
    engine_config = None
    if is_game_project and (project_dir / "engine.json").exists():
        try:
            engine_config = json.loads((project_dir / "engine.json").read_text(encoding="utf-8-sig"))
        except Exception as e:
            result["warnings"].append(f"Could not read project engine.json ({e}); generating a default.")
    if engine_config is None:
        engine_config = {
            "window": {
                "width": 1280,
                "height": 720,
                "title": window_title or name,
            },
            "rendering": {
                "max_chunk_render_distance": 96.0,
                "chunk_inclusion_distance": 128.0,
            },
        }
    if window_title:
        engine_config.setdefault("window", {})["title"] = window_title
    # Only the engine-exe path needs the auto-load hint; game projects load directly
    if not is_game_project:
        engine_config["game"] = {"definition_file": "game.json"}
    config_path = output_dir / "engine.json"
    config_path.write_text(json.dumps(engine_config, indent=2), encoding="utf-8")
    files_copied += 1

    # ── 13. Launcher script ─────────────────────────────────────────────
    launcher = output_dir / f"Play {name}.bat"
    launcher.write_text(
        f'@echo off\r\ncd /d "%~dp0"\r\nstart "" "{game_exe_name}"\r\n',
        encoding="utf-8",
    )
    files_copied += 1

    # ── 14. Python startup script (only for engine-exe packaging) ──────
    if not is_game_project:
        scripts_dir = output_dir / "scripts"
        scripts_dir.mkdir(exist_ok=True)
        startup_py = scripts_dir / "startup.py"
        startup_py.write_text(
            '"""Auto-generated startup script for packaged game."""\n'
            "import phyxel\n"
            "\n"
            "# Game definition is auto-loaded by the engine from game.json\n"
            "# This script runs during engine init for any additional setup.\n"
            'phyxel.Logger.info("startup", "Packaged game starting...")\n',
            encoding="utf-8",
        )
        files_copied += 1

    # ── 15. Optional: MCP server for AI iteration ───────────────────────
    if include_mcp:
        mcp_src = PHYXEL_ROOT / "scripts" / "mcp"
        if mcp_src.exists():
            mcp_dst = output_dir / "scripts" / "mcp"
            mcp_dst.mkdir(parents=True, exist_ok=True)
            for f in mcp_src.iterdir():
                if f.is_file() and f.suffix == ".py":
                    shutil.copy2(f, mcp_dst / f.name)
                    files_copied += 1
            result["warnings"].append("MCP server included — requires 'pip install mcp httpx'")

    # ── 16. README ──────────────────────────────────────────────────────
    readme = output_dir / "README.md"
    readme.write_text(
        f"# {name}\n\n"
        f"A voxel game built with the Phyxel Engine.\n\n"
        f"## How to Play\n\n"
        f'Double-click `Play {name}.bat` or run `{game_exe_name}` directly.\n\n'
        f"## Controls\n\n"
        f"| Key | Action |\n"
        f"|-----|--------|\n"
        f"| WASD | Move |\n"
        f"| Mouse | Look around |\n"
        f"| Space | Jump |\n"
        f"| Shift | Sprint |\n"
        f"| K | Toggle character control |\n"
        f"| V | Toggle camera mode |\n"
        f"| Left Click | Attack / Break voxel |\n"
        f"| T | Spawn template object |\n"
        f"| ESC | Exit |\n\n"
        f"## Requirements\n\n"
        f"- Windows 10/11\n"
        f"- Vulkan-compatible GPU\n"
        f"- [Vulkan Runtime](https://vulkan.lunarg.com/sdk/home) (usually pre-installed with GPU drivers)\n",
        encoding="utf-8",
    )
    files_copied += 1

    # ── Production-completeness soft-gate (game-production tracker) ──────
    _check_production_completeness(project_dir, result, strict_cli=strict)

    # ── Done ────────────────────────────────────────────────────────────
    result["success"] = len(result["errors"]) == 0
    result["files_copied"] = files_copied
    return result


# ============================================================================
# CLI
# ============================================================================

def main() -> None:
    parser = argparse.ArgumentParser(
        description="Package a Phyxel game into a standalone distributable directory."
    )
    parser.add_argument("name", help="Game name (used for executable and folder)")
    parser.add_argument(
        "--definition", "-d",
        help="Path to game definition JSON file",
        default=None,
    )
    parser.add_argument(
        "--from-engine",
        help="Export current game state from running engine (localhost:8090)",
        action="store_true",
    )
    parser.add_argument(
        "--project-dir",
        help="Path to a scaffolded game project directory (with its own CMakeLists.txt and compiled exe)",
        default=None,
    )
    parser.add_argument(
        "--prebake-world",
        help="Save the running engine's world to SQLite first, then include the pre-baked DB",
        action="store_true",
    )
    parser.add_argument(
        "--world-db",
        help="Path to an existing pre-baked worlds/default.db to include",
        default=None,
    )
    parser.add_argument(
        "--output", "-o",
        help="Output directory (default: ~/Documents/PhyxelProjects/<name>)",
        default=None,
    )
    parser.add_argument(
        "--config", "-c",
        help="Build configuration (Debug/Release, default: Debug)",
        default="Debug",
    )
    parser.add_argument(
        "--all-resources",
        help="Include all resources (not just those referenced by the definition)",
        action="store_true",
    )
    parser.add_argument(
        "--include-mcp",
        help="Include MCP server for AI agent iteration (dev only)",
        action="store_true",
    )
    parser.add_argument(
        "--title",
        help="Window title (default: game name)",
        default=None,
    )
    parser.add_argument(
        "--strict",
        help="Block packaging (error) on incomplete/stale required production milestones "
             "(default: soft-warn; overrides production.json strictPackaging)",
        action="store_true",
    )
    parser.add_argument("--motionbricks-runtime", type=Path,
                        help="Opt-in directory containing motionbricks and GGML DLLs")
    parser.add_argument("--motionbricks-assets", type=Path,
                        help="Opt-in verified directory containing g1-f32/ and styles/")
    parser.add_argument("--motionbricks-notices", type=Path,
                        help="Reviewed Apache-2.0/NVIDIA model license notice file or directory")

    args = parser.parse_args()

    if args.output:
        output_dir = Path(args.output)
    else:
        docs = Path(os.environ.get("USERPROFILE", os.path.expanduser("~"))) / "Documents" / "PhyxelProjects" / args.name
        output_dir = docs
    output_dir = output_dir.resolve()

    definition = None
    definition_path = None

    if args.definition:
        definition_path = Path(args.definition).resolve()
        if not definition_path.exists():
            print(f"Error: Definition file not found: {definition_path}", file=sys.stderr)
            sys.exit(1)
        definition = json.loads(definition_path.read_text(encoding="utf-8-sig"))
    elif args.from_engine:
        try:
            import httpx
            resp = httpx.get("http://localhost:8090/api/game/export_definition", timeout=10)
            resp.raise_for_status()
            definition = resp.json()
            print(f"Exported game definition from running engine")
        except Exception as e:
            print(f"Error: Could not export from engine: {e}", file=sys.stderr)
            sys.exit(1)

    # Pre-bake world if requested
    world_db_path = None
    if args.prebake_world:
        print("Pre-baking world (saving engine state to SQLite)...")
        try:
            world_db_path = prebake_world()
            print(f"  World saved to {world_db_path}")
        except Exception as e:
            print(f"Error: Failed to pre-bake world: {e}", file=sys.stderr)
            sys.exit(1)
    elif args.world_db:
        world_db_path = Path(args.world_db).resolve()
        if not world_db_path.exists():
            print(f"Error: World database not found: {world_db_path}", file=sys.stderr)
            sys.exit(1)

    project_dir = Path(args.project_dir).resolve() if args.project_dir else None

    print(f"Packaging game '{args.name}' -> {output_dir}")
    if project_dir:
        print(f"  Source: game project at {project_dir}")
    result = package_game(
        name=args.name,
        output_dir=output_dir,
        definition=definition,
        definition_path=definition_path,
        config=args.config,
        include_all_resources=args.all_resources,
        include_mcp=args.include_mcp,
        window_title=args.title,
        project_dir=project_dir,
        world_db_path=world_db_path,
        strict=args.strict,
        motionbricks_runtime=args.motionbricks_runtime,
        motionbricks_assets=args.motionbricks_assets,
        motionbricks_notices=args.motionbricks_notices,
    )

    if result["warnings"]:
        for w in result["warnings"]:
            print(f"  Warning: {w}")

    if result["errors"]:
        for e in result["errors"]:
            print(f"  ERROR: {e}", file=sys.stderr)
        sys.exit(1)

    print(f"  {result['files_copied']} files copied")
    print(f"  Output: {output_dir}")
    print()
    exe_path = output_dir / (args.name + ".exe")
    print(f"To run: {exe_path}")


if __name__ == "__main__":
    main()
