#!/usr/bin/env python3
"""Rebuild a bitmap font's .txi glyph table from its atlas image.

Some source fonts ship a .txi whose upperleftcoords/lowerrightcoords describe a different (logical) grid than the
image actually holds - e.g. a 512x512 atlas laid out as 16 columns x 16 rows while the table addresses 32 columns
(feedback EndarSpire2 2027-01-01: fnt_d16x16 drew thin fragments of transparent space). The engine draws each glyph
from the table's rectangle, so such a table samples empty pixels.

This tool keeps the .txi's other lines and rewrites only the two coordinate blocks from the image:
  * the grid is `--columns` x `--rows` (default 16 x numchars/16), cells are image_width/columns wide;
  * the cell height is the inked height / rows unless `--cell-height` is given (fonts often use only the top part);
  * each glyph spans its cell's full height (one shared baseline) and its ink width (+1 px); an empty cell keeps a
    35 %-wide advance so a space still advances.
Coordinates are written in the bottom-origin convention the engine already reads (upper-left v > lower-right v).

    python tools/font_txi_from_atlas.py resources/fonts/fnt_d16x16.png resources/fonts/fnt_d16x16.txi \
        [--out fixed.txi] [--columns 16] [--rows 16] [--cell-height 19] [--check]

--check only reports how many table rectangles sit in their grid cell (exit 1 below 90 %).
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from PIL import Image


def _read_coords(lines: list[str], key: str) -> tuple[int, list[tuple[float, float]], int, int]:
    """(declared count, coords, index of the key line, index after the block)."""
    for i, line in enumerate(lines):
        parts = line.split()
        if parts and parts[0].lower() == key:
            n = int(parts[1]) if len(parts) > 1 else 0
            out, j = [], i + 1
            while j < len(lines) and len(out) < n:
                p = lines[j].split()
                if len(p) >= 2:
                    try:
                        out.append((float(p[0]), float(p[1])))
                    except ValueError:
                        break
                j += 1
            return n, out, i, j
    raise ValueError(f"no {key} block")


def _ink_fraction(alpha: Image.Image, ul: tuple[float, float], lr: tuple[float, float]) -> bool:
    w, h = alpha.size
    x0, x1 = sorted((ul[0] * w, lr[0] * w))
    v0, v1 = (1 - ul[1], 1 - lr[1]) if ul[1] > lr[1] else (ul[1], lr[1])
    y0, y1 = sorted((v0 * h, v1 * h))
    box = (int(x0), int(y0), max(int(x0) + 1, int(round(x1))), max(int(y0) + 1, int(round(y1))))
    return alpha.crop(box).getbbox() is not None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("png", type=Path)
    ap.add_argument("txi", type=Path)
    ap.add_argument("--out", type=Path, help="default: overwrite the .txi (a .txi.orig backup is kept)")
    ap.add_argument("--columns", type=int, default=16)
    ap.add_argument("--rows", type=int)
    ap.add_argument("--cell-height", type=float)
    ap.add_argument("--alpha-threshold", type=int, default=40)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    img = Image.open(args.png).convert("RGBA")
    alpha = img.split()[3].point(lambda a: 255 if a > args.alpha_threshold else 0)
    text = args.txi.read_text(encoding="latin-1")
    lines = text.splitlines()
    n_ul, ul, i_ul, e_ul = _read_coords(lines, "upperleftcoords")
    n_lr, lr, i_lr, e_lr = _read_coords(lines, "lowerrightcoords")
    n = min(len(ul), len(lr))
    inked_chars = [c for c in range(n) if c > 32]
    W, H = img.size
    cols = args.columns
    rows = args.rows or max(1, (n + cols - 1) // cols)
    bbox = alpha.getbbox()
    if not bbox:
        print("the atlas has no ink", file=sys.stderr)
        return 1
    cell_w = W / cols
    cell_h = args.cell_height or (bbox[3] / rows)
    new_ul, new_lr, empty = [], [], 0
    for c in range(n):
        col, row = c % cols, c // cols
        x0, y0 = col * cell_w, row * cell_h
        cell = alpha.crop((int(x0), int(y0), int(x0 + cell_w), int(min(H, y0 + cell_h))))
        ink = cell.getbbox()
        if ink:
            x1 = x0 + min(cell_w, ink[2] + 1)
        else:
            empty += 1
            x1 = x0 + cell_w * 0.35
        y1 = y0 + cell_h
        new_ul.append((x0 / W, 1 - y0 / H))
        new_lr.append((x1 / W, 1 - y1 / H))

    def inside(c: int, a_ul, a_lr) -> bool:
        """The table rectangle's centre lies in glyph c's grid cell."""
        cx = (a_ul[c][0] + a_lr[c][0]) / 2 * W
        cy = (1 - (a_ul[c][1] + a_lr[c][1]) / 2) * H if a_ul[c][1] > a_lr[c][1] else (a_ul[c][1] + a_lr[c][1]) / 2 * H
        col, row = c % cols, c // cols
        return col * cell_w <= cx < (col + 1) * cell_w and row * cell_h <= cy < (row + 1) * cell_h

    hits = sum(inside(c, ul, lr) for c in inked_chars)
    print(f"{args.txi.name}: {hits}/{len(inked_chars)} table rectangles (codes > 32) sit in their {cols}-column "
          f"grid cell (cell {cell_w:.1f}x{cell_h:.2f} px)")
    if args.check:
        return 0 if hits * 10 >= len(inked_chars) * 9 else 1

    def block(key: str, pts: list[tuple[float, float]]) -> list[str]:
        return [f"{key} {len(pts)}"] + [f"{u:.6f} {v:.6f} 0" for u, v in pts]

    first, second = sorted([(i_ul, e_ul, "upperleftcoords", new_ul), (i_lr, e_lr, "lowerrightcoords", new_lr)])
    out_lines = (lines[:first[0]] + block(first[2], first[3]) + lines[first[1]:second[0]]
                 + block(second[2], second[3]) + lines[second[1]:])
    fixed = "\n".join(out_lines) + "\n"
    dest = args.out or args.txi
    if dest == args.txi:
        backup = args.txi.with_suffix(".txi.orig")
        if not backup.exists():
            backup.write_text(text, encoding="latin-1")
    dest.write_text(fixed, encoding="latin-1")
    print(f"wrote {dest}: grid {cols}x{rows}, cell {cell_w:.1f}x{cell_h:.2f} px, {empty} empty cells")
    return 0


if __name__ == "__main__":
    sys.exit(main())
