# Ambient VFX emitters (game.json `ambient_vfx`)

Feedback 2026-12-22 (skytest): a level needs persistent, authored environmental effects — a campfire flame, a chimney's
smoke plume, low ground mist, embers, steam from a vent, drifting dust — loaded with the level, deterministic, and
switchable at runtime, the way `ambient_emitters` places sounds. `spawn_vfx` / `spawn_effect` only make one-shot bursts.

## 1. Contract

- `game.json "ambient_vfx": [ {...}, ... ]`; a reload replaces them (never doubled). Bad entries refuse the whole list
  with the entry index and reason; unknown keys are refused with the known-key list (the same rule as
  `ambient_emitters`).
- Per emitter: `id`, `preset` (`flame`, `embers`, `smoke`, `mist`, `steam`, `dust`), `position [x,y,z]`,
  `direction [x,y,z]` (default up), `scale` (1 = the preset's size; scales size, speed, spread and light radius),
  `rate` (particles/s), `lifetime` (s), `color [r,g,b]`, `intensity`, `area [x,y,z]` (spawn half-extent, m), `seed`,
  `active` (default true), `cull_distance` (m, default 40: no particles and no light beyond it), `light`
  (`true` = the preset's, or `{color, intensity, radius, flicker}`; `false` = none).
- Runtime: trigger action `set_ambient_vfx {id, active}`; API `ambient_vfx` (list), `ambient_vfx/set_active`,
  `ambient_vfx/reset`; MCP `list_ambient_vfx`, `set_ambient_vfx_active`. Same in the editor and packaged games.
- Readback per emitter: definition, `emitted` (particles so far), `culled` (inside cull distance or not), `light_id`,
  `budget_skipped`, and for presets not drawn yet, `drawn: false` with the reason.

## 2. How it runs

- `Core::AmbientVfx`, owned by `EngineRuntime` (like `AmbientEmitters`), bound by each host to its `VfxSystem` and
  `LightManager`; ticked per frame with the camera position.
- Emission is an accumulator (`rate × dt`), so the particle count is a pure function of the definition and elapsed
  time. Spawn positions inside `area` are drawn from the emitter's own generator seeded from (`seed`, `id`); a reset
  restarts every sequence. (Each particle's velocity jitter still comes from the shared VFX generator.)
- The light is a `LightSource::Scene`-style point light owned by the emitter: created when the camera comes inside
  `cull_distance` and the emitter is active, removed otherwise; `flicker` modulates intensity with seeded noise.
- **Budget:** all ambient emitters together keep at most 3,000 live particles (the shared pool is 10,000; combat and
  spells keep the rest). An emitter over budget skips emission and counts `budget_skipped`.

## 3. Looks, in two milestones

The particle pass is **additive and emissive** (glowing voxels). That is right for `flame` and `embers` and wrong for
`smoke`, `mist`, `steam` and `dust`: they would glow and could never darken what is behind them (fake-looking,
see the water/look rules).
- **M1 (built):** the emitter system, all six presets defined, validated, listed and switchable; `flame` and
  `embers` drawn, with lights.
- **M2:** a second particle pass, alpha-blended and lit (sun + ambient at the particle), for `smoke`, `mist`, `steam`,
  `dust`. Until then those load and report `drawn: false` with the reason, never a glowing stand-in.

## 4. Feature design keys

- **Pipeline:** authored level content (not world generation).
- **API:** above; validated at `validate_game_definition` time with the same rules.
- **Visual test:** a one-chunk flat test world with one emitter per preset in a row, captured at a stated pose; the
  control is the same scene with the emitters inactive. Numeric: emitted counts against `rate × time`, light
  present/absent across `cull_distance`.
- **Performance tiers:** the cost is particle count (capped by the budget) plus one point light per lit emitter in
  range. Knobs that keep the look: `rate`, `cull_distance`, the budget. 30 fps tier: lower budget; 120+: as authored.
