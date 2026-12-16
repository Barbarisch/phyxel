# Water Core — the foundation for all future water work

> **2026-10-24: §30 is the plan of record - read it first.** The order: small-body water PHYSICS first (floating debris,
> disturbing the surface - track A, §30.4), then the moonshot LOOK (track B), each measured and fitted into the performance
> tiers (30 / 60 / 120 fps / above, [`PerformanceTiers.md`](PerformanceTiers.md)). Work outside the plan is logged with its
> reason in the drift log (§30.5). The "2 ms for all water" budget
> below is superseded.
>
> **2026-10-27: locality (§30.0b).** Where things happen decides what is simulated; distance from the camera decides cost and
> detail (ripples, kept GPU memory, wake pace, update rate); the camera never changes an outcome. Items L1-L5 in §30.4.
>
> **2026-12-13: canonical voxel lattice (§67).** Production simulated water is 1/8 m, matching the voxel foundation. This
> supersedes the older 1/9/power-of-three resolution policy in §2, §4.5 and the historical §26 ledger. Legacy saved pitches are
> accepted only to migrate their slept boxes; they are not a second production water model.
>
> **Status (2026-10-19): DESIGN OF RECORD and BUILD LEDGER, branch `feat/water-rethink`.** **Read §0a first** - one page:
> the goal, the scale model, what is signed off, the path to large water, the open items. **§27 is the plan for water at
> every scale** (simulated where it counts, cheap appearance elsewhere - the owner, 2026-10-19). §26 is the one water model
> and its build ledger; §1-§25 are the earlier design and ledgers; where a later section changed an earlier one, the later
> wins. Appendix A holds §0a's running log as it stood before 2026-10-19. `Water.md` is the reference for the OLD CA water
> that still runs in normal sessions (retired by §27 W4); `WaterRethink.md` is the 2026-10-07 stock-take. Standing rules:
> §0a.

---

## 0. The brief, restated (user, 2026-10-07/08)

1. **Small-scale function and feel are paramount.** Water flows, volume is respected, water shows
   visual signs of being disturbed by debris and characters, and it can be pushed, pumped, poured
   and removed.
2. **Small bodies are the core; large bodies sit on top of it.** Oceans, lakes and rivers are built
   from the same water, optimised where nothing moves, never the other way round.
3. **Water is a physical entity, never a universal level.** Digging down must never reveal a wavy
   sheet. Edits never create water. (Standing rule, repeated.) *Refined by item 8:* far and resting water may be DRAWN
   with cheap appearance motion, but it always EXISTS as recorded water - an amount, a level per column, real edges -
   so the rule still holds: no water where none was recorded, no level shared by bodies that are not connected.
4. **Shorelines of large bodies are probably small-scale.** (User's instinct; §8.3 agrees and says
   why.)
5. **Performance matters, but at small scale it should not be the constraint.** Measure, don't guess.
6. **What exists is reference, not a constraint.** Blow it away where something better is possible.
7. **Be slower, more thorough, far more detailed.** This document is the foundation for all future
   water work.
8. **Simulation where it counts, appearance elsewhere** (owner, 2026-10-19): *"we can never reasonably expect to have
   real simulated water at large lake or ocean level scales. the plan has to include methods that include simulation
   where it counts but cheap 'appearance' looking water."* The plan for it is §27.

---

## 0a. Where the water stands (updated 2026-12-13; the earlier page is in git history, its 2026-10-19 log is Appendix A)

**HANDOFF (2026-12-04):** the work is being handed to another tool. Start at [`WaterHandoff.md`](WaterHandoff.md) - what works, what is broken, how to test. Where this table and the owner's view of a clip disagree, the owner is right.

**The goal.** Water in the world that behaves physically where the player can touch it and looks right everywhere, from a
puddle to an ocean. **Nothing below is done unless the owner signed it off.** "Built" = in the code, not signed off.
The measured integration candidate lives on `feat/water-rethink`; the owner approved integrating that measured baseline into
`main` on 2026-12-12. Open items remain open after integration and require their own visual acceptance.

| # | Feature | What it is, in plain words | Status | Known defects today | The one clip |
|---|---|---|---|---|---|
| 1 | Pond | Small water simulated cell by cell (canonical 1/8 m): blasts shove it, debris falls in, it sloshes and settles flat; a pond that sleeps is still drawn as water | **SIGNED OFF** behavior (2026-10-09 .. 10-30: §19.8, §26, §32); 1/8 migration built and measured in §67 | the canonical migration still needs its final full-rate runtime clip gate | `water_core_m4/s32_look_side_by_side.mp4` |
| 2 | Splashes and floaters | A drop throws droplets; wood floats, rides the current, comes to rest | **SIGNED OFF** (2026-10-09 / 10-17; droplets cosmetic 51.11) | none recorded | `water_core_h1/current_floats_pond.mp4` |
| 3 | Ripples (near) | The simulated surface's small waves, drawn on the water near the viewer | **SIGNED OFF** (2026-10-11, §22.12) | none recorded | `water_core_e/facet_fix_before_after.mp4` |
| 4 | Wading, scene changes | A character slows in water and pushes a bow wave; water stays with its own world across scene loads | **SIGNED OFF** (2026-11-28, 58.6) | none recorded | `water_core_m4/sweep_a4_wade_v2_side_by_side.mp4`; scenes: `water_core_m4/sweep_a2i_scenes_v4.mp4` (the take the owner signed - v2 was the rejected one) |
| 5 | Lake patches | A splash on a big lake wakes only a small simulated patch around it, which goes back to sleep; a lake of any size costs the same | **SIGNED OFF** (S1-S4 2026-11-11; generated-lake disturbance/return result accepted 2026-12-12 after §66's measurement-driven corrections) | The 1/8 migration re-exposed a tile-addressing assumption; §67's exact gates are green. The migrated internal clip verifies returned-level appearance, but its 1.6 Hz unique cadence is not the final motion gate. | `water_demo/lake.mp4` |
| 6 | The record | All the lake, river and sea water nobody is touching, stored per 1 m column and drawn as the same surface as the pond | W1a **SIGNED OFF** (2026-10-20). A run's top is the water's LEVEL over part-sand ground (58.18 - the raised beach slab gone): **SIGNED OFF** with §60 (2026-12-01, `w60_walls_side_by_side.mp4` shows both) | the shore's water walls fixed by §60 (signed off); the engine's own water ledgers still count water as height (exact over whole cubes, off by the sand's share over part-sand ones) | `water_core_m4/w60_walls_side_by_side.mp4` (the owner, 2026-12-01, on the slab clip: "shows walls of water that look totally wrong" - it was made before §60) |
| 7 | The far skin | Distant water drawn cheaply, with no simulation and no per-column record, out to the horizon | S3 **SIGNED OFF** (2026-11-11). Built, not signed off: the launch-fill/moving-camera handoff fixes (§51.5-51.7, §58.4) | Focused camera flights at 40 and 120 m/s have zero motion holes and zero double-drawn points, but the owner has not yet seen the missing-segment complaint retested in a same-path clip. | none |
| 8 | Rivers and reaches | Generated rivers whose record carries a current; the stretch near the player simulated and following them; one ripple layer over the river | Level rivers' look **SIGNED OFF** (2026-11-14). Built, not signed off: flow, the following reach, the ripple layer (W5, §54); the stage falling downstream (58.5); the 0.35 drawn-ripple gain for the white rectangles (§58.12/§61, 2026-12-05) | The rejected demo clip is only 7.45 actual fps (§62.8) and cannot judge engine cadence; a hard capture-quality gate is now built. The toned river gain previously measured zero near-white pixels, but both the speckles/line and cadence need a clean-GPU same-camera clip and owner review. | `water_core_m4/w53_clip.mp4` |
| 9 | The sea and the shore band | The sea drawn to the horizon; a simulated band at the beach near the player whose swash runs up the sand and blends into the drawn swell | Sea to the horizon **SIGNED OFF** (W6.1, 2026-11-20). Built, not signed off: the shore band (W6.2), the drawn swell's ramp at the waterline (58.17), mean skin depth (§64), far-terrain underlay (§65.4), and continuous drawn foam/skin-depth attributes (§63.1) | The old clip still shows blocky foam, a bright handoff line and 4 m colour steps. The code paths producing those blocks are now smoothed without changing wet coverage, but a new same-camera Coast clip and owner review are still required. | `water_core_m4/w62b_clip.mp4` |
| 10 | Far ripple | Past the ripple layer's reach, a cheap moving texture carrying the water's own roughness, so ripples do not end in a hard change to still | **SIGNED OFF**, ON by default (2026-11-29) | none recorded | `water_core_m4/w58_seen_river_side_by_side.mp4` |
| 11 | Edge blend | The stored water's surface lifted to meet a simulated patch's edge so no line shows between them | **SIGNED OFF**, ON by default (2026-11-29) | the patch's inner level step of row 5 still shows | `water_core_m4/w58_seen_patch_side_by_side.mp4` |
| 12 | Water on the 1/8 m terrain | Water reads and simulates on the voxel foundation's real 1/8 m lattice | Ground reading **SIGNED OFF** (2026-12-01); canonical simulation migration built/measured in §67 | old slept metadata is migrated at load; full-rate migrated motion evidence remains open | `water_core_m4/w60_walls_side_by_side.mp4` |

**Evidence (2026-12-01, the owner's OK):** the water evidence folders keep only the clips this table points to and the ones the owner
signed off (28 files); the ~1,742 others - every older clip or image this plan cites - were removed from the branch and live in git
history (`git log --diff-filter=D -- docs/evidence/`).

**The owner's review (2026-12-01):** the table agreed - *"sweep_a2i_scenes_v4.mp4 looks good now. w60_walls_side_by_side.mp4 looks good now. lets figure out those last two things. other videos i didnt comment on look ok"*. "Those last two things": the river's low frame rate (row 8) and the shore band's edges (row 9) - the next work. Also seen in the demo tour (§61), logged: the lake patch's stair-stepped wave lines, the river's square white speckles, the beach foam's blocky squares.

**The demo (§61):** `docs/evidence/water_demo/water_demo_tour.mp4` - a pond, a lake patch waking and sleeping, a river, the sea at a beach,
with what each stop shows and the defects seen in it. Recorded 2026-12-01, **NOT signed off** - the owner (2026-12-03): "all the old issues seem to be present in them".

**Where the 2026-12-01 goal ended (2026-12-04):** the table agreed, the evidence cut, row 12 built and signed off, the demo recorded -
and the demo REJECTED: the lake level gap (row 5), the river stutter (row 8) and the beach foam / skin edges (row 9) are all still
there. §66's lake fix is now built and awaiting a clean-GPU clip/sign-off; open next after that: the river stutter (undiagnosed), then the shore. Track B (the
moonshot look) and track C (the tier tables, §57) wait.

**Standing rules:** no voxel ever floats up as if gravity were off, in any run, control or demo included (owner 2026-10-25; only a
material made to do that could, and none exists); small bodies first; one water model - the pond's - for everything simulated (a second kind of water needs
the owner's explicit, plainly-explained approval); appearance water draws recorded water and never moves or makes it; no
universal level; edits and digging never create water; ripples and splashes carry forward wherever water is simulated; always
tools to measure and tune current speed; measure, don't argue; nothing is done until the owner sees it in motion; look
decisions (thresholds, defaults) are the owner's; the order is §30's: small-body physics (track A), then the moonshot look
(track B), each fitted into the performance tiers (whole-frame numbers always); work outside the plan is logged with its
reason (§30.5); any `solver_*.comp` change passes `tools/debris_settle_bench.py`; GPU water
tests are in `phyxel_integration_tests`, run from the repo root with the bench engine stopped, on Release; separate runs
drift ~0.2 ms - compare costs only interleaved on the same water.

## 1. Principles (the invariants every later decision must satisfy)

| # | Principle | What it forbids | How it is checked |
|---|---|---|---|
| P1 | **Mass is the truth.** Every unit of water is a quantity of mass somewhere: in a simulated cell, a column span, or a body record. The world's total water is a number that only sources and sinks may change. | Levels without mass; water that appears because a renderer decided to draw it; "pinned full" reservoirs that mint mass. | `water_mass_ledger` route: Σ cells + Σ spans + Σ body masses, before/after any operation, ± sources − sinks = 0 to 1e-4. |
| P2 | **Motion is real.** Where water moves it has velocity and inertia; it sloshes, pours in arcs, carries things, piles up against walls, drains at physical rates. | Diffusion-only spreading; kinematic "flow maps" standing in for transport; waves that are only shading. | The feel scenarios (§3) with predicted rates (Ritter, Torricelli, Hunt) and the camera-walk probe. |
| P3 | **One water, three resolutions.** Simulated cells (fine), column spans (medium), body records (coarse) describe the same water; at rest they agree exactly; resolution follows where motion is, existence never follows the camera. | Separate "sim water" and "render water"; a sheet at a level; far planes. | Settle→write-back equality test; the camera-walk probe (WP0 tool) on every change. |
| P4 | **Sub-voxel by default.** Small water lives at the engine's sub-voxel tiers (⅓, ⅑), like every other detail object in this engine. A trough, a bucket's splash, a doorway flood are sub-voxel events. | Simulating a bucket at 1 m³ cells. | Resolution policy §4.5; the trough and pour scenarios. |
| P5 | **Water obeys the voxels.** Solids are the engine's real occupancy at micro resolution (`PackedOccupancyPool`, 9³ per cube — the same pool GPU debris and lighting read). Water finds every hole a debris cube would find. | A separate "water solid mask" that drifts from the world. | Drain-hole and breach scenarios; `occupancy_diff`-style parity check between the pool and the sim's solid view. |
| P6 | **Two-way coupling.** Bodies entering water displace it and are pushed by it; characters leave wakes; blasts shove it; a pump moves it; a bucket takes it. | One-way "sample depth, apply drag" only. | Splash, wading, push, pump, scoop scenarios with mass and motion assertions. |
| P7 | **Rest is free and exact.** Settled water costs nothing, sits perfectly flat, survives save/load bit-exactly, and wakes only when disturbed. | Simulating oceans at rest; jitter; refill-on-load. | Sleep latency and reload tests. |
| P8 | **Large bodies are the same water, compressed.** An ocean is a body record + spans + a boundary condition; its interior is never simulated because nothing moves there, which is a cost decision, not a different kind of water. | A second water system for big bodies. | Shoreline and outlet scenarios run the SAME core against a body boundary. |
| P9 | **Grounded, red-before-green, measured.** Every behaviour has a prediction from a cited formula or a stated spec before the run; every rig is small, one-variable, with a control. | "Looks right". | The Stop-hook discipline. |

---

## 2. The water model

### 2.1 Units
- World unit = 1 voxel = **1 m** (fine items: 1/81 u ≈ 1.23 cm, `docs/FineVoxelItems.md`).
- Mass unit = **m³ of water** (density 1 000 kg/m³ when a force is needed). A full voxel cell = 1.0;
  a full ⅓-cell = 1/27 ≈ 0.037; a bucket ≈ 0.01–0.02 (10–20 L).
- Time: the core steps at a fixed **Δt = 1/60 s** (substeps when CFL requires), rendered with
  interpolation. Gravity 9.81 m/s².

### 2.2 Three representations, one truth (P3)

| Tier | Name | Holds | Resolution | Lives in | Written by |
|---|---|---|---|---|---|
| **C** | **Active Volume (AV) cells** | fill fraction f ∈ [0,1], face velocities, (temperature/dye later) | 1, ⅓ or ⅑ voxel (per AV, §4.5) | GPU + CPU mirror, transient | the core solver |
| **B** | **Column spans** | per column: [bottom, top], float top (fractional fill of the top cell); multi-run for overhangs/caves | 1 column × float Y | chunks (`Chunk::WaterSpanLocal`, ChunkBlobCodec v2 — exists) | generation; AV write-back at rest |
| **A** | **Body records** | id, class (puddle/pond/lake/river/ocean), level, total mass, bbox, outlet columns, discharge, recharge | world | `world_meta` `WaterBodyTable` (new) | generation; AV write-back; sources/sinks |

Rules: an AV overrides B and A inside its box while awake; at sleep it writes its surface to B (top
per column, multi-run where the AV found overhangs) and its mass delta to A, then frees itself.
B and A agree by construction (A.mass = Σ B over the body's columns, checked). The renderer draws C
where awake, B elsewhere near/mid, and A-derived tiles far (§8.5).

### 2.3 What a "body" is at small scale
A **puddle** (≤ 0.05 m deep film, evaporates), a **pond** (finite, conserved, any size the AV can
hold), a **container** (a gameplay volume with capacity: bucket, trough, cup — mass held, not
simulated, poured out as a source), a **stream reach** (steady discharge between an inflow and an
outflow boundary). Each gets a body record the moment it rests; records are what persistence,
scooping and pumps account against.

---

## 3. The feel specification (the heart of this document)

Each scenario is a bench rig **inside one chunk**, one variable, a written prediction, a control,
and a validation depth. They are listed in the order they gate the build (§11). "Feel" items that
cannot be measured are judged by same-vantage captures against the WP0 references and the user's
sign-off, and that is stated where it applies.

| # | Scenario | Rig (WaterBench_Small unless noted) | Prediction (before the run) | Control | Depth |
|---|---|---|---|---|---|
| **S1 Pour** | Tip a 0.02 m³ bucket onto flat stone from 1 m | 8×8 flat pad | Spreads to a puddle; film ≥ 0.01 m holds (P1: 0.02 ± 1e-4 m³ on the pad); at rest in < 3 s; no mass anywhere else | Same pour onto a 1-deep pit: all 0.02 m³ in the pit | L3 + L4 |
| **S2 Trough fill** | Pump 0.001 m³/s into a 2×1×1 trough (⅓-res cells) | trough rig | Surface rises linearly, full at 2 000 s… ⇒ use 0.1 m³/s: full in 20 s; then overflows at the rim onto the pad as S1-type film; mass ledger = pumped − overflow | Pump into a sealed trough: level stops at the rim, no overflow, ledger exact | L3 + L4 |
| **S3 Dam break** | Basin bench (exists): 3-deep block x 12–18 at the WEST end of the flat floor, released EAST toward the vertical wall (x 29), L = 10 u | Basin | Front reaches the wall at the Ritter speed 2√(g·h₀) ≈ 10.8 m/s → ≈ 0.92 s (frictionless bound; measured must be ≤ 15 % slower); wall crest ≥ still level + 0.8 × incident amplitude; flat within 1 mm after 10 s; mass ± 1e-4. **CA red (2026-10-08): front 6.26 s (ratio 0.15), not flat at 12 s (spread 0.45), mass exact — `docs/evidence/water_feel/S3_basin_ca_*.json`** | Same block, sim disabled: nothing moves | L3 |
| **S4 Breach** | Basin full to 3; dig a 1-wide notch in the east wall 1 above the floor | Basin | Outflow rate through the notch ≈ Torricelli A·√(2g·h) (h = head above notch sill; within 20 % while h > 0.5); level falls accordingly; outside puddle grows by exactly what left | Notch above the surface: no flow | L3 + L4 |
| **S5 Drain hole** | Basin full; dig a 1×1 hole in the floor into a 4×4×3 sealed cavity below | Basin | Water falls into the cavity (3-D path), cavity fills to 48 m³ then the hole surface equalises; basin level drops by 48/area; air trapped? — no (open hole), so it fills completely | Cavity with no hole: stays dry | L3 |
| **S6 Crate splash** | Drop a 1 m³ crate (density 0.6) from 5 m into the full basin | Basin | Splash crown and ring; crate settles floating at 60 % draft (0.6 m submerged) ± 5 %; surface flat again < 8 s; mass unchanged; displaced volume = 0.6 m³ reflected in level rise = 0.6/area | Crate of density 1.6: sinks, rests on the floor, level rise 1.0/area | L3 + L4 |
| **S7 Wading** | Character walks 10 m through 0.8 m water | channel rig (2 wide × 1 deep × 12 long) | Speed drops to the shipped wading factor; bow wave ahead, wake behind (surface deviation ≥ 2 cm measured at 1 m behind); stride splashes; water pushed sideways returns; mass unchanged | Same walk on dry channel: no surface events | L4 (look) + L3 (mass) |
| **S8 Push** | Blast impulse 2 m from a 4×4 pond | pond rig | Water displaced away ≥ 0.3 m on the near side, returns and settles; mass unchanged; droplets (if any) counted in the ledger and re-absorbed | Blast 20 m away: no response | L3 + L4 |
| **S9 Waterfall** | Pump 0.3 m³/s over a 6-high ledge into an empty pit | ledge rig | Falls as a stream (droplet layer), forms a pool that rises until the pit overflows; landing splash/mist; ledger exact including airborne droplets | Pump off: pool stays at its level, no droplets | L4 (look) + L3 |
| **S10 Stream over rocks** | 1-wide channel, 1:20 slope, 3 subcube rocks, inflow 0.05 m³/s at top, outflow sink at bottom (**v1 rig, Phase A: flat channel with full-cube rocks** — the API cannot carve sub-voxel slopes or place subcube rocks yet; the slope and subcube rocks arrive with the Phase E sub-voxel edit path) | channel rig | Steady state within 10 s: inflow = outflow ± 2 %; standing waves at rocks; no accumulation; depth ~ Manning's for the slope (stated per rig) | Remove rocks: flat steady flow, same discharge | L3 + L4 |
| **S11 Rest, sleep, reload** | After each of S1–S10 | all | AV sleeps within 10 s of the last motion; written spans equal the surface ± 1 mm; total cost at rest = 0; save → cold restart → identical spans and masses | — | L2 + L4 |
| **S12 Shoreline (large-body boundary)** | Coast bench shore band as an AV driven by the ocean body + swell | Coast | Swell enters, shoals, breaks (McCowan 0.78·d), runs up the sand (Hunt's formula ± 20 % on the 1:20 beach), retreats; water on the sand edge moves; nothing persists above the swash line; ocean mass accounting flat | Calm weather: no run-up, waterline static | L3 + L4 (look) |
| **S13 Scoop/pour cycle** | Scoop 0.02 from the pond, pour it 3 m away | pond rig | Pond mass −0.02, new puddle +0.02, ledger exact; repeat ×100: no drift | Scoop from dry ground: 0 | L3 |
| **S14 Pipe/pump transfer** | Pump between two troughs through a 1-wide "pipe" of air cells with a 1-high rise | two-trough rig | Mass moves at the pump rate until the source trough is empty or the sink is full; pipe cells hold only transit water; no leaks into solid | Pipe blocked by one voxel: no transfer, pump stalls (reports it) | L3 |

**Feel items judged by eye (user sign-off, same-vantage A/B against `docs/evidence/water_v4_refs`):**
S6 splash shape, S7 wake, S9 fall and mist, S12 breaking waves, and the surface look of every
rest state (flat, not stair-stepped, not noisy).

---

## 4. The simulation method

### 4.1 Requirements (from §3)
R1 inertia (S3, S4, S6, S7, S8, S12) · R2 strict conservation (every row) · R3 full 3-D topology
(S5 drain, S9 fall, S14 pipe) · R4 two-way bodies (S6, S7, S8) · R5 exact rest and sleep (S11) ·
R6 bounded cost at small scale, GPU-friendly · R7 sub-voxel resolution (S1, S2, S14).

### 4.2 Candidates, honestly

| Method | R1 | R2 | R3 | R4 | R5 | R6 | R7 | Verdict |
|---|---|---|---|---|---|---|---|---|
| Mass CA (today's `WaterSimulation`) | ✗ diffusion, no momentum | ✓ | ✓ | half | ✓ | ✓ | ✓ (cells are cells) | **The reason past attempts felt wrong.** Keep as the mass-accounting reference only. |
| 2.5-D shallow water (pipe model; the WaterRethink WP3 pick) | ✓ surface only | ✓ | **✗** no overhangs, pipes, falls, drains | ✓ surface | ✓ | ✓ | ✓ | Right for open surfaces, wrong as THE core: S5, S9, S14 are impossible. Reappears as the deep-column compression (§4.6). |
| 3-D Eulerian voxel liquid (MAC grid, VOF fill fractions, pressure projection) | ✓ | ✓ with flux limiting | ✓ | ✓ (solid faces; immersed bodies) | ✓ with rest damping | ✓ GPU | ✓ | **The core.** Known-hard parts: free-surface advection without volume drift; surface noise at rest. |
| FLIP/PIC particles + the same MAC grid | ✓✓ | ✓ (particles are mass) | ✓ | ✓✓ splash | ✗ noisy at rest | moderate | ✓ | **The splash/droplet layer** on top of the grid, never the resting water. |
| Tall-cell hybrid (Chentanez & Müller 2011) | ✓ | ✓ | ✓ near surface | ✓ | ✓ | ✓✓ | ✓ | **The compression** of the Eulerian core for deep columns = our spans. Phase G. |

**Decision proposed: a 3-D Eulerian voxel liquid with VOF fill fractions and pressure projection,
running inside bounded active volumes at sub-voxel resolution, with a bounded droplet layer for
spray, and column-span compression for deep still water.** This is one solver; the "shallow-water"
behaviour emerges where the water is shallow instead of being assumed. References: Harlow & Welch
1965 (MAC grid), Hirt & Nichols 1981 (VOF), Stam 1999 (stable advection), Bridson *Fluid Simulation
for Computer Graphics* 2015 (pressure projection, solids, free surface), Zhu & Bridson 2005 (FLIP),
Chentanez & Müller 2011 (tall cells).

### 4.3 One tick, in order (per active volume)
1. **Solids**: refresh the AV's solid mask from the micro occupancy pool at the AV's resolution
   (P5), plus kinematic bodies (characters, furniture, debris) as moving solids with their velocity.
2. **Sources/sinks**: pumps, pours, springs, drains, the body boundary (§5.3), evaporation of films.
3. **Forces**: gravity; external impulses (push, blast); drag from kinematic bodies (two-way, §6).
4. **Advect** velocity and fill fraction (semi-Lagrangian for velocity; a conservative, flux-limited
   VOF transfer for f so Σf is exact to float rounding — the CA's clamp-to-available rule reused).
5. **Project**: solve pressure so velocity is divergence-free in full cells; free-surface cells get
   atmospheric pressure (ghost-fluid); solid faces get zero normal velocity. Jacobi/red-black on
   GPU, PCG on the CPU reference.
6. **Extrapolate** velocity into air cells near the surface (so the surface keeps moving coherently).
7. **Rest detection**: kinetic energy < ε and max |Δf| < ε for N ticks → sleep (§5.2).
8. **Surface**: build the sub-cell surface height per column from f (and lateral surfaces where the
   water column has air below it — overhang cases) for the renderer and the queries.

### 4.4 Correctness rules (each is a unit test before any GPU work)
- Σ f over the AV changes only by sources − sinks − boundary flux (P1).
- Still water stays still: a flat f-field with zero velocity produces zero velocity after a tick
  (no spurious currents from the projection or from solids).
- Hydrostatics: pressure at depth d = ρ g d ± 1 % in a resting column.
- A sealed cavity cannot gain water; an open hole drains at Torricelli ± 20 %.
- Solid faces: no flux through a face whose cell is solid, at every resolution.
- CFL: substep so |v|·Δt ≤ 0.5·cell; falling water from 6 m (11 m/s) at ⅓ cells and 1/60 s needs
  2 substeps — stated, not discovered.
- Determinism: the CPU reference is bit-reproducible; the GPU path matches it within a stated
  tolerance on every §3 scenario (the AVBD solver's `debris_settle_bench` pattern).

### 4.5 Resolution policy (P4, and the "chunks must not be visible" rule)
**Decision (user, 2026-10-08, final form): resolution is a developer-tunable parameter, not a
constant.** The core supports every power-of-three fraction of a voxel — **1, ⅓, ⅑, 1/27, 1/81**
(the fine-item grid, 1.23 cm) — chosen per game in `game.json` (`water.core.cellSize`, **default
⅓**), overridable per active volume (a container may ask for ⅑ or finer; a shore band for 1).
Powers of three only, because the solid mask comes from the micro occupancy pool at ⅑ and the
engine's static tiers are 1/⅓/⅑: a cell size that does not divide those evenly would put a water
cell half inside a microcube. Below ⅑ the solids are still ⅑-resolved (a water cell of 1/27 sees
microcube-aligned walls; fine items at 1/81 are kinematic bodies, not static occupancy — stated so
nobody expects a 1/81 sim to resolve the fluting on a goblet). The solver code is written once,
parameterised by cell size; the scenario harness runs every §3 scenario at ⅓ (default), ⅑ and 1 so
the resolution dependence of each prediction is measured, not assumed, and a game that tunes finer
inherits the same tests.

**Cost is per cell and memory-bound, so the budget — not the knob — decides what fits.** An AV
whose extent at the configured resolution would exceed the tier's `maxCells` is coarsened one
power of three at a time (never finer than the game's floor, never coarser than 1) and the
coarsening is logged, so a developer who sets 1/27 for a 40 m moat learns the cost rather than
getting silent slowness. Mass and existence are identical across resolutions (a re-sampled AV holds
the same mass per column — a pinned test); only motion detail differs — the same contract the
engine's own voxel tiers make. Reference points, pre-run estimates until `perf_harness` rows exist:

| AV extent (longest axis) | Cell | Cells (cube of that extent) | Pressure traffic / tick (40 sweeps × ~16 B) | At 60 Hz |
|---|---|---|---|---|
| ≤ 8 m | **⅑** | 373 k | ~0.24 GB | ~0.25 ms on a 1 TB/s GPU |
| 8–12 m | ⅑ (cap) | 1.26 M | ~0.8 GB | ~0.8 ms — the ⅑ ceiling |
| 12–40 m | ⅓ | ≤ 1.7 M (40 m) | ~1.1 GB | ~1.1 ms |
| > 40 m (shore bands, reaches) | 1 | bounded by `maxCells` | — | — |

| any (1/27, default-⅓ game asking finer per AV) | 1/27 | 27× the ⅑ count | — | only small containers; the budget coarsens anything larger and says so |

At the ⅓ default a 40 m pond is ~1.7 M cells (≈ 1 ms at 60 Hz); at ⅑ the same budget reaches a
12 m pond; at 1, shore bands and reaches. **Multigrid** for the pressure solve (≈ 5× fewer
sweep-equivalents) is the lever that widens every tier; it is planned as the first optimisation
after parity (Phase C), not assumed. Every number here is a pre-run estimate to be replaced by
`perf_harness` rows on the rigs, at each of the three harness resolutions.

### 4.6a Containers are simulated (user decision 3)
A bucket must hold a meaningful amount of water, so **containers are real water**: a container is
an AV at ⅑ bound to the object's frame (a 0.3 m bucket = 3×3×3 cells, 27 cells; a trough 2×1×1 m =
18×9×9 = 1 458 cells). Placed or stationary, it simulates like any AV (fills from a pump, overflows
at the rim, pours when tipped — S1, S2). **Carried**, v1 holds the mass and fill level (no slosh)
and pours as a source when tipped; **carried slosh** (the AV in the item's moving frame with the
inertial force −a_frame added in tick step 3) is a listed feel feature for Phase E once the static
case is right. Capacity is the geometry: a bigger bucket holds more. Test cases: **C1** bucket under
a pump fills to the rim then overflows (ledger: pumped = bucket + overflow); **C2** tipped bucket =
S1; **C3** a carried bucket keeps its mass across a 50 m walk and a save/load; **C4** trough = S2.
**Containers can hold more than their geometry (user, 2026-10-08 — a future gameplay feature).** A
container is therefore two things with one ledger entry: a **physical volume** (the ⅑ AV, what you
see sloshing and what overflows at the rim) and a **reserve** (a logical mass with a capacity knob,
default = 0 extra). Filling: water enters the physical volume; when it reaches the rim, further
inflow goes to the reserve instead of overflowing, until the reserve's capacity is reached, then it
overflows. Pouring: the physical volume empties as a source; the reserve refills it as it drains, so
a "bottomless" bucket pours for as long as its reserve lasts. Mass in the reserve is real mass in
the ledger (P1) — it just has no position until it leaves. Test case **C5**: a bucket with reserve
capacity 1.0 m³ under a 0.1 m³/s pump: rim reached at ~0.2 s, overflow begins only after 10.2 s;
tipped, it pours for ~10 s and the ledger stays exact throughout. The default-zero reserve keeps
ordinary buckets physical; the knob is the gameplay hook (magic vessels, bags, tanks).
Gameplay (what a character can carry) is a later layer on the same mass.

### 4.7 Method primer — what the two candidates are, in plain terms (for decision 1)
Both candidates share **the grid**: the active volume is cut into cells; each cell face carries a
velocity; every tick the solver asks "where does the water want to go under gravity and its own
momentum?", then **fixes the result so water does not compress** (the pressure solve: the water
in a sealed bucket cannot shrink, so pushing on it pushes the whole column, which is what makes a
breach jet and a slosh behave). Solids are cells water cannot enter. That grid is 80 % of the work
and it is identical in both candidates. They differ only in **how the water's position is tracked**:

- **Eulerian (fill fractions, VOF).** Each cell stores how full it is, 0..1. Water moves by
  transferring fractions between neighbours along the velocities. Strengths: exact accounting (a
  number per cell, trivially summed), a surface that rests perfectly flat and still, cheap, no
  particle budget. Weakness: thin sheets and droplets smear (a splash becomes a lump unless the
  grid is fine, which at ⅑ it is), and the surface position inside a cell has to be reconstructed.
- **FLIP (particles carry the water).** The water is tens of thousands of particles that carry
  mass and momentum; the grid is used once per tick to enforce incompressibility, then velocities
  go back to the particles. Strengths: splashes, crowns, sheets and droplets come for free, nothing
  is smeared, feel is excellent while water moves. Weaknesses: resting water is noisy (particles
  jostle; the surface never goes perfectly flat without extra machinery), cost scales with the
  number of particles (~8 per cell: a ⅑-resolution pond is millions), and persistence means
  converting particles back to spans anyway.

**Decision (user, 2026-10-08): both.** The core is built so the water's transport is a
**selectable mode behind one interface**: `WaterCore` owns the grid, the solids, the sources/sinks,
the pressure solve, rest detection and write-back (the shared 80 %); a `SurfaceTransport` strategy
owns how water position moves — `Eulerian` (fill fractions) is the default and is built first
(Phase B); `FLIP` (particle transport) is built second against the same grid (Phase B2, after S1–S5
are green on Eulerian) and must pass the same scenarios. Per-AV selection is allowed (a trough on
Eulerian, a waterfall plunge pool on FLIP) because mass accounting is identical through the
interface (P1). The harness runs every scenario on both so the comparison is evidence, not taste.

**Why Eulerian is the default and goes first:** at ⅑ resolution the Eulerian
surface is fine enough that smearing is below what the eye sees in a bucket or a trough, it rests
exactly flat (P7), and the accounting is the ledger by construction (P1); the one thing it does
badly — airborne water — is exactly what a bounded particle layer does well. The reverse (FLIP as
the primary) spends its budget on the resting state we do not want to simulate. **The decision is
reversible at low cost:** both run on the same grid and pressure solve, so if the Eulerian free
surface disappoints on S6/S9 after Phase B, FLIP's particle transport is an addition, not a
rewrite. That is also the proposed way to decide: Phase B builds the grid and the Eulerian
surface; S3–S5 are the judge; the user watches S6 and S9 captures before Phase E.

### 4.6 Deep still water (compression, later)
Below the top K cells of a column with f = 1 and no motion, cells are not stored: the column is a
tall cell (= a span). Pressure in a tall cell is hydrostatic. This is Chentanez & Müller's
restriction applied to our spans and is what makes a 50 m-deep lake edge affordable. **Phase G,
not the core**; the core is small enough to be fully 3-D.

---

## 5. Active volumes

### 5.1 Lifecycle
- **Wake** on: a voxel edit touching water or within 1 cell of it; a kinematic body entering water;
  a source/sink activating; a pour; an impulse; a body boundary being crossed by something. The AV
  box = the connected water around the trigger (flood over spans, bounded by `maxCells`) + a 2-cell
  margin of air + the solids around it.
- **Grow** when water reaches a box face that borders more water or open air; cap at the tier's
  `maxCells`; beyond the cap the face becomes a **body boundary** (§5.3) — water that leaves is
  accounted to the body, not lost.
- **Merge** two AVs whose boxes touch and share water.
- **Sleep** (§5.2): write back to spans and body records, free.
- **Multiple AVs** are the norm (a pond here, a trough there); total cell budget per tier (§10).
- **An AV lives inside chunk residency and the occupancy window** (gate §14 finding). Solids come
  from `PackedOccupancyPool`, a 32×32 chunk-column directory recentred on the viewer
  (`solver_shared.h:79`), and spans can only be written to resident chunks. So an AV box is clipped
  to the intersection of the resident chunk set and the occupancy window; a face that would cross
  that boundary is a **hold boundary** (no flux, like the debris solver's `SS_FROZEN_UNKNOWN`:
  bodies are HELD when a contact sample needs occupancy the pool lacks, `solver_shared.h:155`).
  Water never flows into ground it cannot see. This bounds where MOTION happens by residency —
  the rule terrain already obeys — and never where water EXISTS (spans/bodies). When residency
  grows, the hold boundary moves and the water resumes; a pinned test asserts the result is
  identical to having had the larger residency from the start (§14 test 2).

### 5.2 Rest and write-back (P7)
Sleep when kinetic energy < ε_K and max |Δf| < ε_f for N = 30 ticks. Write-back: per column, the
surface height from f (and multi-run spans where air lies under water in the column); body record
mass = Σ f × cell volume over the body's columns. **Test:** after write-back, re-waking the same
water from spans and stepping 60 ticks changes nothing (flat stays flat; no mass change). Save →
cold load → identical.

### 5.3 The body boundary (P8; WaterRethink §8.7 item 2 made concrete)
An AV face that borders a large body is a **Dirichlet level + flux ledger**: cells on the face are
held at the body's level (their f set from the level each tick, velocity free); the net mass that
crosses the face is debited/credited to the body record each tick. The body's level is
`f(mass, bathymetry)` — flat-body invariant — and the face level follows it. Oceans have an infinite
reservoir flag (mass unbounded, level fixed). **Lakes are conserved bodies with a water balance**
(user decision 6): mass changes by inflow (the FlowField's accumulated discharge into the lake's
cells × a rainfall rate), minus outflow at the outlet while above the spill, minus evaporation
(area × a climate rate from the biome moisture field). So a lake in a dry climate can **dry up**,
and a wet one overflows — an emergent world-generation feature rather than a knob. Rates need
grounding before Phase G (a simple P − E balance; Thornthwaite-class evaporation from temperature;
rainfall from the climate field) — listed as Phase G grounding work. Ponds are finite. **Swell** (S12) is a prescribed surface motion on an ocean face: the Gerstner field's height
and horizontal velocity at the face drive the AV, so waves enter the simulated band physically.

---

## 6. Coupling (P6)

| Interaction | Mechanism | Scenario |
|---|---|---|
| Rigid body / debris / furniture in water | Body volume marked as a moving solid in the AV (its velocity on the faces); pressure on the body's faces integrated → buoyancy and drag **emerge** from the solver; displaced water is real | S6 |
| Character | Capsule as a moving solid; wading slowdown from the integrated drag, not a table; stride splashes from the surface response; current push from the velocity field | S7 |
| Blast / push tool | Impulse field added in step 3 of the tick, radius and strength grounded on the blast's energy | S8 |
| Pump / pipe | A source cell and a sink cell with a rate; the "pipe" is just air cells water flows through; a blocked pipe stalls the pump and reports | S14 |
| Scoop / bucket | Sink at the scoop column: removes ≤ rate × Δt up to what is there; the container's mass increases; pour = source from the container | S13 |
| Voxel edit | Solid mask refresh; edits never create water (rule 3): a dug cell starts with f = 0 and fills only by flow | S4, S5 |
| GPU debris (existing tiles) | The tile upload reads the AV surface + velocity where awake, spans elsewhere — the existing 6c coupling keeps working, now fed by real motion | S6 |
| Sound | Surface-event hooks (splash energy, flow speed) for `SoundSystemV2` beds and cues | S6, S9 |

Today's one-way coupling code (`setWaterQuery`, `WaterHooks`, `columnWater` tiles) is kept as the
**interface shape** and re-pointed at the AV; the drag/buoyancy *tables* retire once the integrated
forces match them on S6 (red test: the table says 0.625 draft for buoyancy 1.6; the solver must put
a density-0.6 crate at 0.6 ± 0.03).

---

## 7. Rendering the core

- **Surface mesh from the AV** at the AV's resolution: per column the sub-cell height from f, with
  lateral faces where water meets air sideways (overhangs, falls); smooth-shaded, normal from the
  height field plus the solver's own surface velocity for ripples. **Disturbance visuals are the
  simulation**: a wake, a splash ring, a slosh are height in the mesh, not a separate ripple field
  (`RippleField` retires).
- **Shading**: `water_common.glsl` unchanged in model (Beer-Lambert, Fresnel, SSR, foam); foam from
  surface curvature/velocity divergence (whitewater where the solver says so) instead of a crest
  phase guess; per-body turbidity still from the profile.
- **Droplets** (S8, S9, S6 spray): bounded particles rendered as the engine's existing GPU particles
  (cap 10 000 shared with debris — a budget decision in §12); each droplet carries mass and is
  re-absorbed into the AV on landing (ledger-exact).
- **Spans elsewhere** draw via the existing sheet (it becomes a span renderer only; flat-sea and
  bake fallbacks deleted). Far: A-derived tiles (WaterRethink WP2, now Phase G).
- Underwater camera: submergence from the AV f-field where awake, spans elsewhere — one query.

---

## 8. Large bodies on top (Phase G, after the core is proven)

> **Superseded 2026-10-19 by §27** (simulation where it counts, appearance elsewhere); the items below are inside §27 W1-W6.

8.1 **Body table** (`WaterBodyTable`): generated from the bake (ocean, lakes, river reaches) with
level, mass (Σ spans), outlets (from the FlowField), discharge for reaches. Persisted.
8.2 **Spans everywhere** (WaterRethink WP1 steps 1, 1b, 5, 6 — gated READY in its §8.8): river
spans; the hydraulic flood that stops at the outlet; retire flat-sea and bake placement; rebuild on
residency set not count. **1b and 6 are small and move early** because the camera probe and the
River bench need them (Phase D).
8.3 **Shorelines are small-scale** (user's instinct, confirmed): the shore band is an AV at 1-voxel
resolution driven by the ocean body boundary + swell (§5.3); waves collide with the voxels because
they are simulated against them. The analytic Gerstner sheet remains the look of open water beyond
the band, and must agree with the band at rest (probe).
8.4 **Rivers**: reaches are bodies with discharge; an AV at any reach where something happens
(crossing, dam, crate); between AVs the surface is spans + the flow-map look; transport inside an
AV is real (S10).
8.5 **Far tiles and weather**: WaterRethink WP2 and WP6, unchanged in content, last in order.

---

## 9. What exists: keep, re-point, replace, delete — THE DELETE LEDGER

User decision 7: delete rather than keep dead code, and be very careful. Rules: (1) nothing is
deleted until its replacement has passed the scenarios named in its row; (2) every deletion is one
commit, listing the files and the consumers it re-pointed, so it is one revert away; (3) the
reference tests that pin a behaviour we still want are MOVED to the new core before the old file
goes; (4) everything stays in git history (`git show <hash>:<path>`). Sizes are today's line counts.

| Component | Files (lines) | Consumers today | Replacement | Delete when | Risk / care |
|---|---|---|---|---|---|
| **`WaterSimulation`** — the mass CA (gravity split, 0.25 horizontal rate, compression, MIN_HOLD, evaporation, sources/pins, channel mask, flow proxy) + **`water_flow.comp`** (the opt-in GPU port) | `engine/{include,src}/core/WaterSimulation.{h,cpp}` (290 + 588), `shaders/water_flow.comp` (111, + .spv), `tests/core/WaterSimulationTest.cpp` (986, 38 tests) | `WaterManager` only; tests | `WaterCore` solver (Phase B/C) | **After Phase B** passes S1–S5 on the CPU reference. The 38 tests are triaged first: conservation / no-leak / basin-leveling / sealed-pit tests are re-expressed against `WaterCore` (they pin behaviour we keep); the CA-specific ones (MIN_HOLD donor gate, momentum bias, evaporation thresholds, GPU parity of the CA) go with the file | The `enableGpu` resources are allocated at boot unconditionally (WaterManager.cpp:1248) — remove with the manager, not before |
| **`WaterManager`** — the 64×32×64 camera-following window, recentre/shift, `rebuildOcean` + shoreline snap + `fillWaterTable`, river pins (`applyRiverInflows`), `kinematicRiverFlow`, overrides store (`water_overrides`), outflow bank, finite-body deltas, `rebuildSurface` (cell surface build), waterfall lips/mist, `sampleWater`/`columnWater`/`flowAtWorld`/`submergedFraction` | `engine/{include,src}/core/WaterManager.{h,cpp}` (465 + 1 328), `tests/core/WaterManagerTest.cpp` (1 461, 55 tests), `tests/core/WaterBuoyancyTest.cpp` (147) | `Application` (construction, `followTo`/`update`, 30 debug commands, game.json wiring 6417–6687, save/load of `water_overrides` at 6682/16785), `RenderCoordinator` (cell surface, submergence, hydro upload), `DebrisRuntime` (`columnWater` tiles), `VoxelDynamicsWorld` (query callbacks), `AnimatedVoxelCharacter` + `NPCManager` (`WaterHooks`), `EngineAPIServer` (routes) | `WaterCore` AV manager (lifecycle §5) exposing the SAME query names (`sampleWater`, `columnWater`, `flowAtWorld`, `submergedFraction`) so consumers re-point by one include; Tier A/B replace the three stores; the debug commands are rewritten over the AV manager one by one | **After Phase D** (rest/persistence/world data) — the last consumer to move is `DebrisRuntime`'s tile build (Phase E). The `water_overrides` world_meta key is read once by a migration (writes body records) and then ignored | Largest blast radius in the engine. Consumers are re-pointed in Phase D/E commits BEFORE the file is removed; `WaterManagerTest`'s 55 tests are triaged like the CA's (query semantics kept: "+1 cell over naive seaLevel−y" fill semantic, Water.md §… memory, is a candidate to KEEP and re-pin) |
| **`RippleField`** — 128² half-voxel damped wave field, `addRipple`, player-following | `engine/{include,src}/core/RippleField.{h,cpp}` (91 + 161), `tests/core/RippleFieldTest.cpp` (117) | `WaterManager` (tick, follow), `WaterCellRenderPipeline` (R32F texture, set-1 b2), `AnimatedVoxelCharacter` via `WaterHooks.addRipple`, `water_ripple` debug route + MCP tool | The AV surface itself (a wake, a splash ring and a footfall ripple are height in the simulated surface) | **After Phase F** (the AV surface mesh renders and S7's wake is judged) | The `water_ripple` MCP tool and route are deleted in the same commit (an orphan tool that 404s is worse than none). `WaterHooks.addRipple` becomes "add impulse" on the AV |
| **`WaterCellRenderPipeline`** — instanced 30-vertex cell quads + skirts, per-draw host-coherent instance buffer, ripple sampling | `engine/{include,src}/graphics/WaterCellRenderPipeline.{h,cpp}` (100 + 515), `shaders/water_cell.{vert,frag}` (106 + 138, + .spv) | `RenderCoordinator` (creation, `WaterCells` scope, `rebuildSurface` feed), `water_cell_render` A/B route | AV surface mesh pipeline (Phase F) | **After Phase F** sign-off on the rest-state captures | Delete the two `.spv` and update `tools/shader_manifest.py`'s list in the same commit (the manifest check fails otherwise) |
| **DELETED 2026-10-09 (Phase D5, §16.9)** — Flat-sea mode and bake-as-placement in `WaterRenderPipeline` / `RenderCoordinator` (`invCellSize == 0`, the `buildHydroUpload` placement upload at RC.cpp:3395–3419, the `m_lastHydroUploaded` reset hazard in `setWaterLook`/`setWindSpeed`/`setWaves`) | parts of `RenderCoordinator.cpp` (~60 lines), `water.vert`/`water.frag` branches (`basinLevelAt`), `WaterRenderPipeline` sentinel upload | the sheet draw; `water_look`/`water_waves` routes | Span placement only (grounded mode becomes the only mode); look changes re-pack G/B/A into the span grid | **Phase D** (with WP1 step 5/6) — the camera-walk probe self-test must then be re-pointed at a different injectable violation, or retired with a note | This is the "universal water level" the user's rule forbids; its removal is a rule, not a cleanup. `water.enabled` semantics change (pinned tests updated) |
| **`kinematicRiverFlow`**, river pins, `setRiverQuery`/`setRiverOrderQuery`/`setRiverFlowQuery` bindings | inside `WaterManager` + `Application.cpp:6615–6656` | `Application`, `WaterManagerTest` | River reaches as bodies with discharge; real transport inside AVs (Phase G) | with `WaterManager` | None beyond the manager's |
| **Debris water tiles' source** (`DebrisRuntime::updateWater` reading `WaterManager::columnWater`) | `engine/src/core/DebrisRuntime.cpp:157–232` (kept), `shaders/solver_shared.h` tile format (kept) | GPU debris solver (`solver_integrate.comp` buoyancy/drag/current — kept) | Same tiles fed from the AV surface + velocity (Phase E) | not deleted — re-pointed | The Phase 6c bench (`tools/debris_settle_bench.py`) is the regression gate for the re-point |
| **Keep unchanged:** `Chunk::WaterSpanLocal` + codec v2 + `waterSpansForBlock`; `HydrologyMap`/`FlowField`/`PriorityFlood`/`WaterBodyIndex` (gain `filledAt`, outlets); `WaterOccupancy` (+1b); `WaterProfile`; `WaterRenderPipeline` (**the sheet + `SeaMesh` + `water.vert/.frag` DELETED 2026-11-16, §55.2**; the class keeps the underwater fog + the sea state) + `water_common.glsl` + `water_underwater.frag`; buoyancy/drag/wading **interfaces** (`setWaterQuery`, `WaterHooks`); the 30 routes + 13 MCP tools + `water_render_grid` + probes (extended with `water_mass_ledger`, `water_av_list`, `water_av_probe`); benches + references | — | — | — | — | Drag/buoyancy *tables* (VoxelDynamicsWorld.cpp:381–412 constants, `buoyancy` 1.6 default) retire only when S6 passes with integrated forces |

**Order of removal, for the record:** CA + `water_flow.comp` (after B) → flat-sea/bake placement
(D) → `WaterManager` (after D/E) → `RippleField` and the cell renderer (after F). Each is its own
commit, each names its consumers, each leaves the benches and the camera probe green.

---

## 10. Performance envelope (measured, not assumed)

Baselines (WP0): water today 0.2 ms GPU; Basin floor 1.0 ms; Coast/River frames 16–57 ms dominated
by foliage/shadows. **Core budget:** total awake AV cost ≤ **2.0 ms GPU** at the `high` tier on the
4090 with the §3 rigs awake (pressure 40 sweeps, ⅓-res ponds), ≤ 0.3 ms CPU for lifecycle; at rest
**0.000 ms** (P7, asserted). Tiers bound `maxCells` per AV and total awake cells (`low` 128 k,
`medium` 512 k, `high` 2 M) and droplet caps — never resolution policy, never existence. Every phase
ends with `tools/perf_harness.py` rows on the rigs; the CPU reference is for correctness, not speed.

---

## 11. Build order (slower, gated, each phase a few sessions)

| Phase | Deliverable | Gate before | Gate after (red first) |
|---|---|---|---|
| **A. Spec & rigs** — **DONE 2026-10-08** | §12 settled; `WaterBench_Small` (port 8111) with 7 one-chunk rigs (pad S1 · trough S2/C4 · channel S7+S10-v1 · pond S8/S13 · ledge S9 · pipes S14 · bucket C1–C5) authored from a generic rigs spec, verified by layer scans (7/7, dry), reference captures in `docs/evidence/water_v4_refs/small_*.png`; routes `water_ledger`, `water_probe_rect`, `place_water_box`; harness `tools/water_feel.py` (S3 implemented; the others are added as the core makes them runnable) | — | **RED recorded:** `docs/evidence/water_feel/S3_basin_ca_20261008_121725.json` — the CA's front reaches the wall in 6.26 s vs Ritter 0.92 s (ratio 0.147), wall crest 13.91 vs still level 14.24 (no reflection at all), surface spread 0.42 after 15 s (not flat), mass drift −6e-5 (conserved). The first run's crest metric read the draining block as a crest (false pass) and was fixed before the row was kept. |
| **B. The core, CPU reference** — **BUILT 2026-10-08** (§15.7–15.8; S2 4/4, S5 4/4, S4 PASS at 1 and ⅓, S3 front + seiche PASS; open: S1 rest 3.4–3.6 s vs 3 s, S3 run-up at 1 m — §0a)** | §4.4 rules green; S1–S5 predictions met; mass ledger exact |
| **B2. FLIP transport** — **BUILT 2026-10-08, opt-in** (§15.10: 24/24 tests, S3 run-up PASS; fails S1/S2/S4/S5, so fills stay the default; the comparison for the owner not yet read)** | `SurfaceTransport::FLIP` against the same grid (particles carry f and momentum; grid projection; particle↔grid transfer; re-seeding; rest conversion); harness runs S1–S5 on both modes and records the comparison | /design-check | Same scenarios green on FLIP; a written comparison (rest flatness, splash shape, cost) the user reads before Phase E chooses the default per scenario |
| **C. GPU core** — **BUILT 2026-10-08/09, the default for fills** (§15.12–15.16; `backend:"auto"`; open: batching of awake volumes, the 2 M-cell tier ceiling, FLIP on the GPU)** | Same solver on compute (`water_core_*.comp`), ping-pong, no readback except the surface/queries; parity with CPU on S1–S5 within tolerance; perf rows | /design-check (dispatch, buffers, tiers) | parity + ≤ 2 ms at `high` with all §3 rigs awake |
| **D. Rest, persistence, world data** — **design §16; D3 + D1 + D2 + D4 + D5 BUILT 2026-10-09 (ledger §16.9; D4 halves the River trunk defect, residual is the bake's cell resolution)** | AV sleep/write-back to spans and body records; `WaterBodyTable`; edits-never-create-water; span-grid rebuild on residency set (WP1 step 6); hydraulic flood (WP1 step 1b, gated READY); river spans (step 1) | /design-check on §16 | S11; camera-walk probe 0 violations on all benches; River trunk rect 17,677 → 0 |
| **E. Coupling** — **MOSTLY BUILT; small-pond feel SIGNED OFF 2026-10-09 (§19.8).** E1 blasts + E2 debris both ways (§19.2–19.3); moving solids M0–M2 (§20.12–20.14, not signed off); clear water S0 (§21.10) and the droplet pool (§21.12); ripples R0+R1 (§22.9, accepted) + the black/white fix B1/B2 (§22.12, signed off 2026-10-11); waves keep their energy, pond friction, stone drag, the level-jerk fix (§24, not signed off). Open: M3/M4, E4 wading, pond whitewater, containers/pipes/scoop (§0a)** | Moving solids (debris, furniture, characters) two-way; impulses; pump/pipe/scoop/pour/containers | /design-check | S6, S7, S8, S13, S14; drag/buoyancy tables retired on measured parity |
| **F. Rendering the core** — **design §17; F1 + F2 first pass BUILT 2026-10-09 (§17.3), sign-off pending; F3 deletions open** (droplets were built under E, §21; the old RippleField's replacement is `RippleLayer`, §22)** | AV surface mesh + shading; droplets; `RippleField` and cell renderer deleted; flat-sea/bake placement deleted (D5) | /design-check (aesthetic + camera invariant) | Look sign-off on S6/S7/S9 rest states vs refs; probe clean |
| **G. Large bodies on top** — **PAUSED 2026-10-09 by the owner: small bodies first (E, then F finish, then B's open gates).** Design §18; G1–G4 BUILT 2026-10-09 (§18.5–18.8: column solver + band, solver foam/flow, per-body look profile; G4 fine ⅓ m nested band built, OFF by default — the Coast's sea-level shelf, not resolution, is what stops a surf line (§18.8); next: a sloped-beach rig)** | Shoreline AV band with swell (S12); river reaches; far tiles; weather driver; tall-cell compression | /design-check | S12; WaterRethink WP2/WP6 gates |
| **H. The world water system** — **DESIGN §25 (2026-10-11), H0 MEASURED (§25.16-25.17); H1 DESIGNED + checked, READY for (a)/(b) (§25.18); creek beds in 1/3 m subcubes (§25.19); bed option (a) CHOSEN, others recorded (§25.21); H1c designed + checked (§25.22)** | Sources and sinks with a ledger; three tiers (3-D windows, columns, far network) of one water; paths and currents simulated from the ground as it is; settling by Priority-Flood + Fill-Spill-Merge; underground drainage limit and water table; floating items in every tier | /design-check per step (H0 measurement first) | WS-1..WS-11 (§25.12); owner's look in motion |

Rule for every phase: the previous phase's scenarios stay green (the harness runs them all);
nothing is "done" without its evidence row and a same-vantage capture where look is claimed.

---

## 12. Decisions — status after the 2026-10-08 round

| # | Decision | Status |
|---|---|---|
| 1 | **The method** | **SETTLED: both, Eulerian first.** One core, a selectable transport mode (`Eulerian` default, built in Phase B; `FLIP` built in Phase B2 against the same grid), same scenarios run on both, per-AV selection allowed (§4.7). |
| 2 | **Resolution** | **SETTLED: a developer-tunable parameter.** Any power-of-three fraction of a voxel from 1 to 1/81, `game.json` `water.core.cellSize` default **⅓**, per-AV override; the cell budget (not the knob) coarsens oversize volumes and logs it; the harness runs every scenario at ⅓, ⅑ and 1 (§4.5). |
| 3 | **Containers** | **SETTLED: simulated, with a reserve** (§4.6a). Static/placed containers are ⅑ AVs; a container may hold more than its geometry through a logical reserve with a capacity knob (default 0) — the future gameplay hook; carried v1 holds mass and pours; carried slosh is a Phase E feel item. Test cases C1–C5. |
| 4 | **Shorelines** | **SETTLED: small-scale bands on the ocean boundary** (§5.3, §8.3). |
| 5 | **Droplets** | **SETTLED: separate pool**, 20 k, ledger-exact re-absorption. |
| 6 | **Lakes** | **SETTLED: conserved bodies with a water balance** — inflow from the river network, outflow at the spill, evaporation from climate; lakes can dry up or overflow as an emergent world feature (§5.3). Grounding of the rates is Phase G work. |
| 7 | **Delete list** | **SETTLED: delete, carefully.** §9 is now a ledger with files, consumers, replacement, the phase after which each goes, and the risk — one commit per removal, nothing removed before its replacement passes its scenarios. |
| 8 | **Rigs** | **SETTLED:** `WaterBench_Small`, one chunk per rig; the §3 rates stand until a rig says otherwise. |

**All eight decisions are settled (2026-10-08).** Phase A may start on the user's go; Phase B
opens with its design-check.

---

## 13. Risks and unknowns, stated

- **Free-surface advection without volume drift** is the hard numerical problem; VOF with flux
  limiting is the plan, PLIC reconstruction the fallback. Red test: S3 mass ± 1e-4 over 600 ticks.
- **Surface noise at rest** on an Eulerian grid: rest damping + the sleep criterion; judged by eye on
  the rest-state captures. If it cannot be made clean, the fallback is to snap resting columns to
  the written-back spans (exact flat by construction) and only draw the AV while awake.
- **Pressure solve cost** at ⅓ resolution on large AVs: bounded by `maxCells`; multigrid is the
  upgrade path if Jacobi/red-black misses the 2 ms budget.
- **Two-way coupling stability** with light debris (density 0.1 leaves): clamp the pressure impulse
  per body per tick; the AVBD solver already warm-starts contacts — reuse its bench discipline.
- **Merging and splitting AVs** correctly (mass never lost in a merge): ledger tests on a two-pond
  merge rig before Phase E.
- **Three-way agreement** (C/B/A) under save/load during motion: an awake AV must flush to spans
  before save (or save its cells); decided in Phase D's design-check.
- **Determinism across CPU/GPU**: tolerance-based parity like the debris bench; exact equality is
  not promised.

---

## 14. Feature Design Keys gate on this design (run 2026-10-08, before Phase A)

**Verdict: NEEDS WORK → fixed in this revision → READY for Phase A.** Phase B, C, E, F and G keep
their own gates (§11). Four gaps were real and are closed below; the rest holds.

### 14.1 Voxel aesthetic
Water is the engine's standing exception to the cubic look: the AV surface is a smooth sub-cell
height field, as the sea sheet and cell tops already are. **Gap found: droplets.** The droplet
layer had no stated idiom. Decision: droplets render as **water-shaded microcubes** (the engine's
particle idiom, the size of one AV cell at ⅑ or the configured cell), not smooth sprites — in a
voxel world a splash is a burst of tiny cubes, and that matches debris. Detail is unconditional:
resolution is an authoring parameter of the game, not a runtime quality tier; the budget
coarsening (§4.5) is a cost gate that changes motion detail only, is logged, and must never fire
on the shipped-default §3 rigs (asserted by the harness: `coarsened == 0` on every scenario row).

### 14.2 Chunk independence — every chunk-derived quantity
| Quantity | Derived from | Affects | Ruling |
|---|---|---|---|
| AV box | connected water around the trigger (world positions) | where motion is simulated | OK — world-derived, camera-independent |
| **Solid mask** | `PackedOccupancyPool`, 32×32 chunk columns recentred on the VIEWER | behaviour | **Was a hidden camera dependence** (water would flow into unknown ground differently depending on where the viewer stood). Fixed (§5.1): AVs are clipped to the resident ∩ occupancy window, unknown ground is a hold boundary. Motion is bounded by residency (like terrain); existence is not. |
| Span write-back target | chunk residency | persistence | OK by the same rule: an AV never extends over non-resident chunks, so every column it writes is resident |
| Span storage per chunk; vertical chunk clipping of tall columns | chunk identity | storage | OK (Tier B, exists, pinned) |
| Span render grid bounds + rebuild trigger | resident set | coverage | the count-vs-set defect (WaterRethink WP1 step 6) is fixed in Phase D |
| Debris water tiles directory | same 32×32 window | debris coupling | OK — already residency-bounded by the debris solver's own design |
| Cell budget per tier | tier | cost only | OK; coarsening logged, never on default rigs |

No cross-chunk lookup is introduced: an AV reads world positions and the pool. **Equality tests
(must exist before each phase ships):** (1) `WaterCoreSeamTest.WriteBackIdenticalAcrossChunkSeams`
— an AV straddling a chunk boundary writes column tops that are identical on both sides and equal
to a whole-region reference (two bodies at different levels in the fixture); (2)
`WaterCoreResidencyTest.LargerResidencyChangesNothingInsideTheBox` — the same scenario with the
resident set grown by one chunk ring produces bit-identical cells inside the original box (the
hold boundary is a cost bound, not a shape); (3) `WaterCoreSolidsTest.UnknownOccupancyHolds` — a
column whose pool entry is absent is a wall for flux this tick and releases exactly when the entry
appears, mass unchanged.

### 14.3 Procedural generation
The core is runtime; it touches generation only through Tier B/A (spans and bodies, hydrology
stage, already gated in WaterRethink §8.8). `water.core.cellSize` is a **game** setting (game.json),
not world recipe, because spans store float tops independent of cell size, so a world generated
under one resolution reloads correctly under another (pinned: write-back → reload at a different
cell size → same mass per column). Lake water-balance rates (Phase G) are recipe fields. Order-
independence of the runtime does not arise (it is a time integration, deterministic per the CPU
reference); of generation it is inherited.

### 14.4 API surface — the Phase A/B routes, specified now
| Route | Fields (units) | Unchanged | Echo | Clamp (and why) |
|---|---|---|---|---|
| `GET /api/water/ledger` | — | — | `cells` (Σ awake AV mass, m³), `spans` (Σ Tier B), `bodies` (Σ Tier A), `reserves` (containers), `droplets`, `total`, `sources_since_boot`, `sinks_since_boot`, `drift` (= total − initial − sources + sinks) | — (a read; `drift` is the invariant, expected 0 ± 1e-4) |
| `POST /api/water/core` | `cellSize` (fraction of a voxel: 1, 1/3, 1/9, 1/27, 1/81), `transport` (`eulerian`\|`flip`), `hz` (ticks/s), `maxCellsPerAv`, `maxCellsTotal`, `dropletCap` | omitted | full config in effect | `cellSize` ∈ the power-of-three set (a non-divisor puts a cell half inside a microcube — refused, not rounded); `hz` ∈ [20, 120] (CFL substeps derive from it); `maxCells*` ≤ tier ceiling (GPU buffers are sized at tier allocation); `dropletCap` ≤ pool size |
| `GET /api/water/av` | — | — | list: id, box (world voxels), cellSize, transport, cells, awake/asleep, KE, mass, resolution-coarsened flag, hold faces | — |
| `POST /api/water/av/probe` | `x,y,z` (world) or `x,z` (surface) | — | `f`, velocity (m/s), surface Y at the column, body id, pressure (Pa) | — |
| `POST /api/water/source` | `x,y,z`, `rate` (m³/s, negative = sink), `id` | omitted | the source record | `|rate|` ≤ 10 m³/s per source (above it a single cell cannot accept the inflow per tick at ⅑ and the solver would mint pressure — the limit is derived from cell volume × hz and stated in the response) |
| `POST /api/water/impulse` | `x,y,z`, `radius` (m), `strength` (m/s added) | — | affected cells | `strength` ≤ 20 m/s (CFL at the finest cell and `hz`) |
| `POST /api/water/container` | `id`, `reserveCapacity` (m³) | omitted | the container record (physical mass, reserve mass, capacity) | `reserveCapacity` ≥ 0 |
Defaults: none of today's defaults change in Phase A/B (the CA keeps running until its §9 row);
`water.enabled` semantics change in Phase D with the flat-sea deletion (WaterRethink §8.4).

### 14.5 Visual test plan — measurement primitives (gap found: §3 stated predictions but not
how each number is read)
- **Surface height at a column:** `water/av/probe {x,z}` → surface Y (sub-cell, from f).
- **Front position (S3):** per tick, the first column along +x with f > 0.5 at the floor layer;
  speed = Δx/Δt over the 10 u run; compared to Ritter as a ratio.
- **Flow rate (S4, S10, S14):** `ledger` deltas per second on the two sides of the notch/pipe,
  plus the sink's own counter; compared to Torricelli/inflow as a ratio.
- **Draft (S6):** the floating body's y from `get_entity` minus the surface Y at its column.
- **Rest (S11):** max |surface Y − written span top| over the AV's columns after sleep; AV cost
  from `gpu_timing` scope `WaterCore` = 0 when asleep.
- **Look (S6, S7, S9, S12):** `water_bench.py refshots` at the rig's pinned vantage vs the
  reference; user sign-off recorded in the evidence row.
- **Controls** are in every §3 row; the harness refuses to record a row without its control.
Rigs run at the shipped default (⅓) plus ⅑ and 1; the rig deltas from shipped defaults are: no
hydrology bake (Small bench is Flat with no world block), fixed 60 Hz, tier `high` — all stated in
each evidence row.

**Red test for Phase A (the first thing built):** the harness runs S3 against today's CA on the
Basin bench and records: no reflected crest (the CA has no momentum), front speed far below Ritter,
and the sloshing-vs-settling profile — the baseline every later row is compared to.

---

## Build and design log index (§15-§67, Appendix A) - moved to WaterCoreLog.md 2026-12-14

Sections 15 onward are the dated per-phase design and build log (2026-10-08 to 2026-12-13). They moved
verbatim, same section numbers, to [`WaterCoreLog.md`](WaterCoreLog.md) so this document stays the
design of record (§0-§14). Code and commits cite "WaterCore §NN": find §NN in the table, then in the log.
Owner decisions are spread through the log too - search BOTH files before each step.

| § | Heading (status as written at the time) |
|---|---|
| [15](WaterCoreLog.md#15-phase-b-design--the-watercore-cpu-reference-gated-2026-10-08-ready) | Phase B design — the `WaterCore` CPU reference (gated 2026-10-08, READY) |
| [16](WaterCoreLog.md#16-phase-d-design--rest-persistence-world-data-2026-10-08-before-building) | Phase D design — rest, persistence, world data (2026-10-08, before building) |
| [17](WaterCoreLog.md#17-phase-f-design--rendering-the-simulated-water-2026-10-09-before-building) | Phase F design — rendering the simulated water (2026-10-09, before building) |
| [18](WaterCoreLog.md#18-phase-g-design--the-shoreline-band-2026-10-09-before-building) | Phase G design — the shoreline band (2026-10-09, before building) |
| [19](WaterCoreLog.md#19-phase-e-design---coupling-small-bodies-that-respond-2026-10-09-before-building) | Phase E design - coupling: small bodies that respond (2026-10-09, before building) |
| [20](WaterCoreLog.md#20-moving-solids---displacement-e3s-core-item-1-splashes---design-2026-10-09---design-check-ready-for-m0-2011) | Moving solids - displacement (E3's core; item 1 "splashes") - DESIGN, 2026-10-09 - design-check READY for M0 (20.11) |
| [21](WaterCoreLog.md#21-a-splash-you-can-see---droplets-whitewater-clear-water-item-2---design-2026-10-10---design-check-ready-for-s0-after-one-fold-in-219) | A splash you can see - droplets, whitewater, clear water (item 2) - DESIGN, 2026-10-10 - design-check READY for S0 after one fold-in (21.9) |
| [22](WaterCoreLog.md#22-ripples-you-can-see---a-sub-cell-wave-layer-on-every-small-body-owner-2026-10-10---design---design-check-ready-for-r0-after-one-fold-in-228) | Ripples you can see - a sub-cell wave layer on every small body (owner, 2026-10-10) - DESIGN - design-check READY for R0 after one fold-in (22.8) |
| [23](WaterCoreLog.md#23-other-liquids---a-slime-experiment-owner-2026-10-11---plan-not-designed-in-detail-not-built) | Other liquids - a slime experiment (owner, 2026-10-11) - PLAN, not designed in detail, not built |
| [24](WaterCoreLog.md#24-water-that-is-not-thick-stones-that-slow-down-owner-2026-10-10---design-2026-10-11) | Water that is not thick, stones that slow down (owner, 2026-10-10) - DESIGN, 2026-10-11 |
| [25](WaterCoreLog.md#25-the-world-water-system---sources-paths-settling-underground-design-2026-10-11-replaces-the-creek-only-plan) | The world water system - sources, paths, settling, underground (DESIGN, 2026-10-11; replaces the creek-only plan) |
| [26](WaterCoreLog.md#26-one-water-model---the-ponds-everywhere-owner-2026-10-13---design-supersedes-255s-tiers) | One water model - the pond's, everywhere (owner, 2026-10-13) - DESIGN; supersedes §25.5's tiers |
| [27](WaterCoreLog.md#27-water-at-every-scale---simulated-where-it-counts-appearance-elsewhere-owner-2026-10-19---plan-of-record-supersedes-26-p4-p5-and-8) | Water at every scale - simulated where it counts, appearance elsewhere (owner, 2026-10-19) - PLAN OF RECORD; supersedes §26 P4-P5 and §8 |
| [29](WaterCoreLog.md#29-the-surface-stays-on-the-gpu-2026-10-24-status-s1-s3s4-s2-tall-motion-built-and-on-the-rest-paused-by-30) | The surface stays on the GPU (2026-10-24). Status: S1, S3/S4, S2 (tall, motion) BUILT and ON; the rest PAUSED by §30 |
| [30](WaterCoreLog.md#30-the-plan-of-record-owner-2026-10-24-status-plan-of-record---revised-2026-10-24-physics-first-track-a-supersedes-the-2-ms-budget) | The plan of record (owner, 2026-10-24). Status: PLAN OF RECORD - revised 2026-10-24 (physics first, track A); supersedes the 2 ms budget |
| [31](WaterCoreLog.md#31-m4---the-water-pushes-the-body-owner-2026-10-24-the-water-physics-are-the-primary-concern-floating-debris-or-being-able-to-disturb-the-water-on-the-surface-with-debris-was-the-keys-status-built-signed-off-by-the-owner-and-on-by-default-2026-10-24-318-two-defects-found-319) | M4 - the water pushes the body (owner, 2026-10-24: "the water physics are the primary concern... floating debris, or being able to disturb the wate... |
| [32](WaterCoreLog.md#32-a-pond-that-slept-is-still-water-2026-10-24-319-b-status-built-on-not-signed-off-321) | A pond that slept is still water (2026-10-24; 31.9 b). Status: BUILT, ON, not signed off (32.1) |
| [33](WaterCoreLog.md#33-a2g---no-block-ever-floats-up-the-pushs-fallback-made-safe-owner-2026-10-25-status-built-on-not-signed-off-331) | A2g - no block ever floats up: the push's fallback made safe (owner 2026-10-25). Status: BUILT, ON, not signed off (33.1) |
| [34](WaterCoreLog.md#34-a2h---the-shoving-is-a-switch-off-by-default-owner-2026-10-25-status-built-not-signed-off-342) | A2h - the shoving is a switch, off by default (owner 2026-10-25). Status: BUILT, not signed off (34.2) |
| [35](WaterCoreLog.md#35-a2c---a-slept-pond-still-wakes-after-a-save-and-reload-322-item-3-p7-status-built-not-signed-off-352) | A2c - a slept pond still wakes after a save and reload (32.2 item 3, P7). Status: BUILT, not signed off (35.2) |
| [36](WaterCoreLog.md#36-a2d---the-wake-on-touch-default-is-pinned-322-item-4-status-done-2026-10-25-a-test-no-behaviour-change) | A2d - the wake-on-touch default is pinned (32.2 item 4). Status: DONE 2026-10-25 (a test; no behaviour change) |
| [37](WaterCoreLog.md#37-a2e---a-body-reads-the-water-run-it-is-in-322-item-5-status-built-not-signed-off-372) | A2e - a body reads the water run it is in (32.2 item 5). Status: BUILT, not signed off (37.2) |
| [38](WaterCoreLog.md#38-a2j---the-measuring-tools-clock-status-done-2026-10-25-tools-and-a-debug-log-column-no-behaviour-change) | A2j - the measuring tools' clock. Status: DONE 2026-10-25 (tools and a debug log column; no behaviour change) |
| [39](WaterCoreLog.md#39-a2f---the-wake-stall-322-item-6-merged-with-a7-status-measured-design-not-built) | A2f - the wake stall (32.2 item 6, merged with A7). Status: MEASURED, DESIGN (not built) |
| [40](WaterCoreLog.md#40-l1--l5---one-viewer-distance-and-the-outcome-check-that-guards-it-300b-status-both-built-not-signed-off-402-403) | L1 + L5 - one viewer distance, and the outcome check that guards it (§30.0b). Status: both BUILT, not signed off (40.2, 40.3) |
| [41](WaterCoreLog.md#41-l3---a-sleeping-pond-near-the-camera-keeps-its-gpu-memory-304-l3-status-built-not-signed-off-415) | L3 - a sleeping pond near the camera keeps its GPU memory (§30.4 L3). Status: BUILT, not signed off (41.5) |
| [42](WaterCoreLog.md#42-l4---pace-a-far-wake-304-l4-status-built-off-by-default-not-signed-off-425-scope-d7-awaits-the-owner) | L4 - pace a far wake (§30.4 L4). Status: BUILT, OFF by default, not signed off (42.5; scope D7 awaits the owner) |
| [43](WaterCoreLog.md#43-l2---ripple-detail-by-distance-304-l2-status-built-on-by-default-since-2026-10-29-435-the-owner-saw-no-difference) | L2 - ripple detail by distance (§30.4 L2). Status: BUILT, ON by default since 2026-10-29 (43.5), the owner saw no difference |
| [44](WaterCoreLog.md#44-a10---displacement-gated-the-owner-2026-10-29-status-steps-1-2-built-on-by-default-445-447-step-3-the-fade-dropped---it-changes-outcomes-449) | A10 - displacement, gated (the owner, 2026-10-29). Status: steps 1-2 BUILT, ON by default (44.5-44.7); step 3 (the fade) DROPPED - it changes outco... |
| [45](WaterCoreLog.md#45-a12---water-at-rest-looks-alive-the-owner-2026-10-29-status-the-rest-motion-rejected-and-removed-453-the-wind-forced-ripple-prototype-not-convincing-parked-454-the-hand-over-built-on-by-default-since-455) | A12 - water at rest looks alive (the owner, 2026-10-29). Status: the rest motion REJECTED and removed (45.3); the wind-forced ripple prototype not ... |
| [46](WaterCoreLog.md#46-a13---l5-judges-distributions-not-only-the-band-2026-10-30-status-built-not-signed-off) | A13 - L5 judges distributions, not only the band (2026-10-30). Status: BUILT, not signed off |
| [47](WaterCoreLog.md#47-a2i---the-water-core-across-world-and-scene-changes-2026-10-31-status-built-not-signed-off) | A2i - the water core across world and scene changes (2026-10-31). Status: BUILT, not signed off |
| [48](WaterCoreLog.md#48-a4---wading-e4-scenario-s7-2026-10-31-status-built-not-signed-off-486) | A4 - wading (E4, scenario S7) (2026-10-31). Status: BUILT, not signed off (48.6) |
| [49](WaterCoreLog.md#49-a5---the-tall-cell-floor-and-the-volumes-box-319-a-2026-11-01-status-built-not-signed-off-494) | A5 - the tall-cell floor and the volume's box (31.9 a) (2026-11-01). Status: BUILT, not signed off (49.4) |
| [50](WaterCoreLog.md#50-the-plan-moves-to-large-water-owner-2026-11-01-status-plan-revised-300-order-304-parked-rows-w-step-0-measured-503-w1f-built-on-505-w1g1-the-neighbour-rule-built-the-runaway-traced-to-the-solver-506a-c-its-root-the-gpu-pressure-in-float-fixed-506d-still-water-still-the-stoned-lake-asleep-the-freeze-still-stores-motion-open) | The plan moves to large water (owner, 2026-11-01). Status: PLAN REVISED (30.0 order, 30.4 parked rows); W step 0 MEASURED (50.3); W1f BUILT, ON (50... |
| [51](WaterCoreLog.md#51-water-at-scale-has-levels---three-forms-by-distance-owner-2026-11-02-status-plan-of-record-s1-s2-built-on-s3--s4-built-on-signed-off-by-the-owner-2026-11-11-514g-517c) | Water at scale has LEVELS - three forms by distance (owner, 2026-11-02). Status: PLAN OF RECORD; S1, S2 BUILT, ON; S3 + S4 BUILT, ON, SIGNED OFF by... |
| [52](WaterCoreLog.md#52-w4---the-world-on-the-new-water-owner-2026-11-14-the-core-path-first-status-step-0-done-w41--w42-built-not-signed-off-w4-built-not-signed-off-the-owners-clip-w4_clipmp4-d9-bounded-found-53-the-cut-the-owners-then-w5) | W4 - the world on the new water (owner, 2026-11-14: the core path first). Status: STEP 0 DONE; W4.1 + W4.2 BUILT, not signed off; W4 BUILT, not sig... |
| [53](WaterCoreLog.md#53-d9-bounded---the-splash-stutter-split-owners-order-2026-11-14-item-2-status-found-the-cut-needs-the-owners-call-533) | D9 bounded - the splash stutter, split (owner's order 2026-11-14, item 2). Status: FOUND; the cut needs the owner's call (53.3) |
| [54](WaterCoreLog.md#54-w5---rivers-that-flow-owners-order-2026-11-14-item-3-status-w51-built-not-signed-off-w5_clipmp4-w52a-built-not-signed-off-w52_clipmp4---its-seam-fails-where-the-records-river-rises-downstream-the-fix-is-the-owners-call-542-w52b-built-not-signed-off-w52b_clipmp4-543-w53-built-not-signed-off-w53_clipmp4-544) | W5 - rivers that flow (owner's order 2026-11-14, item 3). Status: W5.1 BUILT, not signed off (`w5_clip.mp4`); W5.2a BUILT, not signed off (`w52_cli... |
| [55](WaterCoreLog.md#55-w6---shores-and-the-open-sea-owners-order-2026-11-14-item-4-status-step-0-measured-what-draws-the-sea-today-w61-built-not-signed-off-w61_clipmp4-551-w61b-the-old-sheet-deleted-552-w62-step-0-measured-553---the-owner-build-the-band-now-w62a-the-shore-band-built-l4-done-554-225-ms-standing-93-ms-walking-a-100-200-ms-frame-per-swap---open-w62b-the-band-blends-into-the-sea-built-not-signed-off-555-w62b_clipmp4) | W6 - shores and the open sea (owner's order 2026-11-14, item 4). Status: STEP 0 MEASURED (what draws the sea today); W6.1 BUILT, not signed off (`w... |
| [28](WaterCoreLog.md#28-the-launch-count-2026-10-23-measured---it-is-not-the-cost-status-measured-line-sweeps-built-off) | The launch count (2026-10-23): measured - it is not the cost. Status: MEASURED; line sweeps built, OFF |
| [56](WaterCoreLog.md#56-the-sign-off-sweep-owners-order-2026-11-14-item-5-2026-11-18-status-the-sheet-ready-for-the-owner-two-clips-made-one-regression-found-and-fixed-the-far-skin-re-read-everything-after-any-write-two-non-water-defects-logged) | The sign-off sweep (owner's order 2026-11-14, item 5) (2026-11-18). Status: the sheet READY for the owner; two clips made; one regression found and... |
| [57](WaterCoreLog.md#57-track-c-step-1---the-realistic-play-scene-measured-0a-item-6-302-2026-11-18-status-the-rig-built-measured-clean-numbers-only-nothing-to-sign-off-on-looks-two-defects-logged-not-fixed) | Track C, step 1 - the realistic play scene, measured (§0a item 6, §30.2) (2026-11-18). Status: the rig BUILT, measured clean; numbers only (nothing... |
| [58](WaterCoreLog.md#58-the-owners-verdicts-on-the-sign-off-sweep-2026-11-20-and-the-order-that-follows-status-recorded-work-restarted-at-item-1) | The owner's verdicts on the sign-off sweep (2026-11-20) and the order that follows. Status: RECORDED; work restarted at item 1 |
| [59](WaterCoreLog.md#59-ice-and-water---a-plan-section-the-owner-2026-11-29-status-opened-nothing-designed-or-built) | Ice and water - a plan section (the owner, 2026-11-29). Status: OPENED, nothing designed or built |
| [60](WaterCoreLog.md#60-water-on-the-18-m-terrain-0a-row-12---the-design-step-2026-12-01-status-signed-off-by-the-owner-2026-12-01-w60_walls_side_by_sidemp4-looks-good-now) | Water on the 1/8 m terrain (§0a row 12) - the design step (2026-12-01). Status: SIGNED OFF by the owner 2026-12-01 ("w60_walls_side_by_side.mp4 loo... |
| [61](WaterCoreLog.md#61-the-demo-tour---the-water-as-it-is-today-2026-12-01-the-owners-goal-step-5-status-recorded-not-signed-off) | The demo tour - the water as it is today (2026-12-01, the owner's goal step 5). Status: RECORDED, not signed off |
| [62](WaterCoreLog.md#62-the-rivers-frame-rate-0a-row-8---measured-2026-12-01-status-one-cost-removed-built-suites-in-release-the-rest-open---a-plan-for-the-owner) | The river's frame rate (§0a row 8) - measured (2026-12-01). Status: one cost removed (built, suites in Release); the rest OPEN - a plan for the owner |
| [63](WaterCoreLog.md#63-the-shore-bands-weird-edges-0a-row-9---what-draws-each-one-2026-12-02-status-fixes-built-not-signed-off) | The shore band's "weird edges" (§0a row 9) - what draws each one (2026-12-02). Status: fixes built, not signed off |
| [64](WaterCoreLog.md#64-the-near-water---far-skin-hand-over-63-decision-1---design-2026-12-02-status-the-owner-approved-2026-12-02-step-1-the-mean-depth-built-unit-tested-not-seen-on-screen-step-2-the-band-after-the-l4-measure) | The near water -> far skin hand-over (§63 decision 1) - design (2026-12-02). Status: the owner approved (2026-12-02); step 1 (the mean depth) BUILT... |
| [65](WaterCoreLog.md#65-the-terrain-cracks-seen-through-the-water-63-decision-2---the-diagnosis-step-2026-12-02-status-the-far-terrains-poke-through-built-2026-12-03-654-not-signed-off) | The terrain cracks seen through the water (§63 decision 2) - the diagnosis step (2026-12-02). Status: the far terrain's poke-through BUILT 2026-12-... |
| [66](WaterCoreLog.md#66-the-level-step-and-wake-squares-inside-a-lake-patch-2026-12-03-to-2026-12-06-status-built-not-signed-off) | The level step and wake squares inside a lake patch (2026-12-03 to 2026-12-06). Status: BUILT, not signed off |
| [67](WaterCoreLog.md#67-canonical-18-m-water-lattice-2026-12-13-status-built-release-gates-green-appearance-clip-captured-full-rate-motion-gate-pending) | Canonical 1/8 m water lattice (2026-12-13). Status: BUILT, Release gates green; appearance clip captured, full-rate motion gate pending |
| [Appendix A](WaterCoreLog.md#appendix-a-0as-running-log-as-it-stood-on-2026-10-19-moved-verbatim-from-0a) | §0a's running log as it stood on 2026-10-19 (moved verbatim from §0a) |
