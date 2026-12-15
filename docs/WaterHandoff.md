# Water - handoff (updated 2026-12-13)

This page is the starting point for whoever picks up the water work next. It says what is finished, what remains open, where
the code is, and how to test it. It is written to be believed: nothing is called fixed here unless the owner watched it fixed.

## Integration decision (2026-12-12)

The owner explicitly approved integrating the measured water branch into `main` and pushing it to GitHub. That decision ships
the accepted lake behavior, the retained exact performance improvements, the diagnostics, and the test coverage described here.
It does **not** silently close the remaining visual/performance work: river cadence still misses the 16.67 ms p90 target, and the
river speckle, beach, and moving-camera far-skin fixes remain built/test-covered but not owner-signed. Those open items are listed
below so the merge is a reproducible baseline rather than a claim that every water complaint is finished.

## Canonical 1/8 migration (2026-12-13)

Production simulated water now uses the voxel foundation's canonical **1/8 m** lattice, not the retired 1/9 hierarchy. New API
creates, direct-record lakes, generated patches, wakes and restored slept boxes all converge on 1/8. The lighting/physics
occupancy pool still has a legacy-packed internal representation; `stateAtVoxel8` is the tested adapter at that boundary, and
water never receives legacy coordinates. Old saved `cellSize` values are recognized only so their boxes can be migrated to 1/8.
New editor API requests for any other water pitch are refused instead of silently starting a second simulation model.

The migration exposed a real record-tile bug: an 8 m tile still assumed nine 8-cell brick columns, inherited from the old
72-cell tile. Production tiles contain 64 cells and therefore exactly eight brick columns. Deriving that count from the active
volume pitch repaired activation, return ownership and negative-coordinate addressing. The exact RiverCarve activation now has
one live patch and zero detached physical/ripple/flow components; the natural splash has zero detached physical-slope islands,
zero drawn/normal kink, and returns every measured column at exactly 6.00000 m with a 0.00 mm step and zero changed columns.

The same audit found a second real defect in restricted GPU residency: newly marked halo bricks outside the active set were
overwritten with the old map state. The restore now runs only where the new need mask is empty. Across 600 canonical restricted
calls the production path had zero differing targets; the deliberately broken control had 98,974. All runtime water tools and
production-behaviour fixtures now request 1/8; remaining 1/9 constructions are explicitly low-level compatibility/numerical or
object-size controls, not production selection. The canonical affected Release integration gate passes **82 / 82**, and the
independent shore-reach gate passes **6 / 6**. Final pre-push gates also pass: Python contracts **47 / 47**, Release unit
`*Water*:ShoreReach*` **362 / 362**, and Release integration `*Water*:*Scene*` **151 / 151**. The first integration pass had one
timing-only outlier in `ASleepReadsOnlyItsTilesStillInCells`; its output stayed exact, it passed alone, and the complete rerun
passed 151 / 151 with a 23.08 ms tile-only path versus its 49.12 ms whole-read control. A post-migration same-camera lake clip
now exists at `docs/evidence/water_demo/lake.mp4`, captured from the presented swapchain because desktop capture could not see the
Vulkan window. It shows a continuous returned level, but contains only 24 unique awake frames at 1.551 Hz and 13 returned frames
at 1.592 Hz; the 30 fps file duplicates those frames for transport. Readback also delayed patch return to 44 s. Treat it as
appearance-only evidence, not performance/timing evidence or final full-rate motion sign-off.

## Where it lives

- Development branch **`feat/water-rethink`**. Its measured state is being merged into `main` under the owner's explicit
  2026-12-12 approval. Continue experimental water work on a feature branch; do not treat this integration decision as standing
  permission to push unrelated future experiments directly to `main`.
- Design of record and build log: [`WaterCore.md`](WaterCore.md). Its §0a table is the one-page status; sections §58-§66 are
  the most recent work. The file is long (~17k lines); read §0a, then the section a defect points to.
- Engine code: `engine/include/core/water/`, `engine/src/core/water/` (the core: `WaterCoreManager`, the solver, the record
  readers, `WaterSkin` for far water), water shaders in `shaders/water_*`. Editor wiring and timers: `editor/src/Application.cpp`.
- Tools: `tools/water_*.py` (bench driving, clips, measurements). The demo: `tools/water_demo_tour.py`.

## What the owner has signed off (works, seen in motion)

Pond physics; splashes and floating wood; near ripples; wading and scene changes; lake patches' cost rule (a splash costs the
same on any size of lake); the stored water's surface at shores (§60); level rivers' look; the sea to the horizon; far ripple;
the edge blend at a patch's box edge; water on the 1/8 m terrain. Each has its clip in §0a.

## Current defect status

1. **Lake patch level gap, wake squares, detached disturbances, and delayed contact: ACCEPTED (§66).** Frozen brick columns used to act as permanent walls: the
   focused red control holds a 21.86 mm sharp step. The new conservative fine-column exchange passes level across those frozen
   bricks without waking or allocating them; the step is 1.75 mm (1.90 mm with editor-style tick batching). It is explicitly
   limited to 1.5-50 mm resting seams, so decimetre/metre wave and terrain profiles remain the solver's job. Flat water is
   bit-identical, absent sparse air is untouched, and disconnected 1 m/5 m pools exchange nothing. The owner then rejected the
   2026-12-06 lake clip because activating stored grid-8 water launched ~49 mm square-edge disturbances away from the falling
   blocks. The cause was compaction treating the unsampled part of an off-lattice 1/8 m bed cell as an air void. The GPU now keeps
   the exact record-run floor per fine column and does not compact a fresh seed until physical transport changes it. Release red/
   green tests pin both halves: a no-input whole-patch wake has a 0.01 mm worst adjacent step (0.97 mm uniform adjustment), while
   the real impact moves the source 333 mm and stays within 1.28 mm / 1.85 mm beyond 3 m. The next clip still exposed faint squares
   around 11 s: debug height/normals were continuous, but 3-4 mm/s residual flow made the partial-wake storage footprint visible in
   material phase/roughness. A render-only 0.02-0.08 m/s smooth handoff now suppresses that residue without changing solver state or
   real currents; its red/green integration gate measured a 3.1 mm/s rendered brick-edge jump before and zero after. The owner was
   right that the returned-water rectangles were not merely block shadows. A 31 x 31 half-metre live probe measured 264 / 961
   samples in rectangular regions 2.1-3.73 mm low. The return correction rejected unchanged columns whenever their stored bottom
   and live grid-9 bottom differed too much; RiverCarve has old stored bottoms both below and above today's grid-8 bed. Bottom-shift
   magnitude is now ignored: the captured local bed hash alone decides whether the old geometry is reusable, so a real edit still
   rejects it. The same live probe now returns all 961 samples exactly to baseline and remains exact after dynamics are cleared.
   Around clip t = 11 s, record-tile boundary pairs are no worse than ordinary water (99th percentile 1.38 vs 1.50 mm; maximum
   1.76 vs 2.87 mm). The remaining complaint was then measured as a compact 1.95 mm raw fine-grid settling kink 6.891 m from the
   source, not another tile transition. A symmetric clamped quiet-water surface estimator preserves coherent slopes and centimetre-scale
   splashes. The remaining visible signal was then measured directly: one quiet quad's normal differed from its neighbours by
   0.00367 at 9.05 s, enough to make a specular dot. A render-only smooth normal dead band removes sub-0.6-degree quiet slopes,
   hands off through 1.1 degrees, and is bypassed by moving water. The final natural run measures a 0.54 mm drawn height kink but
   zero disconnected visible-normal signal; the returned record remains exactly 6.00000 m with zero changed columns. CPU/GPU
   mesh parity is exact. The owner still saw detached marks, and the source-colour event log then measured the missing lifecycle
   transition: nine scattered tiles returned individually to the record 9.36-11.54 s after activation, changing their columns
   into walls while the generated patch remained awake. The exact RiverCarve Release regression reproduces it: red is 11 active
   returns, first at 9.42 s with 154 awake columns. Generated patches now keep every live tile until the whole physical solve is
   asleep; ordinary ponds/reaches retain incremental recording. Green is zero active returns. The same-camera live rerun has 21
   initial preparation events and no return event in all 15 s while the final sample still has 79 awake / 16 moving columns.
   Patch handoff remains exactly level (6.00000 m, 0.00 mm adjacent step) with no draw holes/doubles and exact books.
   The delayed-impact hitch is now measured on a real 60 Hz cadence rather than by starting simulated frames back-to-back. The
   production three-tile seed batch is red at 12.96 ms maximum with 4 frames over 10 ms; two tiles is green at 9.69 ms with zero.
   The change removes repeated per-cell seed-floor/body lookups and a duplicate occupancy scatter. Byte-for-byte scatter parity is
   still 0 differing bytes out of 6,213,120 (occupancy/bodies) and 11,183,616 (with fills/faces). The contact gate remains green:
   the patch is live at frame 19 before contact frame 30, with no forced completion and a 13.18 ms worst whole frame. The complete
   natural-lake gate passes at 9.84 ms maximum / zero frames over 10 ms, zero off-source islands, exact 6.00000 m return, 0.00 mm
   adjacent step and zero changed columns. The pre-migration same-camera capture had 423 wake frames in 15 s (28.2 fps), returned
   the patch after 34 s, then had 204 returned-water frames in 8 s (25.5 fps). After the measurement-driven disturbance and
   contact-latency corrections, the owner reviewed that result and reported that it "actually looks really good." The visual lake
   defect is therefore accepted. The tracked `lake.mp4` has since been replaced by §67's canonical-1/8 appearance capture, whose
   low unique cadence and readback perturbation are recorded above; it does not replace the accepted motion result or claim fps.
2. **River cadence: invalid old evidence; lake-side bottleneck now instrumented (§62.8-62.10).** The rejected clip has only 105 frames in 14.1 s—7.45
   actual fps—matching the external-GPU-load state, not the clean ~50 fps engine state. The recorder now hard-fails under 27 real
   fps or 95% duration. Re-record with no other GPU program and retain `nvidia-smi` before/after; continue engine-side work only if
   that valid take still stutters. New correlated frame/water/GPU-call instrumentation is calibrated in WaterCore §62.9: its
   worst unaccounted CPU time is 0.0069 ms outer / 0.0023 ms manager-update. A clean RiverCarve baseline measures 54.27 ms per
   active frame, a 29.47 ms water device call and 18.31 ms CPU fence wait. The old stage profiler invalidly inserted 18 compute
   barriers; its red/green workload-invariance test is 74 vs 92 -> 74 vs 74. Do not use a stage breakdown until a quiet-GPU
   profiled run matches the unprofiled whole-call distribution. That calibration is now complete. Restoring partial wake changed
   the RiverCarve active frame 53.34 -> 30.80 ms and solver call 31.71 -> 7.55 ms. Incremental far-skin accounting and the
   readiness-gated GPU patch surface then reduced tiler CPU 7.73 -> 0.43 ms and active frame 30.00 -> 27.52 ms without changing
   the solver or the lake disturbance gates. Durable route metrics measure the remaining serialization directly: 22.38 ms
   submit-to-signal = 15.92 ms graphics-queue delay + 6.46 ms water device, with 12.10 ms exposed fence wait. The same-camera
   no-solver baseline is 18.23 ms (54.8 fps), so water work alone cannot reach 60 fps there. The GPU has dedicated compute family 2;
   moving water to it requires concurrent buffer sharing and a GPU semaphore handoff to both rendering and debris, not a raw queue
   swap. Existing convergence evidence rejects dropping 40 sweeps to 20 because it prolongs lake motion/noise.

   **2026-12-12 continuation (WaterCore 62.11):** the synchronized dedicated-compute move is now built. Additional measured cuts
   removed a scattered far-skin rebuild (30 fields / 30,042 cells -> 4 / 8), duplicate packed-surface decoding (0.95 -> 0.42 ms
   host read), and 25% of the common surface readback bytes (1,163,264 -> 873,984 bytes; 0.195 -> 0.150 ms device copy). Ripples
   also use the dedicated compute queue. A second, lower-priority compute queue was tested and removed because p90 worsened
   19.39 -> 21.85/23.64 ms. Frame-exact correlation names every long frame as a water-fence wait caused by GPU scheduling
   contention: some ~3.7 ms calls wait ~26 ms before execution; others stretch to 15-19 ms with an ordinarily short stage
   pre-empted. The latest full route is 16.411 ms median (60.9 fps), 18.507 ms p90, 27.552 ms p99. The median is at the goal;
   the visible tail remains open and is not signed off.

   **2026-12-12 GI attribution (WaterCore 62.12):** same-camera capture-free controls isolate the tail to total GI load, not the
   water draw. GI off is 8.304/9.964/11.200 ms median/p90/p99 and makes every water call fence-ready; water draw off remains
   17.389/18.962/26.687 ms. Shader bisect attributes ~4.1 ms to the probe refresh and ~3.7 ms to the VoxFound receiver lookup.
   Rear-neighbour read reordering was a measured no-op and removed. Moving probe refresh after rendering worsened the normal route
   to 18.098/22.262/30.646 ms and was removed. Live dispatch telemetry then rejected 1/16 refresh: a 32x work swing changed the
   probe scope only 4.96 -> 3.17 ms; the phase-8 scope is 4.207 ms dispatch and 0.001 ms barrier. Keeping the same 6,912 probes,
   108 groups and 18 rays but recording at most eight groups per command improved two-run frame p99 from 29.394/36.531 to
   25.536/28.291 ms and water-wait p99 from 17.034/23.556 to 15.173/17.288, with unchanged ~4.1 ms GI work. Batch 16 failed;
   batch 4 did not beat 8. Eight is the candidate default. A fixed-time, fixed-camera LightingLab A/B changed **0 of 587,384
   pixels** (including a zero-change control pair), and the ambient rig reproduced the same A1/A2/A4 results on both sides; A3's
   saved micro-roof room is already open/bright in the one-command baseline, so that historical gate cannot validate this change.
   The new same-camera candidate is `docs/evidence/water_demo/river.mp4`; the pre-batching take is retained as
   `river_before_gi_batching.mp4`. Owner review remains required. Do not run GPU measurement while another game is using the card.

   **2026-12-12 nonblocking-collection A/B (WaterCore 62.14):** a deterministic Vulkan gate proves a 200 ms-busy async call can
   be skipped without dropping its fixed tick. On the restored river route, the opt-in candidate removed the CPU fence wait
   (p99 23.147 -> 0.005 ms) and cut update p99 30.954 -> 14.767 ms, while preserving total ticks (842 control / 843 candidate).
   It is rejected as a shipping policy: 806 one-tick calls became 276 mostly 3-4-tick calls, device median rose
   4.057 -> 17.469 ms, and frame p90 worsened 20.475 -> 21.839 ms. The diagnostic switch remains off by default.

   **Receiver visibility is now isolated:** scene mode 14/16 changed VoxFound Preview 5.040 -> 0.183 ms and GPU Frame
   16.559 -> 10.716 ms while GI refresh stayed 4.146/4.109 ms; water wait fell 5.961 -> 0.005 ms. An exact same-chunk occupancy-base
   cache retains every visibility answer and improves mode 14 to VoxFound 3.884 ms / GPU Frame 15.302 ms / frame median 15.171 ms,
   while the normal shipped route is 16.069 / 17.861 / 25.524 ms median/p90/p99, so river cadence remains open. Top-face
   no-visibility mode 20 is diagnostic only (measurable pixel and door-room changes). A mixed-mask specialization hung the fine-voxel
   lab and a probe-ray cache regressed GI 3.898 -> 4.155 ms; both were removed. Evidence is in
   `river_measurement_gi_visibility_{mode14,mode16,cached_chunk}.json` and `river_measurement_shipped_cached_chunk.json`.
   A six-boundary water-submission experiment was bit-exact but made scheduling much worse: frame p99 25.524 -> 39.822 ms,
   wait p99 15.021 -> 27.015 ms, and two-tick catch-ups 9 -> 112 for the same 865 ticks. It was removed completely; evidence is
   `river_measurement_shipped_stage_batches.json`.
   An exact per-ray cache of the last cube bitfield word also regressed (VoxFound 4.516 -> 5.367 ms, GPU frame
   16.043 -> 17.056 ms, p99 25.524 -> 38.629 ms) because its register cost exceeded the saved reads. It was removed;
   `river_measurement_shipped_cached_word.json` records the failed run. Receiver traversal instrumentation then measured
   37,762 pixels averaging 5.72 eligible neighbours, 44.95 cube visits, 23.52 mixed descents and 223.87 micro-cell visits.
   A bounded mask-once path preserved exact occupancy parity but was also rejected live: frame median 16.069 -> 17.299 ms,
   VoxFound 4.516 -> 5.363 ms and two-tick catch-ups 9 -> 75. It was removed; evidence is
   `river_gi_receiver_metrics*.json` and `river_measurement_shipped_mixed_mask_once.json`.

   The retained optimization now changes the packed lookup again: every chunk carries a direct packed uint16 address per cube
   (empty / solid / one-based mixed-mask slot), replacing both the mixed-index binary search and the intermediate prefix-rank
   lookup. Red/green layout, corrupt-count, packed-grid and `OccupancyTraversal.*` gates pass (200,000 random rays and 20,000
   light pairs, zero hit/miss differences). Two restored-world runs measure frame **11.080/18.816/22.320** and
   **10.892/18.111/21.723 ms** median/p90/p99, GPU frame **11.646/11.304 ms**, GI **2.338/2.279 ms**, and VoxFound
   **2.497/2.472 ms**. The live route used 2,273,965 of 16,777,216 pool words (~9.1 MB) for 64 chunks with zero drops.
   Evidence: `river_measurement_shipped_direct_address{,_b}.json`. P90 is still above 16.67 ms, so cadence remains open.

   Do not cite the earlier “seven valid fixed-camera LightingLab poses” as a render gate. Inspection on 2026-12-12 found its
   saved `wall_open` frame is a forest, not the LightingLab wall. A new direct-address run loaded the real wall, but the startup
   VoxFound stream blocked the main loop for over 90 s, the camera command timed out, and the screenshot route failed. The exact
   occupancy gates are valid; a real rendered A/B is still required before claiming pixel-level appearance parity.
   Re-testing nonblocking collection improves p90 to 13.715 ms but batches the retained work into 311 two-, 76 three- and
   two four-tick calls, with up to two ticks of output latency; it remains diagnostic-only. Re-testing the graphics queue gives
   14.742/18.929/23.088 ms median/p90/p99 versus dedicated compute's 11.483/20.328/23.827 and was reverted. Evidence:
   `river_measurement_rank_table_{async_defer,graphics_queue}.json`. Four-group GI batching also regresses p90/p99 to
   20.660/25.211 ms and is rejected again (`river_measurement_rank_table_gi_batch4.json`); eight groups remains shipped.
   Giving the dedicated compute queue priority 1.0 and graphics 0.5 was also rejected (11.211/19.450/26.960 ms; wait p99
   14.647 ms). With direct addressing, serializing water on graphics remained worse at 12.685/18.833/22.346 ms and was reverted.
   A deterministic parallel river-force pass was bit-exact but made its own force median **1.10 -> 1.464 ms** and ripple median
   **3.47 -> 3.877 ms**; it was removed. Evidence: `river_measurement_rank_table_graphics_priority05.json`,
   `river_measurement_direct_address_graphics_queue.json`, and `river_measurement_direct_address_parallel_force.json`.

   An opt-in live force calibration now measures the actual inputs without changing solver output. Twelve samples on the restored
   route found 44,363 active cells, 31,431 candidates, and a **0.883 ms** median build replay: **0.296 ms** filter,
   **0.446 ms** shear/cube-root, **0.137 ms** hash/output. It is off by default. Evidence:
   `river_force_breakdown_direct_address.json`. Measure depth-change/reuse rate before attempting an exact root cache.
   That follow-up now rejects the cache: median candidates are 28,712 dynamic-reach and 2,697 stored-record cells; median
   bit-exact depth changes are 28,558 versus only 2,817 unchanged. About 91% of candidates would pay the cache check and still
   recompute the root. Evidence: `river_force_depth_reuse_direct_address.json` (its added bit tracking inflates the shear timing,
   so use the preceding breakdown file for phase cost).
   The retained exact CPU follow-up specializes `RippleLayer::addImpulseCells` for interior cells while preserving the generic
   border rule and arithmetic order. Corner/edge/interior parity is bit-exact. Two restored runs reduce river-force median
   **1.10 -> 0.891/0.901 ms**, the live apply snapshot **0.432 -> 0.253/0.242 ms**, and ripple median
   **3.47 -> 3.228/3.276 ms**. Frame p90 remains **20.355/19.961 ms** because GPU-frame p90 was **13.082/13.201 ms**;
   this is a retained CPU win, not the cadence fix. Evidence: `river_measurement_direct_address_interior_impulse{,_b}.json`.
   The retained exact GPU follow-up resolves the receiver's starting chunk/base once outside its up-to-eight probe-neighbour
   visibility rays. Cross-chunk endpoints still take the general path. Against the immediately preceding control, two restored
   runs measure frame **10.839/19.174/22.535** and **11.208/19.465/23.297 ms**, GPU-frame p90 **12.793/12.861 ms** versus
   **13.201 ms**, and wait p99 **12.152/12.509 ms** versus **14.440 ms**. It helps but does not close the 16.67 ms p90 gate.
   Evidence: `river_measurement_receiver_shared_start_base{,_b}.json`.
   Extending the same idea into each mixed-cell micro DDA was exact but regressed GPU frame to **12.101/13.226/14.130 ms**
   and frame p90 to **20.617 ms**. The extra live state/register pressure outweighed the saved address work, so it was removed.
   Evidence: `river_measurement_micro_same_chunk_base.json`.
   Calibrated submit-to-device attribution now names the remaining tail instead of inferring it. A fresh restored control is
   **10.794/19.395/26.217 ms** frame median/p90/p99: water device work is **3.280/4.526/9.982 ms**, but queue delay is
   **7.122/15.869/17.402 ms** and CPU fence wait **0.207/10.470/16.366 ms**. In the attributed repeat, Scene Pass is the
   dominant overlap for 794 calls; the worst 17.690 ms queue interval spans 9.964 ms of Scene Pass, 3.340 ms of GI and 3.643 ms
   of shadows before water begins during the next frame's mid shadow. Evidence:
   `river_measurement_{retained_checkpoint,queue_attribution}.json`.
   An opt-in editor deadline proved that pacing removes the fence starvation (wait p90 **0.012 ms**) but was rejected: nominal
   60/64/70 Hz produced frame-interval p90 **18.878/17.877/17.090 ms** and 52/15/2 two-tick calls. A high-resolution-timer repeat
   at nominal 60 was unchanged (**18.798 ms** p90, 51 two-tick calls). All pacing code was removed. The next fix must address the
   real cross-queue schedule/shared runtime rather than ship an editor sleep. Evidence:
   `river_measurement_frame_cap{60,64,70}.json` and `river_measurement_frame_cap60_highres.json`.
   Submit-window conditioning now rejects another scheduling guess. `Debris Begin` measured **1.249 ms** median, but only
   **0.0013 ms** was required clock/update work; moving its **1.1865 ms** debris-water-table preparation after WaterCore made
   frame p90 worse (**20.007 -> 21.369 ms**) and left queue p90 effectively unchanged (**15.960 -> 15.517 ms**). That switch
   and split API were removed. The retained route tool now groups queue delay by the graphics scope active at submission. On a
   fresh restored control (887 calibrated calls), GI submissions were most common and worst at the tail: 532 calls,
   **6.611/16.314/17.405 ms** queue median/p90/p99. Scene submissions were 177 calls at
   **12.591/14.569/16.574 ms**; GPU-particle submissions were 35 at **7.837/8.966/9.639 ms**. Overall frame was
   **11.166/20.019/22.552 ms** and queue **6.987/15.981/17.165 ms**. This is GPU saturation after submission, not a one-ms
   CPU placement defect; no appearance or simulation behavior changed. Evidence:
   `river_measurement_debris_phase_{control,after}.json` and `river_measurement_submit_delay_groups.json`.
   A fresh current mode-14/16 isolation measured the retained exact receiver path at VoxFound **2.244 ms** and GPU Frame
   **11.154 ms**, versus **0.182/8.479 ms** with only those marches removed diagnostically; frame p90 changed
   **17.632 -> 11.432 ms** while GI stayed **2.349/2.404 ms**. An exact scalar mixed-mask-base specialization then passed
   200,000-ray and 20,000-light parity but was rejected live: VoxFound **2.244 -> 2.250 ms** and frame p90/p99
   **17.632/21.540 -> 18.861/24.495 ms**. It was removed completely. Evidence:
   `river_measurement_current_direct_address_mode{14,16}.json` and `river_measurement_mixed_scalar_base.json`.
   A temporary cube-only bisect was also removed as non-additive: no-walk/cube-only/full measured VoxFound
   **0.167/2.530/2.247 ms**. Ignoring mixed blockers makes rays walk farther, so cube-only being slower than full cannot split
   outer versus inner cost; it only proves mixed micro hits are a material early-exit source. Evidence:
   `river_measurement_cube_walk_mode{16,21,14}.json`.
3. **River speckles/line: BUILT, NOT SIGNED OFF.** The measured draw-only gain 0.35 previously produced zero near-white pixels
   while preserving ripple motion; it is now the default (red at 1.0, green at 0.35). Needs the same-camera river clip.
4. **Beach artifacts: BUILT, NOT SIGNED OFF (§63.1).** Foam and skin depth now interpolate continuously at shared mesh corners;
   the far-terrain underlay and mean-depth fixes remain. Thirteen focused mesh/skin/no-hole tests pass. Needs the same-camera Coast
   clip to judge foam blocks, the bright handoff and 4 m colour steps in motion.
5. **Far-skin missing segments: test-covered, NOT SIGNED OFF.** Camera flights at 40 and 120 m/s report zero motion holes and zero
   double-drawn points. Re-run the original moving-camera path and let the owner watch it before closing the complaint.

The demo tour that shows all of this: `docs/evidence/water_demo/water_demo_tour.mp4` (not signed off - the owner: "all the
old issues seem to be present").

## How to test

- Always **Release**. Debug is ~300x slower for the water suites.
- Put the uv Python on PATH first (the exes link `python312.dll`):
  `export PATH="/c/Users/jack/AppData/Roaming/uv/python/cpython-3.12-windows-x86_64-none:$PATH"`
- Unit: `build/tests/Release/phyxel_tests.exe --gtest_filter='*Water*:ShoreReach*'`
- Integration (GPU water; run from the repo root, no bench engine running):
  `build/tests/integration/Release/phyxel_integration_tests.exe --gtest_filter='*Water*:*Scene*'`
- Result at handoff: see "Test state" below.
- Bench worlds: `C:\Users\jack\Documents\PhyxelProjects\WaterBench_*` (Coast = sea/beach, RiverFallOn = river, RiverCarve =
  generated lake, Creek = pond). Copy a bench's `worlds/` folder before a run and restore it after; runs change the stored
  water. All four used in the last work were restored and match their backups at handoff.
- Run a bench engine: `phyxel up <bench dir>` with the uv Python on PATH; drive it over HTTP on the project's port
  (`tools/water_bench.py`). Engine screenshots (`/api/screenshot`) omit some water layers; clips use gdigrab.

## Rules the owner set (keep them)

- Nothing is done until the owner sees it in motion and says so. Status words: "built, not signed off".
- Never commit `tools/meshy.local.json`.
- Docs change in the same commit as the code; a failing test first, then the fix.
- One water model (canonical 1/8 m cells) for everything simulated; no universal water level; edits and digging never create
  water; no voxel ever floats up as if gravity were off; camera distance may change cost and detail, never outcomes.

## Test state at handoff

Latest run 2026-12-06 on the current Release build:
- Unit `*Water*:ShoreReach*`: **343 / 343 passed** in 16 min 17 s. This includes the new river-look, foam-corner,
  skin-depth-corner and all existing far-skin flight tests.
- Capture-quality Python contract: **2 / 2 passed**.
- Focused integration regressions: **11 / 11 passed**: the seam and deep uneven lake pair, three exchange-scope controls, mesh
  parity, and five lifecycle tests that failed in the earlier clean full run. The required full integration gate
  `*Water*:*Scene*` then passed **134 / 134** in 25 min 08 s. In that full run,
  `APatchBuiltOverFramesKeepsEachFrameShort` was green; the worst observed staged phase was 5.56 ms.
- 2026-12-10 L11 focused result: exact RiverCarve lifecycle red/green **11 active returns at 9.42 s -> 0**; paced return and
  exact-level handoff pass. The cold contact-deadline test passed three isolated runs (frames 27-28 of 30, zero forced work), but
  forced once at frame 29 after a longer GPU suite. Keep the pre-impact hitch open and measure it separately; do not attribute it
  to the now-suppressed tile-return defect.
- The aggregate MCP Release build is green. Its earlier failure was not water or test discovery: the e2e post-build unconditionally
  copied a repository-root `worlds/` directory that does not exist. The copy is now conditional; e2e discovery also has an explicit
  60 s allowance (the executable currently enumerates in 58 ms).
- 2026-12-11 instrumentation focus: MCP Release build green; `RouteRecorderTest.*` **6 / 6** and
  `WaterBrickTest.PerStageTimestampsDoNotChangeSubmittedWorkload` **1 / 1** pass. The latter was first red at 92 profiled versus
  74 normal barriers and is green at 74 versus 74 after removing profiler-only synchronization. Full water gates remain required
  before the eventual push; they were not run during calibration while another game occupied the GPU.
- 2026-12-11 lake performance follow-up: MCP Release build green; `GpuAsyncEqualsSync` and
  `AStagedLakeImpactDoesNotLaunchSquareWakeEdges` **2 / 2** pass after the new timeline invariants and readiness-gated GPU surface.
  The latter remains zero-input inert, moves the real source 333 mm, has zero undrawn seeds/unmatched quads, and draws zero remote
  step in its six-frame pre-arrival window. The full required water gates are the next checkpoint before commit/push.
