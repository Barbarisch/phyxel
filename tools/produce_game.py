#!/usr/bin/env python3
"""Create, build, package, and runtime-verify a Phyxel game in one command."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import create_project
import package_game
import smoke_test_standalone


ATLAS_CACHE_VERSION = 4
ATLAS_CACHE_MAPS = ("albedo", "nr")
ATLAS_CACHE_CLASSES = (512, 1024)


def _atlas_source_hash(package_dir: Path, base_size: int) -> int:
    """Mirror AtlasManager's versioned FNV-1a authoritative-source key."""
    value = 1469598103934665603

    def mix(data: bytes) -> None:
        nonlocal value
        for byte in data:
            value ^= byte
            value = (value * 1099511628211) & 0xFFFFFFFFFFFFFFFF

    mix(struct.pack("<I", ATLAS_CACHE_VERSION))
    mix(struct.pack("<i", base_size))
    source_dir = package_dir / "resources" / "textures" / "source"
    for path in sorted((p for p in source_dir.iterdir() if p.is_file()), key=lambda p: p.name):
        data_size = path.stat().st_size
        mix(path.name.encode())
        mix(struct.pack("<Q", data_size))
        with path.open("rb") as stream:
            mix(stream.read(64 * 1024))
            if data_size > 64 * 1024:
                stream.seek(-64 * 1024, os.SEEK_END)
                mix(stream.read(64 * 1024))
    mix((package_dir / "resources" / "materials.json").read_bytes())
    return value


def _inspect_atlas_cache(path: Path, expected_hash: int, base_size: int) -> dict:
    """Reject stale, truncated, malformed, or layout-incompatible BC7 arrays."""
    header_format = "<4sIQiiiiQ"
    header_size = struct.calcsize(header_format)
    with path.open("rb") as stream:
        raw = stream.read(header_size)
        if len(raw) != header_size:
            raise ValueError(f"truncated atlas cache header: {path}")
        magic, version, source_hash, size, layers, mips, _pad, data_size = struct.unpack(
            header_format, raw
        )
        if magic != b"PBX7" or version != ATLAS_CACHE_VERSION:
            raise ValueError(f"unsupported atlas cache format: {path}")
        if source_hash != expected_hash:
            raise ValueError(f"stale authoritative-source hash: {path}")
        expected_mips = base_size.bit_length()
        if size != base_size or layers <= 0 or mips != expected_mips:
            raise ValueError(f"incompatible atlas dimensions: {path}")
        offsets_raw = stream.read(8 * mips)
        if len(offsets_raw) != 8 * mips:
            raise ValueError(f"truncated atlas cache offsets: {path}")
        offsets = list(struct.unpack(f"<{mips}Q", offsets_raw))
        expected_offsets = []
        expected_size = 0
        dimension = base_size
        for _ in range(mips):
            expected_offsets.append(expected_size)
            blocks = (dimension + 3) // 4
            expected_size += layers * blocks * blocks * 16
            dimension = max(1, dimension // 2)
        if offsets != expected_offsets or data_size != expected_size:
            raise ValueError(f"incompatible BC7 mip layout: {path}")
        payload = stream.read()
        if len(payload) != data_size:
            raise ValueError(f"truncated atlas cache payload: {path}")
    return {
        "file": path.name,
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "source_hash": f"{source_hash:016x}",
        "base_size": size,
        "layers": layers,
        "mips": mips,
    }


def promote_gpu_ready_atlas_cache(runtime_dir: Path, output_dir: Path) -> dict:
    """Promote only validated runtime-generated arrays into the pristine package."""
    source_cache = runtime_dir / "cache" / "textures"
    target_cache = output_dir / "cache" / "textures"
    entries = []
    for base_size in ATLAS_CACHE_CLASSES:
        source_hash = _atlas_source_hash(runtime_dir, base_size)
        for map_name in ATLAS_CACHE_MAPS:
            path = source_cache / f"voxel_bc7_{map_name}_{base_size}.bin"
            if not path.is_file():
                raise ValueError(
                    f"runtime did not produce required BC7 cache for {map_name}/{base_size}"
                )
            entries.append(_inspect_atlas_cache(path, source_hash, base_size))

    target_cache.mkdir(parents=True, exist_ok=True)
    for entry in entries:
        shutil.copy2(source_cache / entry["file"], target_cache / entry["file"])
    manifest = {
        "schema_version": 1,
        "cache_version": ATLAS_CACHE_VERSION,
        "container": "BC7 texture array; mip-major, layer-minor",
        "formats": {"albedo": "BC7_SRGB_BLOCK", "nr": "BC7_UNORM_BLOCK"},
        "device_compatibility": {
            "required_feature": "BC7 texture compression",
            "device_specific": False,
            "fallback": "authoritative PNG sources are packaged and rebuilt as RGBA arrays",
        },
        "entries": entries,
    }
    manifest_path = target_cache / "atlas_cache_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return {
        "success": True,
        "manifest": str(manifest_path),
        "files": len(entries),
        "bytes": sum(entry["bytes"] for entry in entries),
        "entries": entries,
    }


def find_cmake() -> str | None:
    """Find CMake on PATH or in standard Visual Studio installations."""
    found = shutil.which("cmake")
    if found:
        return found
    program_files = Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
    candidates = []
    for edition in ("Community", "Professional", "Enterprise", "BuildTools"):
        candidates.append(
            program_files
            / "Microsoft Visual Studio"
            / "2022"
            / edition
            / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
        )
    return str(next((path for path in candidates if path.is_file()), "")) or None


def _vulkan_sdk_env() -> dict:
    """os.environ plus VULKAN_SDK when it is missing but an SDK is installed.

    A game session's MCP server may be started by a client whose environment lacks VULKAN_SDK, and CMake's
    find_package(Vulkan) then fails at configure (feedback 2026-12-29 EndarSpire2). The newest installed SDK is used."""
    env = dict(os.environ)
    if env.get("VULKAN_SDK") and Path(env["VULKAN_SDK"]).is_dir():
        return env
    roots = [Path("C:/VulkanSDK")] if os.name == "nt" else [Path.home() / "VulkanSDK", Path("/opt/VulkanSDK")]
    found = []
    for root in roots:
        if root.is_dir():
            found += [d for d in root.iterdir() if d.is_dir() and (d / ("Include" if os.name == "nt" else "include")).is_dir()]
    if found:
        sdk = max(found, key=lambda d: [int(x) if x.isdigit() else x for x in d.name.replace("-", ".").split(".")])
        if os.name != "nt" and (sdk / "x86_64").is_dir():
            sdk = sdk / "x86_64"
        env["VULKAN_SDK"] = str(sdk)
    return env


def progress(message: str) -> None:
    """Feedback 2026-12-30 (EndarSpire2): a package job showed no stage or output until it finished. Progress goes
    to stderr as it happens (stdout stays the one JSON result); the MCP package job relays it."""
    try:
        sys.stderr.write(message.rstrip() + "\n")
        sys.stderr.flush()
    except (OSError, ValueError, UnicodeError):
        pass


def stage(name: str) -> None:
    progress(f"[stage] {name}")


def _run(command: list[str], cwd: Path) -> dict:
    """Run a step, relaying each output line to stderr as it arrives; keep the tail for the result."""
    tail: list[str] = []
    size = 0
    try:
        process = subprocess.Popen(
            command,
            cwd=str(cwd),
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            env=_vulkan_sdk_env(),
        )
    except OSError as exc:
        return {
            "success": False,
            "returncode": None,
            "command": command,
            "output_tail": str(exc),
        }
    for line in process.stdout:
        progress("  " + line)
        tail.append(line)
        size += len(line)
        while size > 6000 and len(tail) > 1:
            size -= len(tail.pop(0))
    process.wait()
    return {
        "success": process.returncode == 0,
        "returncode": process.returncode,
        "command": command,
        "output_tail": "".join(tail)[-6000:],
    }


def prebake_standalone(executable: Path, port: int, startup_timeout: float) -> dict:
    """Persist a packaged switched world through its localhost-only test API."""
    executable = executable.resolve()
    if not executable.is_file():
        return {"success": False, "errors": [f"executable not found: {executable}"]}

    base = f"http://127.0.0.1:{port}"
    process = subprocess.Popen(
        [str(executable), "--test", str(port), "--mute"],
        cwd=str(executable.parent),
    )
    started_at = time.monotonic()
    deadline = started_at + startup_timeout
    result: dict | None = None
    try:
        render = None
        while time.monotonic() < deadline and process.poll() is None:
            try:
                render = smoke_test_standalone._request(
                    base, "/api/render/stats", timeout=10.0
                )
                if render.get("voxfound_clusters", 0) > 0:
                    break
            except Exception:
                pass
            time.sleep(0.2)
        if render is None or render.get("voxfound_clusters", 0) <= 0:
            result = {
                "success": False,
                "errors": ["switched world did not become ready for pre-baking"],
            }
            return result

        saved = smoke_test_standalone._request(
            base,
            "/api/debug/voxfound_preview",
            {"save": True},
            timeout=120.0,
        )
        if saved.get("error"):
            result = {"success": False, "errors": [saved["error"]], "save": saved}
            return result
        if int(saved.get("saved_chunks", 0)) <= 0:
            result = {
                "success": False,
                "errors": ["switched-world save produced no persisted chunks"],
                "save": saved,
            }
            return result

        result = {
            "success": True,
            "errors": [],
            "startup_seconds": round(time.monotonic() - started_at, 3),
            "save": saved,
        }
        return result
    finally:
        response = {}
        forced = False
        if process.poll() is None:
            try:
                response = smoke_test_standalone._request(
                    base, "/api/engine/shutdown", {}, timeout=3.0
                )
                if not response.get("success"):
                    raise RuntimeError(response.get("error", "shutdown rejected"))
                process.wait(timeout=30.0)
            except Exception:
                forced = True
                process.terminate()
                try:
                    process.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=3.0)
        if result is not None:
            database = executable.parent / "worlds" / "default.db"
            result["database"] = str(database)
            result["database_bytes"] = database.stat().st_size if database.is_file() else 0
            result["shutdown"] = {
                "response": response,
                "returncode": process.returncode,
                "forced": forced,
            }
            if forced or process.returncode != 0 or not database.is_file():
                result["success"] = False
                result.setdefault("errors", []).append(
                    "pre-bake runtime did not shut down cleanly with a world database"
                )


def _dir_bytes(path: Path) -> int:
    total = 0
    for dirpath, _dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(dirpath, f))
            except OSError:
                pass
    return total


def _existing_parent(path: Path) -> Path:
    p = path
    while not p.exists() and p.parent != p:
        p = p.parent
    return p


def disk_preflight(project_dir: Path, output_dir: Path, engine_resources: Path, include_all_resources: bool,
                   run_smoke: bool, prebake_world: bool) -> dict:
    """Refuse before the long compile when the output volume cannot hold the package (EndarSpire2 2027-01-01: a
    job compiled for 17 minutes, then died copying with WinError 112 on a volume with 0.05 GB free).

    Estimate: the project's resources, plus every engine resource (an upper bound; a referenced-only package ships
    fewer), plus ~0.5 GB for the executable and runtime DLLs. The smoke test and the world pre-bake each copy the
    whole package beside it, so each adds one more package. 10 % margin."""
    project_res = _dir_bytes(project_dir / "resources") if (project_dir / "resources").is_dir() else 0
    engine_res = _dir_bytes(engine_resources) if engine_resources.is_dir() else 0
    package = project_res + engine_res + 512 * 1024 * 1024
    copies = 1 + (1 if run_smoke else 0) + (1 if prebake_world else 0)
    required = int(package * copies * 1.1)
    volume = _existing_parent(output_dir)
    free = shutil.disk_usage(volume).free
    out = {"success": free >= required, "required_bytes": required, "free_bytes": free, "volume": str(volume),
           "estimate": {"project_resources_bytes": project_res, "engine_resources_bytes": engine_res,
                        "package_bytes": package, "copies": copies,
                        "include_all_resources": include_all_resources}}
    if not out["success"]:
        out["error"] = (f"not enough disk space on {volume}: the package needs about {required / 2**30:.1f} GB "
                        f"({copies} cop{'y' if copies == 1 else 'ies'} of ~{package / 2**30:.1f} GB), "
                        f"{free / 2**30:.1f} GB free. Free space or pass another output folder.")
    return out


def produce(
    name: str,
    project_dir: Path,
    output_dir: Path,
    definition_path: Path | None = None,
    config: str = "Release",
    strict: bool = False,
    run_smoke: bool = True,
    smoke_port: int = 18090,
    startup_timeout: float = 180.0,
    prebake_world: bool = False,
    include_all_resources: bool = False,
) -> dict:
    root = Path(__file__).resolve().parent.parent
    project_dir = project_dir.resolve()
    output_dir = output_dir.resolve()
    result = {"success": False, "name": name, "stages": {}}

    stage("preflight")
    preflight = disk_preflight(project_dir, output_dir, root / "resources", include_all_resources,
                               run_smoke, prebake_world)
    result["stages"]["preflight"] = preflight
    if not preflight["success"]:
        return result

    stage("scaffold")
    if not (project_dir / "CMakeLists.txt").exists():
        if definition_path is None:
            result["stages"]["scaffold"] = {
                "success": False,
                "error": "project does not exist and no --definition was supplied",
            }
            return result
        definition = json.loads(definition_path.read_text(encoding="utf-8-sig"))
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            create_project.create_project(name, project_dir, root, definition)
        result["stages"]["scaffold"] = {
            "success": True,
            "created": True,
            "output_tail": captured.getvalue()[-3000:],
        }
    else:
        if definition_path is not None:
            project_definition = project_dir / "game.json"
            if not project_definition.is_file():
                result["stages"]["scaffold"] = {
                    "success": False,
                    "created": False,
                    "error": (
                        "--definition was supplied for an existing project, but "
                        f"{project_definition} does not exist"
                    ),
                }
                return result
            requested = json.loads(definition_path.read_text(encoding="utf-8-sig"))
            existing = json.loads(project_definition.read_text(encoding="utf-8-sig"))
            if requested != existing:
                result["stages"]["scaffold"] = {
                    "success": False,
                    "created": False,
                    "definition_verified": False,
                    "error": (
                        "--definition differs from the existing project/game.json; "
                        "existing projects are not re-scaffolded. Synchronize the "
                        "definition and generated assets into the project, or use a "
                        "new project directory."
                    ),
                }
                return result
            result["stages"]["scaffold"] = {
                "success": True,
                "created": False,
                "definition_verified": True,
            }
        else:
            result["stages"]["scaffold"] = {"success": True, "created": False}

    cmake = find_cmake()
    if not cmake:
        result["stages"]["configure"] = {
            "success": False,
            "error": "CMake was not found on PATH or in Visual Studio 2022",
        }
        return result

    stage("configure")
    configure = _run([cmake, "-B", "build", "-S", "."], project_dir)
    result["stages"]["configure"] = configure
    if not configure["success"]:
        return result

    stage("build")
    build = _run(
        [cmake, "--build", "build", "--config", config, "--target", name],
        project_dir,
    )
    result["stages"]["build"] = build
    if not build["success"]:
        return result

    stage("package")
    try:
        packaged = package_game.package_game(
            name=name,
            output_dir=output_dir,
            definition_path=project_dir / "game.json",
            config=config,
            project_dir=project_dir,
            strict=strict,
            include_all_resources=include_all_resources,
        )
    except OSError as exc:
        # A full disk (WinError 112 / ENOSPC) or another copy failure: a structured error, not a traceback.
        free = shutil.disk_usage(_existing_parent(output_dir)).free
        packaged = {"success": False, "error": f"{type(exc).__name__}: {exc}",
                    "disk_full": getattr(exc, "winerror", None) == 112 or getattr(exc, "errno", None) == 28,
                    "free_bytes": free, "file": getattr(exc, "filename", None)}
    result["stages"]["package"] = packaged
    if not packaged["success"]:
        return result

    multi_scene = False
    try:
        multi_scene = isinstance(json.loads((project_dir / "game.json").read_text(encoding="utf-8-sig"))
                                 .get("scenes"), list)
    except (OSError, ValueError, AttributeError):
        pass
    if prebake_world and multi_scene:
        # Feedback 2026-12-31 (EndarSpire2): a multi-scene game keeps one world database per scene
        # (worlds/<scene>.db) and may start on a menu, so the single default.db bake waited for a world that
        # never came and failed the whole package. Each scene builds its world on first entry instead.
        result["stages"]["prebake"] = {
            "success": True, "skipped": True,
            "reason": "multi-scene game: each scene builds worlds/<scene>.db on first entry; "
                      "a single default.db pre-bake does not apply"}
    elif prebake_world:
        output_dir.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(
            prefix=f".{name}-prebake-", dir=output_dir.parent
        ) as temp_root:
            bake_dir = Path(temp_root) / name
            shutil.copytree(output_dir, bake_dir)
            stage("prebake")
            prebake = prebake_standalone(
                bake_dir / f"{name}.exe", smoke_port, startup_timeout
            )
            result["stages"]["prebake"] = prebake
            if not prebake["success"]:
                return result
            baked_db = Path(prebake["database"])
            worlds_dir = output_dir / "worlds"
            worlds_dir.mkdir(exist_ok=True)
            shutil.copy2(baked_db, worlds_dir / "default.db")
            try:
                stage("atlas_cache")
                cache = promote_gpu_ready_atlas_cache(bake_dir, output_dir)
            except (OSError, ValueError) as exc:
                result["stages"]["atlas_cache"] = {
                    "success": False,
                    "error": str(exc),
                }
                return result
            result["stages"]["atlas_cache"] = cache
        packaged["files_copied"] = int(packaged.get("files_copied", 0)) + 6
        packaged["warnings"] = [
            warning for warning in packaged.get("warnings", [])
            if "No pre-baked world database" not in warning
        ]

    if run_smoke:
        # The smoke run writes settings, logs, screenshots and player/world DB
        # state beside the executable. Exercise a byte-for-byte package copy so
        # the artifact handed to the player remains a pristine first-run build.
        output_dir.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(
            prefix=f".{name}-smoke-", dir=output_dir.parent
        ) as temp_root:
            smoke_dir = Path(temp_root) / name
            try:
                shutil.copytree(output_dir, smoke_dir)
            except shutil.Error as exc:
                # shutil.Error carries one (src, dst, why) per failed file; its str() is one huge line (EndarSpire2
                # 2026-12-31: it broke the job reader and was reported as a "chunk is longer than limit" ValueError).
                failures = exc.args[0] if exc.args and isinstance(exc.args[0], list) else []
                result["stages"]["smoke"] = {
                    "success": False,
                    "error": f"copying the package for the launch check failed for {len(failures)} file(s); "
                             "the package in the output folder is unchanged",
                    "copy_failures": [{"file": str(f[0]), "why": str(f[2])[:300]} for f in failures[:20]],
                }
                return result
            stage("smoke")
            smoke = smoke_test_standalone.smoke_test(
                smoke_dir / f"{name}.exe", smoke_port, startup_timeout
            )
            if not smoke.get("success"):
                # The copy is deleted with the temp folder: keep what the failed run wrote (crash reports, logs)
                # beside the package so the failure can be read (EndarSpire2 2026-12-31: "crash file not preserved").
                kept = output_dir.parent / f"{name}-smoke-failure"
                shutil.rmtree(kept, ignore_errors=True)
                kept.mkdir(parents=True, exist_ok=True)
                saved = []
                for pattern in ("crashes/*", "*.log", "logs/*", "*.dmp"):
                    for f in smoke_dir.glob(pattern):
                        if f.is_file():
                            dest = kept / f.relative_to(smoke_dir)
                            dest.parent.mkdir(parents=True, exist_ok=True)
                            shutil.copy2(f, dest)
                            saved.append(str(dest))
                smoke["failure_files"] = saved
                smoke["failure_dir"] = str(kept)
        smoke["isolated_package_copy"] = True
        result["stages"]["smoke"] = smoke
        if not smoke["success"]:
            return result
    else:
        result["stages"]["smoke"] = {"success": True, "skipped": True}

    result["success"] = True
    return result


# Folders of an editor project that are never game content (build output, review captures, tool state).
_STAGE_SKIP = {"build", "dist", "review", ".git", ".phyxel", ".claude", "__pycache__", "screenshots",
               "node_modules", ".vs", "out"}


def _force_remove(func, path, _exc):
    """rmtree helper: git object files are read-only on Windows; clear the flag and retry."""
    os.chmod(path, stat.S_IWRITE)
    func(path)


def stage_from_project(name: str, source_dir: Path, staging_dir: Path) -> dict:
    """Make a buildable game project from an EDITOR project without touching it (feedback 2026-12-28 EndarSpire2:
    a game session could not package, because its project has no C++ build and scaffolding one into it would
    overwrite its game.json / engine.json / Claude files). The scaffold goes to staging_dir, then the project's
    own content (game.json, engine.json, resources/, worlds/, dialogue, ...) is copied over it, so the build uses
    exactly what the editor project has. Re-running refreshes the copy; the source is only read."""
    root = Path(__file__).resolve().parent.parent
    source_dir = source_dir.resolve()
    staging_dir = staging_dir.resolve()
    definition_path = source_dir / "game.json"
    if not definition_path.is_file():
        return {"success": False, "error": f"{definition_path} does not exist - not a Phyxel project"}
    if staging_dir == source_dir or source_dir in staging_dir.parents:
        return {"success": False, "error": "the staging directory must be outside the source project"}
    out = {"success": True, "source": str(source_dir), "staging": str(staging_dir)}
    # The staging project is the engine's, not the user's: its generated C++ is rewritten on every run, so an engine
    # fix to the generated game reaches a staging folder made by an earlier run (the build dir is kept: incremental).
    out["created"] = not (staging_dir / "CMakeLists.txt").exists()
    definition = json.loads(definition_path.read_text(encoding="utf-8-sig"))
    captured = io.StringIO()
    with contextlib.redirect_stdout(captured):
        create_project.create_project(name, staging_dir, root, definition, link=False)
    copied, skipped = [], []
    for entry in sorted(source_dir.iterdir()):
        if entry.name in _STAGE_SKIP or entry.name.endswith(".log"):
            continue
        target = staging_dir / entry.name
        # Dot-folders are development tooling, never game content (feedback 2026-12-29 EndarSpire2: a project-local
        # `.tools/mdlops` with its own `.git` failed the copy on read-only git objects). Skip them, and remove a copy
        # an earlier run left in the staging folder.
        if entry.is_dir() and entry.name.startswith("."):
            skipped.append(entry.name)
            if target.exists():
                shutil.rmtree(target, onerror=_force_remove)
            continue
        if entry.is_dir():
            shutil.copytree(entry, target, dirs_exist_ok=True,
                            ignore=shutil.ignore_patterns("__pycache__", "*.log", ".git", ".svn", ".hg"))
        else:
            shutil.copy2(entry, target)
        copied.append(entry.name)
    out["copied"] = copied
    if skipped:
        out["skipped_dev_folders"] = skipped
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--project-dir", type=Path)
    parser.add_argument("--from-project", type=Path,
                        help="An editor project (game.json, no C++ build) to package: it is copied into a staging "
                             "build project (build/games/<name>, or --project-dir) and left untouched")
    parser.add_argument("--definition", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--config", choices=("Debug", "Release"), default="Release")
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--skip-smoke", action="store_true")
    parser.add_argument("--smoke-port", type=int, default=18090)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    parser.add_argument(
        "--prebake-world",
        action="store_true",
        help="Generate and package the standalone switched-world database before smoke",
    )
    parser.add_argument("--all-resources", action="store_true",
                        help="Ship every engine resource, not only those the definition references")
    args = parser.parse_args()

    if args.from_project is not None:
        staging = args.project_dir or (Path(__file__).resolve().parent.parent / "build" / "games" / args.name)
        stage("stage (copy the project)")
        staged = stage_from_project(args.name, args.from_project, staging)
        if not staged["success"]:
            print(json.dumps({"success": False, "name": args.name, "stages": {"stage": staged}}, indent=2))
            return 1
        args.project_dir = Path(staged["staging"])
        args.definition = None
        if args.output is None:
            args.output = args.from_project.resolve() / "dist" / args.name
    elif args.project_dir is None:
        parser.error("--project-dir or --from-project is required")

    output = args.output or (args.project_dir.parent / "dist" / args.name)
    result = produce(
        args.name,
        args.project_dir,
        output,
        definition_path=args.definition,
        config=args.config,
        strict=args.strict,
        run_smoke=not args.skip_smoke,
        smoke_port=args.smoke_port,
        startup_timeout=args.startup_timeout,
        prebake_world=args.prebake_world,
        include_all_resources=args.all_resources,
    )
    print(json.dumps(result, indent=2))
    return 0 if result["success"] else 1


if __name__ == "__main__":
    sys.exit(main())
