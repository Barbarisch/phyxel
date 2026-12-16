#!/usr/bin/env python3
"""gen_flora_textures.py -- source textures for the flora system's new materials (docs/TreeSystemPlan.md phase 2a).

Provenance (recorded per file in resources/textures/source/FLORA_TEXTURES.json):
  * DERIVED materials re-colour an existing CC0 texture of this repo (ambientCG / Poly Haven, see CC0_SOURCES.json):
    the source's luminance keeps its detail, multiplied into a target colour. Still CC0 (derivative of CC0).
  * PROCEDURAL materials (cactus, cactus pad, mushroom cap, fruit) are drawn by this script (own work, CC0).
Why not tools/fetch_cc0_textures.py (the plan's suggestion): no cactus material was confirmed on ambientCG, and that
tool's HTTP User-Agent carries a personal contact address -- this session sends no personal data to outside services.

Deterministic (fixed seeds); same inputs -> byte-identical PNGs. Run: python tools/gen_flora_textures.py
"""
import json
import math
import os
import random

from PIL import Image

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "resources", "textures", "source")
FACES = ["side_n", "side_s", "side_e", "side_w", "top", "bottom"]
SIZE = 512

# name -> (source texture stem or None for procedural, target RGB 0-255, brightness gain)
DERIVED = {
    "fern":          ("leaf_jungle", (70, 128, 52), 1.05),
    "flower_purple": ("leaf",        (150, 70, 170), 1.25),
    "flower_white":  ("leaf",        (236, 232, 220), 1.6),
    "mushroom_stem": ("leaf",        (232, 222, 200), 1.7),
    "reed":          ("leaf_spruce", (150, 150, 82), 1.25),
    "cattail_head":  ("log",         (98, 62, 36), 1.15),
    "lily_pad":      ("leaf_jungle", (46, 102, 40), 1.0),
    "pondweed":      ("leaf",        (70, 98, 44), 0.95),
    "kelp":          ("leaf",        (104, 92, 40), 0.95),
    "log_weathered": ("log",         (150, 146, 138), 1.35),
}
PROCEDURAL = ["cactus", "cactus_pad", "mushroom_cap", "fruit"]


def lum(px):
    return 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2]


def derived(stem, face, rgb, gain):
    path = os.path.join(SRC, f"{stem}_{face}.png")
    if not os.path.exists(path):
        path = os.path.join(SRC, f"{stem}_top.png")
    im = Image.open(path).convert("RGBA").resize((SIZE, SIZE), Image.LANCZOS)
    px = im.load()
    out = Image.new("RGBA", (SIZE, SIZE))
    po = out.load()
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b, a = px[x, y]
            l = min(1.0, gain * lum((r, g, b)) / 255.0)
            po[x, y] = (int(rgb[0] * l * 1.6) if rgb[0] * l * 1.6 < 255 else 255,
                        int(rgb[1] * l * 1.6) if rgb[1] * l * 1.6 < 255 else 255,
                        int(rgb[2] * l * 1.6) if rgb[2] * l * 1.6 < 255 else 255, a)
    return out, os.path.relpath(path, REPO).replace("\\", "/")


def procedural(name, face):
    rnd = random.Random(f"{name}:{face}")
    im = Image.new("RGBA", (SIZE, SIZE))
    p = im.load()
    for y in range(SIZE):
        for x in range(SIZE):
            n = rnd.random() * 0.12
            if name == "cactus":
                # vertical ribs (darker grooves every 1/8 of the tile) + spine clusters
                rib = 0.5 + 0.5 * math.cos(2 * math.pi * x / (SIZE / 8))
                v = 0.55 + 0.35 * rib + n
                c = (int(58 * v), int(118 * v), int(62 * v))
                if face in ("top", "bottom"):
                    d = math.hypot(x - SIZE / 2, y - SIZE / 2) / (SIZE / 2)
                    v2 = 0.6 + 0.4 * (0.5 + 0.5 * math.cos(2 * math.pi * 8 * math.atan2(y - SIZE / 2, x - SIZE / 2) / (2 * math.pi))) * min(1, d * 2)
                    c = (int(58 * v2), int(118 * v2), int(62 * v2))
            elif name == "cactus_pad":
                v = 0.75 + n + 0.1 * math.sin(x * 0.05) * math.sin(y * 0.05)
                c = (int(92 * v), int(140 * v), int(70 * v))
            elif name == "mushroom_cap":
                v = 0.85 + n
                c = (int(196 * v), int(36 * v), int(30 * v))
            else:  # fruit
                v = 0.8 + n + 0.15 * math.sin(x * 0.03 + y * 0.02)
                c = (int(190 * v), int(40 * v), int(36 * v))
            p[x, y] = (min(255, c[0]), min(255, c[1]), min(255, c[2]), 255)
    # point features: spines / areoles / cap spots
    feat = {"cactus": (240, 238, 210, 140, 2), "cactus_pad": (235, 230, 190, 90, 3),
            "mushroom_cap": (245, 245, 238, 26, 14), "fruit": (230, 120, 90, 10, 6)}[name]
    for _ in range(feat[3]):
        cx, cy = rnd.randrange(SIZE), rnd.randrange(SIZE)
        rr = feat[4]
        for yy in range(-rr, rr + 1):
            for xx in range(-rr, rr + 1):
                if xx * xx + yy * yy <= rr * rr:
                    p[(cx + xx) % SIZE, (cy + yy) % SIZE] = (feat[0], feat[1], feat[2], 255)
    return im


def main():
    prov = {"_comment": "Flora textures (tools/gen_flora_textures.py). DERIVED = luminance of a repo CC0 texture "
                        "re-coloured; PROCEDURAL = drawn by the script. Both CC0.", "files": {}}
    for name, (stem, rgb, gain) in DERIVED.items():
        for f in FACES:
            im, src = derived(stem, f, rgb, gain)
            out = os.path.join(SRC, f"{name}_{f}.png")
            im.save(out, optimize=False)
            prov["files"][f"{name}_{f}.png"] = {"kind": "derived", "from": src, "rgb": rgb, "gain": gain}
    for name in PROCEDURAL:
        for f in FACES:
            out = os.path.join(SRC, f"{name}_{f}.png")
            procedural(name, f).save(out, optimize=False)
            prov["files"][f"{name}_{f}.png"] = {"kind": "procedural", "seed": f"{name}:{f}"}
    with open(os.path.join(SRC, "FLORA_TEXTURES.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(prov, fh, indent=1, sort_keys=True)
        fh.write("\n")
    print("wrote", len(prov["files"]), "textures")


if __name__ == "__main__":
    main()
