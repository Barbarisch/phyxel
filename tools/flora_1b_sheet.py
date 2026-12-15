#!/usr/bin/env python3
"""Contact sheets for the phase-1b owner stop: crops the editor's Viewport panel out of the rig screenshots
(tools/flora_1b_rig.py) and tiles them with captions. Run: python tools/flora_1b_sheet.py"""
import json
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
EV = os.path.join(REPO, "docs", "evidence", "flora")
CROP = (242, 44, 1197, 672)          # the Viewport panel in a 1600x900 editor capture
TILE_W = 480


def tile(path, caption):
    im = Image.open(os.path.join(REPO, path)).convert("RGB").crop(CROP)
    im = im.resize((TILE_W, int(im.height * TILE_W / im.width)))
    canvas = Image.new("RGB", (im.width, im.height + 22), (20, 20, 20))
    canvas.paste(im, (0, 22))
    ImageDraw.Draw(canvas).text((6, 4), caption, fill=(235, 235, 235))
    return canvas


def sheet(tiles, cols, out, title):
    w, h = tiles[0].width, tiles[0].height
    rows = (len(tiles) + cols - 1) // cols
    img = Image.new("RGB", (cols * w, rows * h + 26), (10, 10, 10))
    ImageDraw.Draw(img).text((8, 6), title, fill=(255, 255, 255))
    for i, t in enumerate(tiles):
        img.paste(t, ((i % cols) * w, 26 + (i // cols) * h))
    img.save(os.path.join(EV, out))
    print(out, img.size)


pairs = json.load(open(os.path.join(EV, "p1b_pairs.json")))
sheet([tile(p["screenshot"]["path"], f"{p['pair']['template']} (left) | model {p['pair']['species']} age "
            f"{p['pair']['age']} (right)") for p in pairs], 3, "p1b_sheet_pairs.png",
      "Forge template (left) vs age-aware model at the same height (right); pose: centre, 0.5H up, 2H+10 back, yaw -90")
ages = json.load(open(os.path.join(EV, "p1b_row_ages.json")))
sheet([tile(r["screenshot"]["path"], r["spawned"].replace("fp_", "model ")) for r in ages], 3, "p1b_sheet_oak_ages.png",
      "Model oak, seed 7, ages 5/10/20/40/80/200 yr, one pose")
dec = json.load(open(os.path.join(EV, "p1b_row_decay.json")))
sheet([tile(r["screenshot"]["path"], r["spawned"].replace("fp_oak_decay", "decay stage ") +
            (" (LogWeathered shown as LogSpruce until 2a)" if r["spawned"][-1] in "567" else "")) for r in dec], 4,
      "p1b_sheet_oak_decay.png", "Model oak age 42 yr, decay stages 0-7 (8 = gone), one pose")
leaves = [("control", "p1b_leaves0.json"), ("16 x forge_oak_m", "p1b_leavesforge.json"),
          ("16 model oaks, 2-cell leaves", "p1b_leaves2.json"), ("16 model oaks, 1-cell leaves", "p1b_leaves1.json")]
sheet([tile(json.load(open(os.path.join(EV, f)))[0]["screenshot"]["path"], lbl) for lbl, f in leaves], 2,
      "p1b_sheet_leaves.png", "Leaf clump A/B, camera (0,28,40) yaw -90 pitch -12; numbers in p1b_leaves_ab.txt")
