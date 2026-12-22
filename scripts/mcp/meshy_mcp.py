"""Meshy / mesh-import operations for the MCP server (feedback 2026-12-18, skytest).

Thin, synchronous wrappers around tools/meshy_import.py (the tested importer: voxelize, colour -> material,
provenance, credit ledger with a budget floor). The server runs them in an executor; a paid generation runs as
a background job.

Where things go (project-local, never the engine's resources):
    <project>/resources/meshy/<stem>/          the source mesh, provenance, preview, reduced GLB
    <project>/resources/templates_g8/imported/<stem>.voxel   (tier g8, the default - what game.json places)
    <project>/resources/templates/imported/<stem>.voxel      (legacy tiers fine / micro / subcube)
    <project>/.phyxel/meshy_ledger.jsonl       one line per paid generation (task ids, credits before/after)

The Meshy API key comes from MESHY_API_KEY, the repo-root .env, or tools/meshy.local.json {"api_key"}; it is
never returned, logged or written.
"""
from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path

_TOOLS = Path(__file__).resolve().parents[2] / "tools"
if str(_TOOLS) not in sys.path:
    sys.path.insert(0, str(_TOOLS))

import meshy_import as mi  # noqa: E402

KINDS = ("prop", "building", "item")
MESH_SUFFIXES = (".glb", ".gltf", ".obj", ".stl", ".ply", ".off")


def _spec(a: dict) -> dict:
    """Importer spec from tool arguments, refusing bad values before any work (or any credits)."""
    kind = a.get("kind", "prop")
    if kind not in KINDS:
        raise mi.ImportError_(f"kind '{kind}' unknown ({', '.join(KINDS)})")
    tier = a.get("tier") or ("fine" if kind == "item" else "g8")
    tier = mi.TIER_ALIASES.get(tier, tier)
    if tier not in mi.TIER_RES:
        raise mi.ImportError_(f"tier '{tier}' unknown ({', '.join(mi.TIER_RES)})")
    if tier not in mi.KIND_ALLOWED_TIERS[kind]:
        raise mi.ImportError_(f"kind {kind} cannot use tier {tier} (allowed: {', '.join(mi.KIND_ALLOWED_TIERS[kind])})")
    try:
        size = float(a.get("size"))
    except (TypeError, ValueError):
        raise mi.ImportError_("size (metres along size_axis) is required; the importer never guesses a scale")
    if size <= 0:
        raise mi.ImportError_("size must be > 0 metres")
    axis = a.get("size_axis", "y")
    if axis not in mi.SIZE_AXES:
        raise mi.ImportError_(f"size_axis '{axis}' unknown ({', '.join(mi.SIZE_AXES)})")
    fill = a.get("fill")
    if fill not in (None, "solid", "shell"):
        raise mi.ImportError_("fill must be solid or shell")
    up = a.get("up", "y")
    if up not in ("y", "z", "-y", "-z", "x", "-x"):
        raise mi.ImportError_(f"up '{up}' unknown (y, z, x, -y, -z, -x)")
    spec = {"kind": kind, "tier": tier, "size": size, "size_axis": axis, "fill": fill, "up": up,
            "preview": bool(a.get("preview", True)), "check_library": False,
            "stem_prefix": False,   # a project names its own templates
            "default_material": a.get("default_material"), "note": a.get("note"),
            "size_basis": a.get("size_basis"), "reduce": False}
    if a.get("clusters") is not None:
        spec["clusters"] = int(a["clusters"])
    if a.get("map"):
        spec["map_overrides"] = mi.parse_map_string(a["map"]) if isinstance(a["map"], str) else \
            {str(k): v for k, v in dict(a["map"]).items()}
    if a.get("only_materials"):
        spec["only_materials"] = list(a["only_materials"])
    if a.get("grip") is not None:
        g = a["grip"]
        if kind != "item":
            raise mi.ImportError_("grip is for kind item only")
        if not (g == "auto" or (isinstance(g, (list, tuple)) and len(g) == 3 and
                                all(isinstance(v, (int, float)) for v in g))):
            raise mi.ImportError_("grip must be \"auto\" or [x, y, z] metres in the template frame")
        spec["grip"] = None if g == "auto" else [float(v) for v in g]
    return spec


def _dirs(project_dir: str, stem: str, tier: str):
    work = Path(project_dir) / "resources" / "meshy" / stem
    lib = "templates_g8" if tier == "g8" else "templates"
    dest = Path(project_dir) / "resources" / lib / "imported"
    return work, dest


def _publish(project_dir: str, r: dict, tier: str) -> dict:
    """Copy the importer's .voxel into the project's template library; report what was made."""
    work, dest = _dirs(project_dir, r["stem"], tier)
    dest.mkdir(parents=True, exist_ok=True)
    voxel = Path(r["files"]["voxel"])
    target = dest / voxel.name
    shutil.copy2(voxel, target)
    back = mi.read_voxel_file(str(target))
    ext = mi.extent_cells(back["cells"])
    res = back["grid_res"]
    return {
        "ok": True,
        "template": r["stem"],
        "template_path": str(target),
        "tier": tier,
        "grid": res,
        "cells": len(back["cells"]),
        "bounds_m": [round(e / res, 3) for e in ext],
        "materials": sorted(set(back["cells"].values())),
        "work_dir": str(work),
        "files": {k: str(v) for k, v in r["files"].items()},
        "lint_problems": r.get("lint_problems", []),
        "tier_fallback": r.get("provenance", {}).get("tier_fallback"),
        # items: where the hand holds it + the items.json "held" block that puts it there (also written to the
        # template as # grip_point_m / # grip_held), and how many transparent samples made no cells
        **({"grip": r["grip"]} if r.get("grip") else {}),
        **({"alpha_dropped_samples": r["alpha_dropped_samples"]} if r.get("alpha_dropped_samples") else {}),
        "emissive_clusters": [c["material"] for c in r.get("clusters", []) if c.get("emissive")],
        "next": (f"place it from game.json structures (template \"{r['stem']}\") or look at it with "
                 f"inspect_template {target}"),
    }


def import_local(project_dir: str, a: dict, log=print) -> dict:
    """meshy_import: a mesh file already on disk -> a project .voxel. No network, no credits."""
    src = a.get("path") or ""
    if not src or not os.path.isfile(src):
        raise mi.ImportError_(f"mesh file not found: {src!r}")
    if not src.lower().endswith(MESH_SUFFIXES):
        raise mi.ImportError_(f"unsupported mesh type {Path(src).suffix!r} ({', '.join(MESH_SUFFIXES)}); "
                              "convert FBX to GLB first (e.g. FBX2glTF)")
    name = a.get("name") or Path(src).stem
    spec = _spec(a)
    stem = mi.sanitize_stem(name)
    work, _ = _dirs(project_dir, stem, spec["tier"])
    work.mkdir(parents=True, exist_ok=True)
    r = mi.import_all(src, name, str(work), spec, source="local-mesh", log=log)
    return _publish(project_dir, r, r["provenance"]["tier"])


def balance() -> dict:
    """Credits left, with the budget floor every paid call keeps."""
    _ensure_key()
    b = mi.meshy_balance()
    floor = mi.DEFAULT_BUDGET_FLOOR
    out = {"balance": b, "budget_floor": floor}
    if b < floor:
        out["warning"] = (f"balance {b} is below the budget floor {floor} (~10 % of the allotment): "
                          "paid generations are refused until it is topped up")
    return out


def generate(project_dir: str, a: dict, log=print) -> dict:
    """meshy_generate: text or image -> Meshy -> project .voxel. Spends credits; refused below the floor."""
    prompt, image = (a.get("prompt") or "").strip(), (a.get("image") or "").strip()
    if bool(prompt) == bool(image):
        raise mi.ImportError_("give exactly one of prompt (text-to-3D) or image (image-to-3D)")
    if image and not (os.path.isfile(image) or image.startswith(("http://", "https://"))):
        raise mi.ImportError_(f"image not found: {image!r}")
    name = a.get("name") or ""
    if not name:
        raise mi.ImportError_("name is required (the template stem)")
    spec = _spec(a)
    _ensure_key()
    stem = mi.sanitize_stem(name)
    work, _ = _dirs(project_dir, stem, spec["tier"])
    work.mkdir(parents=True, exist_ok=True)
    cached = work / (stem + ".meshy.glb")
    if cached.is_file() and not a.get("regenerate"):
        # the same name was generated before: re-import the paid model instead of paying again
        log(f"[meshy] {stem}: reusing {cached} (pass regenerate:true to pay for a new model)")
        r = mi.import_all(str(cached), name, str(work), spec, source="meshy", log=log)
        out = _publish(project_dir, r, r["provenance"]["tier"])
        out["reused_model"] = str(cached)
        return out
    gen = {}
    for k in ("ai_model", "art_style", "texture", "target_polycount", "topology", "enable_pbr"):
        if a.get(k) is not None:
            gen[k] = a[k]
    ledger = str(Path(project_dir) / ".phyxel" / "meshy_ledger.jsonl")
    Path(ledger).parent.mkdir(parents=True, exist_ok=True)
    floor = int(a.get("budget_floor", mi.DEFAULT_BUDGET_FLOOR))
    mode = "text-to-3d" if prompt else "image-to-3d"
    r = mi.generate_and_import(mode, prompt or image, name, str(work), spec, gen_params=gen,
                               budget_floor=floor, ledger_path=ledger, log=log)
    out = _publish(project_dir, r, r["provenance"]["tier"])
    led = r.get("ledger", {})
    out["meshy"] = {"task_ids": led.get("task_ids"), "credits": led.get("credits"),
                    "balance_after": led.get("balance_after"), "ledger": ledger}
    if isinstance(led.get("balance_after"), (int, float)) and led["balance_after"] < mi.DEFAULT_BUDGET_FLOOR:
        out["warning"] = f"Meshy balance {led['balance_after']} is now below the budget floor"
    return out


_LOCAL_KEY_FILE = _TOOLS / "meshy.local.json"


def _ensure_key():
    """MESHY_API_KEY for the importer: environment, repo .env, then tools/meshy.local.json. Never echoed."""
    try:
        mi.load_api_key()
        return
    except mi.ImportError_:
        pass
    if _LOCAL_KEY_FILE.is_file():
        import json
        key = (json.loads(_LOCAL_KEY_FILE.read_text(encoding="utf-8-sig")).get("api_key") or "").strip()
        if key:
            os.environ[mi.MESHY_KEY_ENV] = key
            return
    raise mi.ImportError_("no Meshy API key: set MESHY_API_KEY, add MESHY_API_KEY=... to the repo .env, or put "
                          "{\"api_key\": ...} in tools/meshy.local.json (gitignored)")
