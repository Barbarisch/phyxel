# Island check: floating template pieces (game.json load)

Feedback 2026-12-22 (skytest): a level built from 123 tiled templates had to set `allow_floating: true` on every one
(the per-template grounding check looks only under a template's own anchor, and a tile's architecture often does not
touch that tile's floor). Nothing then warned about pieces that really were airborne.

## What it does

Every load of `game.json` structures on the switched world (cold boot, deferred load, reload) records the cells each
grid-8 template paints, including templates a saved world already holds (their cells are expanded without painting).
Once all structures are placed:

- the cells are split into 6-connected components; touching templates join one component, so a beam from one tile
  resting on a post from the next is one piece;
- a component is **supported** when any cell has a solid neighbour no template painted (terrain, a heightfield, a
  fill) or sits on the editable region's floor; in a world built only from templates, the largest component is the
  ground;
- every other component is an **island**: reported with its cell count, bounds (m), top materials, the structures it
  spans, and its gap down to the first solid cell (m, `null` when nothing is below within 64 m).

It never refuses anything. Islands go to the load result (`island_check`, returned by `reload_game_definition` /
`load_game_definition`), a load warning naming the largest one, and the log.

## Controls

- Structure entry `"allow_islands": true`: its pieces are listed as `allowed` and not warned about (a hanging sign, a
  bridge whose supports are in another entry that also sets it). An island is allowed only when every structure it
  spans sets it.
- `game.json "island_check"`: `false` turns the check off; `{ "min_cells": N, "max_listed": M }` hides islands smaller
  than N cells (default 1) and caps the list (default 50). Checked by `validate_game_definition`.
- `allow_floating` is unchanged: it only governs the per-template grounding/snap check.
- **Logical objects** (feedback 2026-12-29 skytest): in a grid-8 template, a line `# object: <name>` puts the `B`/`V`
  lines after it into one object until the next `# object:` line (`# object:` with no name ends it; the same name may
  appear again later in the file). A converter writes one per source object: a tree whose canopy does not touch its
  trunk, the separate rocks of a pile, a banner's cloth panels. When any piece of an object is supported, all its
  pieces are; an object none of whose pieces is supported is still an island. The result reports
  `supported_by_object` (components supported only that way). Objects are per placed template: the same name in two
  templates (or two placements) is two objects. The paint reply reports the template's `objects` count.

  ```
  # grid: 8
  # object: spruce_014
  B 0 0 0 2 24 2 LogSpruce
  B -6 30 -6 14 20 14 LeafSpruce
  # object: rock_pile_003
  B 20 0 0 6 4 6 Stone
  B 30 6 0 3 3 3 Stone
  ```
- **Declarations on an object line** (feedback 2026-12-30 skytest), for separate source records that rest on or hang
  from each other, or an audited intentional gap:
  - `# object: banner_03 supported_by=wall_east,wall_west` - the object is supported when any object NAMED
    `wall_east` or `wall_west` (in any placed template, e.g. the wall tile next to it) is supported. Counted as
    `supported_by_named`. A named support that is itself unsupported, or that nobody placed, holds nothing up: the
    island is still reported, with `supported_by_unmet` listing the names.
  - `# object: bottle_02 allow_island reason="sits in the source shelf gap"` - an island made only of objects declared
    this way is reported as allowed (`allowed_by_marker` count; the listed island carries `allowed_by_marker` with
    each `name: reason`). The reason is required (a template without one is refused), and an island that also holds
    unmarked cells still warns.
  The name is everything before ` supported_by=` / ` allow_island` (names may hold spaces).

## Cost

One sort plus a flood fill over the placed cells (binary-search lookups), plus world reads for cells next to them.
The time is in the result (`check_ms`) and the log line.

Code: `core/voxfound/IslandCheck.{h,cpp}` (pure, unit-tested in `tests/core/IslandCheckTest.cpp`), recorded in
`VoxFoundWorld` (`island_record` / `island_check` edit actions), driven by `GameDefinitionLoader::loadStructures`.
