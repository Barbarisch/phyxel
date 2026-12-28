"""Promoted engine runtimes: game engines run a COPY of the engine binary.

Every game engine on the machine used to run `<engine_home>/build/editor/<cfg>/phyxel.exe`,
so an engine-dev rebuild could not link while any game was running (Windows locks a running
exe), and a rebuild that did land changed the engine under every game mid-session.

`phyxel promote` (run by the engine session when a build is good) copies the built binary and
its DLLs to `<engine_home>/.phyxel-runtime/<stamp>/` and points `current.json` at it.
`phyxel up` and a game session's `launch_engine` then run the promoted copy; games pick up a
new engine only when they restart. Engine-dev rebuilds never touch a running game's binary.

Scope: the binary only. Shaders/resources are still read from the engine home (the engine's
working directory), so a shader or resource change reaches games on their next launch.
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path
from typing import Optional

RUNTIME_DIR = ".phyxel-runtime"
KEEP = 3  # promoted runtimes kept (older ones are pruned when not in use)
_COPY_SUFFIXES = (".exe", ".dll", ".so", ".dylib", "._pth")  # not .pdb/.lib: large, not needed to run;
# ._pth: the embedded Python's stdlib search path (2fe6337b) - without it the engine dies at Python init


def exe_name() -> str:
    return "phyxel.exe" if sys.platform.startswith("win") else "phyxel"


def runtime_root(home: Path) -> Path:
    return home / RUNTIME_DIR


def current(home: Path) -> Optional[dict]:
    """The promoted runtime record, if any and its binary still exists."""
    p = runtime_root(home) / "current.json"
    try:
        rec = json.loads(p.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    exe = Path(rec.get("binary", ""))
    return rec if exe.is_file() else None


def current_binary(home: Path) -> Optional[Path]:
    rec = current(home)
    return Path(rec["binary"]) if rec else None


def _git_head(home: Path) -> Optional[str]:
    try:
        out = subprocess.run(["git", "-C", str(home), "rev-parse", "--short", "HEAD"],
                             capture_output=True, text=True, timeout=10)
        return out.stdout.strip() or None
    except (OSError, subprocess.SubprocessError):
        return None


def promote(home: Path, config: str = "Release") -> dict:
    """Copy build/editor/<config>/ binary + DLLs into a fresh runtime dir and make it current."""
    src = home / "build" / "editor" / config
    exe = src / exe_name()
    if not exe.is_file():
        raise FileNotFoundError(f"no built engine at {exe} - build {config} first")
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    dest = runtime_root(home) / f"{stamp}-{config}"
    n = 1
    while dest.exists():
        n += 1
        dest = runtime_root(home) / f"{stamp}-{config}-{n}"
    dest.mkdir(parents=True)
    copied = []
    for f in sorted(src.iterdir()):
        if f.is_file() and (f.name == exe.name or f.suffix.lower() in _COPY_SUFFIXES):
            shutil.copy2(f, dest / f.name)
            copied.append(f.name)
    # The shaders this binary was built with travel with it: the engine reads shaders/ beside its exe before the
    # working directory's (Utils::resolveShaderPath). Without this a pull that changed shaders/ broke every promoted
    # engine at start ("Failed to open file: shaders/blur.frag.spv", feedback 2026-12-28 EndarSpire2).
    shader_src = home / "shaders"
    n_shaders = 0
    if shader_src.is_dir():
        (dest / "shaders").mkdir()
        for f in sorted(shader_src.iterdir()):
            if f.is_file() and f.suffix.lower() == ".spv":
                shutil.copy2(f, dest / "shaders" / f.name)
                n_shaders += 1
    warnings = []
    if n_shaders == 0:
        warnings.append(f"no shaders/*.spv under {home}: this runtime reads the working directory's shaders")
    if sys.platform.startswith("win") and not any(c.lower().startswith("python3") and
                                                  c.lower().endswith(".dll") for c in copied):
        warnings.append(f"no python3*.dll beside {exe}: the engine will exit at load unless "
                        "the DLL is on PATH (see docs/feedback 2026-12-05)")
    rec = {"binary": str(dest / exe.name), "dir": str(dest), "config": config,
           "promoted_at": datetime.now().isoformat(timespec="seconds"),
           "source": str(exe), "git_head": _git_head(home), "files": copied,
           "shaders": n_shaders}
    (runtime_root(home) / "current.json").write_text(json.dumps(rec, indent=2) + "\n",
                                                    encoding="utf-8")
    pruned = prune(home)
    return {**rec, "pruned": pruned, **({"warnings": warnings} if warnings else {})}


def prune(home: Path, keep: int = KEEP) -> list:
    """Delete old runtime dirs beyond `keep`, never the current one; a dir whose binary is
    still running is locked on Windows and is simply skipped."""
    root = runtime_root(home)
    cur = current(home)
    cur_dir = Path(cur["dir"]).resolve() if cur else None
    dirs = sorted((d for d in root.iterdir() if d.is_dir()), key=lambda d: d.name, reverse=True)
    removed = []
    for d in dirs[keep:]:
        if cur_dir and d.resolve() == cur_dir:
            continue
        try:
            shutil.rmtree(d)
            removed.append(d.name)
        except OSError:
            pass  # in use by a running game engine
    return removed
