"""Hermetic contract tests for the standalone game packager."""

import json
import sys
from pathlib import Path


TOOLS_DIR = Path(__file__).resolve().parent.parent / "tools"
sys.path.insert(0, str(TOOLS_DIR))

import package_game  # noqa: E402


def _write(path: Path, contents: bytes = b"fixture") -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(contents)


def test_packager_requires_every_generated_shell_overlay():
    required = set(package_game.REQUIRED_RESOURCES)
    assert {
        "resources/character_parts.json",
        "resources/appearance_presets.json",
        "resources/ui/intro_screen.json",
        "resources/ui/narrative_screen.json",
        "resources/ui/victory_screen.json",
        "resources/ui/game_over_screen.json",
        "resources/ui/credits_screen.json",
    } <= required


def test_scan_game_definition_treats_door_templates_as_boot_critical():
    needs = package_game.scan_game_definition(
        {"doors": [{"id": "airlock", "template": "door_ship_bulkhead"}]}
    )
    assert needs["templates"] == {"door_ship_bulkhead"}


def test_scan_game_definition_finds_declaratively_equipped_items():
    needs = package_game.scan_game_definition({
        "triggers": [{
            "then": [
                {"type": "equip_npc_item", "name": "Trask", "item": "blue_blade"},
                {"type": "equip_npc_item", "name": "Bandon", "item_id": "red_blade"},
            ],
        }],
    })

    assert needs["items"] == {"blue_blade", "red_blade"}


def test_scan_game_definition_finds_behavior_owned_npc_weapons():
    needs = package_game.scan_game_definition({
        "npcs": [{
            "name": "Boarder Alpha",
            "behavior": "ranged",
            "weapon": "energy_pistol",
        }],
    })

    assert needs["items"] == {"energy_pistol"}


def test_scan_game_definition_finds_player_weapon():
    needs = package_game.scan_game_definition({
        "player": {
            "type": "animated",
            "weapon": "short_sword",
        },
    })

    assert needs["items"] == {"short_sword"}


def test_scan_game_definition_finds_container_content_items():
    needs = package_game.scan_game_definition({
        "containers": [{
            "id": "opening_footlocker",
            "contents": [
                {"item": "short_sword", "count": 1},
                {"id": "health_potion", "count": 2},
            ],
        }],
    })

    assert needs["items"] == {"short_sword", "health_potion"}


def test_package_project_produces_runnable_layout(tmp_path, monkeypatch):
    """A built project packages without reaching into a real Phyxel checkout."""
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"

    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", ["world.vert.spv"])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game,
        "REQUIRED_RESOURCES",
        ["resources/materials.json"],
    )

    _write(engine_root / "shaders" / "world.vert.spv")
    _write(engine_root / "resources" / "materials.json", b"{}")
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "cache" / "textures" / "voxel_bc7_albedo_512.bin", b"cache")
    _write(project / "build" / "Debug" / "ContractGame.exe", b"binary")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll", b"python-runtime")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode("utf-8"),
    )
    _write(project / "worlds" / "default.db", b"sqlite")
    _write(project / "private_reference" / "beat_map.json", b'{"local_only":true}')
    _write(output / "screenshots" / "stale_test_capture.png", b"old run")
    _write(output / "contractgame.log", b"old log")
    _write(output / "settings.json", b"old settings")

    game_definition = {
        "name": "Contract Game",
        "world": {"type": "Flat"},
    }
    _write(project / "game.json", json.dumps(game_definition).encode("utf-8"))
    _write(
        project / "engine.json",
        json.dumps({"window": {"title": "Contract Game"}}).encode("utf-8"),
    )

    result = package_game.package_game(
        name="ContractGame",
        output_dir=output,
        project_dir=project,
    )

    assert result["success"], result
    assert (output / "ContractGame.exe").read_bytes() == b"binary"
    assert (output / "python312.dll").read_bytes() == b"python-runtime"
    assert (output / "shaders" / "world.vert.spv").exists()
    assert (output / "resources" / "materials.json").exists()
    assert (output / "resources" / "textures" / "source" / "stone.png").exists()
    assert (output / "cache" / "textures" / "voxel_bc7_albedo_512.bin").read_bytes() == b"cache"
    assert json.loads((output / "game.json").read_text(encoding="utf-8")) == game_definition
    assert json.loads((output / "engine.json").read_text(encoding="utf-8"))["window"]["title"] == "Contract Game"
    assert (output / "worlds" / "default.db").read_bytes() == b"sqlite"
    assert not (output / "screenshots").exists()
    assert not (output / "contractgame.log").exists()
    assert not (output / "settings.json").exists()
    assert not (output / "private_reference").exists()
    assert (output / "Play ContractGame.bat").exists()
    assert (output / "README.md").exists()


def test_package_merges_project_sound_events_and_provenance(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", [])
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "sounds" / "base.wav")
    _write(engine_root / "resources" / "sounds" / "sounds.json",
           json.dumps({"events": {"ui.click": {"files": ["base.wav"]}}}).encode())
    _write(engine_root / "resources" / "sounds" / "SOURCES.json",
           json.dumps({"files": {"base.wav": {"license": "CC0"}}}).encode())
    _write(project / "resources" / "sounds" / "private" / "line.wav", b"voice")
    _write(project / "resources" / "sounds" / "sounds.json",
           json.dumps({"events": {"dialogue.trask.wake": {
               "files": ["private/line.wav"], "channel": "Voice"
           }}}).encode())
    _write(project / "resources" / "sounds" / "SOURCES.json",
           json.dumps({"files": {"private/line.wav": {
               "license": "private purchased-game placeholder", "redistributable": False
           }}}).encode())
    _write(project / "build" / "Debug" / "AudioGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode())

    result = package_game.package_game("AudioGame", output, project_dir=project)

    assert result["success"], result
    events = json.loads((output / "resources/sounds/sounds.json").read_text())["events"]
    assert {"ui.click", "dialogue.trask.wake"} <= events.keys()
    sources = json.loads((output / "resources/sounds/SOURCES.json").read_text())["files"]
    assert {"base.wav", "private/line.wav"} <= sources.keys()
    assert (output / "resources/sounds/private/line.wav").read_bytes() == b"voice"


def test_package_includes_every_compiled_runtime_shader(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", ["base.spv"])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", [])
    _write(engine_root / "shaders" / "base.spv")
    _write(engine_root / "shaders" / "future_pipeline.spv")
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(project / "build" / "Debug" / "ShaderGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode())

    result = package_game.package_game("ShaderGame", tmp_path / "dist", project_dir=project)
    assert result["success"], result
    assert (tmp_path / "dist" / "shaders" / "future_pipeline.spv").exists()


def test_package_copies_referenced_project_grid8_template(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", [])
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(project / "build" / "Debug" / "GridGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode())
    _write(project / "resources" / "templates_g8" / "rooms" / "bridge.voxel", b"# grid: 8\n")
    definition = {
        "structures": [{"type": "template", "template": "bridge"}],
    }

    result = package_game.package_game(
        "GridGame", output, definition=definition, project_dir=project
    )

    assert result["success"], result
    assert (output / "resources" / "templates_g8" / "rooms" / "bridge.voxel").exists()


def test_package_copies_template_for_declaratively_equipped_item(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game, "REQUIRED_RESOURCES", ["resources/items.json"],
    )
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "animated_characters" / "humanoid.anim")
    _write(
        engine_root / "resources" / "items.json",
        json.dumps({"items": [{
            "id": "blue_blade",
            "templateFile": "weapons/blue_blade.voxel",
        }]}).encode("utf-8"),
    )
    _write(
        engine_root / "resources" / "templates" / "weapons" / "blue_blade.voxel",
        b"# original test blade\n",
    )
    _write(project / "build" / "Debug" / "BladeGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )

    result = package_game.package_game(
        "BladeGame",
        output,
        definition={"triggers": [{"then": [{
            "type": "equip_npc_item", "name": "Trask", "item": "blue_blade",
        }]}]},
        project_dir=project,
    )

    assert result["success"], result
    assert (
        output / "resources" / "templates" / "weapons" / "blue_blade.voxel"
    ).exists()


def test_equipped_item_prefers_fine_template_over_same_named_grid8_twin(
        tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game, "REQUIRED_RESOURCES", ["resources/items.json"],
    )
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "animated_characters" / "humanoid.anim")
    _write(
        engine_root / "resources" / "items.json",
        json.dumps({"items": [{
            "id": "short_sword",
            "templateFile": "weapons/sword_short.voxel",
        }]}).encode("utf-8"),
    )
    fine = b"# grid: 81\n# fine handheld source\n"
    _write(
        engine_root / "resources" / "templates" / "weapons" / "sword_short.voxel",
        fine,
    )
    _write(
        project / "resources" / "templates_g8" / "weapons" / "sword_short.voxel",
        b"# grid: 64\n# resampled twin\n",
    )
    _write(project / "build" / "Debug" / "SwordGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )

    result = package_game.package_game(
        "SwordGame", output,
        definition={"player": {"type": "physics", "weapon": "short_sword"}},
        project_dir=project,
    )

    assert result["success"], result
    packaged = (
        output / "resources" / "templates" / "weapons" / "sword_short.voxel"
    )
    assert packaged.read_bytes() == fine
    # The held item resolves to the fine source under templates/. Since 2026-12-31 the project's whole
    # resources/ tree ships (so its grid-8 world twin is in the package too, as it is in the editor); the
    # contract is only that the item is not swapped for the twin.


def test_package_copies_template_for_behavior_owned_npc_weapon(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game, "REQUIRED_RESOURCES", ["resources/items.json"],
    )
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "animated_characters" / "humanoid.anim")
    _write(
        engine_root / "resources" / "items.json",
        json.dumps({"items": [{
            "id": "energy_pistol",
            "templateFile": "weapons/energy_pistol.voxel",
        }]}).encode("utf-8"),
    )
    _write(
        engine_root / "resources" / "templates" / "weapons" / "energy_pistol.voxel",
        b"# original test pistol\n",
    )
    _write(project / "build" / "Debug" / "RangedGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )

    result = package_game.package_game(
        "RangedGame",
        output,
        definition={"npcs": [{
            "name": "Boarder Alpha",
            "behavior": "ranged",
            "weapon": "energy_pistol",
        }]},
        project_dir=project,
    )

    assert result["success"], result
    assert (
        output / "resources" / "templates" / "weapons" / "energy_pistol.voxel"
    ).exists()


def test_package_rejects_unknown_declaratively_equipped_item(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game, "REQUIRED_RESOURCES", ["resources/items.json"],
    )
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "items.json", b'{"items": []}')
    _write(project / "build" / "Debug" / "BladeGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )

    result = package_game.package_game(
        "BladeGame",
        tmp_path / "dist",
        definition={"triggers": [{"then": [{
            "type": "equip_npc_item", "name": "Trask", "item": "missing_blade",
        }]}]},
        project_dir=project,
    )

    assert not result["success"]
    assert (
        "Referenced item not found in registry: missing_blade"
        in result["errors"]
    )


def test_missing_referenced_template_is_packaging_error(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", [])
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(project / "build" / "Debug" / "GridGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode())

    result = package_game.package_game(
        "GridGame", tmp_path / "dist",
        definition={"structures": [{"type": "template", "template": "missing_room"}]},
        project_dir=project,
    )

    assert not result["success"]
    assert "Referenced template not found: missing_room" in result["errors"]


def test_package_fails_when_required_runtime_resource_is_missing(tmp_path, monkeypatch):
    """Strict runtime inputs are errors, not successful-but-broken packages."""
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"

    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game,
        "REQUIRED_RESOURCES",
        ["resources/required.json"],
    )

    _write(project / "build" / "Debug" / "BrokenGame.exe", b"binary")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll", b"python-runtime")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode("utf-8"),
    )

    result = package_game.package_game(
        name="BrokenGame",
        output_dir=tmp_path / "dist",
        project_dir=project,
    )

    assert not result["success"]
    assert "Required resource missing: resources/required.json" in result["errors"]


def _material_project(tmp_path, monkeypatch, project_textures):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", ["resources/materials.json"])
    _write(engine_root / "resources" / "textures" / "source" / "stone.png", b"engine-stone")
    _write(engine_root / "resources" / "materials.json", json.dumps({"version": 1, "materials": [
        {"name": "Stone", "textures": {"all": "stone.png"}},
        {"name": "Glass", "textures": {"all": "stone.png"}, "alpha": 0.2},
    ]}).encode())
    for name, data in project_textures.items():
        _write(project / "resources" / "textures" / "source" / name, data)
    _write(project / "resources" / "materials.json", json.dumps({"materials": [
        {"name": "Glass", "textures": {"all": "stone.png"}, "alpha": 0.05},
        {"name": "SnowNeedles", "textures": {"side": "snow_needles.png", "top": "snow_needles_top.png"}},
    ]}).encode())
    _write(project / "build" / "Debug" / "MatGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode())
    return project


def test_package_carries_project_materials_and_textures(tmp_path, monkeypatch):
    # A project's resources/materials.json is merged over the engine's in the editor (same name = replaced at the
    # same ID, new names appended); a packaged game must ship the same catalog and the project's textures, or its
    # materials draw as the missing-texture checker (feedback 2026-12-21, skytest).
    project = _material_project(tmp_path, monkeypatch, {
        "snow_needles.png": b"p-side", "snow_needles_top.png": b"p-top", "snow_needles_nr.png": b"p-nr",
    })
    output = tmp_path / "dist"
    result = package_game.package_game("MatGame", output, project_dir=project)
    assert result["success"], result
    mats = json.loads((output / "resources/materials.json").read_text())["materials"]
    assert [m["name"] for m in mats] == ["Stone", "Glass", "SnowNeedles"]   # engine order kept, new names appended
    assert mats[1]["alpha"] == 0.05                                           # the project's Glass wins
    src = output / "resources/textures/source"
    assert (src / "stone.png").read_bytes() == b"engine-stone"
    assert (src / "snow_needles_top.png").read_bytes() == b"p-top"
    assert (src / "snow_needles_nr.png").read_bytes() == b"p-nr"            # normal+roughness sidecar too


def test_package_refuses_a_project_material_whose_texture_is_missing(tmp_path, monkeypatch):
    project = _material_project(tmp_path, monkeypatch, {"snow_needles.png": b"p-side"})
    result = package_game.package_game("MatGame", tmp_path / "dist", project_dir=project)
    assert not result["success"]
    assert any("SnowNeedles" in e and "snow_needles_top.png" in e for e in result["errors"]), result["errors"]


def test_package_resolves_scene_authored_items_and_project_rigs(tmp_path, monkeypatch):
    """Feedback 2026-12-29 EndarSpire2: items authored inside a scene's
    definition and rigs in the project's animated_characters were reported
    missing, and a menu scene was asked for a world database."""
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    output = tmp_path / "dist"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(
        package_game, "REQUIRED_RESOURCES", ["resources/items.json"],
    )
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "animated_characters" / "humanoid.anim")
    _write(engine_root / "resources" / "items.json", b'{"items": []}')
    _write(
        project / "resources" / "templates" / "weapons" / "scene_blade.voxel",
        b"# project blade\n",
    )
    _write(
        project / "resources" / "animated_characters" / "droid.anim",
        b"# project rig\n",
    )
    _write(project / "worlds" / "deck.db")
    _write(project / "build" / "Debug" / "SceneGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )

    result = package_game.package_game(
        "SceneGame",
        output,
        definition={"startScene": "menu", "scenes": [
            {"id": "menu", "sceneType": "menu", "menuLayout": {}},
            {"id": "deck", "worldDatabase": "worlds/deck.db", "definition": {
                "items": [{"id": "scene_blade",
                           "templateFile": "weapons/scene_blade.voxel"}],
                "npcs": [{"name": "Droid",
                          "animFile": "resources/animated_characters/droid.anim"}],
                "triggers": [{"then": [{
                    "type": "equip_npc_item", "name": "Droid", "item": "scene_blade",
                }]}],
            }},
        ]},
        project_dir=project,
    )

    assert result["success"], result
    assert (output / "resources" / "templates" / "weapons" / "scene_blade.voxel").exists()
    assert (output / "resources" / "animated_characters" / "droid.anim").read_bytes() == b"# project rig\n"
    assert not any("menu.db" in w for w in result["warnings"]), result["warnings"]


def test_undefined_container_only_item_is_a_warning(tmp_path, monkeypatch):
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", ["resources/items.json"])
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(engine_root / "resources" / "items.json", b'{"items": []}')
    _write(project / "build" / "Debug" / "BoxGame.exe")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll")
    _write(
        project / "build" / "CMakeCache.txt",
        f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode(),
    )
    definition = {"containers": [{"id": "locker", "contents": [{"item": "spare_parts", "count": 2}]}]}
    result = package_game.package_game("BoxGame", tmp_path / "dist", definition=definition, project_dir=project)
    assert result["success"], result
    assert any("spare_parts" in w for w in result["warnings"])

    # The same id also equipped from a trigger still needs its template.
    definition["triggers"] = [{"then": [{"type": "equip_npc_item", "name": "A", "item": "spare_parts"}]}]
    result = package_game.package_game("BoxGame", tmp_path / "dist2", definition=definition, project_dir=project)
    assert not result["success"]


def test_pickups_and_spawn_item_ship_their_items():
    """Feedback 2026-12-29 LOTR_FOFTR: game.json "pickups" and the spawn_item action name items whose held templates
    must ship (a packaged game placed none: the templates were not in the package)."""
    needs = package_game.scan_game_definition({
        "pickups": [{"id": "deed", "item": "bag_end_deed", "position": [0, 0, 0]}],
        "triggers": [{"id": "t", "then": [{"type": "spawn_item", "item": "iron_pickaxe", "position": [1, 2, 3]}]}],
    })
    assert {"bag_end_deed", "iron_pickaxe"} <= needs["items"], needs["items"]


def test_icon_only_items_package_but_world_items_still_need_a_template(tmp_path, monkeypatch):
    """Feedback 2026-12-30 EndarSpire2: stackable icon-only inventory items (no templateFile) failed packaging with
    "Referenced item has no templateFile". They now pack with a warning; an item placed in the world or held still
    needs its 3D template."""
    engine_root = tmp_path / "engine"
    project = tmp_path / "project"
    monkeypatch.setattr(package_game, "PHYXEL_ROOT", engine_root)
    monkeypatch.setattr(package_game, "REQUIRED_SHADERS", ["world.vert.spv"])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCE_DIRS", [])
    monkeypatch.setattr(package_game, "REQUIRED_RESOURCES", ["resources/materials.json", "resources/items.json"])
    _write(engine_root / "shaders" / "world.vert.spv")
    _write(engine_root / "resources" / "materials.json", b"{}")
    _write(engine_root / "resources" / "items.json", b'{"items": []}')
    _write(engine_root / "resources" / "textures" / "source" / "stone.png")
    _write(project / "build" / "Debug" / "IconGame.exe", b"binary")
    python_root = tmp_path / "python"
    python_lib = python_root / "libs" / "python312.lib"
    _write(python_lib)
    _write(python_root / "python312.dll", b"python-runtime")
    _write(project / "build" / "CMakeCache.txt",
           f"PYTHON_LIBRARIES:INTERNAL={python_lib.as_posix()}\n".encode("utf-8"))
    _write(project / "worlds" / "default.db", b"sqlite")
    _write(project / "engine.json", b"{}")
    icon_item = {"id": "repair_parts", "name": "Parts", "stackable": True, "maxStack": 9999, "icon": "x.png"}
    definition = {"name": "Icon Game", "world": {"type": "Flat"}, "items": [icon_item],
                  "containers": [{"id": "crate", "contents": [{"item": "repair_parts", "count": 3}]}]}
    _write(project / "game.json", json.dumps(definition).encode("utf-8"))

    ok = package_game.package_game(name="IconGame", output_dir=tmp_path / "dist", project_dir=project)
    assert ok["success"], ok["errors"]
    assert any("repair_parts" in w and "icon-only" in w for w in ok["warnings"]), ok["warnings"]

    definition["pickups"] = [{"id": "p", "item": "repair_parts", "position": [0, 0, 0]}]
    _write(project / "game.json", json.dumps(definition).encode("utf-8"))
    bad = package_game.package_game(name="IconGame", output_dir=tmp_path / "dist2", project_dir=project)
    assert not bad["success"]
    assert any("repair_parts" in e and "placed in the world or held" in e for e in bad["errors"]), bad["errors"]


def test_project_resources_overlay_ships_everything_game_json_names(tmp_path):
    """Feedback 2026-12-31 (EndarSpire2): 75 of 181 referenced project files (UI images, a bitmap font,
    door templates) were missing from the package. The whole project resources/ tree is laid over the
    engine's, and a referenced file still missing is reported."""
    project = tmp_path / "project"
    out = tmp_path / "out"
    _write(project / "resources" / "ui" / "kotor" / "menu" / "bg.png")
    _write(project / "resources" / "fonts" / "dialog.png")
    _write(project / "resources" / "fonts" / "dialog.txi")
    _write(project / "resources" / "templates" / "doors" / "leaf_a.voxel")
    _write(project / "resources" / "meshy" / "source.obj")          # import source: not shipped
    (project / "game.json").write_text(json.dumps({
        "hud": [{"image": "resources/ui/kotor/menu/bg.png"}, {"font": "fonts/dialog.txi"}],
        "doors": [{"template": "resources/templates/doors/leaf_a.voxel"}],
    }), encoding="utf-8")

    assert len(package_game.missing_project_references(project, out)) == 3
    package_game.overlay_project_resources(project, out)
    assert (out / "resources" / "ui" / "kotor" / "menu" / "bg.png").is_file()
    assert (out / "resources" / "fonts" / "dialog.png").is_file()
    assert (out / "resources" / "templates" / "doors" / "leaf_a.voxel").is_file()
    assert not (out / "resources" / "meshy").exists()
    assert package_game.missing_project_references(project, out) == []
