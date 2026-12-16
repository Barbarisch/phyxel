#!/usr/bin/env python3
"""tree_forge -- a thin wrapper around the engine's flora generator CLI, phyxel_floraforge.

docs/TreeSystemPlan.md §4 / phase 6: the tools and the engine share ONE algorithm (core/voxfound/FloraForge, the C++
port of this file's former Python generator; the Python algorithm, gen_tree.py and tree_library.json are deleted). This
script only finds the built binary and passes every argument through, so old command lines keep working:

  python tools/tree_forge.py --preset oak --height 13 --seed 11 --out oak.voxel [--stats oak.json]
  python tools/tree_forge.py --batch tools/forge_library.json --outdir resources/templates_g8/nature
  python tools/tree_forge.py --species oak --age 80 --out oak80.voxel      (the age-aware model, phase 1b)
  python tools/tree_forge.py --help

The binary: $PHYXEL_FLORAFORGE, else build/Release/phyxel_floraforge(.exe), else build/Debug/... Build it with the
build_project MCP tool (target phyxel_floraforge, part of the default build). Output is the grid-8 (1/8 m) .voxel
format; the old grid-3 C/S/M output and --tier (forest | hero) are gone.
"""
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def floraforge_binary():
    env = os.environ.get("PHYXEL_FLORAFORGE")
    if env and os.path.isfile(env):
        return env
    exe = "phyxel_floraforge.exe" if os.name == "nt" else "phyxel_floraforge"
    for cfg in ("Release", "Debug"):
        path = os.path.join(REPO, "build", cfg, exe)
        if os.path.isfile(path):
            return path
    return None


def main(argv):
    binary = floraforge_binary()
    if not binary:
        sys.stderr.write("tree_forge: phyxel_floraforge is not built (build the project, or set PHYXEL_FLORAFORGE)\n")
        return 2
    # the engine's resources (species table, presets) are read relative to the repo root, so the binary runs there --
    # file arguments are resolved against the CALLER's directory first (a relative --out lands where you asked)
    args = list(argv)
    for i, a in enumerate(args[:-1]):
        if a in ("--out", "--stats", "--outdir", "--batch"):
            args[i + 1] = os.path.abspath(args[i + 1])
    return subprocess.call([binary] + args, cwd=REPO)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
