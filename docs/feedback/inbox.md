# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-29)

**Newest promoted build: 2027-01-01 (this commit; restart the engine AND the MCP server).** New: data-authored character-creation menus (story-bound text inputs, `enabledWhen`, `adjust_story_variable`), `enabled:false` menu buttons hold, menu `text_color_hover` / `_pressed` / `_disabled`, game screens close on a scene change, `ui_widgets` `screenshot_rect` (the widget in screenshot pixels), production-tracker writes are locked, `package_game` disk-space preflight. Before that, **1dc31dc7 (2027-01-01).** New: party-queue HUD bindings + actions in both hosts; X clears the newest queued action in the editor (it derezzed the player); story variables survive scene changes; `holdAcquiredItems` changes only when a definition names it; menu `run_actions` can open/close submenus; injected hover holds + `hovered` readback; `set_npc_dead` `clip` + `DeathBack` mapping; `tools/bsa_archive.py` (Skyrim SE LZ4 archives) + external glTF textures; root-motion bone fallback; package smoke keeps crash files and reports copy failures. Before that, **07faab82 (2026-12-31).** New: combat-round clarification (default attack on the selected target, `clear_newest`, `queue_full: "replace_newest"`). Before that, 5f47e5e6: New: combat rounds for real-time-with-pause (combat.round_seconds / default_attack / auto_pause) in the editor and packaged games; the editor hosts the party queue + tactical pause; an injected mouse press fires the click action. Before that, 8ed5eff2: New: selectable journal quest items, import rotate_* turns clips, project apiPort on a bare relaunch. Before that, 95eaedcc: New: project bitmap fonts (resources/fonts/<name>.png + .txi, "font": "<name>"), HUD buttons honor visibleWhen, delete_slot keeps the submenu. Before that, a0bf0e9f: New: static HUD buttons honor actionBind, journal quest-items view, Movie audio bus + movieVolume, settings widgets honor enabled/visible, idempotent remove_objective, play_video accepts path. Before that, 4fb30449 (save slots): New: named save slots (save_player/load_player slot, save_slots, menu load_slot/delete_slot + {{save.*}} tokens, trigger save_game/load_slot). Before that, e868e316 (journal, widget skins, label align, menu run_actions): New: interactive journal in the editor + packaged games; slider/checkbox/dropdown skins; label textAlign/verticalAlign; menu buttons run trigger actions (play_video). Before that, 0b0a3ee5 (tank camera, clip fallback, scene objectives, abilities key): New: tank camera chases the body; missing locomotion clips fall back to walk/run/idle; scene-definition objectives load; editor ToggleAbilities opens the spellbook. Before that, c7055280 (changed template clears its old box): New: a template whose file changed clears its whole old box on reload (and its listed record). Before that, 5b4b1a41: New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

New since 2026-12-26 (details in docs/feedback/archive.md):
- Menu settings widgets (slider / checkbox / dropdown with `"setting"`), saved to settings.json; readback in
  `ui_widgets`, set with `ui_click {id, value}`. Keys listed in `engine_guide phyxel-mechanics` > Menus.
- Usable items: items.json `"use": {"heal", "consume", "cooldown", "event"}`; `UseItem` key (U) / `use_item`.
- Multi-scene: a world scene's respawn point is its own authored start; its root `localization` block applies
  to menu scenes; Main Menu in the pause menu goes to the manifest's menu scene.
- game.json `"render"` character shadow / cull / LOD distances and NPC `"castShadows": false`.
- Large template loads: no undo history during load (skytest copy 202 s -> 84 s); `/api/status` `load` and
  `engine_running` report the load phase, count and current template.
- `package_game` on a project without its own C++ build points to `tools/produce_game.py`.

### What the engine owner needs from each session (each item also has an Engine note in its entry)

Only items still open are listed. Fixed items the engine owner verified itself are archived without waiting for a
retest (their notes are in `docs/feedback/archive.md`): if one comes back, file a NEW entry with the raw output.

**EndarSpire2:** Restart the engine + MCP server, then: (1) re-run `audit_kotor_chargen_shell_runtime.py` (disabled menu buttons now hold); (2) re-run `run_first_minute_acceptance.py` - on a copy of your project it passed every tutorial/input check on this build; (3) measure hover in `ui_widgets` `screenshot_rect`, not x/y/w/h: in the editor the screenshot is the whole window and your old box landed on Movies/Options. File a NEW entry only if one fails. Your two packaging entries are closed by package_f4ce0ac0; `package_game` now refuses up front when the output volume is too small (`stages.preflight`).

**skytest:** Restart the engine + MCP server. `tools/bsa_archive.py` extracts from your SE archives (no
bethesda-structs needed) and the importer now samples separate texture files beside a `.gltf`, DDS included - try
one creature with its extracted diffuse and file a new entry if colours are still lost.

**LOTR_FOFTR:** Re-import the spider with `overwrite:true` (root motion now found on `root_node`; no restart needed).
Your `LOTR_FOFTR` package build started 2026-12-31 08:50 is still running 24 h later (cmake pid 66260 / cl.exe
pid 60648) and holds an engine header open - check whether it is stuck.

**Waiting on the owner:** the 12-20 click check, the multiply-decal look (12-27), the character-preview look (12-30),
and one `/mcp` -> Reconnect per session so each server gets `reload_mcp_tools` and `run_acceptance`.

**Declined for now:** smooth (non-voxel) terrain surface meshing - terrain stays 1/8 m voxel steps.
<!-- engine-status:end -->

## 2026-12-20 — skytest — bug
Editor input bug: moving the mouse cursor across the editor viewport changes the camera even when no mouse button is held and the viewport was not intentionally captured. Needed ordinary hover for inspection and UI interaction without mutating the view. Reproduction is manual editor input (no MCP command): hover/move the pointer over the visible viewport; raw result: camera yaw/pitch changes from pointer motion alone. Camera-look should require explicit capture/drag and should release reliably.

> **Engine note 2026-12-20:** your engine already had this morning's gate (look waits for a real click into the
> viewport), but an engaged look kept a free cursor, so after a click to inspect, plain hover kept turning the view.
> Now: a fresh left/right press over the viewport engages look AND locks the cursor (hidden, so it cannot wander);
> Esc, the window losing focus, or leaving play releases it and gives the pointer back. Hover alone never engages; a
> button pressed elsewhere and dragged in does not engage. Unit test:
> `GameplayCameraControllerTest.EditorLookEngagesOnlyOnAFreshPressOverTheViewport`. My own live check cannot use real
> mouse input, so please check after a restart: (1) hover does not turn the camera; (2) click, then move: it turns and
> the cursor is hidden; (3) Esc: cursor back, hover no longer turns it.

**Engine note 2026-12-30 - WAITING ON skytest:** fixed earlier (confirmed in EndarSpire2). Click into the game view (cursor hides, the view turns with the mouse), press Esc (cursor comes back), and check that plain hover never turns the view. Report the three results and this entry closes.

**Engine note 2026-12-30 (evening) - WAITING ON THE OWNER (a physical click):** skytest confirmed plain hover no longer moves the camera (their note archived). The click-to-capture / Esc half cannot be driven by synthetic Win32 input, so the owner checks it by hand: click into the game view (cursor hides, view turns), Esc (cursor back).

## 2026-12-27 — EndarSpire2 — feature-request
Surface-wear decals need receiver-integrated shading modes rather than only an independent alpha-masked quad. Needed a generic floor scorch/dirt treatment that shares the underlying surface's lighting/material response and can modulate albedo/roughness (ideally multiply/overlay plus soft alpha) without looking like a separate black plate. On Release-1798377194, `decals {op:"add", decal:{id:"review_m01aa_02a_plane07_00",material:"KOTOR_LHR_BLST02",position:{x:30.595877,y:30.885625,z:18.7602},normal:{x:0,y:1,z:0},size:{w:1.349024,h:1.217992},spin:0,uv:{offset:[0,0],scale:[1,1]},tint:"#ffffff",depthBias:0.006}}` returned raw `{"id":"review_m01aa_02a_plane07_00","success":true}` and `decals {op:"list"}` reported it visible, but the exact-camera frame `screenshots/screenshot_20261227_082017_636.png` shows a stark black splatter disconnected from the surrounding floor response; after `decals {op:"remove",id:"review_m01aa_02a_plane07_00"}` returned success, control frame `screenshots/screenshot_20261227_082028_487.png` removed it. Please add generic receiver-modulated/soft-alpha decal shading controls; alpha-masked cutouts remain useful for signage but are insufficient for surface wear.

**Engine note 2026-12-27 (later):** first part built: give the decal's material `"alpha": 0.01` in materials.json and it is a SOFT decal - blended by the texture's alpha, lit like the surface (decal faces never carried the material alpha before, so every decal was cutout). Restart onto the newest build and try it on your scorch; say if the soft decal reads too faint. Not built yet: multiply/overlay modes and roughness modulation (a new render pass; look needs owner sign-off). Tell us whether soft alpha alone covers your floor wear.

**Engine note 2026-12-29:** your answer (archived): soft alpha decals are not enough; a multiply/overlay decal mode with authored opacity is needed. Queued as an engine feature; it is a new render pass, so the owner signs off the look on clips before it ships. Nothing needed from you now.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine) and the owner's sign-off on the look:** built (5d4c3f10). A decal with `"blend": "multiply"` and optional `"opacity"` (0..1) multiplies what is already drawn under it: surface x mix(1, texture x tint, texture alpha x opacity). The floor keeps its own texture, light and shadow; white or transparent texels leave it alone; it casts no shadow. Overlay is not offered (multiply covers darkening wear, grime, scorch and tinted stains). Live: full and 0.4-opacity multiply decals darkened grass beside a normal decal. Try it on your floor wear and scorch, and say whether it reads right.

**Engine note 2026-12-30 (evening):** EndarSpire2 accepted multiply decals (opacity 0.7 on their floor, cold load, 26 decals, surface keeps its colour, detail, lighting and shadow; overlay not needed - archived). Waiting only on the owner's sign-off on the look.

## 2027-01-01 — EndarSpire2 — bug
Promoted build 6a6e81a4 strict input-only combat route exposes a generic real-time default-attack approach/collision bug: the grounded animated player began first-corridor combat at (37.3008,30.875,20.3810), then ordinary pointer attack and Space resume inputs moved it to (44.3382,34.5,30.1174) by normal victory. A continuation using only A/D/W remained on the imported exterior roof and stalled at (45.4358,33.625,50.9884); screenshot G:/Github/phyxel/screenshots/screenshot_20270101_104334_087.png visibly shows the avatar above the interior and exposed sky. The route door was unlocked/open/settled, so it was not the obstruction. Raw results: review/first_minute_acceptance/20270101T152754Z/result.json and review/full_opening_acceptance/20270101T154207Z/result.json. Needed: default attack approach must respect navigable interior routes/collision and must not step or climb a player onto overhead/exterior geometry.

## 2027-01-01 — EndarSpire2 — feature-request
A data-authored character-creation flow needs to choose one of several prebuilt animated player appearances before transitioning into gameplay, persist that choice, and have the world player use the selected asset (with editor/standalone parity). The menu can persist a story value such as player_appearance_id, but the world definition exposes only one fixed player.animFile and the shared action vocabulary has set_npc_appearance but no player equivalent or story-bound player appearance mapping. Command: engine_guide {"topic":"phyxel-characters"}; raw result documents a fixed animated player animFile and set_npc_appearance for NPCs only. Please add a generic declarative player-appearance catalog plus a menu/trigger action or story-variable binding that safely swaps/recreates the player while preserving position, health, inventory, equipment, controls, and animation state.

## 2027-01-01 — EndarSpire2 — bug
Current promoted Release strict cold-route retest reproduces open bug 775308a3 after every prior input-only check passed. Command `py -3.14 tools/run_full_opening_acceptance.py --port 8120`; raw result: `[FAIL] player_stays_on_interior_floor_through_first_corridor_combat: default-attack approach must not climb the player onto ceilings or exterior geometry`, with grounded player before `(37.7437286,30.875,20.2686234)` and after ordinary default-attack victory `(43.6553001,33.875,29.8802052)`, vertical_drift `3.0`; actor remains loaded, successful strike and victory/open-route checks pass. Evidence: `review/first_minute_acceptance/20270101T163708Z/result.json` and screenshot `G:/Github/phyxel/screenshots/screenshot_20270101_114608_446.png`, visibly showing the animated player standing/climbing high on corridor wall geometry. This is a default-attack approach/step-up collision defect, not route authoring or a locked door.

## 2027-01-01 — EndarSpire2 — feature-request
A data-authored character-creation menu needs a generic player-click action that assigns one value selected at random from an authored finite list to a story string variable, with editor/standalone parity and deterministic seeding available to tests. Current menu actions can set a fixed value or numerically adjust a bounded value, so a visible Random Name button cannot truthfully implement its behavior without hardcoding one name or inventing project-side runtime code. Please add an action such as `set_story_variable_random_choice` accepting `name`, `choices`, and optional `seed_variable`; expose the resulting value through the existing story binding immediately. Reproduction: the project can bind its name text input to `story.player_name`, but there is no supported menu action that chooses among authored string candidates.

## 2027-01-01 — EndarSpire2 — bug
A game project with a data-authored HUD screen gated by `equipment.open` needs the ordinary bound `ToggleCharacter` action to expose that screen (or a documented generic player action that does), with editor/standalone parity. On the current promoted build, settings.json binds C to ToggleCharacter and the HUD contains an interactive `hud_equipment`, but after closing all modals the player input does nothing visible. Commands/raw result: `inject_input({keys:[C],hold:0.12})` -> `{active_injections:1,hold:0.11999999731779099,injected:[C],success:true}`; after the injection `ui_widgets({interactive_only:true})` -> `{count:0,success:true,widgets:[]}` while `screens` still lists registered `hud_equipment`. Please either make ToggleCharacter drive the relevant character/equipment provider or expose a generic bindable toggle action and document the intended provider/screen contract.

## 2027-01-01 — EndarSpire2 — bug
A source bitmap font with a 512x512 atlas and embedded TXI metrics does not render its glyphs correctly. The atlas stores ASCII in a 16-column physical layout, while upperleftcoords/lowerrightcoords use the source font's logical coordinate convention and texturewidth is 5.120000. A label using this named font returns the correct text and widget bounds, but the screenshot shows only narrow vertical fragments; direct pixel checks show the engine samples transparent/guide portions (for example the TXI rectangle for ASCII E is transparent while the actual E is elsewhere in the physical atlas). Command: fire_trigger transition_to_m01ab followed by ui_widgets and screenshot; raw visible result was text='Endar Spire - Starboard Section' in widget readback but no readable caption in screenshot G:/Github/phyxel/screenshots/screenshot_20270101_133559_969.png. Please support the source TXI logical atlas/texturewidth semantics for high-resolution bitmap fonts, or expose a documented project import conversion that preserves glyph placement.

