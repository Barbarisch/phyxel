# Game Creation Guide — AI-Driven Workflow

This guide walks through creating a complete voxel game using the Phyxel engine from an AI interface (Copilot, Claude Code, or any MCP-compatible agent).

## Prerequisites

- Phyxel engine built (`./build_and_test.ps1 -Config Debug`)
- Python environment with `pip install mcp httpx`
- For Copilot: the `@game-creator` agent is available in `.github/agents/`
- For Claude Code: MCP server configured (see CLAUDE.md)

## Quick Start (One-Shot Game)

The fastest path is a single `load_game_definition` call with a complete JSON payload:

```
@game-creator Create a medieval village game with mountains terrain,
a blacksmith NPC, a merchant, and a main quest about finding a lost sword.
```

The agent will:
1. Verify the engine is running
2. Build a game definition JSON
3. Validate it
4. Load it into the engine
5. Screenshot the result

## Critical: Editor vs. Project Mode

The engine has two modes. **Using the wrong mode is the #1 source of confusion.**

| Mode | Launch Command | Who Uses It | World Saved To |
|------|---------------|-------------|---------------|
| **Editor mode** | `.\phyxel.exe` | Engine development, testing | `<engine>/worlds/default.db` |
| **Project mode** | `.\phyxel.exe --project <path>` | **Game development** | `<project>/worlds/default.db` |

**When developing a game, ALWAYS use `--project` mode:**
```powershell
.\phyxel.exe --project C:\Users\jack\Documents\PhyxelProjects\MyGame
```

Project mode:
- Loads world from the **project's** `worlds/default.db`
- Auto-loads game definition from the **project's** `game.json`
- `save_world` writes back to the **project's** database
- `build_game` / `run_game` API endpoints build and launch the standalone game
- Window title shows the project name

**Without `--project`, all MCP changes go to the engine's own world — NOT your game.**

## Step-by-Step Workflow

### Step 1: Start the Engine

```
Check if the engine is running. If not, build and launch it.
```

Tools used: `engine_running` → `build_project` → `launch_engine`

### Step 2: Design Your World

Choose a world type and chunk range:

| World Type | Good For |
|------------|----------|
| Empty | Authored interiors and arenas built entirely from structures/templates |
| Flat | Outdoor builds that need a generated level ground plane |
| Perlin | Natural outdoor terrain, fields |
| Mountains | Epic landscapes, mountain villages |
| Caves | Dungeons, underground adventures |
| City | Urban environments, dystopian settings |

Chunk range determines world size. Each chunk is 32×32×32 m (a region holds at most 64 chunks):
- `from: {-1,0,-1}` to `{1,0,1}` = 3×1×3 = 9 chunks (small world)
- `from: {-2,0,-2}` to `{2,0,2}` = 5×1×5 = 25 chunks (medium world)
- `from: {-3,0,-3}` to `{3,0,3}` = 7×1×7 = 49 chunks (large world)

**Pick the `y` rows that hold the terrain's surface.** The rows above are right for `Empty` and
`Flat` (ground at y 16). Generated `Perlin` / `Mountains` / `Caves` terrain sits well above sea
level -- typically y 40-90 and far higher in mountains -- so a region on chunk row `y: 0` is solid
ground up to its ceiling: a flat plane at y 31 with nothing to see from above (feedback
2026-12-17). Use rows that hold the surface, e.g. `from: {-2,1,-2}` to `{1,2,1}` (4×2×4 = 32
chunks), or `"streaming": true`. The engine checks this at boot: when the sampled surface lies
above the region's ceiling or below its floor it logs `Region terrain: ...` with the rows to use,
and the world's boot report carries `terrain_surface {min_y, max_y, warning}`.

**The range is the PLAY AREA, not the visible world (since 2026-09-23).** For Flat / Perlin /
Mountains / Caves the world streams by default: your `from`/`to` region is generated (or loaded
from the scene DB) first and becomes the play bounds - an invisible wall - and the same generator
keeps filling real voxel terrain past it to the streaming radius (about 256 units), with heightmap
far terrain out to the horizon. The player can see that terrain but never reach it, so the last
chunk is never in view from inside. `"streaming": false` opts a scene out (an interior with no
outside view); `loadRadius` / `unloadRadius` (in chunks) tune the residency. Streamed chunks are
regenerated deterministically and never saved; the region's saved chunks always win.

`Empty` never generates terrain or streams. It still creates the authored chunk region so
templates, fills, NPCs, collision, and navigation can be added normally without a hidden ground
plane beneath an interior.

**Plants and wildlife (`world.ecology`, `world.flora`, `world.fauna`).** Generated terrain grows trees and
plants and, in streaming worlds, spawns wandering wildlife NPCs (`fauna_0`, ...). For an authored world turn them off
inside `"world"`: `"ecology": false` turns off both; `"flora": false` turns off plants and the far-tree layer;
`"fauna": false` turns off wildlife. `validate_game_definition` refuses these keys at the top level and any
non-boolean value; `project_info` reports the resolved `ecology: {flora, fauna}`. Delete `worlds/default.db` after
changing them, so saved chunks do not keep old trees.

### Step 3: Add Structures

Structures are placed after terrain generation. Two types — **use fills for shells/terrain,
templates for everything detailed** (furniture, props, decor: `search_templates` the catalog
FIRST; ~50 purpose-built assets with subcube/microcube detail exist — don't hand-build a
chair out of fill boxes).

**Fill regions** — solid or hollow boxes of a material:
```json
{"type": "fill", "from": {"x":0,"y":16,"z":0}, "to": {"x":10,"y":20,"z":10}, "material": "Stone"}
```
Fills only place into **empty air**; voxels already occupied by terrain or earlier fills are
skipped (the loader logs per-fill `placed/failed` counts). Add `"replace": true` to overwrite
occupied voxels (e.g. carving windows into an existing wall with Glass).

**Templates** — pre-built objects:
```json
{"type": "template", "name": "tree.voxel", "position": {"x":15,"y":17,"z":15}}
```
A template is named by its catalog name (`"tree_oak_l"`) or by the `file` that `search_templates`
returns (`"nature/tree_oak_l.voxel"`); both resolve to the same template.

**Grounding.** A template drops onto the ground under its **anchor**: the template's lowest layer (a tree's trunk
base), or the cell named by a `# anchor: x y z` line in the template (template-local cells). The ground is searched
under the anchor's columns only, so a tree on a slope stands on its trunk and its canopy may overhang higher ground.
Every placement reports `grounding` in its result (`spawn_template` / `/api/world/template`, also on `"dry_run": true`):
`anchor` (`declared` / `lowest_layer`), `supported`, `ground_top_y`, `authored_gap_m` (anchor height above the
ground before snapping; negative = buried), `placed_gap_m`, and `problem` when something is wrong. Per structure:

| Key | Default | Effect |
|---|---|---|
| `snap` | `true` | move the template so its anchor rests on the ground |
| `grounding_tolerance` | `0.25` | metres of gap still counted as grounded (unsnapped placements) |
| `strict_grounding` | `false` | refuse the placement when the anchor has no ground below it, or (unsnapped) is off the ground by more than the tolerance |
| `allow_floating` | `false` | skip the check: an intentional floating or hanging placement |

A grounding problem without `strict_grounding` still places the template and appears in the load's warnings.

**A typical interior mixes both** — fills for the shell, templates for the furnishing:
```json
"structures": [
  {"type": "fill", "from": {"x":10,"y":16,"z":10}, "to": {"x":26,"y":16,"z":26}, "material": "Wood"},
  {"type": "fill", "from": {"x":10,"y":17,"z":10}, "to": {"x":26,"y":22,"z":26}, "material": "Stone", "hollow": true},
  {"type": "fill", "from": {"x":14,"y":18,"z":10}, "to": {"x":16,"y":20,"z":10}, "material": "Glass", "replace": true},
  {"type": "template", "name": "tavern_bar.voxel",  "position": {"x":12,"y":17,"z":20}},
  {"type": "template", "name": "tavern_table.voxel","position": {"x":18,"y":17,"z":14}},
  {"type": "template", "name": "chair_wood.voxel",  "position": {"x":20,"y":17,"z":14}},
  {"type": "template", "name": "fireplace.voxel",   "position": {"x":24,"y":17,"z":24}}
]
```

**One-sided and render-only surfaces (material variants).** Any material name in a 1/8 m template (`B ... Stone`) or
a paint call can carry modifiers: `<material>#hide=<faces>`, `<material>#show=<faces>` (faces: `+x -x +y -y +z -z`,
comma separated, or `all`) and `<material>#nocollide`, combined with `#` (`Stone#show=+x#nocollide`).

| Variant | What it does | Use |
|---|---|---|
| `Stone#show=+x` | its voxels draw only their +X face | an interior wall seen from the room only; from outside it is not a slab |
| `Stone#hide=-x,+y` | those faces are never drawn | trims the back / top of a one-sided surface |
| `Stone#hide=all` | nothing drawn, still collides | an invisible collision shell |
| `Stone#nocollide` | drawn, does not collide (bodies, characters, navigation pass through) | render-only trim |

The variant IS its base material (texture, physics, transparency, emission). Hidden faces still hide their neighbours,
cast shadows and block light; only the drawn face is dropped, so a one-sided room stays dark and enclosed. A loose
piece broken off one draws every face. Each distinct variant used in a world takes one of its 256 material-palette
slots. A malformed modifier is refused with the reason (`unknown face 'up'`). Far LOD levels (distant chunks) are
not verified one-sided yet. Design: `engine/include/core/MaterialVariant.h`; masks are shared across a template's cells, so a
curved one-sided room takes 6-10 slots per material (it took ~30): `docs/FaceMaskLayer.md`.

**1/8 m fills.** Add `"units": "voxel"` to a fill and its `from`/`to` are 1/8 m voxels (the world's real grid, 8 per
metre) instead of metres: `{"type":"fill","units":"voxel","from":{"x":20,"y":64,"z":20},"to":{"x":21,"y":120,"z":21},
"material":"Metal","replace":true}` is a 25 cm-square post 7 m tall. A fill that fails is counted and named in the
load result's warnings.

**Heightfields: authored 1/8 m terrain and graded roads (`"type": "heightfield"`).** For terrain converted from
another tool, a road graded into a slope, or any ground that must rebuild exactly from source files. Every coordinate
is a 1/8 m voxel, and the entry must say so (`"units": "voxel"`; anything else is refused, so a metre-valued file cannot
land 8x too small).

```json
{"type": "heightfield", "id": "valley", "units": "voxel",
 "origin": {"x": 32, "z": 32}, "size": [192, 192], "cell": 1, "base_y": 64,
 "heights_file": "terrain/valley.r16", "height_scale": 1, "height_offset": 0,
 "layers": [{"material": "Grass", "depth": 2}, {"material": "Dirt", "depth": 10}], "fill": "Stone",
 "material_palette": ["Cobblestone", "Gravel"], "material_map_file": "terrain/valley.r8",
 "clear_above": 0}
```

| Field | Meaning |
|---|---|
| `origin {x, z}` | voxel x / z of sample (0, 0)'s corner |
| `size [w, d]` | samples along x and z; sample index = `z * w + x` (x fastest). At most 4096 x 4096 |
| `cell` | voxels per sample along x and z (default 1, up to 64): a coarse source covers cell x cell columns per sample |
| `base_y` | the lowest solid voxel of every column (inclusive) |
| `heights` / `heights_file` | each column's TOP: voxels `base_y .. top-1` are solid. Inline ints (`null` = no column), or a file: `.json` (the same array) or `.r16`/`.raw` (little-endian uint16, w*d values; `no_data`, default 65535, = no column). `top = height_offset + value * height_scale` |
| `layers` | `[{material, depth}]` from the surface down, depths in voxels; below them `fill` (default the last layer's material) |
| `material_palette` + `material_map` / `material_map_file` | per-sample repaving of the TOP layer: 0 = the layers, k = `material_palette[k-1]`. Inline ints, or `.json` / `.r8` (one byte per sample). This is how roads, paths and plazas are drawn |
| `clear_above` | voxels of air written above every column top: grades a road DOWN through ground the world generator put there |

Files resolve against the project folder, then `resources/`. The cells are a pure function of the entry and its
files, and the world's definition ledger tracks each heightfield: a restart over a saved world does not stamp it again,
removing it from `game.json` returns its cells to the generated world, and **editing its source file rebuilds it from
the file on the next load** (every cell of the box it covered goes back to the generated world first, so runtime edits inside that box are lost), so the tooling's output stays the source of truth rather than opaque edits in `world.db`.
A heightfield must fit the editable region (`world.from`/`to`); one that does not is refused whole, nothing placed, with both boxes in the reason.
An entry has no cell limit: its interior is written as whole 8x8x8 blocks, so terrain solid down to its base is cheap (skytest: 42 entries, 166 M solid cells, in about 2 s). Only a dry run (`validate`) is limited to a 33,554,432-cell list. A large map can still split into several entries (each is tracked and rebuilt on its own). Known limit: removing an entry of more than 33,554,432 cells from `game.json` leaves its voxels until the world database is deleted. Unknown materials, a wrong sample count or a map index outside the
palette are refused with the reason. Design: `engine/include/core/voxfound/Heightfield.h`.

At runtime the same grid is reachable over the API: `place_voxel`, `remove_voxel`, `fill_region`, `clear_region` and
`place_voxels_batch` take `"units": "voxel"` (place/remove also take `size`, the brush edge in voxels). Those edits
live only in the saved world; anything that must be rebuilt from source belongs in a heightfield.

Browse the catalog with `search_templates` / `list_templates` (e.g. the tavern set:
`tavern_bar`, `tavern_table`, `chair_wood`, `stool`, `bench_wood`, `barrel`, `crate_wood`,
`fireplace`, `candle_holder`, `lantern`, `torch_wall`).

### Step 4: Create NPCs

Each NPC needs:
- **Unique name** (no duplicates)
- **Position** above terrain surface (Y = terrain height + 2)
- **Behavior**: `idle` (stays put), `patrol` (walks waypoints), `wander` (random movement), `follow` (party companion)
- **Dialogue** (optional): branching conversation tree
- **Story character** (optional): personality traits, goals, faction

A `follow` NPC can own a player-relative formation slot. Positive
`lateralOffset` is target-right and positive `trailingOffset` is behind the
target; the slot rotates with the target. `distance` is the hold radius around
that slot. If the rotated slot falls outside the NavGraph in a narrow passage,
the follower safely falls back to the target centreline instead of losing its
route.

```json
{
  "name": "Companion",
  "behavior": "follow",
  "follow": {
    "target": "player",
    "distance": 0.75,
    "repathDistance": 1.0,
    "teleportDistance": 40.0,
    "lateralOffset": 1.25,
    "trailingOffset": 2.5
  }
}
```

Player and NPC `appearance` blocks can set morphology colors and proportions,
and can add lightweight visual equipment with `attachments`. Each attachment is
a colored primitive in the named bone's local space; friendly aliases such as `Head`
and `Spine2` resolve against namespaced humanoid bones. These details follow all
animations but do not enlarge character collision. Missing bones are skipped,
and at most 32 details are accepted per appearance. An optional `rotation`
vector applies bone-local Euler rotation in degrees; each component is clamped
to the inclusive range -180 through 180. The optional `shape` is `box` by
default. `"tapered"` emits four deliberately stepped slices along local Y and
scales their X/Z cross-section toward +Y using `tipScale`; its Y component is
normalized to 1. Tapered details remain one logical attachment and bone group,
and still do not affect collision. `"cluster"` accepts a bounded `parts` array
of colored boxes, each with its own `size`, `offset`, optional `color`, and
optional `label`. Part transforms are relative to the parent attachment after
its bone-local `offset` and `rotation`. A cluster is still one logical
attachment and animated bone group, supports up to 48 parts (192 across one
appearance), and remains visual-only.

For geometry shared by several characters, use `partRefs` instead of copying
attachment arrays. IDs come from `resources/character_parts.json`; registry
entries are accepted only when they declare `collision: "visual_only"` and
`lod: "automatic"`. A reference may provide a `material` override for the whole
part set and label-keyed `materials` overrides. Supported instance values are
`color`, multiplicative `tint`, `roughness`, and `metallic`. Referenced parts
enter the same distance LOD groups as inline details and cannot change the
controller or per-segment collision model.

```json
"appearance": {
  "torsoColor": [0.18, 0.22, 0.28, 1],
  "attachments": [
    {"bone":"Head", "size":[0.30,0.28,0.29],
     "offset":[0,0.12,-0.10], "color":[0.08,0.09,0.11,1],
     "label":"helmet"},
    {"bone":"Spine2", "size":[0.34,0.30,0.08],
     "offset":[0,0.06,-0.19], "color":[0.28,0.06,0.07,1],
     "rotation":[0,0,18], "shape":"tapered",
     "tipScale":[1.15,1,0.85], "label":"chest_plate"},
    {"bone":"Head", "shape":"cluster", "label":"face",
     "parts":[
       {"size":[0.05,0.025,0.018], "offset":[-0.07,0.075,-0.165],
        "color":[0.05,0.06,0.07,1], "label":"left_eye"},
       {"size":[0.05,0.025,0.018], "offset":[0.07,0.075,-0.165],
        "color":[0.05,0.06,0.07,1], "label":"right_eye"}
     ]}
  ],
  "partRefs": [
    {"id":"humanoid_soft_boots",
     "material":{"color":[0.04,0.05,0.07,1],"roughness":0.7,"metallic":0.05}}
  ]
}
```

Third-person interiors may add `camera.compositionVolumes`. Each volume has an
`id`, world-space `min`/`max`, optional `priority` and `blendDistance`, and may
bias `distance`, `pitch`, and `safeHeading`. `headingInfluence` is explicitly
bounded to 0..1 and defaults to zero. The policy starts from the live manual
orbit every frame, blends only while the player is inside the selected volume,
and then passes the result through the ordinary MMO boom collision solver; it
does not persistently overwrite wheel distance or mouse yaw/pitch.

```json
"camera": {
  "mode": "third_person",
  "compositionVolumes": [{
    "id": "narrow_corridor",
    "min": {"x": 4, "y": 12, "z": 8},
    "max": {"x": 28, "y": 18, "z": 14},
    "distance": 4.0, "pitch": -14,
    "safeHeading": 90, "headingInfluence": 0.15,
    "blendDistance": 1.5, "priority": 10
  }]
}
```

**Dialogue → gameplay state.** Conversation outcomes are machine-readable, so patterns like
"convince 3 NPCs, then the win unlocks" are fully declarative:

```json
"nodes": [
  { "id": "give_secret", "speaker": "Greta",
    "text": "...fine. The key is under the cellar hatch.",
    "actions": [
      {"type": "set_story_variable", "name": "greta_secret", "value": true},
      {"type": "complete_objective", "id": "obj_greta"}
    ],
    "nextNodeId": "" },
  { "id": "hub", "speaker": "Greta", "text": "What do you want?",
    "choices": [
      {"text": "Tell me the secret.", "targetNodeId": "give_secret",
       "condition": {"variable": "greta_trust", "equals": true}},
      {"text": "Nothing, sorry.", "targetNodeId": ""}
    ]}
]
```

- **Node `actions`** run when the node is shown — same vocabulary as trigger `then` entries:
  `set_story_variable {name,value}`, `complete_objective {id}`, `fail_objective {id}`,
  `transition_scene {target}`, `quit_game`.
- **Node `audio`** (`"audio": "voices/greta_01.wav"`, resolved like `play_sound` — the project's
  `resources/sounds/` first) is a recorded line: it plays once on the Voice channel (3D at the NPC)
  when the node is shown and is cut when the player advances or the conversation ends. A node with
  audio is never TTS-spoken or AI-rephrased. A file that cannot play emits
  **`dialogue_audio_failed`** `{tree, node, audio, error}` and the line falls back to TTS.
- **Cinematic trees** (a voiced intro played as a cutscene): add `"cinematic": true` or an object to the
  tree. Each line without choices then advances on its own - `holdSeconds` (0.4) after its recorded
  `audio` ends, or, with no audio, after its `"duration"` or a reading time (`secondsPerChar` 0.055,
  at least `minSeconds` 1.5). `"frameSpeaker": true` frames each line's speaker (the node's `"frame"`,
  else its `speaker`, else the conversation's NPC; `"player"` works) with an over-the-shoulder camera
  (`frameDistance` 2.2 m, `frameHeight` 1.55 m, `frameSide` 0.6 m), kept clear of walls, and releases
  the camera when the conversation ends. A node's own `set_camera_pose` / `play_npc_animation` actions
  run after the framing, so they override it. Choice nodes, and any node with `"autoAdvance": false`,
  wait for the player; Enter still skips ahead; the `[Enter]` prompt is hidden on auto lines. Each
  automatic step fires **`dialogue_auto_advanced`** `{tree, node}`.
  ```json
  "dialogue": {"id": "intro", "startNodeId": "n1",
    "cinematic": {"frameSpeaker": true, "holdSeconds": 0.5},
    "nodes": [{"id": "n1", "speaker": "Guide", "text": "...", "audio": "voices/intro_01.wav", "nextNodeId": "n2"},
              {"id": "n2", "speaker": "Guide", "text": "...", "duration": 3.0}]}
  ```
- **Choice `condition`** hides a choice until earned: `equals` / `not_equals` / `gte` / `lte` /
  `"exists": true` against a story variable. Missing variables fail closed (choice hidden).
- Every node shown fires a **`dialogue_node_reached`** gameplay event `{tree, node, speaker}` —
  triggers can gate on it: `{"when": {"event":"dialogue_node_reached","node":"give_secret"},
  "then": [...]}`. Extra `when` keys must match the event payload.

### Step 5: Write the Story

Story arcs contain beats — key moments the player progresses through:
- **Hard beats**: Must happen in order
- **Soft beats**: Should happen but can be skipped
- **Optional beats**: Enrichment, not required

Constraint modes:
- **Strict**: Beats must happen in exact order
- **Guided**: General order with flexibility
- **Open**: Any order

### Step 6: Set Player & Camera

- **Player type**: `animated` (voxel character) — the only functional type. `physics` and `spider`
  are accepted but silently aliased to `animated` (the Bullet-era `PhysicsCharacter`/
  `SpiderCharacter` ragdoll classes were removed with the Bullet Physics removal); use `animated`
  directly.
- **Respawn point**: `"player": {"spawnPoint": {"x":..,"y":..,"z":..}}` (or `spawn_point`) is where a dead player
  comes back, applied on every load. Without it the player's `position` is the respawn point - never the engine
  default. A malformed spawnPoint fails validation. The load result reports it as `spawn_point {x,y,z,authored}`.
  A `set_spawn_point` API call lasts until the next load; move it from story beats with the trigger action below.
- **Camera**: Position 30-50 units from the action, pitch -25° to -35° for overview

### Step 7: Load & Verify

1. Validate: `validate_game_definition` catches schema errors before loading
2. Load: `load_game_definition` creates everything atomically
3. Screenshot: `screenshot` lets you see the result
4. Iterate: use individual tools to refine

### Step 8: Add Game Mechanics

After your world, NPCs, and story are in place, layer on gameplay systems:

**Player Health & Respawn:**
- Player has a health system. When health reaches 0, a death overlay appears and a respawn timer starts.
- `set_spawn_point` — Set where the player respawns after death
- `damage_player` / `heal_player` / `kill_player` / `revive_player` — Manage player health
- `get_player_health` / `get_respawn_state` — Inspect current state

**Objectives & Progression:**
- `add_objective` — Track quests with title, description, priority, category
- `complete_objective` / `fail_objective` — Update objective status
- Active objectives appear in the default HUD's **Objectives panel (top-left)**, `[x]`/`[ ]`
  marked and priority-sorted; the panel auto-hides when empty
- The whole game HUD is **data-driven** on the custom-Vulkan UISystem (health, hotbar, objectives,
  dialogue, combat) and customizable via a `game.json "hud"` block — see `docs/HudSystem.md`

**Background Music:**
- `control_music` with `action: "add_track"` — Add music files to the playlist
- `control_music` with `action: "play"` — Start playback (loops automatically)
- Supports Sequential and Shuffle modes, volume control (0.0–1.0)
- Music persists across game sessions via `save_player` / `load_player`

**Day/Night Cycle:**
- `set_day_night` — Configure time of day, day length, time speed
- Dawn (6:00), Day (8:00), Dusk (18:00), Night (20:00)
- Ambient and sun colors animate automatically

**Combat & Equipment:**
- `equip_item` / `unequip_item` — Manage NPC/player equipment (6 slots)
- `attack` — Sphere+cone hit detection with knockback
- `damage_entity` / `heal_entity` — Apply damage/healing to any entity

**Crafting:**
- Not currently exposed over MCP/HTTP — `CraftingSystem` exists as a C++ gameplay class, but
  `add_recipe`/`craft_item` tools don't exist in `phyxel_mcp_server.py` or `EngineAPIServer.cpp`
  as of this writing.

**Pause System:**
- ESC key toggles pause (freezes world simulation, shows pause menu)
- `toggle_pause` / `get_pause_state` — Control via MCP

**The edge of the world is a wall** (`playBounds`, optional, per scene):
- Every kinematic character (player and NPCs) is clamped each frame to the scene's play bounds,
  so nobody can walk off the last chunk of a fixed-size world into the void.
- By default the bounds are the scene's authored `world.from`/`to` region (the world streams
  past it, see Step 2). A scene with no `world` block uses the rectangle of the chunks it has;
  a streaming world with no region has none, its extent grows ahead of the player.
- To stage a smaller area inside a bigger world, author `"playBounds": {"min": {"x": -32, "z": -32},
  "max": {"x": 64, "z": 64}}` (voxel coordinates, half-open). An inverted or zero-area box is
  refused at load, not clamped. A scene without the key reverts to the derived rectangle.
- The wall is invisible. Put something visible at an edge the player can reach (a fence, a hedge,
  a cliff) so the stop reads as a place, not a bug.

**Coming back to a scene puts you where you left** (no authoring needed):
- On unload the SceneManager records the player's position; on re-entry the player spawns there
  instead of at the scene's authored `player.position`. A first visit uses the authored entry.
- A region trigger arms on its first evaluation rather than firing, so re-entering while standing
  inside the exit you left through does not send you straight back. A trigger fires on a real
  outside-to-inside step after that.
- Authored one-way arrivals (a fall into a pit, a teleport to a fixed spot) are not covered: there
  is no `spawn` override on `transition_scene` yet.

**Cleared enemies stay cleared** (`npcs[].respawns`):
- A kill of an authored NPC is recorded in the player profile (keyed by scene + entity id) and
  the scene loader does not re-spawn it when the scene is re-entered. This is the default.
- `"respawns": true` on an NPC definition opts it out - wildlife, a guard post, anything that
  should come back. The skip is counted (`npcs_skipped_slain` in the load result) and logged.
- Companions are handled by the party (they return after a long rest), not by this ledger.

**Day/Night Cycle** (`dayNight`, world-level - at the TOP of a multi-scene file, beside
`playerDefaults`):
- `{"enabled": true, "timeOfDay": 9.0, "dayLengthSeconds": 1200, "timeScale": 1.0,
  "paused": false, "dayNumber": 1}`. Every field is optional; an absent one keeps the engine
  default. Field names match `set_day_night` (MCP) and `/api/daynight/set`, so an authored value
  and a scripted one mean the same thing.
- The cycle is **off by default** - a game that wants a moving sun must say so. `create_project.py`
  writes an enabled block into new projects (20 real minutes per day, play starting at 9 am).
- Validation refuses a bad block by name (`timeOfDay` outside 0..24, `dayLengthSeconds` <= 0,
  `dayNumber` < 1) instead of clamping it.
- The clock times itself from real elapsed time; its rate does not depend on frame rate. A stall
  advances it by at most 0.1 s.

**Sky** (`sky`, world-level beside `dayNight`) - every knob works on its own; a game never restates
the whole sky to change one thing:
- `{"mode": "space"}` - renders stars and celestial bodies over the full sphere with no planet
  horizon or black lower hemisphere. It is visual-only by default, so it adds no ambient, haze, or
  directional light to spacecraft/interior art. Set `"lightsWorld": true` only when those authored
  bodies should illuminate geometry. The default mode is `"atmosphere"`.
- `{"exposure": 10, "tonemapCurve": 1}` - persistent scene grading (exposure 0.05..64;
  curve 0 = raw linear, 1 = AgX). `/api/debug/tonemap` remains a temporary live override and
  reports both the authored baseline and whether an override is active.
- `{"latitudeDeg": 40}` - how high the sun climbs: the noon sun stands 90 - latitude degrees up,
  in the south (default 40 -> 50 deg; 0 = straight overhead).
- `{"lunarCycleDays": 28}` - days from one full moon to the next (>= 2; default 28). With short
  days a short cycle keeps the moon's phases visible in a session, e.g. 8.
- `{"nightFill": 1.0}` - how bright a moonless night is, as a multiple of the default (0 = black,
  as physics has it; 2 = twice as bright). Night only: it never changes daylight.
- `{"bodies": [...]}` - the drawn sun, moon and any extra bodies. A body named `"sun"` or `"moon"`
  starts from the default one, so `{"name": "moon", "tint": [1, 0.6, 0.5]}` gives a red moon
  and changes nothing else; any other name starts from a bare star. Fields: see the `sky` row in
  the config table below.
- The moon starts full on day 0; a moon's `phaseOffset` moves it (0 = new, 0.5 = full).

**Authored light circuits** (`lightCircuits`, top level or under `world`) group separated emissive
fixtures without adding visible connector voxels. Each circuit has an `id`, persistent
`intensity`, and one to four world-metre `lobes` (`min`/`max` arrays). Shading uses the nearest
point on the sparse union of those lobes, never their enclosing box. An optional `flicker` block
accepts `enabled`, `seed`, `amplitude`, `frequencyMin`, `frequencyMax`, `duty`, `burstSeconds`,
`restSeconds`, `attackSeconds`, and `recoverySeconds`. `storyEnable` may name a boolean/numeric
world story variable declared under `story.world.variables`; while it is false or absent the
circuit returns exactly to steady output.
The seeded envelope updates the existing
light ID, so fixtures modulate together without re-registration or selection churn.

**Interior visibility** (`interiorVisibility`, top level or under `world`) lets a fixed VoxFound
interior reject geometry room-by-room even when many rooms share one 32 m engine chunk. Rooms and
portal bounds are world-metre arrays. The camera's room is always visible; open portals are walked
through their clipped screen apertures so a straight corridor can show several rooms while sealed
or off-axis branches remain culled. An exterior camera deliberately shows every room.

```json
"interiorVisibility": {
  "rooms": [
    {"id":"bridge", "min":[20,30,60], "max":[34,36,76]},
    {"id":"corridor", "min":[34,30,66], "max":[52,36,70]}
  ],
  "portals": [
    {"rooms":["bridge","corridor"], "min":[33.8,31,66.5], "max":[34.2,35,69.5], "open":true}
  ]
}
```

**Culling the exterior from inside.** Geometry in no room (terrain, the outdoors) is drawn every frame unless a
portal names the reserved room `"outside"`. Then it is drawn only when the camera is outside every room or the walk
reaches `"outside"` through an open portal in view, so a sealed interior stops drawing the landscape around it. A room
with no door to the outdoors still needs one portal to `"outside"`: author it `"open": false`. Doors that open and
close should keep their portal in step (`open`), or the outdoors will not show through an opened door.

```json
"portals": [{"rooms":["bag_end_hall","outside"], "min":[379,98,140], "max":[381,101,140.3], "open":false}]
```

The main GPU cluster pass applies this after ordinary distance/chunk occlusion and before its
per-cluster frustum test. `get_render_stats.voxfound_preview` reports `portal_rooms_visible` and
`portal_clusters_culled` for acceptance and performance captures.

**Camera Mode & Control Scheme** (see `docs/CameraControlSystem.md` for the full design):
- The `camera` block accepts `"mode"`: `"first_person"` | `"third_person"` |
  `"overhead"` | `"isometric"` | `"free"`. Overhead and isometric are
  **orthographic** rigs that follow the player (overhead = straight-down map
  view; isometric = classic fixed ~35° 3/4 view).
- `"controlScheme"` picks how input drives the character:
  `"wow"` (World of Warcraft: A/D turn, Q/E strafe, left-drag orbits the camera,
  right-drag steers the body, both buttons run, NumLock autorun, Numpad-/ walk,
  wheel zoom with wall collision; the cursor stays free and the left button never
  swings — **the default for `third_person` since 2026-09-15**) | `"fps"`
  (mouse-look turns the view, W/S walk where you look, A/D strafe — the default
  for `first_person`) | `"tank"` (A/D turn the body, W/S forward/back, RMB
  orbits the camera — the editor's classic feel). `"mode": "chase"` is the plain
  third-person orbit without collision. Under `"wow"` the keyboard Interact moves
  from E (now strafe-right) to **F** and the inventory to **B** -- in the editor's
  game view as in a packaged game, and the "[F] ..." prompt names the key; a right
  click on an NPC walks to it and talks, a left click selects it.
- A top-level `"controls": {"clickToMove": true}` makes a left click on the ground
  walk there along the NPCs' NavGraph (BG3-style). Off by default, as in WoW.
  With the `wow` scheme, the third-person view follows the body's path direction;
  holding a mouse button still suspends that automatic follow for manual orbiting.
  Wall collision shortens the camera boom, and the local player fades smoothly
  if that pushes the camera close to the body instead of abruptly filling or
  clipping through the view. Third-person games can author `shoulderOffset`
  (positive = camera-right) to move the player away from screen centre.
  `adaptiveShoulder` defaults true: the collision-aware rig mirrors that offset
  when the other shoulder has materially more clearance and recentres only in a
  severely compressed slot. `shoulderTransitionSpeed` controls the lateral slide.
  `collisionRecoverySpeed` can ease the boom back out after geometry clears while
  preserving immediate inward collision response; zero restores immediately.
  For tight interiors: `adaptiveShoulder` only acts on an authored `shoulderOffset`.
  A CENTRED camera (`shoulderOffset` 0) can instead set `compressedShoulder` (metres,
  0-3, default 0 = off): when a wall or column squeezes the boom below 70 % of
  `distance`, it slides up to that far sideways toward the side with materially more
  room, and stays on that side while it is as good. The camera always keeps a clear
  line to the player's head, so the slide must be wide enough to see past the
  obstacle (about 1.5 for a 1 m column 2 m behind); when no side can, it stays
  centred and `ownerFadeDistance` is what keeps the view readable. `ownerFadeDistance` (metres,
  default 0.85) is how far from the player's body the camera starts fading the player
  out; raise it (e.g. 1.6) so a short boom fades the player before it fills the view.
  `ownerHideDistance` (metres, default 0.05, at most `ownerFadeDistance`) is the clear distance at
  or below which the player is not drawn at all: in a narrow corridor, where no side has room for
  `compressedShoulder`, set it to about the compressed boom's clearance (e.g. 1.3) and the player
  disappears instead of filling the view with a translucent body; it reappears as the boom opens.
  Held items fade out with the player (they keep their shadow, as the body does). Both distances apply
  to the player's own camera rig only: a `free` camera never fades or hides the player.
  `GET /api/camera` reports `camera_owner_alpha` / `camera_owner_hidden` for the current frame.
  ```json
  "camera": { "position": {"x":2,"y":24,"z":-6}, "yaw": 90, "pitch": -25,
              "mode": "first_person", "controlScheme": "fps" }
  ```
- Works both for a single-scene root `camera` block and per scene in multi-scene
  games (each scene's `definition.camera`). The engine-side `GameShell`
  re-resolves the rig/scheme on every scene transition, so e.g. level1 can be
  first-person and level2 isometric. Defaults when unauthored: first-person +
  fps; a `third_person` mode with no `controlScheme` gets `wow`.
- Optional rig tuning is data-driven: `distance`, `distanceMin`, `distanceMax`,
  `zoomStep`, `fov`, `eyeHeight`, `orthoScale`, `pitchClampMin`, and
  `pitchClampMax`; the MMO third-person rig also accepts `shoulderOffset`,
  `adaptiveShoulder`, `compressedShoulder`, `ownerFadeDistance`, `ownerHideDistance`, `shoulderTransitionSpeed`, `collisionRecoverySpeed`,
  `collision` (default `true`; `false` lets the boom pass through walls) and
  `collisionPadding` (alias `collisionRadius`, default 0.35 m, 0-2: the gap kept
  between the camera and the first colliding voxel). The boom collides against
  the world's 1/8 m voxels (plant matter does not block it) in the editor's game
  view and in the shipped game alike, so a thin interior wall stops it at its face.
  These values are reapplied
  when a temporary combat/cinematic rig hands control back to the authored
  exploration rig. `fov` is the live vertical perspective angle used by
  rendering, shadows, LOD, and picking.
- `set_camera` (MCP/HTTP) accepts the same `mode` values plus `control_scheme`
  for live switching during a dev session; the editor's Camera panel has Rig and
  Scheme combos for the same thing. The standalone test endpoint's detached
  pose also accepts `projection` (`perspective` or `orthographic`), `fov`, and
  `ortho_scale`; releasing it reapplies the authored gameplay rig, including
  its FOV.

**Scene start (`game_started`):**
- A trigger on `{"event": "game_started"}` runs once the definition's world content is in place: at the end of the
  load, or -- on a switched (1/8 m) world whose structures arrive a few frames later -- when they have been placed.
  Use it instead of a short timer for anything that must hold from the first frame (a cinematic camera pose, a ride
  that starts at t = 0, an opening caption), so the unposed rig is never on screen:
  ```json
  { "id": "opening", "when": {"event": "game_started"},
    "then": [{"type": "move_along_path", "id": "ride", "target": "prop:cart", "points": [...]},
             {"type": "show_subtitle", "speaker": "Narrator", "text": "The pass is closed beyond the river.", "duration": 4}] }
  ```
- It fires on every load and reload (and a one-shot trigger then fires once per load).

**Timer Countdown HUD:**
- Add `"hud": true` (and optional `"hudLabel"`) to a timer trigger to show a large
  top-center countdown (turns red under 10 s):
  ```json
  { "id": "timeout", "when": {"event": "timer", "seconds": 60},
    "hud": true, "hudLabel": "Escape the maze!",
    "then": [{"type": "transition_scene", "target": "game_over"}], "once": true }
  ```
- Renders in the editor preview and in standalones; `list_triggers` reports the
  remaining seconds for hud timers.

**Dynamic Menu Text:**
- Menu-scene labels/buttons interpolate `{{token}}` per frame:
  - `{{playtime}}` — unpaused gameplay clock, formatted `M:SS.s` (speedrun time
    on a credits screen)
  - `{{story.<var>}}` — a StoryEngine world variable (set via `story_set_variable`
    or story beats), e.g. `"text": "Score: {{story.score}}"`
- Unknown tokens render literally.

### Step 9: Save

- `save_world` persists to `worlds/default.db`
- **game.json stays the source of truth for its structures.** The saved world records which `structures` entries
  it holds (the definition ledger, saved with the voxels). On the next load over that save: an entry it already
  holds - same JSON, same template file - is not placed again (so damage the player did to it stays); an entry
  game.json no longer has, or whose template file changed, is removed first (its cells that still hold what it
  placed go back to the generated world - air in an `Empty` world); and if anything was removed, every entry is
  placed again so an overlapping neighbour is whole. The load result reports `structures_already_present` and
  `structures_removed`. A world saved before this ledger existed has none: its first load re-places everything
  and the next `save_world` records it. To start over from game.json alone, delete `worlds/default.db`.
- `save_player` persists player state (camera, health, spawn point, inventory) to SQLite
- `export_game_definition` exports as reusable JSON
- `save_template` saves structures as reusable templates

### Step 10: Package for Distribution

There are two paths: **editor preview** (quick iteration) and **standalone game** (distributable).

#### Path A: Editor Preview (Quick Iteration)

Use the editor's HTTP API to preview your game definition in the running engine.
This is NOT a standalone game — it requires the engine to be running.

```
1. Engine running with world loaded from load_game_definition
2. save_world (persists current state to worlds/default.db)
3. export_game_definition (exports as reusable JSON)
4. screenshot / iterate as needed
```

#### Path B: Standalone Game (Recommended for Distribution)

Creates a self-contained game project with its own C++ source and executable.

The supported path is one command. It scaffolds a missing project, configures
and builds Release, packages validated runtime dependencies, launches the real
standalone, and verifies rendering, menu flow, movement, and clean shutdown:

```powershell
python tools/produce_game.py MyGame `
  --project-dir "$env:USERPROFILE\Documents\PhyxelProjects\MyGame" `
  --definition samples/game_definitions/my_game.json `
  --output "$env:USERPROFILE\Documents\PhyxelBuilds\MyGame" `
  --prebake-world
```

For an existing project, omit `--definition`. The detailed commands below are
useful for diagnosing an individual stage, but are not required for normal use.
With `--prebake-world`, the producer launches an isolated copy of the packaged
standalone in automation mode, waits for world generation, saves its populated
chunks, copies only the validated `worlds/default.db` into the output, and then
smoke-tests that final database-backed package. The player-facing launch does
not use the automation API. Automation shutdown deliberately does not write a
player profile or `settings.json`; the pre-baked database therefore contains
world data, not the harness camera, inventory, or temporary player state. During
a normal player launch, profile saves retain the most recent gameplay-rig camera
pose rather than a detached cinematic or spectator pose.

```powershell
# ── Step 1: Scaffold the project ──────────────────────────
python tools/create_project.py MyGame --game-definition samples/game_definitions/my_game.json
# Output: Documents/PhyxelProjects/MyGame/

# ── Step 2: Copy engine assets to the project ─────────────
# Runtime assets are copied after a build and selected again by the packager.
# These manual copies are only for diagnosing an individual asset:
$proj = "$env:USERPROFILE\Documents\PhyxelProjects\MyGame"
Copy-Item "shaders\*.spv" "$proj\shaders\" -Force
Copy-Item "resources\textures\cube_atlas.png" "$proj\resources\textures\" -Force
Copy-Item "resources\textures\cube_atlas.json" "$proj\resources\textures\" -Force
# Copy animation files referenced by your NPCs:
Copy-Item "character.anim" "$proj\" -Force

# ── Step 3: Pre-bake the world ────────────────────────────
# The engine must be running with your game definition loaded.
# Save all chunks, then copy the database to the project:
curl.exe -s -X POST http://localhost:8090/api/world/save -H "Content-Type: application/json" -d '{"all": true}'
Copy-Item "worlds\default.db" "$proj\worlds\default.db" -Force

# ── Step 4: Build the game ────────────────────────────────
# CMake is not in system PATH on MSVC. Add it first:
$env:PATH += ";C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
Push-Location $proj
cmake -B build -S .
cmake --build build --config Debug
# Output: build/Debug/MyGame.exe (with all assets copied by CMake post-build)
Pop-Location

**Packaging an editor project (no C++ build of its own):** `package_game {name}` from a game session, or
`python tools/produce_game.py <Name> --from-project <project>` from the engine repo, copies the project into a staging
build project (`build/games/<Name>`; the project is only read), builds its game exe, packages it (default
`<project>/dist/<Name>`) and launch-checks the package.

# ── Step 5: Package ──────────────────────────────────────
python tools/package_game.py MyGame --project-dir $proj
```

> **Important notes:**
> - `load_game_definition` is an **editor-only preview** — it does not create a project
> - `save_world` saves to the engine's current database path, not a custom one — you must copy the file
> - PowerShell aliases `curl` to `Invoke-WebRequest` — use `curl.exe` for raw HTTP
> - Generated CMake builds populate development assets; packaging selects and validates shipping assets
> - A successful `produce_game.py` run proves the packaged executable itself, not just compilation

**Output structure** (`Documents/PhyxelProjects/MyGame/`):
```
MyGame/
├── MyGame.exe              # Standalone game executable
├── MyGame.cpp/.h           # Generated C++ source (GameShell)
├── main.cpp                # Entry point
├── CMakeLists.txt          # Build config (links phyxel_core)
├── game.json               # NPCs, story, camera (no world gen)
├── engine.json             # Engine config (resolution, title)
├── character.anim          # Animation files (if NPCs use them)
├── shaders/                # Compiled SPIR-V shaders
├── resources/
│   └── textures/           # Texture atlas (cube_atlas.png/.json)
├── worlds/
│   └── default.db          # Pre-baked terrain (avoids regeneration work)
└── build/
    └── Debug/
        └── MyGame.exe      # Built executable + all runtime assets
```

**Package options:**
- `--project-dir` — use a scaffolded game project (own exe, no Python/MCP)
- `--prebake-world` — generate and save the packaged standalone world in an
  isolated run before the final smoke test
- `--world-db` — supply an existing pre-baked database
- `--all-resources` — include everything (not just what the game references)
- `--config Release` — use Release build for final distribution
- `--output /path` — custom output directory

## Cold-load check (after any large level change)

A definition that parses is not a level that loaded. After regenerating or migrating content: make sure every
project-relative structure path exists from the project root, back up the world, cold-start the engine, and read
the deferred-placement result in the log ("Deferred world content applied ...: N structures, 0 failed, M doors")
against the counts you expect. Anything short of exact N with 0 failed is a broken level, even when the API
answered success.

## Scene lights (`"lights"`)

Authored point and spot lights that load with the level and are **replaced, never doubled, on reload**
(an absent or empty `lights` clears them). Ids are unique and show as `name` in `list_lights`.

Any number of lights can be registered; each frame the engine uploads the ones nearest the viewer (32 by default). The per-fragment cost grows with that uploaded count, so a light-dense interior can lower it with `"render": {"maxPointLights": 8}` (integer 0-32): every light stays registered and the uploaded set still follows the viewer room to room. `get_render_stats` `lights.uploaded_point` / `dropped_point` show the effect.

```json
"lights": [
  {"id": "bridge_lamp", "type": "point", "position": {"x": 6, "y": 2.5, "z": 13},
   "color": [1.0, 0.85, 0.6], "intensity": 4, "radius": 8},
  {"id": "hangar_spot", "type": "spot", "position": {"x": 6, "y": 5, "z": 11},
   "direction": {"x": 0, "y": -1, "z": -0.3}, "innerConeDeg": 18, "outerConeDeg": 28,
   "color": {"r": 0.3, "g": 0.5, "b": 1.0}, "intensity": 8, "radius": 12}
]
```

Defaults: white, intensity 1, radius 10 (point) / 20 (spot), spot pointing straight down with 25°/37°
half-angles, `enabled: true`. Validation refuses a missing/duplicate id, a missing position, a bad
cone (0 < inner ≤ outer < 90) and `"castShadows": false` (there is no per-light shadow opt-out yet).
Top-level definitions only: per-scene lights in a multi-scene game are not loaded yet.

**How many lights.** There is no cap on how many lights a level holds - author every lamp of every room. Each
frame the renderer draws the 32 point lights (and 32 spots) most relevant to the camera, keeping lights it already
drew unless a clearly better one comes into range, so rooms light up as you walk into them and nothing flickers at
the boundary. `list_lights` marks each light `uploaded` (drawn this frame) and reports `upload_budget_point`. A room
with more than 32 lights within view loses the least relevant ones.

## Project audio files (voice lines, music, effects)

Put a project's audio under **`<project>/resources/sounds/`** (subfolders allowed, e.g. `voices/greta_01.wav`).
Formats: `.wav` (PCM), `.mp3`, `.ogg`, `.flac`. There is no import step and nothing to reload: a file added while the
editor runs is listed by the next `list_sounds`, and plays at once.

- **Naming:** every consumer takes the path relative to `resources/sounds/` - `play_sound {"file":"voices/greta_01.wav"}`,
  a dialogue node's `"audio"`, an ambient emitter's sound, a `sounds.json` event. A project-relative path
  (`resources/sounds/voices/greta_01.wav`) or an absolute path also works.
- **Lookup order:** the project's `resources/sounds/` first, then the engine's. A project file shadows an engine file
  of the same name.
- **Checking:** `list_sounds` returns `sounds` (project first, then engine), `project_sounds` (the project's files
  only) and `project_sounds_dir`. If a file you placed is missing from `project_sounds`, it is not under that folder or
  has another extension. A dialogue line that cannot play emits `dialogue_audio_failed`; a trigger's `play_sound` emits
  `trigger_action_failed`.
- **Packaging:** packaged games ship the project's `resources/` folder, sounds included.

## Ambient sound emitters (`"ambient_emitters"`)

Authored positional sound sources fixed in the world - a humming console, dripping pipes, a distant alarm. (The
biome soundscape around the listener is separate: `resources/sounds/ambience.json`.) Loaded with the level,
**replaced, never doubled, on reload**, the same in the editor and a packaged game.

```json
"ambient_emitters": [
  {"id": "drips", "sounds": ["sfx/cave_drip.wav", "click.wav"], "position": {"x": 10, "y": 21, "z": 10},
   "spread": {"x": 2, "y": 0, "z": 2}, "interval": 1.5, "interval_variation": 0.5,
   "volume": 0.8, "volume_variation": 0.2, "pitch_variation": 0.1,
   "min_distance": 2, "max_distance": 25, "seed": 42},
  {"id": "engine_hum", "continuous": true, "sounds": ["ambience/cave_bed.wav"],
   "position": {"x": 50, "y": 21, "z": 50}, "min_distance": 3, "max_distance": 15},
  {"id": "alarm", "active": false, "sounds": ["whoosh.wav"], "position": {"x": 30, "y": 22, "z": 30}, "interval": 2}
]
```

- **Interval** emitters (default) play one sound every `interval` +/- `interval_variation` seconds, picked from
  `sounds`, at `position` + a random offset inside `spread` (half-extent per axis), with `volume` +/-
  `volume_variation` and pitch 1 +/- `pitch_variation`. A shot due while the listener is beyond `max_distance` is
  counted (`skipped_out_of_range`) but not played; the schedule keeps running either way.
- **Continuous** emitters loop their sound at `position` while the listener is inside `max_distance` (1 s fade in),
  and fade out when it leaves (5 % past the edge, so hovering there does not restart it).
- **Attenuation:** full volume inside `min_distance`, fading linearly to silence at `max_distance` (default 1 / 30).
- `channel`: `ambience` (default) or `sfx`. Sounds resolve like `play_sound` (the project's `resources/sounds` first).
- **Deterministic:** every random draw comes from the emitter's own generator, seeded from `seed` (default 1) and
  its `id`. The sequence is a pure function of the definition.
- Control: trigger action `{"type": "set_ambient_emitter", "id": "alarm", "active": true}` (an unknown id fails as
  `trigger_action_failed`); API `/api/rpg/ambient_emitters` (list), `/ambient_emitters/set_active {id, active}`,
  `/ambient_emitters/reset`; MCP tool `ambient_emitters`.
- **Verify a cold load:** `ambient_emitters` lists each emitter's live state (`shots`, `played`,
  `skipped_out_of_range`, `next_in`, `loop_playing`, `listener_distance`, `last`) and `first_shots` - the first 16
  shots since load or reset (sound, position, volume, pitch, time). After `reset`, `first_shots` repeats exactly.
- `positional` (default true): `false` = an area sound, full volume anywhere inside `max_distance` (no falloff from
  `min_distance`). `random_selection` (default true): `false` = the sounds play in list order, wrapping. `priority`
  (integer) is accepted and listed but has **no effect yet**.
- A continuous emitter needs no `interval` / `interval_variation` (ignored if given, 0 included).
- **Every key is checked**: the full set is `id position spread sounds sound continuous active interval
  interval_variation volume volume_variation pitch_variation min_distance max_distance channel seed positional
  random_selection priority`. Times are **seconds**, distances **metres**; an unknown key (`interval_ms`) or a wrong
  type (`"interval": "2"`) is refused with the known list.
- Validation refuses (and loads nothing, naming the entry): a missing id / position / sounds, a duplicate id, a sound
  file that does not exist, `interval <= 0` (interval emitters), `interval_variation >= interval`,
  `min_distance >= max_distance`, an unknown key, a wrong type.

## Project materials (`resources/materials.json`)

A project's `resources/materials.json` (same format as the engine's) is merged over the engine's at load: new names are
added, a same-name entry (e.g. `Glass`) replaces the engine's for this project only. Its textures are looked up in the
project's `resources/textures/source` first, so a project never edits the engine's catalog. Each face names its albedo
PNG; an optional `<albedo>_nr.png` beside it supplies that face's normal (RGB) + roughness (A) map, and `physics`
carries mass/friction/`metallic`/`roughness`/`colorTint`. **What a voxel is drawn in = the face's texture x the cell's
own `tint=` (templates) - `colorTint` is NOT a draw colour** (it only colours the light a glowing material gives off),
so darkening a template means re-tinting its cells or a darker texture, in the world and in a hand alike. Ids are deterministic: engine order, then the project's new
names in file order. `GET /api/materials` (MCP `list_materials`) reports each material's `alpha`, `alpha_source`,
`transparent` and what the live world drew from it (`world`). `package_game` ships the same merged catalog and the
project's textures, and refuses a project material whose texture file exists in neither place.

- `alpha` < 0.99 makes a material transparent (blended, see-through).
- `"alphaSource": "material"` makes a transparent face's coverage exactly `alpha`. By default (`"texture"`) the
  texture's own alpha can only ADD coverage - engine Glass's smudge marks. Such a material is also lit as CLEAR
  glass: only its `alpha` fraction shows the lit colour (a lamp-lit 0.02 pane is a faint 2% haze; use ~0.004 for clean
  glass, down to one alpha step), and it reflects lights as a sharp highlight whatever its alpha.
  `docs/GlassTransparency.md` section 10.
- `"emissiveBrightness"` (default 1) scales how bright an `"emissive": true` surface DRAWS. At 1 a glow clips to near
  white after exposure whatever its colour; lower values (0.03-0.2) keep the colour. It is stored per texture, so a material
  using `textureOf` shares its source's value (a warning names the clash): give it its own `textures` instead.
- See-through materials (`alpha` < 0.99) work on held items, doors and other moving objects too, not just world voxels. An
  energy blade: an opaque bright core (e.g. `glow`) wrapped in a shell of an emissive, see-through material
  (`"emissive": true, "alpha": 0.3, "alphaSource": "material", "emissiveBrightness": 0.05`, tinted with the blade colour).
  The core's faces are kept wherever a see-through voxel covers them, so the core shows through.
- `"emissiveLight": {"enabled", "radiusScale", "maxRadius", "castShadows"}` controls the LIGHT a glowing material
  (`emissive` or `emissiveStrength`) generates, never its glow. Each lit 1 m cube of it becomes one point light of
  reach up to 15 m (face-touching cubes of the same colour merge into one area light), and every light within reach
  of a pixel traces its own shadow. `enabled: false` = glows, no light, no light budget slot; `radiusScale` (default 1)
  and `maxRadius` (metres, 0 = none) shorten the reach; `castShadows: false` skips that light's shadow trace (cheaper,
  and the light passes through walls). Bad values warn and keep the default. `GET /api/debug/light_stats` reports
  `no_shadow_point` / `no_shadow_point_uploaded`.

## Props and timed paths (`"props"`, `move_along_path`)

A **prop** is a 1/8 m template drawn as one movable object (it is not baked into the world), so a trigger can move it:
a cart, a lift, a barge.

```json
"props": [ { "id": "cart", "template": "vehicles/courier_cart", "position": {"x": 12, "y": 20.125, "z": 6},
             "yaw": 0, "collide": true } ]
```

`template` is a project or engine `templates_g8` template (stem or `folder/stem`); `position` is its min corner in
metres; `yaw` is facing degrees (0 = the template's +Z forward); `collide` (default true) blocks characters like a
door leaf. A reload replaces every prop. A bad entry is a load warning naming the field.

**Finer decoration (curved walls, arches, mouldings).** A prop or door-leaf template may use a finer grid than the
world's 1/8 m: `# grid: 16`, `32`, `64` ... up to 256 cells per metre (a grid-32 arch draws as a smooth curve where
the same arch at 1/8 m steps). The world itself stays 1/8 m: a world template (`structures`, `place_template`) with
a finer grid is refused, naming the grid. For walkable rooms, keep the simple solid shape (walls, floor) as 1/8 m
world voxels and lay the fine decoration over it as props with `"collide": false`, so movement and the camera
collide with the plain shape and the fine surface is only drawn.

**Seats.** A prop can name the places a character rides: `"seats": [{"id": "driver", "offset": {"x": 0.5, "y": 1.0,
"z": 1.25}, "yaw": 0, "clip": "sitting_idle"}]`. `offset` is in the prop's frame (+Z = its forward), turned with it;
`yaw` is the rider's facing relative to the prop; `clip` is what a rider in that seat holds. Seats are listed by
`GET /api/paths` with their prop.

A seated NPC STAYS seated: it is held on its seat every frame, follows the prop through every later
`move_along_path` (listed as a rider or not), until it leaves. Board with a path rider's `"seat"` or with the
action `{"type": "take_seat", "name": "Guest", "prop": "cart", "seat": "rear", "clip"?: ...}`; get off with
`{"type": "leave_seat", "name": "Guest", "position"?: {x, y, z}, "yaw"?: deg, "clip"?: "idle"}`. A seat another NPC
holds, an unknown seat or prop is refused with the reason. If the prop disappears the NPC is released with a
`seat_lost {npc, prop, seat}` event. `GET /api/paths` lists `seated`.

**`move_along_path`** (trigger / dialogue / cue action, both hosts, `core/PathMotion.h`) moves a target along timed
points:

```json
{ "type": "move_along_path", "id": "opening_ride", "target": "prop:cart", "duration": 8, "face_motion": true,
  "points": [ {"position": {"x": 12, "y": 20.125, "z": 6}}, {"position": {"x": 16, "y": 20.125, "z": 14}},
              {"position": {"x": 28, "y": 20.125, "z": 26}} ],
  "riders": [ {"target": "npc:Iona", "offset": {"x": 0.75, "y": 0.25, "z": 1.25}},
              {"target": "camera", "offset": {"x": 0.75, "y": 2.4, "z": -3.5}, "pitch": -18} ],
  "cues": [ {"t": 2, "actions": [ {"type": "start_dialogue", "npc": "Iona"} ]} ],
  "on_complete": [ {"type": "release_camera"}, {"type": "set_story_variable", "name": "arrived", "value": true} ] }
```

- `target`: `"camera"`, `"player"`, `"prop:<id>"`, `"npc:<name>"`.
- `points`: each `{position, t?, yaw?, pitch?}`. Give every point a `t` (seconds, first 0, increasing) or none and a
  `duration` (spread by distance). `smooth` (default true) curves through the points; `false` = straight segments.
  `face_motion: true` turns the target to its direction of travel. Yaw is the target's own convention (camera: 0
  looks +X, 90 looks +Z; everything else: facing, 0 faces +Z); turns take the short way.
- `riders`: other targets carried along; `offset` is in the target's frame (+Z = its forward), turned with it; `yaw`
  is relative to the heading; `pitch` for a camera rider. Vehicle options:
  - `seat`: a seat of the prop the path moves; the rider takes its offset, yaw and clip (`offset` / `yaw` add to it).
  - `lead`: metres AHEAD ALONG THE PATH (negative = behind) for a draft animal or a follower: a horse pulling a cart
    walks the road and turns the corner before the cart does, where a fixed `offset` would swing it off the road.
    `offset` then shifts it sideways / up in the road's frame (a pair of horses = two lead riders at `x` +-0.6). Past
    the ends the road is extended straight. A lead NPC plays `idle` when the path ends or is stopped.
  - `clip` / `end_clip` (NPC riders): a clip played when the path starts, and when it ends or is stopped.
  ```json
  "riders": [ {"target": "npc:Horse", "lead": 3.2, "clip": "walk"},
              {"target": "npc:Driver", "seat": "driver"},
              {"target": "npc:Guest", "seat": "rear", "end_clip": "idle"} ]
  ```
- `cues`: actions run when the path reaches `t`. `on_complete`: actions run on arrival.
- Events: `path_started`, `path_cue`, `path_complete {id}` (use it as a trigger `when`), `path_failed {id, error}` (a
  target disappeared; the path stops).
- A missing target refuses the action before anything moves (`trigger_action_failed`).
- `stop_path {id}` stops a path where it is (no `on_complete`; lead riders and `end_clip`s still play their end clip).
- A camera stays where the path leaves it until `release_camera`; an NPC moved by a path has its behavior suspended
  (`set_npc_behavior` to resume it); riders are placed every frame (they do not walk).
- Status: `GET /api/paths` / MCP `list_paths` (running paths + props).

## Imported meshes (`meshy_import`, `meshy_generate`)

A GLB/OBJ model (or a Meshy.ai text/image generation) becomes a project template at the 1/8 m world
grid: `meshy_import {path, name, size}` writes `resources/templates_g8/imported/<name>.voxel`, which
`game.json` places like any template: `{"type": "template", "name": "<name>", "position": {...}}`.
`size` is metres along `size_axis` (default the height) and is required. Set `up: "z"` for z-up
exports. Colours become the nearest engine materials; override with `map: "0=Wood,1=Metal"` or
restrict with `only_materials`. Details shrink to the grid: anything thinner than 12.5 cm may vanish.
`meshy_generate` spends Meshy credits; check `meshy_balance` first. Full reference:
[`MeshyImport.md`](MeshyImport.md).

## Decals (`"decals"`)

Render-only textured quads for scorch marks, dirt, damage and signage: one image across the whole quad (continuous UVs,
not restarted per metre), no voxels and no collision. They are lit and shadowed like any surface.

```json
"decals": [
  {"id": "scorch_1", "material": "Scorch", "position": {"x": 7, "y": 21.375, "z": 4},
   "normal": {"x": 0, "y": 1, "z": 0}, "size": {"w": 3, "h": 2}, "spin": 0,
   "uv": {"offset": [0, 0], "scale": [1, 1]}, "tint": "#ffffff", "depthBias": 0.004}
]
```

- `material`: any material, project materials included; its +Z face texture is the image. `position` is the centre ON
  the surface; `depthBias` (metres, default 0.004) lifts it off along `normal` so it does not z-fight.
- `uv.scale` > 1 repeats the image; `offset` picks the part shown. `spin` turns it about the normal (a wall decal's
  image is upright at 0; a floor decal's top points to -Z).
- **Hard or soft edges:** with an opaque material, texels whose alpha is under the shared cutout threshold are not
  drawn (give the PNG an alpha channel). Give the material `"alpha": 0.01` in materials.json for a **soft** decal: it
  blends over the surface with the texture's alpha as coverage and is lit like the surface. One-sided: seen from
  the normal side.
- **Multiply (wear, grime, scorch, stains):** `"blend": "multiply"` (default `"normal"`) and optional `"opacity"`
  0..1 (default 1, quantised to 1/16). The decal MULTIPLIES what is already drawn under it: surface x mix(1,
  texture x tint, texture alpha x opacity). A dark texture darkens, a coloured one tints, white or transparent
  texels leave the surface alone, and the surface keeps its own texture, lighting and shadows. It casts no shadow.
  `"opacity"` without multiply is refused (a normal decal's strength is its material alpha). Overlay is not
  offered.
- A load or reload of the definition REPLACES every decal (decals added at runtime included). Bad entries fail
  validation naming the field and index; an unknown material is refused with the reason.
- Runtime: `GET /api/decals`, `POST /api/decals/add {decal}`, `POST /api/decals/remove {"id"}` (MCP `decals`), in the
  editor and standalone `--test` builds alike.

## Damage types (`"damageTypes"`)

A game can declare its own damage types beside the built-in tabletop list, so `"Energy"` stays Energy in strikes,
resistances and readback: `"damageTypes": ["Energy", {"id": "Ion", "label": "Ion", "aliases": ["EMP"]}]`.
Weapon parts and strikes report `typeSource` (`builtin` / `project` / `unregistered`); aliases resolve to their id,
also in a target's `combat.resistances`. Details: `docs/WeaponProperties.md`.

## Items, containers and fixtures (`"items"`, `"containers"`, `"fixtures"`)

All three work the same in the editor and in a packaged game, and a reload replaces them (never doubles them).

**Items** - the game's own item definitions, registered before the player's inventory and the containers fill:

```json
"items": [ {"id": "repair_parts", "name": "Repair Parts", "stackable": true, "maxStack": 10} ]
```

An item no definition covers stacks to 1. A container never holds a stack above the item's stack size: an authored
`count` above it becomes several stacks, and the log names the item ("define it in game.json items" when it has no
definition). A project item may override an engine item of the same id; the engine's comes back when the project
stops defining it.

**Ranged weapons** - an item with a `"ranged"` block is fired by NPCs whose behavior is `combat` or `ranged` (and by
the player's ranged attack). Damage stays on the item's `damage`; the block is travel plus presentation, and every
key is optional (the engine's `energy_pistol` in `resources/items.json` is a complete example):

```json
"ranged": {
  "muzzleAnchor": [0.07, 0.44, 0.04],          // template-local point the bolt leaves from
  "range": 24, "projectileSpeed": 34, "cooldown": 0.72, "impactRadius": 0.6, "damageType": "Fire",
  "projectileVisible": true,                    // false: no bolt, trail or light (travel and damage unchanged)
  "color": [1.0, 0.12, 0.06], "coreSize": 0.095, "intensity": 2.7,
  "trailRate": 80, "trailLifetime": 0.1, "trailSize": 0.045,
  "light": true, "lightRadius": 3.8, "lightIntensity": 2.3,
  "impact": {"effect": "spark", "count": 6, "size": 0.03, "lifetime": 0.25, "speed": 1.5,
             "color": [0.3, 0.6, 1.0], "intensity": 2.0, "gravity": -5},
  "muzzleFlash": {"count": 3, "size": 0.02, "lifetime": 0.09, "color": [1, 1, 1]}
}
```

`impact` is the burst where a shot lands. `effect` names a preset (`spark` - the default - `flash`, `smoke`,
`fireball`, `explosion`, `magic_missile`, `eldritch_blast`, `heal`, `shield`) and the other keys override it: `size`
in metres per cube, `lifetime` in seconds, `speed` in m/s. The default `spark` impact is 40 cubes of 0.18 m thrown at
~6 m/s - large next to a camera, so a close third-person fight usually wants a smaller `count` and `size`.
`"impact": false` (or `{"enabled": false}`) spawns nothing; the older `"arrivalEffect": ""` still means the same.
`muzzleFlash` takes the same keys except `effect`; by default it is 10 cubes in the bolt's color at 0.65 x
`coreSize`. An unknown key or a wrong type is reported in the load log (with the valid keys) and the default kept.

**Containers** - a lootable chest, crate or locker at a position (an interaction point; the visible box is ordinary
world geometry or a placed template):

```json
"containers": [ {"id": "crew_locker", "name": "Locker", "position": {"x": 4, "y": 20.6, "z": 3.5},
                 "capacity": 18, "locked": true, "key_item": "locker_key", "consume_key": false,
                 "contents": [ {"item": "repair_parts", "count": 7} ],
                 "open_event": "container_opened", "empty_event": "container_emptied"} ]
```

`loot_table`, `interaction_radius` (2), `view_angle_half` (90), `open_sound` / `close_sound` are optional. The open and
empty events (`{container, ...}`) reach triggers once each. State (contents, lock, open) is saved with the player
profile. API: `GET /api/rpg/loot_containers`, `POST .../open | take_all | close {id}` (MCP `loot_containers`).

**Fixtures** - something the player uses that is not a character: a terminal, lever, sign, shrine or console. It is an
interaction point at a position whose use runs actions from the trigger vocabulary (below). No NPC, visible or hidden:

```json
"fixtures": [ {"id": "bridge_terminal", "name": "Terminal", "prompt": "Use terminal",
               "position": {"x": 6, "y": 21, "z": 3}, "radius": 1.8,
               "dialogue": "terminal_log.json", "speaker": "Terminal",
               "enabled_if": {"variable": "power_on", "equals": true}, "once": false,
               "actions": [ {"type": "set_story_variable", "name": "log_read", "value": true} ]} ]
```

- `dialogue` (a `resources/dialogues` file or an inline tree) is shorthand for a first `start_dialogue {file|tree,
  speaker}`; `actions` run after it, in order. A fixture with neither is refused.
- It is offered (prompt shown, usable) only while `enabled` (default true), its `enabled_if` holds (the dialogue-choice
  condition shape; an unset variable fails closed) and, if `once`, it has not been used.
- A use emits `fixture_used {fixture, uses}`; a trigger with `"when": {"event": "fixture_used", "fixture": "<id>"}`
  reacts to one fixture. The `set_fixture_enabled {id, enabled}` action turns one on or off.
- `enabled` and `uses` are saved with the player profile.
- API: `GET /api/rpg/fixtures`, `POST /api/rpg/fixtures/use {id}`, `POST /api/rpg/fixtures/set_enabled {id, enabled}`.
  A refused use returns `success: false` with the reason (disabled / condition / single-use / unknown id).
- A bad entry (no id, no position, no dialogue or actions, an action without a `type`, a duplicate id) is skipped with
  a warning naming it.

## Pickups lying in the world (`"pickups"`, `spawn_item`)

A pickup is an item lying in the world as a prop ([E] picks it up into the inventory). The item needs a `held`
template (any engine weapon/tool, or a project item with one):

```json
"pickups": [
  {"id": "deed", "item": "bag_end_deed", "position": {"x": 405.35, "y": 99.69, "z": 143.55}, "yaw": 90},
  {"item": "iron_axe", "position": [22, 17, 20], "snap": false}
]
```

- `snap` (default true) rests it on the first solid surface below `position`; false keeps the exact height.
- Each entry is placed **once per world**: the world remembers it (saved by `save_world`), so on the next load it is
  neither placed again over the saved prop nor brought back after the player took it. Editing an entry (any field)
  places it again; deleting it removes its prop. Without `id`, the id is `item@x,y,z` (so moving it counts as an edit).
- `validate_game_definition` names a bad entry (no item, no position, an unknown field, a duplicate id). An item the
  registry does not know is reported at load ("Pickup '...' not placed").
- From a trigger: `{"type": "spawn_item", "item": "...", "position": {x,y,z}, "yaw"?: 0, "snap"?: true, "id"?: "..."}`
  places one each time it runs. Event `item_spawned {item, prop_id, id}`; picking one up fires `item_picked_up`.
- `list_placed_objects` shows each prop (category `item`) with its `pickup_id`.
- **Packaged games** place pickups and run `spawn_item` the same way, but do not yet keep the world's props across a
  restart (a packaged game's placed objects come from game.json on each boot): a taken pickup is back in a new session.

## Doors (`"doors"`)

A door is a kinematic object the engine animates; locks, keys (`"locked"`, `"keyItemId"`), `"npcAutoOpen"` and
`"open"` work for both kinds.

**Door events** (both hosts, every way a door moves: the player pressing Interact, the API, a trigger action):
`door_opening` / `door_closing` when it starts moving, `door_opened` / `door_closed` when it arrives, each with
`{door, placed_object_id}` (`door` = the game.json `id`). A door that is already open (or closed) emits nothing; a
locked door that refuses to open emits nothing. Trigger on them with `"when": {"event": "door_opened"}`.

- **Swing** (default): `{"template": "door_wood", "position": {x,y,z}, "rotation": 0, "openAngle": 90}` - one
  leaf rotating about its hinge.
- **Slide / multi-leaf** (`"motion": "slide"`): `"position"` is the door's origin; each leaf is a **1/8 m
  template** (`resources/templates_g8/` of the project first, then the engine's; name or path) with an
  `"offset"` (where it sits closed) and an `"open"` travel, both metres in the door's frame (turned by
  `"rotation"`). `"speed"` is m/s along the longest travel, so every leaf arrives together. A paired door is two
  leaves with opposite travel; a lift-gate is one leaf travelling up:

```json
{"id": "bay_door", "motion": "slide", "position": {"x": 6, "y": 1, "z": 8}, "rotation": 0, "speed": 1.0,
 "leaves": [
   {"template": "slide_leaf", "offset": {"x": -1, "y": 0, "z": 0}, "open": {"x": -1, "y": 0, "z": 0}},
   {"template": "slide_leaf", "offset": {"x": 0,  "y": 0, "z": 0}, "open": {"x": 1,  "y": 0, "z": 0}}]}
```

A leaf blocks characters only while the door is settled closed (a moving leaf never pins anyone); navigation
stays blocked until it is fully open. A leaf that does not resolve refuses the door with the reason in the load
warnings. At runtime: `register_door` with `"motion": "slide"`, `open_door` / `close_door` / `toggle_door`, and
`list_doors` (reports `progress` and each leaf's live offset).

## Example Game Definitions

### Simple Arena

```json
{
  "name": "Arena",
  "world": {"type": "Flat", "from": {"x":0,"y":0,"z":0}, "to": {"x":0,"y":0,"z":0}},
  "structures": [
    {"type": "fill", "from": {"x":4,"y":16,"z":4}, "to": {"x":28,"y":16,"z":28}, "material": "Stone"},
    {"type": "fill", "from": {"x":4,"y":17,"z":4}, "to": {"x":28,"y":20,"z":28}, "material": "Stone", "hollow": true}
  ],
  "player": {"type": "animated", "position": {"x":16,"y":18,"z":16}},
  "camera": {"position": {"x":16,"y":35,"z":-5}, "yaw": 0, "pitch": -35}
}
```

### RPG Village

```json
{
  "name": "Village",
  "world": {"type": "Flat", "seed": 42, "from": {"x":-1,"y":0,"z":-1}, "to": {"x":1,"y":0,"z":1}},
  "structures": [
    {"type": "fill", "from": {"x":10,"y":16,"z":10}, "to": {"x":22,"y":16,"z":22}, "material": "Stone"},
    {"type": "fill", "from": {"x":12,"y":17,"z":12}, "to": {"x":20,"y":21,"z":20}, "material": "Wood", "hollow": true},
    {"type": "template", "name": "tree.voxel", "position": {"x":25,"y":17,"z":15}}
  ],
  "player": {"type": "animated", "position": {"x":16,"y":24,"z":16}},
  "camera": {"position": {"x":50,"y":46,"z":50}, "yaw": -135, "pitch": -30},
  "npcs": [
    {
      "name": "Elder",
      "position": {"x":16,"y":18,"z":16},
      "behavior": "idle",
      "dialogue": {
        "id": "elder_talk", "startNodeId": "greet",
        "nodes": [
          {"id": "greet", "speaker": "Elder", "text": "Welcome, traveler. Our village needs your help."},
          {"id": "quest", "speaker": "Elder", "text": "A dragon has been spotted in the mountains. Will you investigate?"}
        ]
      },
      "storyCharacter": {
        "id": "elder", "faction": "village", "agencyLevel": 1,
        "traits": {"openness": 0.7, "conscientiousness": 0.9},
        "goals": [{"id": "protect_village", "description": "Keep the village safe", "priority": 0.95}]
      }
    }
  ],
  "story": {
    "arcs": [{
      "id": "dragon_quest", "name": "The Dragon Threat", "constraintMode": "Guided",
      "beats": [
        {"id": "arrive", "description": "Arrive at the village", "type": "Hard"},
        {"id": "talk_elder", "description": "Speak with the Elder", "type": "Hard", "requiredCharacters": "elder"},
        {"id": "find_dragon", "description": "Locate the dragon in the mountains", "type": "Hard"},
        {"id": "resolve", "description": "Deal with the dragon", "type": "Hard"}
      ]
    }]
  }
}
```

## Player Controls (Standalone Games)

Standalone games use the standard `GameSettings::defaultKeybindings()`:

| Key | Action |
|-----|--------|
| W/A/S/D | Move forward/left/backward/right |
| Space | Jump |
| Shift | Sprint |
| Ctrl | Crouch |
| E | Interact (talk to NPC; with nothing else in range, gather settled rubble) |
| Left Click | Attack |
| V | Toggle camera mode (1st/3rd/free) |
| Tab | Inventory |
| ESC | Pause menu / back |
| C | `ToggleCharacter`: the player's equipment screen when the game's `hud` draws one (a screen gated on `equipment.open`) and always in the editor; otherwise, in packaged games, the character sheet (`resources/ui/character_screen.json`) |

### Combat rounds (real-time with pause)

A `combat.mode: "real_time"` game can run a fixed round clock, the classic real-time-with-pause rule.
Both hosts (the editor and packaged games) run the same party queue (`core/PartyCommandController`):

```json
"combat": {"mode": "real_time", "max_player_queue": 4, "round_seconds": 3, "default_attack": true,
           "auto_pause": {"combat_start": true, "round_start": false, "queue_empty": true,
                          "member_down": true, "target_killed": false}}
```

- **`round_seconds`** (0 = off, the default): during an encounter each controllable party member **starts at
  most one action per round**, in queue order. An action still running when a round begins finishes first;
  the next one starts in that round. Rounds run only in combat and pause with the tactical pause.
- **`default_attack`**: a `manual` member with nothing queued makes one attack per round on its selected target
  (the player's click/`select_target`), else its last target, else the nearest foe. These actions show
  `"default": true` in the queue readback.
- **`max_player_queue`** counts the running action: 4 = the current action + three waiting.
  **`queue_full`**: `"refuse"` (default) or `"replace_newest"` (a new command takes the place of the newest waiting
  one; the running action is never replaced).
- **`auto_pause`**: each rule engages the tactical pause. Rules: `combat_start`, `round_start`, `queue_empty`
  (a manual member's player-queued actions ran out), `member_down`, `target_killed`, `enemy_sighted` (a new
  enemy joins the fight), `action_menu` (the abilities panel opens), `target_selected` (the player picks a new
  target). Any other name is the project's own rule, fired by the trigger action
  `{"type": "auto_pause_event", "rule": "hazard_sighted"}`; it pauses only when that rule is on and a fight is
  running. A near miss of a built-in name ("round_strat") is refused at load.
  - **Options screen:** a checkbox with `"setting": "autoPause.<rule>"` shows the live rule and changes it at
    once. The player's choice is kept in `settings.json` (under `custom`) and overrides the game.json default
    on the next load. `combat/state` → `rounds.auto_pause` lists every rule.
- **Controls** with `round_seconds` set:
  - In the editor, left-click queues an attack on the foe under the cursor (else the selected or nearest foe) for
    the selected member, and Space toggles the tactical pause. Without `round_seconds`, the editor keeps the
    on-the-spot swing.
  - Packaged games keep their existing keys: K selects a member, F attacks, Z ability, H item, X cancel,
    V promote, O AI policy, Space pause.
  - X clears the selected member's newest waiting action in both hosts during a real-time encounter (else the
    running one). It never dissolves the player there; outside a real-time encounter the editor keeps X as its debug
    "derez character" key.
  - While paused the world stands still; queuing, cancelling and reordering still work.
- **HUD bindings** (both hosts, `ui/PartyQueueHud`), for a project's own queue cells and buttons:
  - floats `combat.paused`, `combat.round`, `combat.roundTime`, `combat.roundSeconds`, `combat.roundProgress` (0..1),
    `party.selected.queueCount` (waiting actions), `party.selected.hasCurrent`;
  - texts `party.selected.id`, `party.selected.name`, `party.selected.current` (running action label),
    `party.selected.policy`, `party.selected.currentIcon`, `party.selected.currentIconKey`;
  - lists `party.members` (`id, name, current, currentIcon, policy`; `selected, alive, queued`) and
    `party.selected.queue` (waiting actions, oldest first: `sequence, type, action, target, targetName, label, icon,
    iconKey`; `slot`, `default`);
  - icons come from `combat.queue_icons`: `{"attack": "ui/icons/attack.png", "item": "ui/icons/item.png",
    "item:medpac": "ui/icons/medpac.png", "ability:flurry": "..."}` - a `"<type>:<action>"` key beats the `"<type>"`
    fallback; `iconKey` is always `"<type>"` or `"<type>:<action>"` so a project can map it itself. Draw them with
    `"iconBind": "item.icon"` in the repeater row;
  - button `actionBind`s `party.select` (record `id`), `party.next`, `party.previous`, `party.clearNewest`,
    `party.cancel` / `party.promote` (record `sequence`), `combat.pause`, `combat.resume`, `combat.togglePause`.
- **API:**
  - `GET /api/rpg/combat/state` adds `party_commands` (per-member queues, `rounds {enabled, round, time_in_round,
    ...}`, the event stream), `real_time_player` and, in the editor, `tactical_paused`.
  - `POST /api/rpg/combat/party_commands {action: state|select|cycle|queue|cancel|clear_newest|reorder|policy|
    select_target, ...}` drives the queues. `clear_newest {actor_id?}` removes the newest waiting action (packaged X
    does the same; with nothing waiting, X still cancels the running action).
  - `POST /api/rpg/combat/pause {paused?}` sets or toggles the tactical pause.
  - `POST /api/rpg/combat/player_attack {target_id?}` queues an attack for the selected member.
- **Events:** `combat_round_started {round}` and `combat_auto_paused {reason, round}` reach triggers. The editor
  also sends `combat_resumed`. The queue's own stream has `round_started`, `auto_pause`, `queued`, `started`
  (with its round), `hit`/`miss`, `completed` and `cancelled`.
- **Not yet:** companion item actions in the editor (the player's item use runs), and items or abilities
  beyond a basic attack in the editor's executor (an ability resolves as an attack, as in packaged games).

### How a fight starts (2026-09-17, Ravenmere G-137)

A turn-based encounter begins from an authored `start_combat` trigger **or** from play:

- **Hostiles.** An NPC is hostile when it appears on the enemy side of any `start_combat`
  action in the game (harvested at load), or when its definition says `"hostile": true`.
  A `combat_ai` profile does *not* make an NPC hostile - companions carry profiles too.
- **You engage.** A left click on a hostile starts the fight (the hostiles within 12 m of it
  join); farther than that the character walks up first. The action bar shows out of
  combat with your spells: arm one, click a hostile, and it is cast as the opening action
  of the fight it started.
- **They engage.** A hostile that sees you within 8 m (eye line clear through the voxels)
  starts the fight itself. One that fled a fight keeps its distance for 30 s, then may.
- A `start_combat` region never restarts a running fight, and drops dead participants.
- Both hosts build the encounter the same way (`Core::HostActions::buildEncounter`), so an editor playtest runs the
  same fight as the shipped game. A `start_combat` with no living enemy fails with a reason (in the editor: a
  `trigger_action_failed` event naming any missing participant; a started fight emits `combat_started`).

### Torches after dark (2026-09-26, Ravenmere T-73)

Nights are dark, so townsfolk light a torch when they are out in the dark. The torch is the
`torch` item from `resources/items.json`: a fine-voxel model in the right hand, with its
`flame` effect (particles plus a point light) riding the hand. Set it per NPC with `"torch"`:

| Value | The NPC holds a lit torch when |
|---|---|
| `"night"` | it is night and the NPC is outdoors. The default for non-hostile NPCs. |
| `"dark"` | it is night, or the NPC is in an enclosed place (a cellar, a mine) at any hour. |
| `"always"` | always. |
| `"never"` | never. The default for hostile NPCs and monsters. |

A game-wide default goes in `"npcDefaults": {"torch": "..."}` at the top level (use
`"never"` to turn torches off for a whole game). An unknown value is refused with a warning.

- **Night** is the sun's elevation, the same arc the sky draws: it begins when the sun
  sinks 2 degrees below the horizon and ends when it rises 2 degrees above it.
- **Indoors** is a scan of the world's voxels around the NPC: a roof overhead within 12
  cubes, and walls on at least three of four sides within 12 cubes at chest height. An
  awning is outdoors, a room with its door open is indoors. Stepping inside puts the torch out
  after half a second; stepping outside lights it after two seconds.
- A combat weapon takes the hand first. The torch never replaces another carried item.
- Test API: `POST /api/rpg/torches` lists each NPC's policy, shelter state, carried and
  drawn item, and its flame light's id and position, plus `dropped_point_lights`.

Rules live in `Core::EncounterInitiator`; the shell wires them (`startEncounterAgainst`).

`GameSettings::defaultKeybindings()` also registers an `Attack → F` binding, but no code path
currently reads that action — attack is hardcoded to Left Mouse Button in both `FpsScheme` and
`TankScheme` (`engine/include/input/ControlScheme.h`). Likewise `Tab`/`ToggleInventory` and
`C`/`PlaceCube` are registered as rebindable actions but no `isActionPressed()` call consumes them
in the standalone `GameShell` path yet — treat those two as configured-but-not-yet-wired rather
than confirmed functional. (`C`/`ToggleCharacter` IS wired: the shell polls it and opens the
data-driven character sheet; PlaceCube shares the key but is dead in shipped games.)

These can be rebound in the Settings → Keybindings screen (once wired to gameplay).

> **Editor-only controls** (not available in standalone games):
> K = toggle character, T = spawn template, F1-F7 = debug overlays

### Breakable voxels and debris (DebrisInteractionPlan Phase 5-6)

Scaffolded games run the same GPU debris as the editor (`DebrisRuntime`), **on by default**:
broken voxels fall as physical pieces that characters push and are pushed by. Blasts and
damaging spells push existing debris. Pieces float or sink in water and make impact/settle
sounds, and settled rubble can be gathered into the inventory, credited by volume.

- `game.json` `"debris": {"enabled": false}` turns it off. `"spellsBreakVoxels": false` keeps
  spells from blasting voxels.
- `--disable-gpu-debris` forces it off for one run. When off, the game logs ONE error; voxels
  still break, but no debris spawns.

## Iterating on a Live Game

After loading, use these tools to refine:

| Task | Tool |
|------|------|
| Add terrain | `fill_region` with material |
| Remove terrain | `clear_region` |
| Add detail blocks | `place_voxel` or `place_voxels_batch` |
| Add trees/objects | `spawn_template` |
| Add NPCs | `create_game_npc` |
| Move camera | `set_camera` |
| Check state | `get_world_state`, `list_npcs`, `screenshot` |
| Undo changes | `create_snapshot` before editing, `restore_snapshot` to revert |
| Save progress | `save_world` |
| Export for reuse | `export_game_definition` |

## Video playback (`play_video`)

Full-screen pre-rendered movies (intros, cutscenes, transitions into gameplay), the same in the editor and packaged
games. Drawn on the UISystem (`resources/ui/video_overlay.json`, module `hud_video`, layer 100 - captions from
`show_subtitle` draw over it on layer 110).

**Make the file.** The engine plays MPEG-1 video + MP2 audio (`.mpg`, decoded by the vendored pl_mpeg). Convert any
video with the `convert_video` MCP tool or `python tools/convert_video.py intro.mp4 --project <dir> --name intro`; it
writes `<project>/resources/videos/intro.mpg` (width capped at 1280 by default, never upscaled; frame rate snapped to
an MPEG-1 rate) and packaging ships the folder.

**Play it** with a trigger or dialogue action:

```json
{"type": "play_video", "file": "intro.mpg", "skippable": true, "volume": 1.0, "id": "intro",
 "on_complete": [{"type": "set_story_variable", "name": "intro_seen", "value": true},
                 {"type": "show_subtitle", "text": "Three days later...", "duration": 3}]}
```

- While it plays the player has no control. Space, Enter, a click or ESC skip it (`"skippable": false` refuses).
- `on_complete` runs when it ends, watched to the end or skipped. Chain videos by putting a `play_video` there.
- Events: `video_started {id, file}`, `video_finished {id, file, skipped, time}`. A trigger on `video_finished`
  works too.
- `stop_video` ends it now (as skipped; `on_complete` still runs). A second `play_video` replaces the first without
  running the first's `on_complete`.
- A missing file or a file that is not MPEG-1 is refused with the reason (`fire_trigger` lists it in `failed`).
- Sound goes through the Music bus, so the music volume setting applies.
- API: `GET /api/video`, `POST /api/video/play {file,...}`, `POST /api/video/stop`, `POST /api/video/skip`.
- Development relaunches: launch the editor with `--skip-videos` (e.g. `launch_engine` args `["--project", "<dir>", "--skip-videos"]`), or `POST /api/video/autoskip {"enabled": true}`. Every **skippable** video then ends on its first frame as skipped: `video_finished {skipped:true}` fires and `on_complete` still runs, so story state matches a player who pressed skip. A plain `/api/video/skip` only skips a video that is already playing, so it misses a `game_started` movie that starts a few frames after the API answers. `GET /api/video` reports `auto_skip`.

Restyle the surface (for example a framed in-world screen instead of full-screen) by defining your own `hud_video`
module in the game's HUD; the providers are `video.active` and `video.texture` (an image `bind`).

## Imported characters (rigged, animated models)

A rigged, animated model in **glTF 2.0** (`.glb` / `.gltf`; `.fbx` is converted through FBX2glTF or assimp on PATH)
becomes a voxel character rig the project owns with the MCP tool `import_character` (no engine needed):

```json
{"path": "C:/art/knight.glb", "name": "knight", "target_height": 1.8,
 "clips": {"Armature|Idle": "idle", "Armature|Walk": "walk"}, "animations": ["C:/art/knight_run.glb"]}
```

It writes `<project>/resources/animated_characters/knight.anim`. An NPC or the player uses it with
`"animFile": "resources/animated_characters/knight.anim"` (a project file of that path is found before the engine's).

What is kept: the skeleton (every joint of the deform armature, names and parents); skinning (the mesh is voxelized at
`voxel_size`, default 0.05 m, and each voxel follows the joint that skins the closest point of the surface most --
voxel characters are rigidly skinned, a voxel belongs to one bone); every named clip (rename with `clips`; merge the
clips of more files with the same skeleton with `animations`); root motion (root travel is stripped from the clip and
recorded as the clip's speed, so the engine moves the character); material colours and base-colour textures; and each
material's `pbrMetallicRoughness` metallic/roughness factors, per voxel (the `.anim` Box line's optional
`roughness metallic` after its colour), so metal armour stays reflective. The result's `materials` lists every source
material with the roughness/metallic kept and its source. Limits: a `metallicRoughnessTexture` is not sampled (its
factor alone is used, reported), and a material reading exactly 1/1 with no texture is treated as unspecified (the
glTF reader cannot tell an omitted factor from an explicit 1) and keeps the engine default. `GET /api/entity/<id>`
reports a character's `surfaces` (roughness, metallic, source rig|appearance, part count). The response shows in direct
sunlight (the character shader's metallic term darkens diffuse and strengthens the sun highlight), not in shade.

Textures may be embedded or separate files beside a `.gltf` (PNG, JPG or DDS; external `.bin` buffers too). A root
bone with no "Hips"/"Root" name gets its root motion from the top-level bone that carries translation keys. To pull
textures (or meshes) out of Bethesda archives, use `python tools/bsa_archive.py list|extract <archive.bsa> ...`: BSA
versions 103/104 (zlib) and 105 (Skyrim SE, LZ4 frames), pure Python, no extra package.

The scale is never guessed: give `target_height` (standing height, metres), `target_length` (the largest dimension, metres - for creatures longer than they are tall, such as a dragon or a horse) or `scale`. The reply reports `bind_size_m` `{x, y_height, z}` and `render_budget` `{parts_at_full_detail, default_shared_part_capacity, share}`: every character drawn in a frame shares one buffer of parts (one voxel box = one part at full detail); a character that does not fit is not drawn at all and `get_render_stats` counts it in `characters.dropped` beside `characters.part_capacity`. A rig over a quarter of the capacity is warned about - use a larger `voxel_size`. A z-up export needs `rotate_x: -90`. Nothing is
written unless the conversion, a height check and the `.anim` lint pass; `dry_run` reports bones, clips, root motion and
height without writing. The state machine plays clips by name (`idle`, `walk`, `run`, `jump`, `death` ...), so rename
the source clips to those. Replacing an existing rig needs `overwrite: true` and an engine restart (the parse cache
keeps the old one).

## Multi-Scene Games

For games with multiple levels, scenes, or areas — see [docs/SceneSystem.md](SceneSystem.md) for full details.

### Quick Start

1. **Design your game definition** with a `"scenes"` array instead of a top-level `"world"` key
2. **Each scene** gets its own `id`, `worldDatabase`, and `definition` (same schema as single-scene games)
3. **`startScene`** sets which scene loads first
4. **`playerDefaults`** and **`globalStory`** sit at the top level and persist across transitions

### Pre-Baking Scene Worlds

Each scene needs a SQLite database with pre-generated terrain. Build them one at a time using the engine:

```
# 1. Launch the engine
launch_engine

# 2. For each scene, load just that scene's definition to generate terrain
load_game_definition  ←  pass the scene's world/structures config

# 3. Build terrain with fill_region, place_voxel, spawn_template, etc.

# 4. Save the world to the scene's database
save_world  ←  saves to worlds/<scene_id>.db

# 5. Repeat for each scene
```

Alternatively, if a scene's definition has a `"world"` key with generation config (Perlin, Flat, Mountains, etc.), the engine generates terrain on first load — no pre-baking needed.

### Scaffolding a Multi-Scene Project

```powershell
# Scaffold with a multi-scene game definition
python tools/create_project.py MyGame --game-definition multi_scene_game.json
```

The generated code automatically:
- Detects `"scenes"` in the game definition
- Creates a `SceneManager` and loads the manifest
- Wires `SceneCallbacks` so `sceneType: "menu"` scenes render via the data-driven `UISystem`
  (custom-Vulkan, no ImGui) and hand control to gameplay when a world scene becomes ready (see "Menus" below)

### Menus & Win/Lose Screens — Two Patterns (don't mix them)

A standalone game has **two** ways to show menus, and they must not be combined or
they draw on top of each other:

1. **Built-in shell (recommended for simple games).** The scaffolded standalone
   ships a `ScreenState` shell — Intro → Main Menu → Playing → Pause, plus Victory
   and Credits screens (`renderVictoryScreen` / `renderCreditsScreen`). With this
   pattern:
   - Set `startScene` to a **world** scene (not a menu scene).
   - End the game with triggers that call **`show_victory`** / **`show_credits`**
     (NOT `transition_scene` to a menu scene):
     ```json
     "triggers": [
       { "id": "win", "when": { "event": "player_jumped" },
         "then": [ { "type": "show_victory" } ], "once": true }
     ]
     ```
   - The built-in Main Menu's "New Game" goes straight to gameplay on the
     `startScene` world.

2. **Authored `menu` scenes (full visual control).** Define `sceneType: "menu"`
   scenes (intro / main_menu / credits) with a `menuLayout`, and drive flow with
   `transition_scene` actions on the buttons. The generated standalone now
   **detects an active menu scene and renders it instead of the built-in shell**
   (via the data-driven `UISystem` — `loadMenuInto`; no ImGui), so the two no longer collide. Use `transition_scene`
   to a world scene from the main menu's "New Game" button, and `transition_scene`
   to a credits **menu** scene to end the game.
   - A button `{"type": "run_actions", "actions": [...]}` runs its steps in order. The steps can be any trigger
     action plus `{"type": "open_submenu", "target": "<panel>"}` / `{"type": "close_submenu"}`, so one click can
     record a choice and move to the next panel (character-creation wizards), or record it and `transition_scene`.
   - Story variables set in a menu carry into the next scene: a scene's `story.world.variables` only seeds
     variables the game does not already have.
   - Root `"holdAcquiredItems": false` holds for the whole game. A scene definition (or a partial spawn load) changes
     it only when it names the key itself.
   - **Character-creation state** (story variables as the menu's state):
     - `"enabled": false` on a button disables it (it draws dimmed, takes no click, and `ui_widgets` reports
       `enabled:false, interactive:false`).
     - `"bind": "story.<name>"` on a label or button shows a story variable live; `"enabledWhen"` / `"visibleWhen"`
       gate on an expression each frame: terms joined by `&&`, each a flag (`story.rolled`, `!story.rolled`) or a
       comparison `<= >= == != < >` against a number or another key
       (`"enabledWhen": "story.points_left >= 1 && story.str < 18"`). A missing variable fails closed.
     - `{"type": "textinput", "variable": "player_name", "maxLength": 24}` is an editable field bound to a story
       variable: it shows the variable while not being typed in, and every edit sets it. Its look: `font`,
       `text_color`, `focus_text_color`, `placeholder_color`, `color` (fill), `focus_bg`, `"transparent": true`
       (no fill), `border_color` (drawn always), `focus_border_color`, `border_width`, `"border": false` (no border,
       not even while focused), `textAlign` `left|center|right`.
     - `{"type": "adjust_story_variable", "name": "str", "delta": 1, "start": 10, "min": 8, "max": 18,
       "pool": "points_left", "poolMin": 0}` steps a number. It is refused (changing nothing, with a
       `trigger_action_failed` event) past `min`/`max` or when the pool would drop below `poolMin`; the pool moves by
       `-delta`, so raising a stat spends points and lowering it refunds them. Use it inside `run_actions` with
       `set_story_variable` / `open_submenu` to build a wizard.
     - `{"type": "set_story_variable_random_choice", "name": "player_name", "choices": ["Revan", "Carth"],
       "seed_variable": "name_seed"}` stores one of `choices` in a story string (a Random Name button); it never
       repeats the value already stored when there is another choice. With `seed_variable` the pick is repeatable:
       that integer variable seeds it and advances by one per click (set it in a test for a fixed sequence).
   - Choosing the player's look: give `player` an `"appearances"` table, `{id: animFile}` or `{id: {animFile, ...}}`
     (any player visual keys), and `"appearanceVariable"` (default `player_appearance_id`). When that story string
     names an entry, the player spawns with it instead of the authored `animFile`; an unknown id warns and keeps the
     authored look. It applies where the player is spawned: set the variable in the character-creation menu, and the
     next scene's player uses it. Position, health, inventory and equipment are the player's own, not the rig's.
     There is no swap of the rig in the middle of a scene.
   - Project bitmap fonts: `resources/fonts/<name>.png` + `<name>.txi`, used as `"font": "<name>"` on a label or
     button. The engine draws each glyph from the `.txi` rectangles. A source font whose table addresses a different
     grid than its image draws thin fragments; `python tools/font_txi_from_atlas.py <png> <txi> --check` tells
     you, and without `--check` it rebuilds the rectangles from the image (16 columns by default, `.txi.orig` kept).
     - Testing: `ui_click {"id": "name", "text": "Revan"}` types into a text input; `ui_widgets` returns its `text`.
   - Button colours: `color` / `color_hover` / `color_pressed` are the background, `text_color` the caption, and
     `text_color_hover` / `text_color_pressed` / `text_color_disabled` the caption per state (HUD-module spelling
     `hoverTextColor` etc. also accepted). `"transparent": true` draws no box, so a caption-only highlight reads.
     `"wrap": true` wraps a caption wider than the button and grows the button's height.
   - Text outline / shadow (any label, button, panel or HUD module; a panel's style covers everything on it):
     `"textOutline": {"color": [0, 0, 0, 1], "width": 1}`, `"textShadow": {"color": [0, 0, 0, 0.8], "offset": [1, 1]}`.
     Bound, wrapped and typewriter text get it too; its alpha follows the text's.
   - Hover actions: `"hoverAction"` / `"hoverEndAction"` on a menu button run once when the pointer (or
     `POST /api/ui/hover`) arrives on / leaves it - any trigger action, `run_actions`, or `open_submenu`. A help
     panel: `"hoverAction": {"type": "set_story_variable", "name": "help", "value": "..."}` plus a label with
     `"bind": "story.help"`. Keyboard focus between buttons does not exist yet, so only the pointer fires them.
   - A game screen opened by a trigger (victory, tutorial or narrative card, party selection) closes when the scene
     changes; it never carries into the next scene.

Pick one. If your `startScene` is a menu scene, the engine uses pattern 2 and the
built-in shell stays hidden; if it is a world scene, the built-in shell drives.

### Settings widgets

A slider, checkbox or dropdown with `"setting": "<key>"` reads and changes a player setting live; every change is
saved to `settings.json` and sends a `setting_changed` event. Same keys in the editor and packaged games:

| Key | Kind | Effect |
|---|---|---|
| `masterVolume`, `musicVolume`, `sfxVolume`, `voiceVolume`, `ambienceVolume`, `movieVolume` | 0..1 | mixer channels |
| `fov`, `brightness`, `mouseSensitivity` | number | camera zoom, ambient light, look speed |
| `invertY` | checkbox | invert vertical look |
| `swapMouseButtons` | checkbox | the right button acts as the left one and back, in play and in the game UI (injected test input is not swapped) |
| `shadows` | checkbox | off = no sun/moon shadows (the shadow maps stay empty) |
| `grass` | checkbox | off = no grass blades or foliage cards |
| `fullscreen`, `vsync` (0 off, 1 on, 2 adaptive) | checkbox / dropdown | applied by packaged games; the editor saves them and keeps its own window |
| `resolution` (0 = 1280x720, 1 = 1600x900, 2 = 1920x1080), `resolutionWidth`, `resolutionHeight` | dropdown / number | window size, same rule as fullscreen |
| `tutorials` | checkbox | off = `show_tutorial` cards are skipped; the game still gets `tutorial_skipped`, `narrative_closed` and `tutorial_closed` (with `"skipped": true`), so triggers that wait for a tutorial carry on |
| `subtitles` | checkbox | off = `show_subtitle` captions still run (timing, events) but `subtitle.active` reads 0 and `subtitle.line` is empty |
| `hideUnusableEquipment` | checkbox | the equipment list leaves out items whose `usableWhen` is false (see below) |
| anything else | number | the game's own option, saved under `"custom"` |

**The player's options in the HUD.** `setting.<key>` is any option's current value, so a project panel can follow
one: `"visibleWhen": "setting.show_minimap"`, `"!setting.hide_damage_numbers"`. It reads the same values the
settings widgets show, changes the moment a checkbox does, and is saved with the rest. A game's own option that the
player never changed reads its `"settingDefaults"` entry from `game.json` (top level, e.g.
`"settingDefaults": {"show_minimap": true, "show_damage_numbers": true}`), or 0 without one. This is how a game
hides its minimap, floating combat numbers or status popups: give those panels a `visibleWhen` on the option.

**Who can use an item.** An item's `"usableWhen"` is a HUD expression (`"story.player_class_soldier"`,
`"story.feat_heavy_armor && story.level >= 3"`). Its rows in `equipment.candidates` carry `usable` (1/0) and
`enabled`, the tooltip adds "(can't use)", and equipping it is refused with `equipment_action_failed`. With the
`hideUnusableEquipment` option on, those rows are left out. An item without `usableWhen` is always usable.

For a list of the monitor's real window sizes, a repeater bound to `settings.resolutions` gets one row per size
(`label` "1920 x 1080"; `width`, `height`, `selected`); a row button with `"actionBind": "settings.resolution.select"`
picks it. `settings.resolution` is the current size as text.

**Key rebinding** (editor and packaged games): a button with `{"type": "rebind", "binding": "MoveForward"}` (or
`"actionBind": "keybindings.rebind"` with `"payload": "MoveForward"`) waits for the next key; Esc cancels. Give the
key button `"bind": "keybinding.MoveForward"` and it always shows the live key ("< press a key >" while capturing).
`keybinding.capturing` is the action being captured. Buttons with `actionBind` `keybindings.reset_defaults`,
`keybindings.accept` and `keybindings.cancel` restore the defaults, keep the changes, or put back the bindings from
before the first change since the last Accept/Cancel (`keybinding.pending` is 1 while there is something to settle).
Every change is live and saved at once. Events: `keybinding_capture_started`, `keybinding_changed`,
`keybinding_capture_cancelled`, `keybindings_reset`, `keybindings_accepted`, `keybindings_cancelled` (`action`).
The `rebind` action also works from a trigger. A HUD module runs only `actionBind` handlers, so on a HUD use the
`actionBind` form; menus and game screens take both.

**Save screen** (editor and packaged games): `{"type": "save_game", "slot": "new"}` writes the current checkpoint to
the first unused `save_<n>`; `"slot": "selected"` overwrites the highlighted save (a new one when there is none);
a number overwrites that row of the list. `"nameVar": "<story variable>"` takes the save's display name from it,
so a text input with `"variable": "save_name"` names the save. The written slot becomes the selected row, and the
`save.*` list refreshes.

**Lists on menus:** a `"repeater"` bound to a HUD list (`settings.resolutions`, `save.slots`...) works on menu
and game screens as on HUD modules; its item buttons run their `actionBind` handlers.

**Loading screen:** a scene with `"transitionStyle": "loading_screen"` shows `resources/ui/loading_screen.json`
(the project's own, else the engine's) in place of the previous menu while it loads, in the editor and in packaged
games. `{{loading_target}}` is the target scene's name. Events `loading_screen_shown {scene}` and
`loading_screen_hidden`.

### Packaging

```powershell
python tools/package_game.py MyGame --project-dir path/to/MyGame
```

The packager finds all `worldDatabase` entries in the scene manifest and copies
each `.db` file to the output `worlds/` directory. It also always includes
`game.json`, `engine.json`, the boot resource JSONs (`materials.json`,
`mc_texture_map.json`), `resources/fonts/` (menu text), and the default character
animation, so the packaged build matches what runs from `build/Debug/`.

### Scene Tools (MCP / HTTP)

| Tool | Use |
|------|-----|
| `list_scenes` | List all scenes in the manifest |
| `get_active_scene` | Get the currently active scene |
| `transition_scene` | Switch to a different scene |
| `add_scene` / `remove_scene` | Modify scenes at runtime. On a single-world game the first `add_scene` turns its loaded world into scene `main` (its own DB and `game.json` definition; `main_world` if the new scene is called `main`), active, so `transition_scene` unloads it like any scene and `transition_scene "main"` comes back to it. The manifest is not written to disk unless you `save_scene_manifest`. |
| `save_scene_manifest` | Persist the manifest to disk |

## RPG Authoring Keys (shipped games, 2026-09-08 — from the Ravenmere build)

These landed while building the Ravenmere party RPG (`docs/archive/game-production/RavenmereGapLedger.md`
has the reasons). All are read by the generated standalone (`create_project.py`); the editor host
executes only the subset noted.

| Key / action | Where | Meaning |
|---|---|---|
| `intro` (top level) `{"title", "text": [paragraphs], "button"}` | standalone | A blocking story card before the first scene of every run (Ravenmere G-116): a menu's New Game shows it, the world scene does not load until the button, Enter or Space. Once per run (New Game after Game Over shows it again). The card's text sits in a scrollable box (`resources/ui/narrative_screen.json`): any length, scrolled by the mouse wheel or Up/Down/PageUp/PageDown, with a scrollbar when it overflows; the button holds a 19-character caption. Without the block a run starts at once. |
| `sky` (top level) `{"latitudeDeg": 40, "bodies": [...]}` | both hosts (the standalone since 2026-09-25) | The celestial bodies (`Graphics::SkyBodies::fromJson`): size, brightness, orbit, phase per body, and the observer latitude that tips every arc south - the noon sun stands 90 - latitude degrees up (default 40 -> 50 deg; 0 = overhead). The default moon is full on day 0; set its `phaseOffset` to start elsewhere in the cycle (0 = new, 0.5 = full). `lunarCycleDays` (default 28) sets the moon's cycle and `nightFill` (default 1) how bright a moonless night is; a body named "sun"/"moon" starts from the default one (2026-09-26). |
| `npcs[].monsterId` | loader (both hosts) | Name a `resources/monsters` stat block (`"wolf"`, `"skeleton"`, `"cult-fanatic"`…). HP = the block's average (a `maxHealth` override wins), AC + attacks come from the block in turn-based combat. Unknown ids warn. |
| `npcs[].invulnerable` | loader (both hosts) | Now applied on its own (it used to require `health`/`maxHealth` beside it). |
| `npcs[].interactable` (default `true`) | loader (both hosts) | `false` = never an interaction target: no `[E] Talk to` prompt and E does nothing for it. For hostile encounter actors and cinematic extras; friendly dialogue NPCs leave it unset. `list_npcs` reports it. |
| `choices[].skillCheck` + `failNodeId` | DialogueSystem (both hosts; the bonus resolver is wired in the standalone) | `{"skill":"Persuasion","dc":12}` / `{"type":"AbilityCheck","ability":"INT","dc":10}`. The option shows as `[Persuasion DC 12] …`; picking it rolls d20 + the player's sheet bonus, jumps to `nextNodeId` on a pass or `failNodeId` on a fail (empty = ends the conversation), and emits `dialogue_skill_check {roll,bonus,total,dc,passed}` for triggers. |
| `choices[].cost` | DialogueSystem (both hosts, the player inventory) | An item price. Fixed `{"item":"medpac","count":2}`, or skill-derived `{"item":"computer_spike","dc":20,"skill_variable":"computer_use","divisor":4,"minimum":1,"maximum":8}` (or `"skill":"Investigation"` / `"ability":"INT"` to read the player sheet): count = clamp(ceil((dc - skill) / divisor), minimum, maximum). The text may use `{cost}` `{have}` `{item}`. Offered only while the player holds the count (`"show_unaffordable": true` keeps it listed); picking it re-reads the inventory and consumes the whole count or nothing - when it cannot pay, the conversation stays on the node. Emits `dialogue_cost_paid` / `dialogue_cost_refused {item,count,have,error}`. A missing skill variable or no inventory hides the choice (fails closed). |
| `choices[].condition` with `item` | DialogueSystem | `{"item":"medpac","gte":1}` - the held count, with the story-variable operators (`equals`/`not_equals`/`gte`/`lte`). |
| `globalStory.world.variables` | standalone | Initial story variables, applied ONCE after the manifest loads. Without them a `{"equals": false}` condition on an unset variable hides the choice (conditions fail closed). |
| `add_objective` `{id, title, description?, category? ("main"), priority? (0), hidden? (false)}` / `complete_objective` / `fail_objective` / `remove_objective` / `reveal_objective` / `hide_objective` `{id}` | both hosts (`Core::HostActions`; trigger `then` + dialogue `actions`) | The objectives HUD shows each as `[ ] title` / `[x] title` (text, not colour only). An existing or empty id, a missing title or an unknown id fails the action with the reason. Author later quest steps `"hidden": true` and surface them from the previous step: `{"when":{"event":"objective_complete","id":"main_1"},"then":[{"type":"reveal_objective","id":"main_2"}]}`. Note: a trigger's `then` must be non-empty. |
| `show_victory` / `show_credits` / `show_game_over` | both hosts | The end screens `resources/ui/victory_screen.json` / `credits_screen.json` / `game_over_screen.json` on the UISystem (`show_game_over` is the fail twin of `show_victory`). In the editor they draw in the game view so an ending can be checked before packaging: `get_screen_state` reports `screen` `victory` / `credits` / `game_over`, the `game_screen_shown` event fires (triggers can react to it), Credits opens the credits screen, Main Menu / Back returns to play (the editor has no main menu), Quit quits. Optional `title` replaces `{{title}}` (default: the project folder name). |
| `set_ambient_emitter` `{id, active}` (alias `set_ambient_emitter_active`) | both hosts | Turns one `ambient_emitters` entry on/off - e.g. start a level's ambience from a `play_video` `on_complete`. |
| `progression` (top level) `{"class", "race", "abilities", "armor_class", "kill_xp", "objective_xp", "auto_level", "xp_thresholds"}` | both hosts (`Core::PlayerProgression`; the editor since 2027-01-01) | The player's character sheet. `auto_level` (default `true`) takes every earned level at once; `false` leaves them pending until the player takes them. HUD providers: `player.level`, `player.xp`, `player.xpPercent`, `player.xpText`, `player.hasProgression`, `player.levelPending` (levels earned, not taken); a button with `"actionBind": "progression.level_up"` takes one (a `class` text on its row picks the class). `xp_thresholds`: your own cumulative XP table, one whole number per level starting at 0, e.g. `[0, 1000, 3000, 6000]` (level 2 at 1000, top level 4); it replaces the built-in table for the pending level, the XP bar, scripted XP and level-up, and is validated. Kill/objective XP (`kill_xp`, `objective_xp`) runs in packaged games only. |
| `award_xp` `{amount}` / `set_xp` `{amount}` / `level_up_player` `{class?}` | both hosts (`Core::PlayerProgression`) | Grant an exact amount at a story gate, set the total, or take one pending level (refused, with the reason, when none is pending or no progression is authored). Events: `player_xp_gained {amount, xp}`, `player_level_pending {level, pending}` (auto-level off), `player_level_up {level, from, class, hp_gained, pending}`. A level-up screen is an authored panel (`panel.open:levelup`, see docs/HudSystem.md) whose confirm button binds `progression.level_up`. |
| (any unknown type) | both hosts | Fails with `unknown action type 'x' - did you mean 'y'?` naming the closest real action. |
| `play_sound` `{event | file, channel?, volume?, position?}` | both hosts (`Core::HostActions`) | Plays a named `resources/sounds/sounds.json` event, or a sound file (`"file": "voices/line_01.wav"`, looked up in the project's `resources/sounds` first, then the engine's; `channel` sfx (default) / voice / music / ambience / master, case-insensitive; an unknown one fails naming these). A failed cue action inside a `move_along_path` is listed under `list_paths` `cue_failures`. Supply `{x,y,z}` for spatial playback or omit `position` for 2D. A missing file emits `trigger_action_failed`. |
| `spawn_effect` `{effect, position, scale?, duration?}` | both hosts (`Core::HostActions`) | A one-shot voxel particle burst at a world position: `explosion` (spray + hot flash light), `smoke` (slow grey rising cubes), `flash` (a blink of white light), `spark`/`sparks`, and the spell presets `fireball` `magic_missile` `eldritch_blast` `shield` `heal`. `scale` (default 1) multiplies speed, size and light radius, and the particle count by scale^2; `duration` (seconds) sets the particles' lifetime. An unknown effect, bad position or non-positive scale/duration spawns nothing and emits `trigger_action_failed` with the known list. |
| `set_fixture_enabled` `{id, enabled}` | both hosts | Turns a game.json fixture on or off (an off fixture shows no prompt and cannot be used). An unknown id or a non-boolean `enabled` emits `trigger_action_failed`. |
| `lock_door` / `unlock_door` `{door, key_item_id?}` | both hosts (`Core::HostActions`) | Locks or unlocks a door by its game.json `id` (the runtime placed-object id also works). `lock_door` may set the key item; without one the door keeps its key. The state is saved with the door, and `door_locked` / `door_unlocked` `{door, placed_object_id, key_item_id}` events fire on a change (also from the `set_door_lock` API/MCP tool, which takes `door_id`), so a later trigger can react. An unknown door emits `trigger_action_failed`. |
| `open_door` / `close_door` / `toggle_door` `{door}` | both hosts (`Core::HostActions`) | Moves a door by its game.json `id` (also `id` / `door_id`, or the runtime placed-object id); `delay` works as for any action. Opening a locked door, or a toggle that would open it, is refused (unlock first) -- an unknown or locked door emits `trigger_action_failed`, never a silent success. A typical gate: `[{"type":"unlock_door","door":"d1"},{"type":"open_door","door":"d1","delay":0.2}]`. |
| `start_dialogue` `{npc}` / `{tree | file, speaker?}` | both hosts (`Core::HostActions`) | `{npc}` starts the NPC's attached tree. With an inline `tree` (the dialogue JSON) or a `file` in `resources/dialogues`, it runs WITHOUT a world NPC -- a communicator, radio, narrator or off-screen speaker -- under the `speaker` label; nodes, `audio`, choices, actions and `conversation_started` / node / end events work as for an NPC. A missing file or start node is a reported failure. |
| `set_npc_behavior` `{npc, behavior, ...}` | both hosts (`GameDefinitionLoader::setNpcBehavior`; also the `set_npc_behavior` MCP tool) | Switches a live NPC's behavior: `idle` `patrol` `wander` `follow` `combat`/`aggressive` `ranged` `caster` `behavior_tree` `scheduled`. Fields not given (faction, weapon, ranges, cooldowns) come from the NPC's game.json entry, so a cinematic extra authored idle with `"weapon"` and `"faction"` turns hostile on cue with its loadout. `combat` with a weapon item that has a `ranged` block fights at range (the same in `npcs[].behavior`). An unknown behavior, or `ranged` without a ranged weapon, is refused. |
| Any trigger `then` action: `"delay": seconds` | trigger system (both hosts) | Defers that individual action from the instant its trigger fires while preserving authored order among actions that become ready together. The executor receives the action without the scheduling metadata. Clearing the trigger system cancels queued actions, so scene teardown cannot leak a delayed consequence into the next scene. |
| `play_npc_animation` `{name|id, clip, suspend_behavior?}` | both hosts (`Core::HostActions`) | Plays a case-insensitively resolved clip on an authored NPC. With `suspend_behavior: true`, the shell suspends AI and clears both retained behavior velocity and control input before `Preview` takes ownership, preventing Follow/Patrol locomotion from replacing the scripted clip on its first frame. |
| `look_npc` `{name|id, direction | yaw/pitch | target {x,y,z} | entity, duration?, turn?}` (aliases `look_npc_at`, `turn_npc_head`) | both hosts (`Core::HostActions`) | Turns an NPC's HEAD and neck only - the body keeps playing whatever clip it is in (walk, idle, a `play_npc_animation`). `direction`: `left` / `right` (60 deg), `up` / `down` (25 deg) or `forward` (look ahead again); or `yaw` / `pitch` in degrees (+ = right / up, relative to the body); or `target` (a world point, re-aimed as the NPC moves) or `entity` (another NPC by name). Clamped to yaw +-75, pitch +-40. `duration` seconds, then it turns back (default: holds until the next `look_npc`). `turn` = seconds per 90 deg (default 0.35) - it eases, never snaps. A rig without a head bone, an unknown NPC or direction is refused. |
| `set_npc_dead` `{name|id, backward?, clip?}` | both hosts (`Core::HostActions`) | Suspends an authored NPC, clears retained movement, enters the character FSM's terminal Death state, and holds the final `death_front` or `death_back` pose. An `animationMapping` `"Death"` entry overrides that choice; add a `"DeathBack"` entry for `backward: true`, or name the clip with `clip` (it becomes that NPC's Death mapping; an unknown clip is refused with the rig's clip list). The clip plays from its first frame, so a death clip with a slow start reads as standing for that long: time the camera cut on the clip, or pick a faster clip. Use this for cinematic casualties that remain visible before a delayed `remove_npc`; a generic `play_npc_animation` runs in looping Preview mode and is not a death-state substitute. A rig with neither `death_front` nor `death_back` is refused (nothing changes; `trigger_action_failed` names the clips it has) -- it would otherwise enter Death standing up. |
| `set_camera_pose` `{position, yaw?, pitch?, projection?, fov?, ortho_scale?}` / `release_camera` | both hosts (`Core::HostActions`) | Parks the gameplay camera at a fixed authored world pose for a short story shot, using perspective by default. `release_camera` hands control back to the active gameplay rig and reapplies its authored projection/tuning. Fixed poses are not collision corrected, so validate them against representative world geometry. |
| `set_world_overlays_visible` `{visible}` | both hosts (`Core::HostActions`) | Shows or suppresses world-anchored nameplates, speech bubbles, and interaction prompts for authored camera beats without hiding mission HUD or compass feedback. New Game restores visibility; explicitly restore it when releasing a cinematic camera. |
| `set_spawn_point` `{x,y,z | position}` / `respawn_player` `{x,y,z | position}?` | both hosts (`Core::HostActions::parseSpawnPoint`) | `set_spawn_point` moves where a dead player comes back (a checkpoint). `respawn_player` brings the player back now at full health, out of the Death state, at the given point (which also becomes the spawn point) or the current one; in a standalone game it also leaves the game-over screen, so `"lose": {"auto_game_over": false}` + a `player_died` trigger with `respawn_player` (and a `delay`) scripts a checkpoint respawn. A missing or non-numeric position, or no player, is a reported failure. |
| `set_player_position` `{position, yaw?}` | both hosts (`Core::HostActions`) | Stages the animated player at numeric `{x,y,z}` world coordinates for authored scene beats. It cancels click-to-move, clears retained movement input, and uses the character's synchronized position path so its controller and visual spring move together. Optional `yaw` is an absolute heading in degrees (+Z is zero), useful for deterministic seated or anchored poses. A floor top within 0.5 m above or below the destination is snapped to (a point just inside or just under an authored floor lands ON it instead of falling through); `"snap_to_floor": false` keeps the exact `y`. |
| `seat_player` `{position, floor_y?, yaw?}` | both hosts (`Core::HostActions`) | Seats the player through the character seat solver at the world-space seat-surface `position`, with an absolute heading in degrees. `floor_y` is the approach floor beneath the seat and defaults to the seat height. The action cancels movement and enters `SittingIdle` directly; unlike previewing `sitting_idle`, it anchors the pelvis and suppresses gravity/root-motion drift. |
| `walk_npc_to` `{npc, to {x,y,z} | entity, speed?, radius?, timeout?, after?, id?, on_arrive?, on_fail?}` | both hosts (`Core::NpcMoveOrders`) | A finite move: the NPC WALKS (pathfinding on the 3D NavGraph, stuck recovery - the patrol nav stack) to `to` (metres; or `"start"` = the NPC's own spawn point, its authored `game.json` position) or to a live `entity` (`player`, `npc_<name>` or a bare NPC name; followed if it moves), and is done within `radius` metres (XZ, default 0.6, at least 0.5). `speed`: `walk` (2 m/s, default), `run` (5) or m/s up to 12. `timeout` seconds (default 60) - then it stops and fails. `after`: `hold` (default: it stands at the goal) or `restore` (its own behaviour - patrol, schedule - comes back). Events `npc_move_started`, `npc_arrived`, `npc_move_failed` `{id, npc, reason}` (no route after 3 searches - a closed door is a wall to the planner, so a route only through a locked door, or a closed door without `"npcAutoOpen": true`, fails this way at once; a door with `npcAutoOpen` that is not locked is opened for the walk and waited for - the target gone, timed out; `blocked: true` with `position` and `goal` when a walk to a point made no progress for 6 s - something stands in the way), `npc_move_cancelled` (a new order for the same NPC replaces the old; `set_npc_behavior` during the walk wins). `on_arrive` / `on_fail` are action lists run like a trigger's `then` (delays included), so a beat chains: `walk_npc_to` the console, `on_arrive` `play_npc_animation` then another `walk_npc_to` with `delay`. `stop_npc_walk {id | npc}` stops it. Live state: `/api/rpg/npc_moves`. A bad field, an unknown NPC or entity is refused and changes nothing. |
| `set_npc_position` (alias `move_npc`) `{name|npc|id|entity_id, position | x,y,z, yaw?, suspend_behavior?}` | both hosts (`Core::HostActions`) | The NPC is named by `name` (its game.json name) or `npc` / `id` / `entity_id` (`npc_<name>` also works); the target is `position: {x,y,z}` or top-level `x, y, z`. An unknown NPC or a missing position is a reported failure (`trigger_action_failed`, and `fire_trigger`'s `failed` list). Stages an existing NPC at numeric `{x,y,z}` world coordinates through `NPCEntity::setPosition`, keeping its entity and animated controller synchronized. Optional `yaw` (degrees) sets the body facing in the same step as the position, e.g. to re-assert an actor's mark and facing at each cinematic shot boundary: `{"type": "set_npc_position", "npc": "Test Actor", "position": {"x": 17.0, "y": 30.6, "z": 17.8}, "yaw": 123}`; `get_entity` reports it as `facing_yaw_deg`. Retained movement input is cleared; set `suspend_behavior: true` when a subsequent authored animation should own the actor until the scene beat ends. |
| `equip_npc_item` `{name|id, item|item_id, instance_uuid?}` / `unequip_npc_item` `{name|id}` | both hosts (`Core::HostActions`) | Equips or clears a registry-defined main-hand item on an existing NPC. The item must be holdable and reference a voxel template; the shared `NpcHeldItems` path then attaches it to the authored grip bone, follows animation, applies grip composition, and owns any item effects/lights. |
| `play_player_animation` `{clip}` | both hosts (`Core::HostActions`) | Holds a case-insensitively resolved player clip in `Preview` for a scripted pose. It cancels click-to-move and clears retained velocity/input first; later player locomotion may take ownership normally. |
| `spawn_npc` `{name|id, position, anim_file?, appearance?, yaw?, maxHealth?, health?, invulnerable?, interactable?, faction?}` | both hosts (`Core::HostActions`) | The health / interactable / faction fields mean what they do on a game.json NPC; a wrongly typed field (or `maxHealth` <= 0) is refused before anything is created. `yaw` is degrees (0 = identity rotation). Creates an idle runtime NPC through `NPCManager` for story entrances and short-lived staging. Names must be unique and position must contain numeric `x/y/z`; `anim_file` defaults to `humanoid.anim`. Appearance uses the normal declarative character schema, and subsequent delayed `play_npc_animation` / `remove_npc` actions can stage and clean up the character. |
| `remove_npc` `{name|id}` | both hosts (`Core::HostActions`) | Removes an authored NPC through `NPCManager`, including its entity-registry entry and associated runtime state. Prefer a delayed removal after a readable exit gesture instead of making a story character disappear in the same trigger tick. |
| `set_npc_active` `{npc, active, position?, yaw?}` | both hosts (`Core::HostActions`) | `false` takes the NPC fully out of the world (body, collision, AI, prompt, targeting) and keeps its authored definition + health, position and facing; `true` brings the SAME identity back, at `position`/`yaw` if given, else where it left. An NPC can start out with `"active": false` in `game.json`. `list_npcs` lists `inactive` names; events `npc_deactivated` / `npc_activated`. Idempotent; an unknown NPC fails naming it. Scene-local (re-entering the scene re-applies the authored state; not in `save_player` yet). |
| `camera_shake` `{intensity 0-1, duration, frequency?, rumble? {low, high}}` | both hosts (`Core::PlayerFeedback`) | A decaying, deterministic shake of the RENDER camera (up to 0.15 m / 1.5 deg at intensity 1); picking, aiming and `GET /api/camera` position stay unshaken; overlapping shakes add, capped at 1. `rumble` is recorded and reported only: the engine has no gamepad output. Readback: `GET /api/camera` -> `feedback`. Events `player_feedback_started` / `player_feedback_ended`. |
| `attach_effect` `{effect, to: "player" \| NPC name \| entity id, offset?, duration, scale?, interval?}` | both hosts (`Core::PlayerFeedback`) | Re-emits a `spawn_effect` preset at the actor's CURRENT position every `interval` (default 0.12 s) for `duration`, each repeat carrying its share of the preset's particles, so it follows the actor. Ends early with reason `target gone`. |
| `clear_region` / `fill_region` `{from, to, material? (fill), replace? (fill), units? "cube" \| "voxel"}` | both hosts (`Core::HostActions::regionEdit`) | Authored destruction / repair on the world: the same world-core edit as the API's fill/clear (collision follows; NPC navigation over the box is refreshed). Kept by `save_world` like any world edit. Event `region_edited {type, changed, trigger}`. Bad input (missing box, unknown material, over 67 M voxels) fails before touching the world. |
| `set_hud_visible` `{visible, keep? [HUD screen ids]}` | both hosts (`Core::HostActions::setHudVisible`) | `false` hides the whole gameplay HUD (every non-modal HUD screen: health, compass, objectives, hotbar...) and world labels until `true`; `keep` lists screens that stay (default `["hud_subtitle"]`, captions). Modal windows (dialogue, tutorial/narrative cards, death) still show; menus are untouched. Restoring is exact: nothing is saved, each panel's `visibleWhen` decides again next frame. Event `hud_visibility {visible}`; `get_screen_state` reports `hud_hidden` / `hud_keep`. |
| `set_player_pinned` `{pinned, position?}` | both hosts (`Core::HostActions::setPlayerPinned`) | Freezes the player where it stands: no gravity, no ground snap. With `position` it is moved there first. Use it to park the player out of sight while a stunt double plays a cutscene: moving the player under a floor instead makes it fall until restaged. `false` gives gravity back. Event `player_pinned {pinned, position}`. |
| `set_npc_pinned` `{npc, pinned}` | both hosts (`Core::HostActions::setNpcPinned`) | Holds an NPC where it is: no gravity, no ground snap; its clip still plays (a cinematic stunt actor over empty space). `false` gives gravity back. An NPC can also be authored / spawned with `"pinned": true`; `list_npcs` reports `pinned`. Event `npc_pinned {npc, pinned, position}`. `driveMode: "animated"` is NOT pinned - it is an animation-driven capsule with gravity. |
| `show_subtitle` `{text, speaker?, duration?}` / `clear_subtitle` | both hosts (`Core::SubtitleQueue`) | A timed, non-interactive caption over the game (the `hud_subtitle` UISystem module): it never takes input, never pauses the game and never blocks later cues, so it can run on `move_along_path` cues in step with `play_sound` voice lines. `duration` in seconds; without one it is `min(8, 2 + 0.06 x characters)`. A new line replaces the current one; it is hidden while the dialogue box is open. Fires `subtitle_finished {text, speaker, replaced}`; `GET /api/subtitle` reports the current line. Empty text, a non-positive duration or a non-string speaker is a reported failure. Use `start_dialogue` instead when the player must read and advance the line. |
| `show_narrative` `{title, text, button?, after?, id?}` / `show_tutorial` `{id, title?, text, button?}` | both hosts (`Core::HostActions::narrativeCard`) | Shows the blocking data-driven narrative card (`resources/ui/narrative_screen.json`) from a trigger or dialogue action; it holds the player's controls until acknowledged. `text` may be a string or paragraph array; acknowledgement uses the button, Enter, or Space. `after` is `resume` (default), `victory`, `credits`, or `main_menu` (the editor has no main menu, so there it resumes). `show_tutorial` is the same card with a required `id`, button `Got it` and `after` `resume`. Events: `narrative_shown` / `tutorial_shown` when shown, `narrative_closed {id, title, kind}` when acknowledged, plus `tutorial_closed {id, title}` for a tutorial -- chain the next beat on these. A missing title and text, a bad `after` or a tutorial without an `id` is a reported failure. |
| `show_party_selection` `{id, title?, members?, allowCancel?, cancel?, setLeader?, screen?, portraits?}` | both hosts (`Core::HostActions::partySelectionCard`) | Shows a blocking party roster (`resources/ui/party_select_screen.json`) to choose one member from. `members` lists entity ids (default: the whole party; each must be a member; at most 8). A row button or keys 1-8 confirm; the Cancel button cancels unless `allowCancel` is false. `setLeader: true` also makes the choice the party leader. Events: `party_selection_shown {id, options}`, then `party_selection_confirmed {id, member, name, index}` or `party_selection_cancelled {id}` -- chain the next beat on these. A missing `id`, an empty party or a non-member is a reported failure. **Skinning (2026-12-30):** `screen` names a layout file in the project's `resources/ui` (same schema as the engine's `party_select_screen.json`; a project file named `party_select_screen.json` replaces the default for every call) and `portraits` maps member ids to images. Layout tokens: `{{party_select.option.N}}` ("1.  Name"), `.N.name`, `.N.portrait`, `.N.id`, `{{party_select.title}}`, `{{party_select.cancel}}`; `image` elements resolve tokens; rows use `select_option {index}`, Cancel uses `back`. Any engine game screen file (narrative, credits...) can be overridden the same way. |
| `ragdoll` `{npc | "player", impulse?, point?}` / `ragdoll_recover` `{npc}` / `set_ragdoll` `{npc, enabled, density?, jointLimitScale?, linearDamping?, angularDamping?}` | both hosts (`Core::HostActions::ragdollAction`) | Physics ragdolls. `ragdoll` knocks the character down now: one jointed rigid body per bone group, built from its current animated pose, colliding with the world and with its own limbs (except neighbouring ones); `impulse` (N*s, e.g. `{"x":0,"y":20,"z":60}`) lands on the body nearest `point`. `ragdoll_recover` stands a living, knocked-down character back up where its body lies (refused if it is not down, or is dead). `set_ragdoll` with `enabled: true` makes **death** go to physics instead of the death clip (`set_npc_dead` then needs no death clip). Author the same on a `game.json` NPC or the `player` as `"ragdoll": true` or `{"enabled": true, ...}`. Events `ragdolled {entity, impulse, trigger}` and `ragdoll_recovered`. Readback: `get_entity` and the MCP `ragdoll` tool return `ragdoll {active, enabled_on_death, settled, recoverable, bodies, joints, root}`; `settled` turns true once every body sleeps (a few seconds on flat ground). A ragdolled NPC's behavior is suspended until it recovers. |
| `show_equipment` `{id, character?, title?, portrait?, portraits?, slots?}` | both hosts (`Core::EquipmentScreen` + `ui/EquipmentHud`) | Opens the equipment screen on the game UI (module `hud_equipment` in `resources/ui/default_hud.json`): the character's slots, the inventory items that fit the chosen slot, character stats, Unequip and Close. `character` is `player` (default) or an NPC id; `slots` limits and orders the slots shown (`main_hand`, `off_hand`, `head`, `chest`, `legs`, `feet`; default all six); `portrait` (or `portraits` `{character: image}`) is a project image under `resources/`. Equipping takes one item out of the player's inventory and puts the replaced item back; unequipping is refused when the inventory is full. The player's main hand is the selected hotbar slot (the item stays in the inventory); in the editor the off hand is the held off-hand item. NPC slots are the NPC's own equipment (the held visual follows). Events: `equipment_shown {id, character, trigger}`, `item_equipped {id, character, slot, item, previous}`, `item_unequipped {id, character, slot, item}`, `equipment_closed {id, character}`, `equipment_action_failed {action, reason}`. The player's slots are saved with `save_player`. HUD keys for a project layout: `equipment.title`, `.character`, `.portrait`, `.active`, `.active_label`, `equipment.slot.<slot>`, lists `equipment.slots` / `equipment.candidates` / `equipment.stats` / `equipment.buttons`, actions `equipment.pick_slot`, `equipment.equip`, `equipment.unequip`, `equipment.close`, `equipment.button`. **A project whose `game.json` has its own `hud` list must include the `hud_equipment` module** (copy it from `default_hud.json`), because a project HUD replaces the default modules. Packaged games: the off hand is a saved slot with no held visual. MCP: `equipment_screen`. |
| `show_menu` / `hide_menu` `{name}` | both hosts (`Core::HostActions::menuAction`) | Shows or hides a project menu already registered on the UISystem (project menu files, `create_menu`), e.g. a custom tutorial screen. Emits `menu_shown` / `menu_hidden {name}`. An unknown name is a reported failure naming the menu. |
| `player.inventory` `[{"item": "torch", "count": 2}]` | editor | What the player carries when the game loads (and on every reload). Without it a game's player starts with an empty inventory; the editor's material palette fills the inventory only when no game with a player is loaded. |
| `lose.auto_game_over` (top level, default `true`) | standalone | Player death ends the encounter and shows game-over. Set `false` to script your own `player_died` trigger. A dead player never takes a turn. |
| `combat_victory` `{reason}` | standalone event | Now also fires when the last hostile ESCAPES (`reason: "enemies_escaped"`): an enemy with `combat_ai.flee_below_hp` that has fled two turns and is ≥45 ft from its foe leaves the encounter instead of kiting forever. |
| `companion_died` | standalone event | A dead party member stays dead (no free respawn at the next scene) until a `long_rest` action, which also heals the player. |

Input in the shipped game: **Space** ends the player's turn (the HUD's End Turn button works too);
dialogue keys (E / Enter / 1-4) are edge-triggered; injected test-API keys age even while a
dialogue or menu is open.
| `progression.abilities` `{str,dex,con,int,wis,cha}` + `progression.armor_class` | standalone | A pre-made with real scores and AC (all-10s / AC 10 made every roll +0 and the cleric a glass cannon). Armor is not yet modelled on the sheet, so `armor_class` stands in for worn armor. |
| `combat_ai[id].weapon` / `damage_dice` / `attack_bonus` | standalone | Companions and hand-authored NPCs without a `monsterId` fight with a real weapon (`"weapon": "mace"` looks up `resources/rpg_items`) instead of the unarmed 1d4 / +3 fallback. The player is attacked against their SHEET armor class, not the HP-based pseudo-AC. |
