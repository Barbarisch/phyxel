# Solid tiled terrain (design, 2026-12-27)

Feedback: skytest 2026-12-21 (tiled import of a large authored world) and 2026-12-22 (solid heightfield
terrain instead of a hollow shell). Status: **T1 built 2026-12-27** (160 x 160 m solid field, 517.9 M cells, 15.0 s load, 1.8 GB); T2 is the converter (skytest); T3 not started.

## The ask, with skytest's numbers

- Imported terrain/backdrop: 292.75 x 164.375 x 409.75 m at 1/8 m; 9,617,000 terrain cells as a SHELL (3.5 M
  playable land + 6.1 M backdrop). All imported families: 15.7 M cells. Current bounded runtime: 199 tiles /
  7.5 M cells in [0,-32,128]..[224,160,320] m.
- Static scenery with collision. Runtime digging is not required (ordinary edits optional).
- The defect: from an elevated camera (150,100,345) looking at (150,100,300) the terrain is a floating shell
  with a visible underside and slope skirts.

## What the engine already has

- The `heightfield` structure (`core/voxfound/Heightfield.h`) is already SOLID: every column is filled from
  `base_y` to its top, with surface `layers` and a `fill` material, from `.r16` / `.json` files. Several
  entries tile; each is a ledger entry, so a reload repaints only a tile whose files changed.
- The world store keeps a whole 8x8x8 block of one material as one entry (`BlockStore` uniform blocks), so
  solid ground is cheap to STORE, and hidden faces are culled, so it is cheap to DRAW.
- The editable region is sized from heightfield extents when `world` is absent (2026-12-26), and an Empty
  world may be up to 4,096 chunks (skytest's extent is 780).

## Why it is not usable at this size today

The heightfield is WRITTEN cell by cell (`heightfieldCells` -> `voxFoundPaintCells` -> `applyCells`), with a
32 M-cell cap per entry. Solid to a base 10 m under the lowest surface, skytest's area is ~2,344 x 3,280
columns x ~80+ cells = **over 600 M cells** - far past the cap and minutes-to-hours of load at today's rate
(7.5 M cells took 84 s on 2026-12-26).

## Plan

- **T1 - bulk solid write.** For each 8x8 column footprint, the part below the shallowest column top in that
  footprint (minus the surface layers) is written as whole uniform blocks; only the surface band (relief
  inside the footprint + layer depth) is painted per cell. Needs one new `RegionEdit` entry point that
  applies a list of block-aligned boxes plus a cell list with ONE rebuild per touched chunk (calling
  `applyBox` per footprint would re-mesh a chunk thousands of times). The per-entry cap becomes a cap on
  surface-band cells, not on volume.
  - Prediction for skytest: surface band ~ 1-3 cells per column -> ~8-25 M painted cells plus ~1 M uniform
    blocks; load in the same range as today's shell (tens of seconds), no underside.
- **T2 - importer path.** skytest's converter emits `heightfield` tiles (`.r16` per tile, `base_y`
  declared) instead of shell templates for terrain. Non-terrain families (buildings, rocks) stay templates.
  Engine side: document the recipe in the world guide; no new format.
- **T3 - tiled placement of large template sets** (the 2026-12-21 half): after T1/T2 the remaining
  template families are 6 M cells; placement already refuses out-of-region templates whole. Streaming
  templates in/out by tile is NOT planned until T1/T2 are measured on skytest's data.

## Validation

- **L2 unit test (red first):** a 2 x 2-tile field with 3 m of relief and base 20 m below: every column is
  solid from base to top (no air under any surface cell), the store holds uniform blocks below the band, and
  the cell result equals today's cell-by-cell writer exactly (same world, faster path).
- **L4 small test world:** 64 x 64 m, two tiles, elevated camera at the skytest pose shape: no visible
  underside (capture before/after at the same stated pose), load wall time logged.
- **Scale:** skytest's full extent on a copy of their project: total load time, painted cells vs blocks,
  RAM, and the underside check at their exact pose.

## Performance tier

No per-frame cost change (hidden faces are already culled; the far band draws terrain LOD as today). The
cost is load time and RAM; both are measured in the scale run and must not exceed today's shell import.
