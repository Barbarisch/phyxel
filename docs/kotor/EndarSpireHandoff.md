# Phyxel engine handoff: local game-development worktree (updated 2026-12-05)

> **2026-12-13: consolidated into `main`.** The Endar Spire work that sections 0-1 describe as
> uncommitted in `G:\Github\phyxel-matsimb-lab` was merged onto `main` (branch
> `feat/consolidate-matsimb-lab`). The KOTOR tooling now lives in `tools/kotor/`, its tests in
> `tests/kotor/`, and these docs in `docs/kotor/`. The "use this exact dirty workspace" instructions
> below are historical. Start from `main`. Private importer output still never belongs in git.

## 2026-12-06 new engine gap: authored sliding bulkheads are not integrated doors

The topology-study follow-up needs a two-leaf science-fiction bulkhead at the
`m01aa_05a` entry portal. The engine has most of the low-level motion machinery,
but it cannot currently author that object as a normal game door:

- `KinematicAnimator` supports translation tracks, composite template parts can
  declare `# part: <name> slide=x+|x-|y+|y-|z+|z-`, and the editor exposes the
  low-level `try_slide` action.
- `DoorManager`, its MCP/API schema, and `GameDefinitionLoader::loadDoors` remain
  rotation-only (`openAngle` / `swingSpeed`). `DoorManager::registerDoor`
  flattens every cube/subcube/microcube in a template into one leaf and rotates
  it around one hinge, so it discards the semantic distinction between two
  sliding parts.
- The normal door interaction, stable source ID, lock/key state, NPC traversal
  policy, character blocking, navigation blocker, persistence, and open/close
  telemetry all live in `DoorManager`. Calling `try_slide` directly therefore
  produces an animated part, not a complete gameplay door, and cannot be used
  as a project-side substitute.
- The switched-world template API also routes `spawn_template` through the
  static grid-8 placer even when `static:false` is requested. The dynamic
  `structures` loader path can reach composite templates, but currently does not
  forward its authored `snap:false` value to `PlacedObjectManager::placeTemplate`.
  Neither workaround is a reliable exact-position door-authoring path.

Required reusable result: authored doors need a linear motion mode (or an
equivalent composite-door adapter) that can drive paired leaves in opposite
directions while retaining every existing `DoorManager` behavior. The public
definition/API must express the motion type, local slide axis, distance, and
speed; `list_doors` must report the live offset/settled state; open/close/toggle,
locking, stable IDs, interaction targeting, collision and NavGrid transitions,
save/load, and removal must work exactly as they do for swinging doors. A manual
door must not proximity-open merely because the player approaches it;
`npcAutoOpen` remains explicit. Acceptance should load a double-leaf sub-voxel
bulkhead from `game.json`, open both leaves sideways without trapping a
character, traverse the cleared portal, close and restore the blocker, then
remove/reload it without leaving kinematic geometry behind.

An original proof asset now exists at
`resources/templates/architecture/door_ship_sliding_double.voxel`. It has two
independent subcube-scale parts (`left_leaf slide=x-`, `right_leaf slide=x+`) and
no extracted game art. The topology project currently has an **unsaved visual
only** P11 room-patch preview at the portal (`endar_m01aa_05a_bulkhead_visual_p11`,
483 cells). That preview is intentionally not a functional door and must remain
rollbackable until the integrated engine path exists and the user accepts the
look.

## 2026-12-05 accepted topology-only Endar Spire structural baseline

This section supersedes the older structural-app/importer status for the current
level-greybox review. It does **not** supersede the v25 gameplay/package record.

- The original live study was not overwritten. Its pre-rebuild DB/definition are
  backed up at
  `<kotor-private-dir>\backups\EndarSpireLightingStudy-before-topology-rebuild-20261204-2230`.
- The current isolated editor project is
  `<phyxel-projects-dir>\EndarSpireTopologyStudy`. The private
  generated source is
  `<kotor-private-dir>\endar_spire-topology-f40-v96`. The user accepted
  this as the clean structural starting canvas on 2026-12-05.
- Importer v96/cache89 `--topology-only` covers both `end_m01aa` and `end_m01ab`:
  20 layout records, 19 physical room templates, 815,715 occupied fine cells in
  2,588 boxes. It emits 173,264 source walkable floor cells plus 23,712 structural
  infill cells, 224,787 boundary-wall cells, flat visible ceilings, and sealed
  non-emissive caps. Source MDL/render cells, props, actors, doors, furniture,
  story content, exterior machinery, decorative ribs, and hazards are all zero.
- Root cause of the prior hovering roofs, giant walls, and exterior clutter: the
  old path combined source render-mesh voxelization with generated walkmesh
  shells/dressing, so exterior machinery, decorative slabs, layered roofs, and
  boundary artifacts accumulated. Topology-only mode never consumes render cells.
- Floor cleanup closes console/furniture collision omissions, fills enclosed
  cavities, then expands the footprint only to a global 0.5 m construction grid.
  This removed the bridge's false interior pillars and the 1/8 m comb of wall
  fins without convex-hulling curved corridors.
- Lighting uses 353 world-aligned, evenly spaced, flush ceiling panels. Hidden
  glow connectors and hanging bezels were both rejected: the former made a room
  one ceiling-sized area source and left vertical walls black; the latter cast
  giant angular shadows. The current templates contain 3,793 visible glow cells,
  zero conduit cells, and zero housing cells. At the corridor pose the runtime
  registered 336 sources, uploaded the nearest 32 with stable spatial selection,
  and rendered an evenly lit corridor.
- Live Release evidence: MCP `build_project {config: Release}` succeeded; 42/42
  focused importer contracts pass; `/api/world/validate` returns zero errors and
  zero warnings. At `(47,32.1,20)`, yaw 90, pitch -3, timing was about 82.4 FPS,
  11.54 ms GPU. Review captures are
  `screenshots/screenshot_20261204_233833_512.png` (corridor),
  `screenshots/screenshot_20261204_233822_694.png` (bridge), and
  `screenshots/screenshot_20261204_233845_344.png` (sealed top view).
- The accepted state was explicitly saved on 2026-12-05: 24 PXF3 chunks,
  643,835 encoded bytes, zero save errors. A stopped-process copy of the complete
  project, including the consistent SQLite DB/WAL pair, is at
  `<kotor-private-dir>\backups\EndarSpireTopologyStudy-ACCEPTED-STRUCTURE-20261205`.
  Its `game.json` SHA-256 is
  `FC7694A8702A5DCFB9E6B67FB781B1A0E5844C857202CFE7E77A834A8761B31A`; the
  private manifest SHA-256 is
  `96CE08ADFF1A34BC2CBE08FE5EF9B02A15D9430DCF738C4A5362ED93238F9E39`.
  A cold restart reloaded the saved project with 30 visible chunks / 3,454 faces
  at the entry view and the same 336 registered / 32 uploaded lights.
- The Release editor is intentionally left running on port 8090 at the validated
  cold-start entry pose; `screenshots/screenshot_20261204_234418_584.png` is the
  post-restart view. Earlier scratch candidates and DBs are recoverable under
  `<kotor-private-dir>\backups` and the project's `worlds` directory.
  A cold restart now begins at the real module entry at eye height instead of
  inside the roof. Treat this saved project and backup as the accepted baseline;
  future critique-driven work must be a recoverable local transaction.
- Remaining scope is explicit: this pass is structural only. It has not restored
  doors, furniture, gameplay, actors, third-person play, story, audio, combat, or
  a standalone package, so the production smoke contract is not applicable yet.

### Ship-wide centered fixtures (accepted pattern applied and saved)

- P1 and P2 were rolled back before their engine-lighting rebuilds. P3 was
  committed and then durably rolled back after the user rejected solid strips;
  P4 was rolled back while still an unsaved preview. No solid strip remains.
- The accepted P5 transaction `endar_visible_centered_fixtures_p5` replaced the
  test corridor's offset lights with six disconnected 7x4 panels at world-fine
  `z=164..167`, centered on `x={176,208,240,272,304,336}` at a 32-cell / 4 m
  cadence. It changed 322 lighting cells, was committed successfully, saved two
  chunks / 68,574 bytes, and retains its durable rollback snapshot.
- Before broad propagation, the stopped project was copied to
  `<kotor-private-dir>\backups\EndarSpireTopologyStudy-before-all-centered-fixtures-20261205-143809`
  (49 files, 7,363,644 bytes). This is the direct recovery point for the
  ship-wide fixture pass.
- `tools/kotor/center_kotor_fixtures.py` performs the broad update without structural
  regeneration. It decompresses the existing grid-8 records for analysis,
  derives corridor direction from the local Steel footprint (not the old
  room-wide panel orientation), maps edge rows onto straight symmetric lanes,
  changes only old `glow` records to `MetalCeiling`, and appends new late
  `glow` overrides. Wide rooms retain several symmetric rows. Four focused
  contracts in `tests/kotor/test_center_kotor_fixtures.py` pass.
- All 19 project-local room templates now converge to 174 separate rectangular
  fixtures with zero unsupported placements and zero remaining near-duplicate
  joins. The reviewed corridor reproduces P5 exactly. Project boot then
  restamped those edited templates over the existing world, proving that the
  result survives the normal load path; no room, wall, floor, or ceiling was
  regenerated.
- Live Release evidence after six seconds of GI settling is
  `screenshots/screenshot_20261205_144906_663.png` at the fixed corridor pose
  `(44.287,32.296,20.940)`, yaw `-175.8`, and
  `screenshots/screenshot_20261205_144944_066.png` at the earlier wider-room
  pose `(34,34,151)`, yaw `90`. Both show distinct visible ceiling fixtures,
  not continuous strips.
- The restamped world was explicitly saved dirty-only: 17 chunks / 605,063
  encoded bytes. Runtime diagnostics report 174 grouped area-point emitters,
  336 registered point records, 32 uploaded, and 304 dropped. The authored
  layout is now correct and source continuity is improved, but the renderer's
  32-upload limit remains an engine constraint rather than a content-layout
  problem. Do not hide that limitation by deleting required fixtures.

#### Critical visual-QA failure found immediately afterward

- Do **not** treat the ship-wide pass above as visually accepted. At the user's
  unchanged pose `(28.657,33.086,92.024)`, yaw `-80.700`, pitch `-0.800`,
  `screenshots/screenshot_20261205_145531_895.png` shows two structural defects
  in one frame: the deliberately doubled ceiling planes and an unclosed ceiling
  height transition that exposes the black inter-ceiling void.
- This is inherited topology-import structure, not a second set of lights. All
  19 templates contain a lower ceiling and a second `MetalCeiling` cap two fine
  Y cells above it, leaving one empty 1/8 m layer. Every `glow` record is on the
  lower layer; there are zero upper-cap glow records, so lighting demand is not
  doubled. The redundant cap is still wasted geometry and becomes visible at
  joins.
- The exact visible transition is `m01aa_06b` at world-fine ceiling Y 280/282
  against `m01aa_05a` at Y 269/271: an 11-cell / 1.375 m height difference.
  Their horizontal caps overlap at Z 692..695, but there is no vertical closure
  between the low and high ceilings, so the higher interior sees into the dark
  void above the lower room. This is not a valid spacecraft pressure-hull join.
- The failed check was procedural: validation counted fixtures, verified
  template convergence, and inspected two chosen views, but did not perform a
  ceiling-layer census, pressure-hull continuity audit, or full route walk.
  Before any acceptance claim, remove the redundant visible cap strategy,
  author a single interior ceiling surface, seal every height transition with a
  vertical bulkhead/soffit, and inspect the complete traversable route from
  player height. Make that work as a bounded, recoverable structural patch;
  preserve the pre-lighting backup named above.

#### P7 single-ceiling ramp preview was rejected and rolled back

- P6 was a first local experiment that removed the redundant caps and sealed
  the 1.375 m transition with one vertical soffit. It was rejected internally
  as too heavy, rolled back exactly, and its two restored dirty chunks were
  saved back to their original hashes before beginning P7.
- Transaction `endar_ramp_single_ceiling_p7` was bounded
  to world-fine `(190,269,650)..(276,283,870)`. Its durable before-snapshot is
  `__patch_endar_ramp_single_ceiling_p7_before`.
- P7 replaces the flat doubled shell only in the `m01aa_06b` rising connector:
  one ceiling follows the real floor at a constant 24 fine cells / 3 m of
  clearance, the four existing panels move onto that surface, neighboring
  `m01aa_05a` and `m01aa_06a` lose their redundant upper caps within the local
  bounds, and boundary walls are trimmed to the remaining ceiling. Both joins
  therefore meet at the same elevation without an exposed void.
- The preview changes 26,843 cells but removes 13,820 net occupied voxels from
  the bounded region. It remains at 174 grouped area emitters; registered point
  records fell from 336 to 330 and the renderer still uploads 32. The exact
  unchanged-camera comparison is the failed baseline
  `screenshots/screenshot_20261205_145531_895.png` versus P7
  `screenshots/screenshot_20261205_151100_370.png`.
- P7 was structurally coherent and efficient, but it was **not visually
  accepted**: the legitimate 1/8 m rise in the floor produced repeated dark
  riser lips on the ceiling that were too noisy for the intended clean canvas.
  More importantly, the user moved to `(29.671,33.800,65.945)`, yaw `100.800`,
  pitch `-11.600`, outside P7's Z bounds and immediately saw the untouched
  double cap at the entrance of `m01aa_05a`; evidence is
  `screenshots/screenshot_20261205_161919_697.png`. This exposed a process
  failure: a global structural invariant had been treated as a local visual
  experiment, while progress language implied the level problem was addressed.
- P7 was rolled back exactly (26,843 cells restored) and the four restored dirty
  chunks were saved back to their prior blob hashes. There is no open patch.
  Do not repeat another local ceiling experiment until a whole-project audit
  defines and mechanically verifies the global invariant: exactly one authored
  ceiling surface per interior X/Z column, no upper cap, no exposed void at any
  room join, no ceiling/wall cells above the retained hull unless explicitly
  classified, and a full-route camera review after the invariant passes.

#### Ship-wide single-ceiling invariant completed and cold-reloaded

- The local experiments above were replaced by a deterministic global pass.
  `tools/kotor/kotor_structure_audit.py` audits every project-local room template and
  every room contact, removes upper caps and boundary-wall overbuild, removes
  cross-room ceilings stacked at different world elevations, and adds only the
  minimal closure cells required at unequal-height joins. The topology
  generator now emits one ceiling and stops its walls at that ceiling, so a
  future import cannot recreate the defect.
- The initial whole-project census found 196,976 redundant cap cells, 16,382
  wall cells above the retained ceiling, 2,016 stacked cross-room ceiling
  columns, and ten unequal-height contacts. Only 556 minimal join-closure cells
  were required. The final authoritative template union is 594,476 occupied
  fine cells, down from 806,178 in the accepted doubled-shell baseline.
- The transform wrote all 19 templates, then a second overlap correction wrote
  six affected templates. Recovery copies are
  `<kotor-private-dir>\backups\EndarSpireTopologyStudy-before-single-ceiling-20261205-201316`
  and
  `<kotor-private-dir>\backups\EndarSpireTopologyStudy-before-overlap-cleanup-20261205-201622`.
- Live synchronization used persistent transaction
  `endar_global_single_ceiling_v1` over the exact ceiling band. Its preview
  accepted 212,790 cell edits with zero clipping and zero verification
  mismatches, then committed 15 chunks / 415,160 bytes while retaining snapshot
  `__patch_endar_global_single_ceiling_v1_before` for durable rollback.
- A cold restart loaded exactly 594,476 fine voxels, matching the authoritative
  template union. The post-restart audit reports zero redundant caps, zero
  wall overbuild, zero stacked ceiling columns, zero missing closure cells, and
  a zero-cell idempotent plan. Forty live views were checked: the two prior
  failure poses plus both directions in all 19 rooms. Contact sheets are
  `screenshots/endar_live_route_review_1_20261205.png` and
  `screenshots/endar_live_route_review_2_20261205.png`; the final restored user
  view is `screenshots/screenshot_20261205_202513_421.png`.
- The Release editor is left running on port 8090 at the user's pre-change
  camera `(29.671,33.800,65.945)`, yaw `100.800`, pitch `-11.600`. The single
  ceiling shell is now the saved baseline. Irregular walkmesh-derived wall
  silhouettes and material/lighting polish remain separate future design work.

### 2026-12-05 measured interior-lighting diagnosis

Resolution update: the engine session consumed and archived both feedback
items. VoxFound face flags now preserve emissive materials on every orientation;
native density-8 light occupancy, reduced receiver bias, and bounded area-light
visibility replace the faulty 8-to-9 resampling path. The measurements below are
kept as provenance for the remaining content/material work, not as open engine
claims.

A later 2026-12-05 engine pass also resolved the black-ceiling component: each
refreshed ambient probe may inject a bounded, occupancy-tested diffuse share from
its strongest local point/area source. The new Release P3 captures above verify
that behavior in the actual project. The polished structural materials and the
331-to-32 source oversubscription remain content work.

- The user's review pose near `(29,32,63)` is not inside the local prototype
  above; it shows the unchanged generated fixtures. `build_topology_ship_room`
  places them at world-aligned tile centres and chooses the nearest valid roof
  cell. It does not compute a corridor medial axis, so panels drift toward walls
  in curved, diagonal, narrow, and irregular runs. This is an importer/content
  placement defect, not evidence that the centered prototype was propagated.
- Runtime census at that pose is 331 registered / 32 uploaded / 299 dropped
  point lights. The nearest-source selector has fade and hysteresis, but the
  illumination set still changes with camera position. The project currently
  uses authored exposure 8, AgX, GI enabled, and bloom disabled. The local
  prototype reduced only six sources to one; it cannot solve the remaining 331
  sources without a deliberate room-by-room conversion or authored circuits.
- All structural surfaces currently use highly metallic materials: `Steel`
  floor is metallic 0.85 / roughness 0.35; `Metal` walls and `MetalCeiling` are
  metallic 0.8 / roughness 0.4. The white stripe down the floor remains in
  debug mode 17 with local-light occupancy visibility bypassed, proving it is a
  view-dependent polished-metal specular highlight rather than light leaking
  through geometry. Painted/coated interior materials need their own less
  metallic, rougher treatment instead of weapon-grade Steel everywhere.
- Debug mode 15 (ambient + directional only) is almost black at the exact pose;
  mode 16 adds the local lights and reproduces the bright corner shapes. Mode 17
  keeps the same local-light BRDF but bypasses `phxLightVisibility`: the jagged
  and triangular wall/ceiling-corner discontinuities change or disappear. This
  isolates a real local-light occupancy/visibility artifact, separate from the
  floor's specular streak. Evidence:
  `screenshots/screenshot_20261205_101009_925.png` (mode 15),
  `screenshots/screenshot_20261205_101011_478.png` (mode 16), and
  `screenshots/screenshot_20261205_101102_696.png` (mode 17).
- Engine lead for the visibility artifact: the project geometry is authored at
  1/8 m, while `VoxelLightOccupancy` stores a 9-per-metre grid populated through
  the 8-to-9 resampler. `phxLightVisibility` then uses a fixed 2/9 m receiver
  offset and trims the target using the measured emitter run. Inspect that
  conversion/bias/endpoint combination for flush ceiling emitters beside thin
  corners. The A/B proves the subsystem; it does not yet prove which line is
  responsible.
- The ceiling stays dark for an additional reason: the old coloured block-light
  fill is explicitly zero, and the forward local lights do not feed the GI probe
  field. A flush downward ceiling emitter directly lights floors and facing
  walls but cannot bounce light back onto its own coplanar ceiling. Bloom is also
  authored off, while the `glow` underside itself is not visibly self-lit. The
  engine needs a legible emissive surface plus a controlled indirect/baseline
  interior-lighting solution; exposure alone will only amplify the artifacts.

## 2026-12-03 authoritative Endar Spire status

Use this section when it conflicts with older historical package/status text
below. The engine feature register KES-F01-KES-F16 is implemented and automated;
the older claim that F04-F11 is still open is obsolete.

- Clean private candidate: `<kotor-private-dir>\dist\EndarSpireGame-final-v25`.
  It contains 942 files and was not mutated by the probes (production smoke and
  full playthrough used isolated copies). SHA-256: executable
  `1D99EE37B7B26D43A13F66CF7A03C2C7EA41B671B67CAA6A2F1286D9B6301F4E`,
  `game.json` `63D33FBE1D9C0FCE60698BE17021A976F13A832E293BFB1A4E2F681B43115173`,
  world DB `6AC3C18E4E90EB414F7816891EBA8A1004348999E9BF416906BF3D889539302F`,
  atlas manifest `0DB3AB1081E889239022DC7D03764F5C676D458A289F280372600C44333E45DC`,
  packaged humanoid animation
  `A675C5F914C0A26ADA8792F4F5FC25B5A52B0AD6C78DCF3980B9A4734EBBD0FC`.
- Current app-first replacement workspace:
  `<phyxel-projects-dir>\EndarSpireStructuralApp`. This is
  the authoritative structural authoring project going forward; do not use the
  earlier CLI scaffold at `<kotor-private-dir>\EndarSpireStructural`
  or the failed app specimen `...\PhyxelProjects\EndarSpireStructural` as the
  replacement. The real editor created this project and its `game.json`. The
  generic durability-test corridor has been removed. The saved world now joins
  seven source-measured shells at their measured placements: `m01aa_01a`,
  `m01aa_02a`, `m01aa_03a`, `m01aa_04a`, `m01aa_10`, `m01aa_05a`, and
  `m01aa_06b`. It contains about 607,256 occupied fine voxels, no furniture,
  props, NPCs, or doors, and persists as 15 PXF3 chunks (789,741 compressed
  bytes). The starting-room roof was sealed with 1,171 missing cells. All seven
  shells use 32 total visible Steel-bordered white ceiling fixtures; all source
  colored emitters were neutralized because they consumed ten arbitrary light
  slots and recreated the user's random-light complaint. That saved DB is
  historical content evidence; importer v78/cache73 supersedes its fixture
  workaround and seals the former `m01aa_05a`/`m01aa_10` east wedge. Regenerate
  through v78 before expanding the authored slice.
- Safe private KOTOR placeholders are enabled in v25: 22 validated WAVs, 14
  catalog events, 12 authored uses, manifest SHA-256
  `F8E6785EC991FC35FEFDAF5DF9DD5E2214751CED6D54B24A286AE01D9A91C3F3`.
  The user confirmed the corrected audio sounds good. Regenerating `game.json`
  with the importer can remove the private actions; rerun
  `tools/kotor/kotor_private_audio.py ... --enable-playback` after regeneration and
  before production. Never commit or redistribute these private files.
- Current automation passes: 131 focused Python contracts; 46 focused Release
  native tests; MCP Release build; strict Release production/pre-bake/cache
  validation; isolated standalone smoke on port 18244; exact-package loot
  persistence and party-command probes on the v23 validation specimen; and the
  complete isolated v25 playthrough on port 18254. The final playthrough looted
  and equipped the fine-voxel sword, killed 2+5 enemies through normal combat
  input, proved lit/tracking blaster fire and both emissive energy blades,
  completed the Trask/Bandon timeline, completed all eight objectives, observed
  launch audio, reached victory, and exited without force.
- Private screenshot evidence is in
  `<kotor-private-dir>\evidence\v25`. The previous raised/off-side
  sword pose was traced to `carry_1h` being authored from an attack wind-up;
  v25 uses a seven-bone relaxed layer with a downward blade and the screenshots
  show the hand resting at the side. The revised pod camera clearly frames the
  seated actor's upper body. Checklist 1.4 in
  `docs/kotor/EndarSpireManualAcceptance.md` was subsequently run by
  the user and **failed**. The human report found undiscoverable inventory/menu
  controls, no minimap or combat HUD, literal ImGui loot UI, failed final-combat
  staging/AI, weak combat readability, truncated/out-of-order narrative beats,
  an unclear escape-pod interaction, inappropriate hinged doors, dark/popping
  and arbitrarily placed lights, and level geometry/dressing that does not
  resemble the remembered Endar Spire closely enough. Treat v25 as an archived
  systems specimen, not a player-ready candidate.
- KES-F17 and KES-F18 are implemented: ordinary walks and automatic combat
  approaches have bounded replans, route-distance guards, and readable terminal
  reasons; audio exposes bounded event/voice lifecycle telemetry and applies
  Voice-driven music/ambience duck/release policy on top of native loops and
  crossfades. KES-F19 is also resolved: app-created Empty projects now carry a
  complete boot definition, persistent VoxFound edits reopen byte-identically,
  background clear uses the authoritative edit path, debug panels reset, and
  the launcher defers global template loading. A second real-app acceptance run
  created `EndarSpireStructuralApp` through the launcher/API surface, authored
  an 823,296-fine-voxel corridor live, cleared and restored 7,680 voxels, saved
  two PXF3 chunks, shut down normally, and reloaded the same two chunks and
  823,296 voxels with no decode errors. The matched editor view survived the
  cold restart and Item Equipper remained closed. `tools/kotor/probe_kotor_playthrough.py` now uses bounded ordinary
  movement/replans and trigger-condition arrival; it never substitutes test
  damage or teleportation.
- KES-F20 is resolved at the reusable editor/API level. Direct project startup
  defers the global template catalog unless content needs it; fixed Empty
  regions instantiate sparse air chunks before saved PXF3 overlays; projects
  with no NPCs defer navigation until a path consumer exists. Engine status now
  exposes boot phase/progress/readiness/command acceptance, and synchronous API
  commands atomically race dispatch against expiry so a caller cannot receive a
  timeout and then have its stale edit/camera request execute. The real 32-chunk
  project completed its world build/switch in 3.36 seconds while restoring all
  three saved chunks; focused lifecycle/sparse-region tests and the MCP build pass.
- KES-F21 is resolved. The importer preserves classified door-anchor portals and
  seals every other uncovered floor edge with a post-clearance Metal interior
  proxy. Shared-face-connected same-colour/intensity emitters group across
  parent-cube and chunk boundaries into one bounded area source; GPU shading uses
  the closest point on its bounds. Importer v78/cache73 assigns one deterministic
  dominant ceiling rail per room by default, with an explicit multi-band override,
  and neutralizes decorative coloured emitters. A clean full `end_m01aa` import
  placed all 14 generated templates for its 15 room records and measured 14
  registered / 14 uploaded / 0 dropped lights (13 grouped area sources). Visual
  validation retained the door portal and showed the former 05a/10 east wedge
  sealed. The clean import also exposed and fixed empty authored chunks lacking
  border-mask storage on their first cross-chunk edit.
- KES-F22 is resolved. Standard editor and standalone diagnostics now count
  switched-preview ranges/faces and report registered/uploaded/dropped/grouped
  lights; the MDI path updates the same counters. Dry authored worlds skip both
  record-tile probing and the far WaterSkin walk until authoritative water or a
  generator source exists (about 0.025 ms in the matched Release scene). Point
  and spot shading evaluates the exact BRDF before occupancy visibility and skips
  only an aggregate-safe `1 / (255 * lightCount)` contribution. At the identical
  isolated worst pose `(27, 31.8, 68.5)`, yaw 90, pitch -2, Release improved from
  58.6 FPS average to 69.2 average / 65.0 minimum: 14.46 ms CPU, 14.28 ms GPU
  history, 6.88 ms VoxFound preview, and 4.35 ms GI. Matched-image change was
  0.477/255 mean (p95 2, p99 3; 0.15% of pixels above 8/255). The required MCP
  Debug reconfigure/build, 41 focused native tests, 36 importer tests, and current
  117-shader manifest all pass.
- KES-F23 is resolved. Complete-definition hosts now provide an explicit
  definition directory and project/package-local grid-8 root; importer v79 also
  emits each room's definition-relative template path. All editor load routes
  pass the live door manager. Missing optional door dependencies or failed
  switched templates are reported as `partial` with warnings/skipped sections
  instead of aborting later independent content or looking complete. A fresh
  editor project launched from the repository CWD placed all 57 structures,
  including 14 private project-local rooms, registered two doors, retained the
  player/four NPCs/four triggers, reached readiness, and shut down orderly. The
  MCP Debug build plus 42 loader, 36 importer, and 13 generator tests pass.
- The 2026-12-04 lighting follow-up is live in the editor project
  `EndarSpireLightingStudy`. The complete 14-room structural import reports 14
  registered / 14 uploaded / 0 dropped emitters, 13 of them grouped area rails,
  with zero selection churn. Voxel area lights now sample half an occupancy cell
  inside their emitter bounds instead of self-shadowing on the exact solid AABB,
  and local point/spot radiance restores the `pi` brightness lost when Lambert
  normalization was introduced. At the fixed `(27, 31.8, 68.5)`, yaw 90,
  pitch -2 corridor pose the final corrected, intentionally moody view averaged
  62.53 FPS over 10 settled Release samples (60.09 minimum, 15.87 ms average
  GPU). The same safe area-source sampling is shared by opaque voxels,
  characters, glass, foliage, grass, and coarse leaf mass so actors do not go
  dark near the ends of a rail.
  The MCP Release build, full shader build, and 117-shader manifest check pass.
  Keep the performance delta visible: the previously dim build averaged about
  69 FPS here because more fragments were incorrectly dark or discarded.

- **Rejected ceiling/sky experiment and recovery (2026-12-04; do not use v88
  as the accepted world baseline):** importer v88/cache82 recognizes
  same-height floor owned by an adjacent module room as a seamless `room_join`.
  The user's marked 43-cell `m01aa_05a`/`m01aa_09` edge is no longer sealed by
  a false bulkhead. Its experiment replaced high source fragments with one planar roof
  per room while preserving their horizontal footprint, so bridge/control-room
  bays remain covered without the old noisy stepped ceiling. It emits 4 m-cadence
  3x3-fine-voxel ceiling panels inside 1.125 m non-emissive steel cassettes and
  keeps the efficient connected area-source circuit. Private output is
  `<kotor-private-dir>\endar_spire-kes-f32-v88`. Although its focused
  contracts pass, human review rejected the result: large areas of the ship were
  open to the sky and the ceiling presentation regressed. Do not regenerate or
  reapply this output.

  Recovery was performed in place without another importer run or world clear:
  the 14 already-cached v85 room templates were additively overlaid at their
  existing coordinates, restoring 302,470 covered/stable voxels, then the world
  was saved. The custom midnight/star block was removed from the project and the
  live sky reset; the project is back to paused midday. An upward inspection at
  the user's current position showed a covered ceiling. Treat the current world
  as a recovered editor state, not a clean v85 regeneration.

  The attempted space presentation exposed an engine gap: the authored celestial
  sky covers only the atmospheric upper hemisphere while the lower hemisphere
  remains black when an Empty world has no ground plane. A spacecraft needs a
  full-sphere space backdrop/skybox. This is recorded in `docs/feedback/inbox.md`.

  **Workflow rule from the user:** critique of one room, wall, ceiling, fixture,
  or visible region authorizes only an in-place editor patch to that target.
  Capture the current camera, edit the smallest voxel region, show the result,
  and wait for acceptance. Never rerun the whole importer, swap every room, or
  alter project-wide sky/lighting for a local critique. Take a recoverable
  snapshot before any broad operation and ask first if a broad change is truly
  necessary.
  The current structural study still contains only the 14 physical `end_m01aa`
  room templates. The five physical `end_m01ab` rooms are the next structural
  pass before furniture; adding them requires expanding the project region to
  x chunk 2 because their imported bounds reach approximately x=87.

  The iteration also proved three engine gaps; do not call them content-polish
  complete. Internal material faces expose the above-ceiling glow connector as
  a continuous rail. The rejected v88 cassettes did not solve fixture ownership;
  separated visible panels still require a non-rendered circuit ID/link.
  Exposure 10 improves legibility live but is not project-persistent.
  Battle flicker needs deterministic circuit modulation, not random per-frame
  intensity. These are recorded in `docs/feedback/inbox.md`. Correctly opening
  adjacent-room visibility also invalidates the old 62.53 FPS content gate:
  Release now averages 40.62 FPS (31.96 min, 25.40 ms GPU) at
  `(27,31.8,68.5)`, yaw 90, pitch -2, and 37.95 FPS (31.91 min, 27.67 ms GPU)
  at the user's marked wall pose. Interior portal visibility/occlusion is open;
  never recover the old number by restoring the false wall, darkening the room,
  or dropping fixtures. The editor is intentionally left running on PID 7632,
  port 8090, exposure 10, at the user's restored current pose near
  `(43.42,31.89,69.38)` for review.

### Final objective audit for v25

| Requested outcome | Authoritative v25 evidence | Status |
|---|---|---|
| Playable voxel Endar Spire opening slice | Strict Release package, 30 persisted world chunks, eight completed story objectives, menu-to-victory isolated playthrough | Automated PASS |
| Visible player and moving third-person camera | `game.json` declares `mode: third_person`; smoke and full playthrough report visible owner alpha 1.0, 4.157 m trailing camera, movement, orbit/fade/recovery | Automated PASS |
| Door interaction remains player-owned and safe | Three packaged doors; ordinary input opened each; manual bulkheads default `npcAutoOpen` false; native traversal/sweep tests pass | Automated PASS; human repeated-sweep feel pending |
| Stable target/focus when companion overlaps | Unified stable selection, Tab/Shift+Tab cycle/lock and Backspace clear are implemented; exact-package door/loot probes operated the selected identity | Automated PASS; UI clarity pending |
| Opening KOTOR-style loot beat | Packaged `opening_footlocker` contains one `short_sword` and two `health_potion`s; loot/equip/persistence probe and full playthrough pass | Automated PASS |
| Weapons use fine voxel scale | Packaged sword has 567 grid-81 fine voxels, pistol 975, and each energy blade 682; all render through held-item bone attachment | Automated PASS |
| Energy blades emit light | Blue and red blade definitions each carry one anchored light; cinematic runtime observed one light per held blade | Automated PASS |
| Safe comparison audio | 22 private normalized WAVs, 14 catalog events, 12 authored uses; audio manifest hash is fixed above; launch/firearm events observed at runtime; event/voice lifecycle telemetry and dialogue ducking are native | Automated PASS; human mix quality remains part of KES-F14 |
| Reusable gaps discovered in the final probes | KES-F17 navigation recovery, KES-F18 audio observability/policy, KES-F19 app-first authoring, KES-F20 interactive project open, KES-F21 shell sealing/grouped fixtures, KES-F22 diagnostics/dry-water/shader-cost work, and KES-F23 project-local definition assets are implemented and verified | F17-F23 resolved; fresh F21 assembled visual/light census, F22 matched Release performance, and F23 fresh-project load gates pass |
| Production standalone | 942-file clean package, strict dependency/atlas checks, pre-bake, isolated smoke, full isolated playthrough, no runtime settings/log/screenshot residue | Automated PASS |
| Player-facing temporal acceptance | The user launched the unchanged executable without `--test` and reported failures across navigation/AI, UI, combat, level fidelity, lighting, doors, dialogue/cinematics, and wayfinding | **FAIL — v25 is not player-ready** |

Do not call the demo finished/player-ready until a replacement build passes the
human KES-F14 checklist. V25 failed that decision and is retained only as
systems evidence; v24 and
the many v10-v23 names below are
historical evidence only.

For a coding agent picking up game development on Phyxel. It covers the engine's current state, how to drive it,
what game systems exist, and the traps that cost previous sessions days. Deeper references are linked; read
`CLAUDE.md` and `docs/AgentContext.md` first. They are the standing rules of this repo, and most of them apply to
any agent.

## 0. Critical worktree handoff — do not start from the branch alone

- The workspace is `G:\Github\phyxel-matsimb-lab` on local branch
  `feat/matsim-lab` at `10fefa7eab6966a8061b70a263d4930d73459097`.
  That commit exactly matches `origin/feat/matsim-lab`, but this is **not**
  `origin/main`. As checked on 2026-12-01, the two committed tips are one commit
  ahead/one behind each other (`origin/main` = `b751a1af`).
- The Endar Spire study and its engine changes are **not committed, staged, or
  pushed**. They exist only among a large set of modified and untracked files in
  this local working tree. A fresh clone, a checkout of `feat/matsim-lab`, or a
  reset/clean will not contain the work. Do not switch branches, reset, clean,
  stash, or overwrite this worktree as a setup step.
- The private purchased-game input is `<kotor-install-dir>`. Deterministic private
  importer output is under `<kotor-private-dir>\endar_spire`; the
  generated C++ game project is `<kotor-private-dir>\EndarSpireGame`;
  the current clean candidate is
  `<kotor-private-dir>\dist\EndarSpireGame-final-v25\EndarSpireGame.exe`.
  Older `kes-f*`, `v10-v24`, and `fixed-audio` directories are historical
  evidence only. None of these private/generated paths belongs in git.
- Private comparison audio is installed under
  `<kotor-private-dir>\EndarSpireGame\resources\sounds\kotor_private`.
  `tools/kotor/kotor_private_audio.py` resolves module dialogue voices, music,
  ambience, and SFX from the user's installation, transcodes them to PCM WAV,
  records source hashes, and marks every file `redistributable: false`.
  `tools/package_game.py` merges this project-local catalog overlay without
  replacing built-in engine events. Never copy these assets into the repository
  or share the resulting private package.
- **Audio safety incident, 2026-12-01:** the first importer incorrectly let
  FFmpeg consume KOTOR-obfuscated dialogue/music as ordinary PCM. It produced
  near-full-scale broadband static and was exposed at excessive event gains.
  The package executable is quarantined. The importer now always deobfuscates
  with PyKotor first, normalizes to `I=-24`, caps true peak at `-8 dBTP`, runs a
  PCM peak/RMS/zero-crossing rejection gate, and uses event gains of 0.08-0.20.
  Playback wiring is opt-in via `--enable-playback`. It was explicitly enabled
  for the corrected package after a safe, audio-unwired production smoke passed.
  Corrected files passed numerical validation, and the user later confirmed in
  a packaged playtest that the audio sounds good. The 50 stale/build/smoke
  executable copies previously
  quarantined with an `UNSAFE_AUDIO_DISABLED` suffix were permanently deleted
  at the user's request. The corrected catalog is now enabled in v25, which
  passed isolated smoke and the complete runtime playthrough.
- Read `docs/kotor/KotorEndarSpireStudy.md` before changing the game. Its feature
  register is authoritative. KES-F01-KES-F19 have reusable implementations and
  automation. Human KES-F14 review still gates visible/player-feel claims, and
  v25 screenshot review confirms the sword-pose and launch-composition fixes.
  KES-F17 through KES-F23 now have reusable implementations and focused automated
  proof. KES-F21 also has fresh assembled visual/light-census acceptance, and
  KES-F22 has matched worst-case Release proof above the 60 FPS target. KES-F23
  has a fresh app-created project/open/load proof with project-local private rooms.
- A new agent session must use this exact existing workspace, begin with
  `git status --short --branch`, preserve unrelated dirty work, and reproduce
  the relevant open feature before implementing a fix. State/API success alone
  is not visual or player-experience acceptance; KES-F14 requires a manual
  packaged-build checklist alongside automation.

### Historical concurrent-session boundary (2026-12-01)

This section records the ownership split used by the earlier parallel sessions;
it is not a claim that another session remains active. Sessions share
the filesystem immediately; there is no merge boundary between them. Before
editing, each session must inspect `git status`, state which feature and files it
owns, and avoid every path owned by the other session. Never run a formatter or
generator across files another session owns.

The continuing Endar Spire/game-fix session owns these areas until it explicitly
releases them:

- KES-F12 door behavior and safety: `DoorManager.*`, door traversal/interaction
  wiring, its focused tests, and generated-game door code;
- KES-F13 player-held weapon pose: `CharacterHeldItem.*`, shared held-item grip
  code and focused tests;
- KES-F08 visible light popping: `LightManager.*`, emissive-light selection and
  focused tests;
- private KOTOR audio placeholder analysis/import and game wiring:
  `tools/kotor/kotor_import.py`, KOTOR probe/tests, package dependency work, and
  everything below `<kotor-private-dir>`;
- `docs/kotor/KotorEndarSpireStudy.md` while those findings are reconciled.

The ownership split below is expired; do not infer that another session is
still active from it. New work should use the current register: KES-F01-F19 are
implemented at the reusable engine level, while the KES-F14 human temporal gate is open.

Copy/paste start prompt for the new session:

```text
Work in the existing dirty workspace G:\Github\phyxel-matsimb-lab.
Do not checkout, reset, clean, stash, switch branches, or overwrite changes.
Start with `git status --short --branch`, then read AGENTS.md, CLAUDE.md,
docs/kotor/EndarSpireHandoff.md, and docs/kotor/KotorEndarSpireStudy.md completely.

The committed branch is feat/matsim-lab at 10fefa7e, but all Endar Spire work
is uncommitted in this exact working tree. Preserve unrelated changes.

The prior cross-session ownership split has expired. KES-F01-KES-F20 have
reusable implementations and focused automation. Choose a specific failed row
from the KES-F14 human checklist. V25 automated/still review already resolves
the earlier raised sword and obstructed pod-shot findings.
Before editing, reproduce the selected issue and report the exact files you
expect to own.
Implement reusable engine behavior with focused tests; do not add a KOTOR-only
content workaround and do not claim player readiness from API state alone.
```

Current in-progress status: KES-F12 has an implemented opt-in `npcAutoOpen`
policy (ordinary manual doors reject follower traversal requests), and moving
leaves temporarily stop blocking characters so they cannot sweep-pin the
player. All seven focused `DoorTraversalTest.*` cases pass. The MCP Release
engine build passes, and `tools/produce_game.py` rebuilt, packaged, and passed
the required standalone smoke test against the exact private package on
2026-12-01 (third-person owner visible, movement injected, clean shutdown).
That generic smoke test does not perform the reported normal door approach or
stand inside the leaf sweep. Exact packaged manual acceptance therefore still
gates calling KES-F12 fixed.

## 1. State of main

- **main = b751a1af** (2026-11-29): the voxel-foundation merge. The world is now the **switched 1/8 m voxel world**
  (`engine/src/core/voxfound/`, `VoxFoundWorld`). The old 32^3 Chunk store with cubes / subcubes / microcubes was
  deleted (steps D1-D4). Docs that describe "cube / subcube (1/3) / microcube (1/9)" chunk voxels are historical. The
  live grid is 8 voxels per metre (templates in `resources/templates_g8/`).
- Rollback point: tag `pre-voxfound-merge` = 52a3db4d. Undo with `git revert -m 1 b751a1af`.
- Merge record, every gate's evidence and the 7 accepted gaps: `docs/VoxFoundMerge.md` section 8. Read the gaps
  before building on blasts, grazing damage, runtime world reloads or TavernTest-style DB-overlay worlds.
- Branch `feat/matsim-lab` and `origin/main` both descend from `4ae49a07`, but
  their committed tips currently diverge by one commit each. MatSim (material /
  fluid lab) rode along. The uncommitted game work described in section 0 sits
  on top of the feature branch and is not represented by either tip.
- Water is **WaterCore** (`docs/WaterCore.md`, status in its section 0a). The old CA `WaterManager` is gone.

## 2. Build, run, test

- Windows, Visual Studio 2022, CMake (not on PATH: add
  `C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin`).
- Build: `cmake -B build -S .` then `cmake --build build --config Release --target phyxel`. **Use Release for any
  live or perf work.** Debug streams very slowly and looks like a hang.
- Shaders: `build_shaders.bat`. The `.spv` files are COMMITTED, and glslc does not track `#include`s, so always
  rebuild and commit them with any shader or include change. `python tools/shader_manifest.py --check` detects stale
  ones.
- Tests: `build/tests/Release/phyxel_tests.exe` (~4,480 unit) and
  `build/tests/integration/Release/phyxel_integration_tests.exe` (~265). Known failures on main: WaterCore's
  `GpuFlipBulkParityAndRunup`, `ShortWaveMatchesAllFine...`; `RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains`;
  `VoxFoundBridge8.PiersReachTheGroundOnALongSpan`. A few wall-clock guards (`VoxFoundBodyRest.F55c*`,
  `WorldReads.Cost`, the `VoxFoundBodySimGpu` F55 rows) flake under load: re-run them alone, never loosen them.
- Run: `build\editor\Release\phyxel.exe --project <projectDir> --port <port>`. Every engine gets its own port. Other
  sessions may run engines on the same machine, so stop only your own (filter by executable path).
- `phyxel.exe` cannot be relinked while it runs.

## 3. Driving the engine (HTTP API)

- Every engine hosts an HTTP API on its port (default 8090). The MCP server `scripts/mcp/phyxel_mcp_server.py` wraps
  it. Direct HTTP is more reliable than MCP for scripted work.
- API commands wait up to 5 s for the game loop; a frame slower than that times them out.
- Readiness: poll `GET /api/debug/load_state` until `settled: true`.
- Useful routes:
  - `/api/debug/engine_timing` (fps, `gpu_frame_ms`);
  - `/api/debug/gpu_timing?frames=N`;
  - `/api/debug/frame_pacing?frames=N` (per-scope main-loop timing; the VoxFound tick is scoped as `VoxFound/VF *`);
  - `/api/camera`;
  - `/api/screenshot`;
  - `/api/projects/open`;
  - `POST /api/debug/voxfound_preview {"stream_status":true}` (the switched world's region and streaming state).
- Perf: `tools/perf_harness.py` (Release, settle gate, pose read-back, ABBA A/B; it refuses a verdict below 8 pairs).
  Measure the A/A noise floor first. Tier lines: 30 / 60 / 120 fps (`docs/PerformanceTiers.md`).

## 4. Making a game project

- Projects live in `C:\Users\<you>\Documents\PhyxelProjects\<Name>` (game.json, engine.json, worlds/default.db).
  Scaffold with `tools/create_project.py` or the `phyxel` CLI (`tools/phyxel-cli`; per-project port + `.mcp.json`).
  Workflow: `docs/GameDevWorkflow.md`, `docs/GameCreationGuide.md`.
- **How a project boots on the switched world** (`VoxFoundWorld::defaultBootConfig`):
  - game.json `world` with `type` or `streaming: true` -> generated around the camera as a 4x2x4-chunk region that
    streams, with the DB's stored chunks overlaid;
  - no typed world -> the DB's stored chunks only (`source: world_db`).
  - A runtime definition load does NOT regenerate switched terrain (accepted gap 6).
- Multi-scene games: a `scenes` array (per-scene world DB, `transitionStyle`). Each scene save/load ends the last
  scene's streaming and boots the next. Since e988e22d a project open does the same (merge miss 7).
- Packaging: `python tools/produce_game.py <Name> --project-dir <dir> --output <dist>` builds Release, packages,
  launches and validates. A packaged game runs `--test [port]` to host a harness API subset (inject_input,
  get_screen_state, fire_trigger, engine_timing...) for scripted playthroughs on the shipped build. The standalone
  `/api/state` camera object includes the live rig mode (`first_person`, `third_person`, or `free`). Smoke applies an
  additional contract whenever that mode is `third_person`: injected input must move the player and a camera in the
  same horizontal direction, the horizontal boom must remain longer than 0.75 m, and the camera owner must be opaque,
  unhidden, and present in the main character pass. First-person/free-camera games keep the ordinary movement gate.

## 5. What exists for an RPG

- **Rules (D&D-style d20):** DiceSystem, CharacterAttributes, ProficiencySystem, CharacterSheet / Progression
  (data in `resources/classes`, `races`, `spells`, `rpg_items`, `loot_tables`, `monsters`), ActionEconomy,
  InitiativeTracker, AttackResolver (`engine/include/core/AttackResolver.h`), ConditionSystem (15 conditions),
  SpellResolver, RestSystem, EncounterBuilder, ReputationSystem, DialogueSkillCheck.
- **Party:** `core/Party.h`, `PartyHud.h`.
- **Combat:** CombatSystem (sphere / cone hits), turn-based (`start_combat`,
  `next_combat_turn`, `end_combat`). The local uncommitted worktree also contains
  `RealTimePlayerCombat`: target selection, bounded queued melee attacks,
  approach, authoritative attack resolution, and Space tactical pause, with
  packaged F-key proof. This code is not present in the branch commit or remote;
  party-member selection/queues and player-fired ranged combat remain open.
- **NPC / story:** NPCManager, NavGrid + A*, BehaviorTree / UtilityAI, DialogueSystem (`resources/dialogues`),
  StoryEngine (`engine/include/story/StoryEngine.h`), AIConversationService.
- **Gameplay:** Health / Respawn, Equipment (6 slots), inventory, ObjectiveTracker, CampaignJournal, DayNight,
  HazardSystem, MusicPlaylist, menus / HUD (`resources/ui`), doors (register / lock / toggle), triggers.
- **Characters:** `resources/animated_characters/*.anim`. New species: `tools/creature_forge/gen_creature.py`
  (spec -> rig); humanoid variants via `tools/anim_pipeline/derive_humanoid_variant.py`. The anim cache never
  invalidates, so restart after regenerating a rig. Model-space facing is +Z. Character appearances and their
  attachments/cluster parts accept normalized `roughness` and `metallic`; omitted values retain the legacy
  `0.5 / 0.0` response, and JSON cluster parts inherit the enclosing attachment values. Attachment shape
  `rounded` emits a fixed 21-cell 3x5x3 voxel ellipsoid in one animated bone group. `capsule` emits five
  symmetric tapered Y slices in one animated bone group for inexpensive contoured limbs. `faceted` emits five
  solid plus-shaped cross-sections (25 cells total), interpolating X/Z extent toward `tipScale` for tunics,
  armor, and body shells without cuboid corners. Like `tapered` and `cluster`, all are visual-only and must not
  be used as collision geometry.
- **Buildings / interiors:** the structure generator v2 (`POST /api/structure/build {"schema":"v2", "typology", "footprint":[w,d]}`;
  both fields are required, or you silently get a hall_house) plus settlements and WorldForge. Furnishing and items
  props exist. There is no ship / interior-deck typology: that would be new generator work.
- **Items:** fine-voxel items (`tools/gen_items.py`, `docs/FineVoxelItems.md`), spawned via `spawn_item`.
- **Destruction:** every break is GPU debris (`DamageSystem::spawnBreakDebris`). Switched-world blasts are calibrated
  to main at p = 2.25 (accepted gaps 1-2: extent differs at low / high energy; no graze damage stages drawn).
- **VFX / lights:** spawn_vfx, beams / projectiles / fields, point / spot lights, glow materials. Lighting model:
  `docs/LightingPipeline.md`. Update its section 0 + 9 with any lighting change.

## 6. Rules and traps (each cost real time)

- Verify at runtime, not by compiling: build -> launch -> settle -> trigger -> capture -> stop.
- A screenshot is not evidence on its own: cite the command and its raw result.
- Screenshot readback must be recorded against the currently acquired image
  before presentation. `RenderCoordinator` now copies the final HUD-composited
  frame into a per-frame host-visible buffer only in editor/test mode; do not
  reintroduce a command that transitions `m_lastImageIndex` after
  `vkQueuePresentKHR`. That invalid ownership caused screenshot-heavy Windows
  runs to hang later in `vkDeviceWaitIdle` during shutdown.
- Run red then green for every fix, with the prediction written first.
- Small test rigs: one variable, a control, settings stated.
- Never present hand-placed voxels as generator output. If a generator is wrong, fix the generator.
- Run live work on COPIES of user projects. Tools such as `water_world_debris_check.py` write into the real
  projects. `water_a2c_reload.py` kills ALL phyxel processes, so don't run it on a shared machine.
- Chunks must not be visible: appearance is a pure function of world position plus world state.
- Readings through the tonemap (exposure x8 + AgX) mislead. Use `POST /api/debug/tonemap {"curve":0}` for debug views.
- The repo is huge (docs/evidence ~430 MB). Gate tools rewrite PNG / JSONL evidence files. Don't commit those
  rewrites by accident.

## 7. Known gaps a game will hit

- The accepted merge gaps 1-7 (`docs/VoxFoundMerge.md` section 8).
- Combat: real-time-with-pause / queued actions are unconfirmed.
- No ship / interior typology in the structure generator.
- Character / grass sub-pixel speckle; T-junction cracks at greedy-merge borders.
- Packaged game logs three known errors (`Invalid world type: flat` on lower-case types, `humanoid.anim` missing from
  the package, `No terrain occupancy grids registered`). Not new; still worth fixing for a shipped game.

## 8. Where to look

`CLAUDE.md` · `docs/AgentContext.md` · `docs/VoxFoundMerge.md` · `docs/VoxelFoundationPlan.md` ·
`docs/FeatureDesignKeys.md` · `docs/GameCreationGuide.md` · `docs/GameDevWorkflow.md` · `docs/PerformanceTiers.md` ·
`docs/LightingPipeline.md` · `docs/WaterCore.md` · `docs/structure-generation/README.md` · `docs/Keybindings.md`
