"""Contract tests for the one-command production orchestrator."""

import json
import os
import struct
import sys
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import produce_game  # noqa: E402


def _write_test_atlas_cache(path, source_hash, base_size, layers=2):
    offsets = []
    data_size = 0
    dimension = base_size
    for _ in range(base_size.bit_length()):
        offsets.append(data_size)
        blocks = (dimension + 3) // 4
        data_size += layers * blocks * blocks * 16
        dimension = max(1, dimension // 2)
    header = struct.pack(
        "<4sIQiiiiQ",
        b"PBX7",
        produce_game.ATLAS_CACHE_VERSION,
        source_hash,
        base_size,
        layers,
        len(offsets),
        0,
        data_size,
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + struct.pack(f"<{len(offsets)}Q", *offsets) + bytes(data_size))


def test_missing_project_requires_definition(tmp_path):
    result = produce_game.produce(
        "MissingGame",
        tmp_path / "project",
        tmp_path / "dist",
        run_smoke=False,
    )
    assert not result["success"]
    assert not result["stages"]["scaffold"]["success"]


def test_pipeline_stops_when_configure_fails(tmp_path, monkeypatch):
    project = tmp_path / "project"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")

    monkeypatch.setattr(
        produce_game,
        "find_cmake",
        lambda: "cmake",
    )
    monkeypatch.setattr(
        produce_game,
        "_run",
        lambda command, cwd: {
            "success": False,
            "returncode": 1,
            "command": command,
            "output_tail": "configure failed",
        },
    )
    result = produce_game.produce(
        "BrokenGame", project, tmp_path / "dist", run_smoke=False
    )
    assert not result["success"]
    assert result["stages"]["configure"]["output_tail"] == "configure failed"
    assert "build" not in result["stages"]


def test_new_project_scaffold_receives_definition(tmp_path, monkeypatch):
    definition = tmp_path / "game.json"
    definition.write_text(json.dumps({"name": "NewGame"}), encoding="utf-8")
    observed = {}

    def fake_create(name, project, root, game_definition):
        observed.update(name=name, definition=game_definition)
        project.mkdir(parents=True)
        (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")

    monkeypatch.setattr(produce_game.create_project, "create_project", fake_create)
    monkeypatch.setattr(produce_game, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(
        produce_game,
        "_run",
        lambda command, cwd: {
            "success": False,
            "returncode": 1,
            "command": command,
            "output_tail": "expected stop",
        },
    )
    result = produce_game.produce(
        "NewGame",
        tmp_path / "project",
        tmp_path / "dist",
        definition_path=definition,
        run_smoke=False,
    )
    assert observed == {"name": "NewGame", "definition": {"name": "NewGame"}}
    assert result["stages"]["scaffold"]["created"]


def test_existing_project_rejects_a_stale_supplied_definition(tmp_path, monkeypatch):
    project = tmp_path / "project"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")
    (project / "game.json").write_text(
        json.dumps({"name": "Game", "version": "old"}), encoding="utf-8"
    )
    requested = tmp_path / "requested.json"
    requested.write_text(
        json.dumps({"name": "Game", "version": "new"}), encoding="utf-8"
    )
    monkeypatch.setattr(
        produce_game,
        "find_cmake",
        lambda: (_ for _ in ()).throw(AssertionError("configure must not run")),
    )

    result = produce_game.produce(
        "Game",
        project,
        tmp_path / "dist",
        definition_path=requested,
        run_smoke=False,
    )

    scaffold = result["stages"]["scaffold"]
    assert not result["success"]
    assert not scaffold["success"]
    assert scaffold["definition_verified"] is False
    assert "generated assets" in scaffold["error"]


def test_existing_project_accepts_a_matching_supplied_definition(tmp_path, monkeypatch):
    project = tmp_path / "project"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")
    definition = {"name": "Game", "version": "current"}
    (project / "game.json").write_text(
        json.dumps(definition, indent=2), encoding="utf-8"
    )
    requested = tmp_path / "requested.json"
    requested.write_text(json.dumps(definition), encoding="utf-8")
    monkeypatch.setattr(produce_game, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(
        produce_game,
        "_run",
        lambda command, cwd: {
            "success": False,
            "returncode": 1,
            "command": command,
            "output_tail": "expected stop",
        },
    )

    result = produce_game.produce(
        "Game",
        project,
        tmp_path / "dist",
        definition_path=requested,
        run_smoke=False,
    )

    assert result["stages"]["scaffold"] == {
        "success": True,
        "created": False,
        "definition_verified": True,
    }
    assert "configure" in result["stages"]


def test_smoke_runs_on_isolated_copy_and_keeps_release_pristine(tmp_path, monkeypatch):
    project = tmp_path / "project"
    output = tmp_path / "dist" / "CleanGame"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")
    (project / "game.json").write_text("{}", encoding="utf-8")

    monkeypatch.setattr(produce_game, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(
        produce_game, "_run",
        lambda command, cwd: {"success": True, "returncode": 0,
                              "command": command, "output_tail": ""},
    )

    def fake_package(**kwargs):
        target = kwargs["output_dir"]
        target.mkdir(parents=True)
        (target / "CleanGame.exe").write_bytes(b"binary")
        return {"success": True, "errors": [], "warnings": [], "files_copied": 1}

    observed = {}

    def fake_smoke(executable, port, timeout):
        observed["executable"] = executable
        (executable.parent / "settings.json").write_text("test mutation")
        return {"success": True, "errors": []}

    monkeypatch.setattr(produce_game.package_game, "package_game", fake_package)
    monkeypatch.setattr(produce_game.smoke_test_standalone, "smoke_test", fake_smoke)

    result = produce_game.produce("CleanGame", project, output)

    assert result["success"]
    assert result["stages"]["smoke"]["isolated_package_copy"] is True
    assert observed["executable"].parent != output
    assert not (output / "settings.json").exists()
    assert (output / "CleanGame.exe").read_bytes() == b"binary"


def test_prebake_promotes_database_and_validated_gpu_cache_only(tmp_path, monkeypatch):
    project = tmp_path / "project"
    output = tmp_path / "dist" / "BakedGame"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")
    (project / "game.json").write_text("{}", encoding="utf-8")

    monkeypatch.setattr(produce_game, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(
        produce_game, "_run",
        lambda command, cwd: {"success": True, "returncode": 0,
                              "command": command, "output_tail": ""},
    )

    def fake_package(**kwargs):
        target = kwargs["output_dir"]
        target.mkdir(parents=True)
        (target / "BakedGame.exe").write_bytes(b"binary")
        (target / "worlds").mkdir()
        return {
            "success": True,
            "errors": [],
            "warnings": ["No pre-baked world database. Game will regenerate."],
            "files_copied": 1,
        }

    observed = {}

    def fake_prebake(executable, port, timeout):
        observed["parent"] = executable.parent
        worlds = executable.parent / "worlds"
        worlds.mkdir(exist_ok=True)
        database = worlds / "default.db"
        database.write_bytes(b"baked")
        (executable.parent / "settings.json").write_text("runtime mutation")
        return {
            "success": True,
            "errors": [],
            "database": str(database),
            "database_bytes": 5,
        }

    monkeypatch.setattr(produce_game.package_game, "package_game", fake_package)
    monkeypatch.setattr(produce_game, "prebake_standalone", fake_prebake)
    monkeypatch.setattr(
        produce_game,
        "promote_gpu_ready_atlas_cache",
        lambda runtime, target: {
            "success": True,
            "manifest": str(target / "cache" / "textures" / "atlas_cache_manifest.json"),
            "files": 4,
            "bytes": 123,
            "entries": [],
        },
    )

    result = produce_game.produce(
        "BakedGame", project, output, run_smoke=False, prebake_world=True
    )

    assert result["success"]
    assert observed["parent"] != output
    assert (output / "worlds" / "default.db").read_bytes() == b"baked"
    assert not (output / "settings.json").exists()
    assert result["stages"]["atlas_cache"]["success"]
    assert result["stages"]["package"]["files_copied"] == 7
    assert result["stages"]["package"]["warnings"] == []


def test_gpu_cache_promotion_validates_sources_layout_and_writes_manifest(tmp_path, monkeypatch):
    runtime = tmp_path / "runtime"
    output = tmp_path / "output"
    source = runtime / "resources" / "textures" / "source"
    source.mkdir(parents=True)
    (source / "panel.png").write_bytes(b"authoritative pixels")
    (runtime / "resources" / "materials.json").write_text(
        '{"materials": []}', encoding="utf-8"
    )
    monkeypatch.setattr(produce_game, "ATLAS_CACHE_CLASSES", (4, 8))
    for base_size in produce_game.ATLAS_CACHE_CLASSES:
        source_hash = produce_game._atlas_source_hash(runtime, base_size)
        for map_name in produce_game.ATLAS_CACHE_MAPS:
            _write_test_atlas_cache(
                runtime / "cache" / "textures" / f"voxel_bc7_{map_name}_{base_size}.bin",
                source_hash,
                base_size,
            )

    result = produce_game.promote_gpu_ready_atlas_cache(runtime, output)

    assert result["success"] and result["files"] == 4
    manifest = json.loads(
        (output / "cache" / "textures" / "atlas_cache_manifest.json").read_text()
    )
    assert manifest["cache_version"] == produce_game.ATLAS_CACHE_VERSION
    assert manifest["device_compatibility"]["required_feature"] == "BC7 texture compression"
    assert {entry["base_size"] for entry in manifest["entries"]} == {4, 8}


def test_gpu_cache_promotion_rejects_stale_authoritative_source_hash(tmp_path, monkeypatch):
    runtime = tmp_path / "runtime"
    source = runtime / "resources" / "textures" / "source"
    source.mkdir(parents=True)
    (source / "panel.png").write_bytes(b"current")
    (runtime / "resources" / "materials.json").write_text("{}", encoding="utf-8")
    monkeypatch.setattr(produce_game, "ATLAS_CACHE_CLASSES", (4,))
    for map_name in produce_game.ATLAS_CACHE_MAPS:
        _write_test_atlas_cache(
            runtime / "cache" / "textures" / f"voxel_bc7_{map_name}_4.bin",
            123,
            4,
        )

    try:
        produce_game.promote_gpu_ready_atlas_cache(runtime, tmp_path / "output")
    except ValueError as exc:
        assert "stale authoritative-source hash" in str(exc)
    else:
        raise AssertionError("stale cache was promoted")


def test_stage_from_project_copies_an_editor_project_without_touching_it(tmp_path):
    # Feedback 2026-12-28 (EndarSpire2): package_game from a game session needs a buildable copy of an editor
    # project (game.json, no C++). The copy is made beside it; the project itself is only read.
    src = tmp_path / "MyGame"
    (src / "resources" / "dialogues").mkdir(parents=True)
    (src / "worlds").mkdir()
    definition = {"name": "MyGame", "world": {"type": "Flat", "from": [0, 0, 0], "to": [0, 0, 0]}}
    (src / "game.json").write_text(json.dumps(definition), encoding="utf-8")
    (src / "engine.json").write_text('{"window": {"title": "Mine"}}', encoding="utf-8")
    (src / "resources" / "dialogues" / "intro.json").write_text("{}", encoding="utf-8")
    (src / "worlds" / "default.db").write_bytes(b"db")
    (src / "review").mkdir()
    (src / "review" / "capture.png").write_bytes(b"png")
    before = {p.relative_to(src): p.read_bytes() for p in src.rglob("*") if p.is_file()}

    staging = tmp_path / "stage"
    r = produce_game.stage_from_project("MyGame", src, staging)
    assert r["success"] and r["created"]
    assert (staging / "CMakeLists.txt").is_file()
    assert json.loads((staging / "game.json").read_text(encoding="utf-8")) == definition   # the project's, not the scaffold's
    assert (staging / "engine.json").read_text(encoding="utf-8") == '{"window": {"title": "Mine"}}'
    assert (staging / "resources" / "dialogues" / "intro.json").is_file()
    assert (staging / "worlds" / "default.db").read_bytes() == b"db"
    assert not (staging / "review").exists()                                            # never game content
    assert not (staging / ".mcp.json").exists()                                         # a staging copy is not linked
    assert {p.relative_to(src): p.read_bytes() for p in src.rglob("*") if p.is_file()} == before

    # A second run refreshes the copy from the project and keeps the scaffold current.
    (src / "worlds" / "default.db").write_bytes(b"db2")
    r2 = produce_game.stage_from_project("MyGame", src, staging)
    assert r2["success"] and not r2["created"]
    assert (staging / "worlds" / "default.db").read_bytes() == b"db2"

    assert not produce_game.stage_from_project("MyGame", src, src / "inner")["success"]
    assert not produce_game.stage_from_project("MyGame", tmp_path / "nothing", staging)["success"]


def test_a_package_ships_only_the_engine_texture_arrays():
    # A "_p<hash>" array is one project's cache keyed by its absolute path on the packaging machine; shipping them
    # all made a 12 GB package (2026-12-28). The engine's own arrays still ship (fast first launch).
    import package_game
    keep = package_game.is_engine_texture_cache
    assert keep(Path("voxel_bc7_albedo_1024.bin")) and keep(Path("voxel_bc7_nr_512.bin"))
    assert not keep(Path("voxel_bc7_albedo_1024_p388578d714c947b9.bin"))
    assert not keep(Path("notes.txt"))


def test_stage_from_project_skips_dev_folders_and_nested_git(tmp_path):
    # Feedback 2026-12-29 (EndarSpire2): a project-local tool `.tools/mdlops` with its own `.git` failed staging on
    # read-only git objects ([Errno 13]). Dot-folders are tooling, not game content: skipped, and a stale copy from an
    # earlier run is removed; a nested `.git` inside a content folder is skipped too.
    import stat as _stat
    src = tmp_path / "MyGame"
    (src / "resources" / "vendor" / ".git").mkdir(parents=True)
    (src / "resources" / "vendor" / "art.png").write_bytes(b"png")
    (src / "resources" / "vendor" / ".git" / "HEAD").write_text("ref", encoding="utf-8")
    obj = src / ".tools" / "mdlops" / ".git" / "objects" / "ab"
    obj.mkdir(parents=True)
    (obj / "cdef").write_bytes(b"blob")
    os.chmod(obj / "cdef", _stat.S_IREAD)                     # git objects are read-only
    (src / "game.json").write_text(json.dumps({"name": "MyGame"}), encoding="utf-8")
    staging = tmp_path / "stage"
    # an earlier run's copy of the tool, read-only object included (what made the retry fail)
    stale = staging / ".tools" / "mdlops" / ".git" / "objects" / "ab"
    stale.mkdir(parents=True)
    (stale / "cdef").write_bytes(b"blob")
    os.chmod(stale / "cdef", _stat.S_IREAD)

    r = produce_game.stage_from_project("MyGame", src, staging)
    assert r["success"], r
    assert r.get("skipped_dev_folders") == [".tools"]
    assert not (staging / ".tools").exists()
    assert (staging / "resources" / "vendor" / "art.png").is_file()
    assert not (staging / "resources" / "vendor" / ".git").exists()
    os.chmod(obj / "cdef", _stat.S_IWRITE)


def test_steps_relay_their_output_and_stage_live_on_stderr(capsys, tmp_path):
    """Feedback 2026-12-30 EndarSpire2: a package job showed no stage or output until the end. Each step's output
    goes to stderr as it arrives; stdout stays free for the one JSON result."""
    produce_game.stage("build")
    result = produce_game._run([sys.executable, "-c", "print('compiling a.cpp'); print('linking')"], tmp_path)
    captured = capsys.readouterr()
    assert result["success"] and "linking" in result["output_tail"]
    assert "[stage] build" in captured.err and "compiling a.cpp" in captured.err
    assert captured.out == ""


def test_multi_scene_prebake_is_skipped_not_failed(tmp_path, monkeypatch):
    """Feedback 2026-12-31 (EndarSpire2): a menu-start multi-scene game failed the whole package waiting
    for a default.db world. Each scene builds its own worlds/<scene>.db, so the bake is skipped."""
    project = tmp_path / "project"
    output = tmp_path / "dist" / "MenuGame"
    project.mkdir()
    (project / "CMakeLists.txt").write_text("fixture", encoding="utf-8")
    (project / "game.json").write_text(json.dumps({"scenes": [{"id": "main_menu"}, {"id": "world"}]}),
                                       encoding="utf-8")
    monkeypatch.setattr(produce_game, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(produce_game, "_run", lambda command, cwd: {"success": True, "returncode": 0,
                                                                    "command": command, "output_tail": ""})
    seen = {}

    def fake_package(**kwargs):
        seen.update(kwargs)
        kwargs["output_dir"].mkdir(parents=True)
        return {"success": True, "errors": [], "warnings": [], "files_copied": 1}

    def no_prebake(*_a, **_k):
        raise AssertionError("multi-scene games must not run the default.db pre-bake")

    monkeypatch.setattr(produce_game.package_game, "package_game", fake_package)
    monkeypatch.setattr(produce_game, "prebake_standalone", no_prebake)
    result = produce_game.produce("MenuGame", project, output, run_smoke=False, prebake_world=True,
                                  include_all_resources=True)
    assert result["success"]
    assert result["stages"]["prebake"]["skipped"]
    assert seen["include_all_resources"] is True


def test_a_volume_too_small_is_refused_before_the_build(tmp_path, monkeypatch):
    # EndarSpire2 2027-01-01: a job compiled for 17 minutes, then died copying (WinError 112, 0.05 GB free).
    project = tmp_path / "Game"
    (project / "resources").mkdir(parents=True)
    (project / "resources" / "big.bin").write_bytes(b"x" * 4096)
    ran = []
    monkeypatch.setattr(produce_game, "_run", lambda *a, **k: ran.append(a) or {"success": True})
    monkeypatch.setattr(produce_game.shutil, "disk_usage",
                        lambda p: type("U", (), {"free": 50 * 1024 * 1024, "total": 0, "used": 0})())
    result = produce_game.produce("Game", project, tmp_path / "dist" / "Game")
    pre = result["stages"]["preflight"]
    assert result["success"] is False and pre["success"] is False
    assert pre["required_bytes"] > pre["free_bytes"] == 50 * 1024 * 1024
    assert "not enough disk space" in pre["error"]
    assert "scaffold" not in result["stages"] and not ran, "nothing was built"


def test_the_preflight_counts_the_smoke_copy(tmp_path):
    project = tmp_path / "Game"
    (project / "resources").mkdir(parents=True)
    engine = tmp_path / "engine_res"
    engine.mkdir()
    one = produce_game.disk_preflight(project, tmp_path / "out", engine, False, run_smoke=False, prebake_world=False)
    two = produce_game.disk_preflight(project, tmp_path / "out", engine, False, run_smoke=True, prebake_world=False)
    assert two["estimate"]["copies"] == 2 and two["required_bytes"] > one["required_bytes"]
