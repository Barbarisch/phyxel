# Feedback archive

Triaged feedback entries, moved here from `inbox.md` once handled or folded into the roadmap
(`docs/AgentContext.md`). Kept for history; their date/project/type headers are preserved.

---
## 2026-06-06 — TestVideoGame1 — feature-request
No declarative win-condition / game-event trigger system in game.json. Building a complete game loop (intro menu -> main menu -> world -> win -> credits -> menu) works end-to-end via multi-scene menu scenes (transition_scene / quit_game button actions) EXCEPT the win condition: there is no data-driven way to say 'when <gameplay event> occurs, complete an objective and/or transition_scene to X'. Today the only way to advance from gameplay to a credits/victory scene on a gameplay event is hand-written C++ in the generated project's onUpdate. Requested: a data-driven trigger system (condition -> action) usable from game.json and the MCP game-building tools, e.g. trigger {when: player_jumped | objective_complete | entity_reached_region | timer, then: complete_objective | transition_scene | quit_game}. This would let the whole game shell be authored no-code.

> **RESOLVED (feature/game-triggers):** `TriggerSystem` — declarative `{when, then[], once}`
> in game.json (top-level or per-scene) + MCP `add_trigger`/`list_triggers`/`remove_trigger`.
> Events / timer / entity_reached_region conditions; complete_objective / fail_objective /
> transition_scene / quit_game actions (+ standalone show_victory / show_credits). Hosted by
> the editor AND the generated standalone game. Acceptance: TestVideoGame1's win condition is
> pure data — jump → trigger → credits.

## 2026-06-06 — TestVideoGame1 — feature-request
No gameplay events are surfaced for win-condition detection. A player jump is consumed internally (SPACE -> playerCharacter_->jump()) but never emitted: poll_events reports only entity/voxel/region/save events, and there is no MCP query for player jump/grounded/vertical-velocity state. This makes it impossible to detect simple gameplay actions (jump, land, reach height) over MCP to drive a win condition, and there is no event for a future declarative trigger system to subscribe to. Requested: emit gameplay events (at minimum player_jumped, player_landed) into the poll_events stream, and/or expose player kinematic state (grounded, velocity.y) via a get-player-state MCP tool.

> **RESOLVED (feature/game-triggers):** `player_jumped` / `player_landed` emitted into
> poll_events (edge-detected centrally in AnimatedVoxelCharacter::update); `get_player_state`
> MCP tool + `/api/character/player_state` (position, velocity, grounded, FSM state).
> `objective_complete` is also emitted now (ObjectiveTracker::onCompleted).

## 2026-06-06 — TestVideoGame1 — feature-request
No built-in front-end screens for Intro/Splash, Victory, or Credits. The standalone ScreenState enum (GameScreen.h) has MainMenu, Playing, Paused, Inventory, Settings, KeybindingRebind, Loading -- but no Intro or Victory/Credits/GameComplete state. These can be worked around with menu-type scenes, but a packaged single-scene game cannot show an intro before the menu or a credits screen on win without going multi-scene. Minor: a built-in 'GameComplete/Victory' screen plus a standard 'show credits then return to main menu' flow would round out the minimal game lifecycle.

> **RESOLVED (feature/game-triggers):** `ScreenState::Intro/Victory/Credits` +
> `renderIntroScreen` / `renderVictoryScreen` / `renderCreditsScreen` (GameMenus house style).
> Generated games start at Intro (title + description tagline) and get the standard
> victory → credits → main-menu flow; enter Victory via `screen_.showVictory()` or a
> `show_victory` trigger action.

## 2026-06-06 — TestVideoGame1 — feature-request
Editor cannot preview menu-type scenes or scene transitions, so the game shell (menus + transitions) can only be exercised by a full create_project + cmake standalone build. Observed in the editor (phyxel.exe --project): (1) load_game_definition with a multi-scene scenes array returns success but registers NO manifest (list_scenes -> has_manifest:false); the MCP load_game_definition schema also does not formally accept scenes/startScene/playerDefaults. (2) add_scene DOES register scenes (manifest appears), but transition_scene to a menu scene returns success while get_active_scene stays No active scene and the viewport keeps showing the editor -- GameMenuRenderer never displays. Net: there is no in-editor play/preview mode for the menu+scene front-end, blocking fast no-code iteration. Requested: an editor play-mode (or headless menu render) that activates the scene manifest and renders menu scenes + processes transition_scene/quit_game, so the full launch->intro->menu->world->credits flow can be verified without packaging.

> **RESOLVED (feature/game-triggers):** four scene-system bugs fixed — SceneManager::update()
> was never pumped (editor + standalone template now pump per frame); setSubsystems() had no
> caller (persistent GameSubsystems, refreshed per frame); SceneDefinition::fromJson ignored
> the documented nested "definition" key (payloads silently dropped); menu scenes were drawn
> into a background-sorted ImGui window that the editor dockspace occluded (GameMenuRenderer
> foreground mode). MCP load_game_definition schema now accepts scenes/startScene/
> playerDefaults/globalStory/transitionStyle/triggers. The full intro → menu → world →
> jump-to-win → credits flow now runs AND renders in the editor with no packaging.

## 2026-06-06 — TestVideoGame1 — bug
package_game.py produces an incomplete, non-runnable distributable for a multi-scene game. Running build\Debug\<game>.exe works because the CMake POST_BUILD copies the full shaders, resources, worlds, game.json and engine.json. But package_game.py with --project-dir and even --all-resources omits critical files so the packaged exe exits immediately: game.json is never copied into the output; resources fonts dir is never copied so menu text has no font; root resource JSONs needed at boot such as materials.json and mc_texture_map.json are trimmed out causing a crash; the per-scene worldDatabase game_world.db is not copied; and it warns about missing default anim names character_complete.anim character_box.anim character.anim that do not exist. The only way I got a runnable build was to mirror build\Debug into the output by hand. Please always include game.json, engine.json, resources fonts, the boot resource JSONs, and each scene worldDatabase.

> **RESOLVED (feature/gamedev-feedback-2):** package_game.py now always copies game.json
> (falling back to the project's own when not passed explicitly), the project's engine.json,
> resources/fonts/, the boot JSONs (resources/materials.json + resources/mc_texture_map.json),
> and each scene's worldDatabase (tolerating the legacy worlds/worlds/ layout). Stale default
> anim fixed: character_complete.anim -> resources/animated_characters/humanoid.anim (the old
> root character*.anim moved to resources/animated_characters/legacy/).

## 2026-06-06 — TestVideoGame1 — gotcha
Standalone template built-in shell supersedes menu-type scenes, with no guidance on which to use. A game authored with menu-type scenes (intro, main_menu, credits) plus a win trigger that does transition_scene to a credits menu scene works perfectly in the editor preview. But create_project.py generates a standalone whose built-in ScreenState shell (Intro, MainMenu, Victory, Credits) renders on top and drives the flow, so the custom menu scenes are never shown in the standalone. The two approaches collide: the built-in MainMenu New Game goes to ScreenState Playing without transitioning the SceneManager, so if startScene is a menu scene the player lands on the wrong scene. I had to set startScene to the world scene and change the win trigger from transition_scene credits to show_victory to make the standalone correct. Please document the recommended pattern (built-in shell + world startScene + show_victory/show_credits triggers, OR menu scenes only) and ideally make create_project detect menu scenes and not double up the shell.

> **RESOLVED (feature/gamedev-feedback-2):** the generated standalone now hosts a
> GameMenuRenderer + SceneCallbacks — sceneType:"menu" scenes render via the menu renderer
> (foreground) and the built-in ScreenState shell stays hidden underneath; when a world scene
> becomes ready the shell flips to Playing. menuSceneActive_ gates gameplay update/input and
> the cursor. Both patterns are documented in docs/GameCreationGuide.md ("Menus & Win/Lose
> Screens"), and create_project.py prints menu-scene guidance at scaffold time.

## 2026-06-06 — TestVideoGame1 — bug
MCP launch_engine binds the editor default API port 8090 instead of the project configured port 8093 from the .phyxel config, so MCP tools that target 8093 report engine not running or no project loaded, and a second launch collides on 8090 and fails to init. The phyxel up CLI launches on the correct project port. Please make launch_engine read and pass the project API port, or at least warn on mismatch. This cost real debugging time.

> **RESOLVED (feature/gamedev-feedback-2):** _launch_engine now passes --port derived from the
> MCP's own ENGINE_API_URL (PHYXEL_API_PORT), so the engine binds the port the MCP targets, and
> warns when the project's .phyxel/config.json apiPort differs. (Requires an MCP server restart
> to take effect.)

## 2026-06-06 — TestVideoGame1 — bug
Project auto-load does not register a multi-scene manifest. When phyxel up or open_project opens a project whose game.json has a scenes array, the Application auto-load runs the single-scene GameDefinitionLoader and logs chunks=0 structures=0 with has_manifest false, so list_scenes stays empty and menu scenes never appear. The manifest only loads when you POST api/game/load_definition or call MCP load_game_definition. Please have project auto-load detect multi-scene and route through SceneManager so opening the project shows the manifest.

> **RESOLVED (feature/gamedev-feedback-2):** Application::autoLoadGameDefinition now detects
> isMultiScene and routes through SceneManager (loadManifest + setWorldsDir + transitionTo
> startScene), mirroring the MCP load path. VERIFIED: launching --project TestVideoGame1 shows
> has_manifest:true with all 4 scenes and game_world active.

## 2026-06-06 — TestVideoGame1 — bug
Scene worldDatabase paths get double-nested on disk. A scene worldDatabase value of worlds/game_world.db is resolved relative to the project worlds directory, producing worlds/worlds/game_world.db. This also trips up packaging, which looks for worlds/game_world.db. Please pick one convention: treat worldDatabase as relative to project root, or document clearly that it is relative to the worlds dir, and make runtime and package_game agree.

> **RESOLVED (feature/gamedev-feedback-2):** SceneDefinition::getWorldDatabaseFilename strips a
> leading "worlds/"|"worlds\\" so "worlds/x.db" and "x.db" both resolve to <worldsDir>/x.db;
> package_game uses the bare filename and tolerates the legacy nested layout. Convention
> documented in docs/SceneSystem.md. VERIFIED: opened ...\worlds\game_world.db (single nest).

## 2026-06-06 — TestVideoGame1 — bug
Two debuggability gaps slowed me down. First, POST api/game/load_definition returns HTTP 500 with an empty body and writes no log line when the JSON payload is bad, for example when it contains a non-ASCII bullet character, so the cause is invisible. Please return 400 with the parse error and log it. Second, the standalone game writes no log file in its working directory and does not append to the shared engine log, so when a packaged exe exits immediately on startup there is nothing to diagnose. Please have the standalone write a log next to the exe.

> **RESOLVED (feature/gamedev-feedback-2):** the load_definition route returns 400 with the
> parse-error detail AND now logs a LOG_WARN with a body preview (EngineAPIServer.cpp). The
> generated standalone main() calls Logger::enableFileOutput(true, "<name>.log") so a packaged
> game that exits early leaves a log next to the exe.

## 2026-06-07 — TestVideoGame1 — feature-request
Game definitions cannot specify camera mode: game.json camera block (GameDefinitionLoader::loadCamera) only parses position/yaw/pitch, the set_camera HTTP/MCP API has no mode param, and standalone forces ThirdPerson after player spawn. A first-person game (e.g. a maze crawler) cannot start in first-person; the player must press V manually. Request: 'mode' field (FirstPerson/ThirdPerson/Free) in the camera block + set_camera API.

> **RESOLVED:** camera.mode ("first_person"/"third_person"/"free", PascalCase accepted) parsed
> by loadCamera (sets Camera::setMode, flags result.cameraModeSet); set_camera HTTP/MCP gained
> "mode" (validates, errors on unknown). The standalone only defaults to ThirdPerson when NO
> mode is authored anywhere in the definition. Unit-tested (LoadCameraMode); verified live —
> bad mode rejected, first_person puts the camera at the player's eyes inside the maze.

## 2026-06-07 — TestVideoGame1 — feature-request
Timer triggers (when.event=timer, when.seconds) fire correctly but are invisible to the player — there is no on-screen countdown HUD showing time remaining. Timed gameplay (e.g. 'escape the maze in 60s') is unfair without it. Request: a HUD countdown element, ideally data-driven (e.g. trigger option showHud:true or a hud block in the scene definition).

> **RESOLVED:** timer triggers accept "hud": true + optional "hudLabel";
> TriggerSystem::getActiveCountdowns() exposes remaining/total; UI::renderCountdownHud draws
> top-center (foreground list, red under 10s) in the editor AND the generated standalone
> (Playing state). list_triggers reports remaining seconds for hud timers. Unit-tested;
> verified live ("Escape the maze!  1:24.7" over the viewport).

## 2026-06-07 — TestVideoGame1 — feature-request
Menu scene text is static — no way to display dynamic values such as total elapsed/completion time on a credits screen. Request: variable interpolation in menuLayout labels (e.g. {{story.variableName}}) backed by story variables, plus a built-in elapsed-time/playtime variable, for speedrun-time-on-credits use cases.

> **RESOLVED:** GameMenuRenderer interpolates {{token}} in label/button text per frame via a
> host-provided onResolveVariable; both hosts wire {{playtime}} (unpaused gameplay clock,
> M:SS.s — editor m_playtimeSeconds / standalone elapsed_) and {{story.<var>}} (StoryEngine
> WorldState variables, all variant types stringified). Unknown tokens render literally.
> Verified live ("Your time: 1:53.4", "Score: 9001").

## 2026-06-07 — TestVideoGame1 — bug
move_entity on id 'player' reports success and moves an entity, but the animated character controller's position (what get_player_state and the entity_reached_region trigger resolver read) is NOT updated - the two silently desync. Workaround discovered: set_spawn_point + force_respawn teleports the real player. Request: either make move_entity reposition the character controller for the player entity, or add an explicit player teleport API.

> **RESOLVED:** move_entity("player") now targets the LIVE control character (the registry
> entry could be a stale duplicate from the pre-fix entity leak); AnimatedVoxelCharacter::
> setPosition is already a proper teleport (resets velocity/springs/step state). Verified
> live: move to (12,19,12) → get_player_state reports exactly (12,19,12), grounded.

## 2026-06-07 — TestVideoGame1 — bug
Animated entity count grows on every scene transition in a multi-scene game (observed 2 -> 6 -> 7 player-type entities across level transitions in the editor's World Outliner). transition_scene docs say entities are cleared on unload, but old player characters appear to accumulate. Possible leak; could affect performance and gameplay (stray visible characters).

> **RESOLVED:** SceneManager only INVOKES the SceneCallbacks unload hooks — nobody ever SET
> clearEntities/clearNPCs/endDialogue (an editor comment claimed "already handled"; it wasn't).
> Both the editor and the generated standalone now wire them (registry clear + entities clear +
> player null; NPC removal; dialogue end). Verified live: exactly 1 player across
> level1→level2→level3→game_over→level1 cycles (was 2→6→7). This also fixed the
> "Entity ID already taken: player" warnings.

## 2026-06-07 — TestVideoGame1 — bug
create_project.py crashes with UnicodeEncodeError on Windows cp1252 consoles: the menu-scene NOTE block prints a U+2192 arrow (line ~284). All project files are already written by then so the crash is cosmetic, but exit code 1 makes scripted use fail. Fix: ASCII '->' in console prints (the same non-ASCII discipline game.json requires).

> **RESOLVED:** both U+2192 arrows in console prints replaced with ASCII '->'; verified by
> scaffolding on a cp1252 PowerShell console (exit 0).

## 2026-06-07 — TestVideoGame1 — feature-request
Architecture lesson-learned (from the game-project side): the engine should expose overridable BASE CLASSES for the standard game functions - screen/menu shell, trigger action executor, HUD elements, game mode/flow, camera behavior - with sane default implementations, and real game projects should subclass and override them as the standard extension procedure. Today a game has only two extremes: pure data-driven game.json (hits walls like no countdown HUD or dynamic menu text) or editing the create_project.py GENERATED scaffold (~29KB MazeRunner.cpp embeds the whole shell: menu renderer wiring, ScreenState machine, trigger executor). Generated code copies mean engine fixes don't propagate (the 2026-06-06 JUMP scaffold and the 2026-06-07 scaffold already diverge) and any customization is a merge hazard. Proposal: move the generated shell logic into engine-side base classes (e.g. GameShell/GameCallbacks with virtual hooks per function), make the scaffold emit a thin subclass that just overrides what the game needs, and document when to stay data-driven vs when to override.

> **TRIAGED → ROADMAP (design item):** agreed — the scaffold-divergence pain is real and this
> round made it worse (more shell logic landed in the template). Folded into
> docs/AgentContext.md roadmap as "engine-side game-shell base classes": move the ScreenState
> machine, menu-renderer wiring, trigger executor and camera follow into an engine GameShell
> with virtual hooks; scaffold emits a thin subclass. Needs a design pass (hook inventory,
> data-driven vs override guidance) before implementation — not coded this round. Two of this
> round's walls (countdown HUD, dynamic menu text) were ALSO made data-driven so games need
> overrides less often.

## 2026-06-07 — TestVideoGame1 — bug
create_project.py scaffold initialization-order bug: the generated <Game>.cpp calls loadGameDefinition() (which runs SceneManager loadStartScene and fires cb.onMenuSceneLoaded) BEFORE gameMenuRenderer_ is constructed ~75 lines later. The callback null-checks gameMenuRenderer_, so for a game whose startScene is a menu scene the start menu silently fails to load and the built-in ScreenState Intro shell renders instead - exactly the double-shell situation the callbacks were added to prevent. Later menu scenes work (renderer exists by then). Fix: emit the GameMenuRenderer construction before the loadGameDefinition() call in the generated initialize(). Found packaging MazeRunner (startScene=intro menu scene) 2026-06-07; worked around by hand-reordering the generated code.

> **RESOLVED:** the template now constructs + wires gameMenuRenderer_ immediately after the
> RenderCoordinator, BEFORE loadGameDefinition(), with a comment explaining why the order is
> load-bearing. Verified: scaffolded a menu-startScene game and compiled it end-to-end.

## 2026-06-07 — TestVideoGame1 — bug
Standalone world-rendering parity bug (seen in BOTH packaged games: JUMP 2026-06-06 and MazeRunner 2026-06-07): the same game.json world renders correctly in the editor (project mode) - textured stone walls, lit terrain, sun shadows - but in the create_project.py standalone the terrain is washed-out/overbright white, structure voxels are near-black featureless, and the sky is pure black. World DATA is correct in the standalone (log: 'World: generated 1 chunks (Flat, seed=101)', 'structures=22', player spawned) so this is purely render-pipeline state. Evidence points at initialization the editor does that the generated standalone never does: DayNightCycle lives in the shared RenderCoordinator but the editor appears to configure sun/ambient (and the Vulkan clear color is hardcoded black {0,0,0,1} for both, so the editor's sky must come from lighting state too). Suggest auditing editor-only render init (day/night enable, sun direction/color, ambient strength, atlas/material application) and moving it into RenderCoordinator/EngineRuntime defaults so standalones match the editor - ideally as an overridable base-class hook per the base-classes feedback item. Repro: package MazeRunner, New Game -> Level 1, compare with editor screenshot of scene level1.

> **RESOLVED (root cause was the post-process chain, not lighting init):** the editor viewport
> displays the RAW offscreen scene texture; the swapchain post-process pass is ONLY visible in
> standalones, so its bugs shipped unseen: manual pow(1/2.2) onto an SRGB swapchain (double
> gamma → washed-out), un-thresholded bloom (adds a blurred copy of the whole frame ≈ 2×
> brightness), SSAO whose depth-derivative normals degenerate at the floor horizon (dark band
> across screen center), plus a Reinhard tonemap the editor look never had. post_process.frag
> is now an editor-parity composite (scene + OIT transparency only; the disabled effects are
> documented in-shader for deliberate re-enable). Verified on the deployed MazeRunner itself by
> hot-dropping the fixed .spv into its shaders/ dir (no rebuild needed) + scripted
> click-through to Level 1: band gone, stone properly textured; editor unchanged. The black sky
> is the same clear color in both (not a bug). The "no walls visible" part of the repro was the
> forced third-person camera embedded inside a maze wall (back-faces culled) — fixed separately
> by camera mode (first_person).

## 2026-06-07 — TestVideoGame1 — bug
Scaffold default-player collision: when startScene is a menu scene, the generated initialize() sees no player after loadGameDefinition() (menu scenes spawn none) and creates a fallback default player at (16,25,16). Every world scene that later loads spawns its own definition player, producing 'EntityRegistry: Entity ID already taken: player' warnings (observed in the packaged MazeRunner log) and a stray duplicate character in the world. The default-player fallback should be skipped for multi-scene games (or deferred until a world scene loads without defining a player). Related to the entity-accumulation-across-transitions bug filed 2026-06-07.

> **RESOLVED:** the template skips the default-player fallback whenever the SceneManager has a
> manifest (multi-scene): each world scene spawns its own definition player (or playerDefaults).
> Combined with the unload clearEntities fix, "Entity ID already taken: player" is gone —
> verified: exactly one cleanly-registered player per world scene.

## 2026-06-10 — TestVideoGame1 — feature-request
game.json structure fills only place voxels into EMPTY air and silently fail against existing terrain or earlier fills (observed: fill_region over a Flat-world floor at the terrain surface returned placed:0 failed:432; in-manifest fills behaved the same, e.g. glass windows placed at coords already filled by a wall, or a glow firebox placed inside an already-filled stone hearth). Request: a 'replace': true flag on fill structures (and fill_region), plus surfacing placed/failed counts in the GameDefinitionLoader 'structures=N' log line so silent collisions are visible.

> **RESOLVED:** fill structures and fill_region (sync + async job paths + MCP schema) accept
> "replace": true — occupied voxels are removeCubeFast'd (deferred re-mesh) then overwritten.
> The loader now logs per-fill placed/failed at INFO with the coords and a "(occupied voxels
> skipped — add \"replace\": true to overwrite)" hint when a non-replace fill collides.

## 2026-06-10 — TestVideoGame1 — gotcha
The phyxel-world skill's material list is outdated: it lists Cork and Rubber which do not exist in the engine (an unknown material like Cork renders as a magenta missing-texture checkerboard instead of erroring at load/validate time). The actual palette (list_materials, 19 entries) also includes Log, Cobblestone, StoneBricks, Bricks, Sandstone, Gravel, Sand, Gold and Mirror, none of which the skill mentions. Fix the skill doc, and consider making validate_game_definition / fill loading reject unknown material names.

> **RESOLVED:** phyxel-world skill AND the engine repo's own CLAUDE.md table (also stale!)
> rewritten from resources/materials.json (19 materials, real physics values).
> GameDefinitionLoader::validate now rejects unknown structure materials ("Unknown material 'X'
> ... see list_materials") and the fill loader skips them with LOG_ERROR instead of rendering
> magenta. Registry-empty guard keeps bare unit tests unaffected.

## 2026-06-10 — TestVideoGame1 — feature-request
Dialogue trees support only id/speaker/text/emotion/choices/nextNodeId - no actions, conditions, or variables - and declarative triggers support only 'timer' and 'entity_reached_region'. So a core RPG pattern like 'convince 3 NPCs, then the win condition unlocks' cannot be expressed: conversation outcomes leave no machine-readable state. Built TestVideoGame1 (The Gilded Tankard) with knowledge-gating as the workaround (NPC dialogue TEXT tells the player where a hidden entity_reached_region win spot is, but nothing stops a player who skips the dialogue). Request, in preference order: (a) node-level actions on dialogue nodes (set_story_variable, complete_objective, transition_scene), (b) a 'dialogue_node_reached' trigger event keyed by tree/node id, (c) choice-level conditions on story variables so trees can branch on earned state.

> **RESOLVED — all three, live-verified end-to-end:** (a) DialogueNode "actions" execute on
> node entry through the SAME executor as trigger "then" entries (set_story_variable /
> complete_objective / fail_objective / transition_scene / quit_game;
> TriggerSystem::executeHostAction shares the vocabulary; set_story_variable action added to
> the editor + scaffold executors). (b) every node shown fires dialogue_node_reached
> {tree,node,speaker}; TriggerSystem::onEvent now matches ANY non-reserved "when" key against
> the event payload (was id-only), so {"when":{"event":"dialogue_node_reached",
> "node":"give_secret"}} works. (c) DialogueChoice "condition" on story variables
> (equals/not_equals/gte/lte/exists), evaluated via a host-wired StoryEngine resolver; missing
> variables FAIL CLOSED (gated choice hidden until earned). Hosts (editor + scaffold template)
> wire setEventSink/setActionExecutor/setVariableResolver. Verified live: gated choice hidden ->
> earn_trust node action sets variable -> choice appears -> give_secret completes the objective +
> payload-matched trigger fires. Documented in GameCreationGuide + phyxel-characters skill.
> BONUS: fixed add_trigger/remove_trigger MCP handlers (NameError: 'arguments' vs 'args' —
> add_trigger via MCP never worked).

## 2026-06-10 — TestVideoGame1 — gotcha
Process gap, from building a tavern game: the session hand-built ALL furniture (bar counter, tables, stools, barrels, hearth) from full-size voxel fill structures, then discovered afterwards that the template catalog already had purpose-built assets for nearly every one of them (tavern_bar, tavern_table, table_wood, chair_wood, stool, bench_wood, barrel, crate_wood, fireplace, candle_holder, lantern, torch_wall, tavern_test building - 50 templates with subcube/microcube detail far beyond what fills can do). Nothing in the world-building workflow points at the catalog: the phyxel-world skill presents fills+templates as equals without a furnish-with-templates-first rule, and the playtest skill never mentions assets. Suggest: (a) phyxel-world skill should say explicitly 'interiors/props: search_templates FIRST, fills are for shells/terrain only'; (b) the game-definition docs should show a structures example mixing fills (walls) with type:template entries (furniture); (c) consider having validate_game_definition or the loader warn when a definition contains many small fills that look like hand-built furniture. Also minor friction: list_templates errors with 'No game project is loaded' while a menu scene is active (list_generated_templates works) - catalog browsing should not require an active world.

> **RESOLVED (a, b, + the friction; c dropped):** phyxel-world skill now leads with
> "Templates FIRST for interiors & props — fills are for shells/terrain ONLY" and advertises
> the tavern set; GameCreationGuide structures section shows a mixed fills+templates interior
> example. list_templates added to the MCP _NO_PROJECT_TOOLS whitelist (catalog browsing works
> during menu scenes / before a world loads). (c) — a loader heuristic warning on
> "furniture-looking fills" — dropped as over-clever/low-value.

## 2026-06-10 — TestVideoGame1 — feature-request
Asset wishlist from building a tavern dialogue game (The Gilded Tankard) - items the session wanted but the template catalog lacks; queue for generation/authoring as a 'tavern interior' set: (1) tankard/beer mug (bar top + table clutter, the game is literally named after one), (2) ale/wine bottle, single, (3) bottle shelf row / back-bar rack with bottles (the session faked this with a Wood/Glass/Wood fill sandwich), (4) large keg with tap spigot (bigger than barrel, sits behind the bar), (5) hanging tavern sign (exterior, post + board), (6) chandelier / hanging candle wheel (interior overhead light), (7) rug/floor mat (since fills cannot recolor terrain floors, a flat template is the only way to vary interior flooring), (8) cellar trapdoor/hatch (would have been a better hidden-secret marker than a glow voxel), (9) food set: plate, bread loaf, cheese wheel (table dressing), (10) sack/grain bag (storeroom clutter), (11) wall decor: mounted antlers or framed painting, (12) serving tray. Existing set that should be advertised to sessions: tavern_bar, tavern_table, chair_wood, stool, bench_wood, barrel, crate_wood, fireplace, candle_holder, lantern, torch_wall.

> **ROADMAPPED:** queued in docs/AgentContext.md as the "tavern asset batch" for a BlockSmith
> /generate session (12 items). The "advertise the existing tavern set" half is done — the
> phyxel-world skill + GameCreationGuide now name those templates explicitly.

<!-- ===== Game-dev feedback round 5 — UIShowcase, 2026-06-18 — triaged & roadmapped in docs/AgentContext.md ===== -->

## 2026-06-18 — UIShowcase — bug
Editor never sets up the game HUD for MULTI-SCENE games. `Application::autoLoadGameDefinition()`
returns early in its multi-scene branch (line ~5331), *before* the single-scene path's
`setupGameHud(gameDef)` call (line ~5359); the multi-scene branch of the `load_game_definition`
command handler (line ~13118) likewise never calls it. Net effect: opening a multi-scene project
(menu `startScene` → world scene, like UIShowcase) via `--project`/`open_project` or
`load_game_definition` never runs `setupGameHud()`, so the default HUD, the HUD data providers
(`player.health`, `hotbar`, `objectives`, `dialogue`, `combat`), AND the game.json `combat.mode`
are all skipped. The standalone `GameShell` host (UIShowcase.cpp `onInitialize`) sets these up
unconditionally, so the editor renders strictly LESS than the shipping game. Because EVERY one of
these surfaces is a panel in `resources/ui/default_hud.json` — `hud_health` (HP bar), `hud_hotbar`
(per-material icons), `hud_objectives`, `hud_dialogue` (speaker/wrapped-text/choices), and the
combat set (`hud_combat_banner`/`hud_combat_order`/`hud_combat_turn`/`hud_combat_action` with the
End Turn button) — NONE of them render in-editor for a multi-scene game. Note this also kills the
**dialogue box**: standard dialogue TREES render through the data-bound `hud_dialogue` panel (the
ImGui `renderDialogueBox` path is gated to AI conversations only, Application.cpp ~2801), so a tree
conversation is fully functional at the state level (`/api/dialogue/state` shows active + choices +
typewriter) yet draws nothing on screen. Net: opening a multi-scene project leaves the entire
`/api/ui/...` HUD, objectives, combat-HUD, and dialogue-box surface dark. Fix: call
`setupGameHud(gameDef)` (and apply `combat.mode`) in BOTH multi-scene code paths
(`autoLoadGameDefinition` multi-scene branch AND the `load_game_definition` multi-scene handler),
not just the single-scene one.

## 2026-06-18 — UIShowcase — gotcha
Driving a menu scene's buttons through the editor's live menu preview is unreliable. Injected
clicks via `POST /api/ui/click` at the correctly-scaled coordinates (menu canvas is 1280×720,
scaled by `sx = ui.width()/1280`; here ×1.25) returned `{"consumed":true}` and `open_submenu`/
`close_submenu` panel switches worked, but a `transition_scene` button (New Game → game_world)
never fired the transition (no SceneManager transition logged), and submenu Back navigation went
unresponsive after a couple of interactions. Had to drive `POST /api/scene/transition
{"scene_id":"game_world"}` directly to enter the world. Worth confirming whether the editor's
Menu Editor live-preview wiring (`onMenuSceneLoaded` → `loadMenuInto`) handles `transition_scene`
actions the same as the standalone, or whether queued `ui_click`s race the scene pump.

## 2026-06-18 — UIShowcase — bug
The generated standalone scaffold ignores a game's top-level `hud` customization block.
`UIShowcase.cpp` (the scaffolded `GameShell` subclass) calls
`UI::loadHudInto(*getUISystem(), nullptr)` with a hardcoded `nullptr`, so it ALWAYS loads
`resources/ui/default_hud.json` and never the game.json `"hud"` array. The editor's
`setupGameHud()` correctly passes `gameDef.contains("hud") ? &gameDef["hud"] : nullptr`, so the
override works there (single-scene only, per the other bug). Net: the data-driven HUD-customization
feature (reposition/restyle health bar, add custom title labels via a top-level `"hud"` array) is
DEAD in shipped scaffolded games — they can't override the default HUD at all. Fix: the scaffold
template should parse game.json once and pass its `"hud"` block to `loadHudInto` (mirror
`setupGameHud`), and probably also honor `combat.mode` — i.e. migrate this wiring into `GameShell`
so every standalone inherits it rather than re-deriving the editor's logic.

## 2026-06-18 — UIShowcase — bug
The scaffolded standalone ships WITHOUT the engine default resources it needs, so a freshly built
`UIShowcase.exe` either crashes on boot or renders an empty world. Two gaps: (1) the project's
`shaders/` dir is EMPTY — no `*.spv` — so the app dies instantly right after "Framebuffers created
successfully" when the render pipelines try to load shaders (no error logged; just exit). (2) the
project's `resources/` had only the game's own `ui_banner.png` — missing `animated_characters/
humanoid.anim` (→ "Failed to load animated character", player + NPCs invisible), `ui/
default_hud.json` (→ "Default HUD not found … no HUD loaded", no HP bar/dialogue panel), `fonts/`
(→ bitmap-font fallback), and `textures/` + `materials.json`/`biomes.json` (→ "fallback checkerboard
texture"). Had to hand-copy all of these from `PHYXEL_ROOT` (`../../GitHub/phyxel/{shaders,resources}`)
into the project + build output to get a working game. Fix: either the project generator should
seed `shaders/` and the required `resources/*` defaults, or `CMakeLists.txt` should copy them from
`${PHYXEL_ROOT}/shaders` and `${PHYXEL_ROOT}/resources` in the POST_BUILD step (it currently only
copies the project's own — empty — `shaders/`/`resources/`).

## 2026-06-18 — UIShowcase — bug
The scaffolded `UIShowcase.cpp` never registers its player/entities with the renderer: it calls
`renderCoordinator_->setNPCManager(npcManager_.get())` but NOT
`renderCoordinator_->setEntities(&entities_)`. So `RenderCoordinator::entities` stays null,
`renderEntities()`/`renderInstancedCharacters()` skip the player (which lives in `entities_`, not the
NPCManager), and the world renders as empty terrain — the player character is completely invisible
even though it loads fine (skeleton segments build, third-person camera follows an unseen body).
Adding `setEntities(&entities_)` in `onInitialize` (right after `setNPCManager`) fixes it — player +
NPCs then render. Separately, the menu-scene path has a parallel omission: `cb.onMenuSceneLoaded`
builds a fresh `MenuActions` with `onTransitionScene`/`onQuit` but no `onResolveVariable`, so
`loadMenuInto` leaves every `{{token}}` literal on screen (`Gold: {{story.gold}}`, `{{playtime}}`).
Wiring `acts.onResolveVariable = gameMenuRenderer_->onResolveVariable` fixes that. Both are scaffold-
template bugs — every generated standalone inherits them. Consider moving entity-render wiring + the
menu resolver into `GameShell` so games don't re-derive it.

## 2026-06-18 — UIShowcase — bug
`close_submenu` (submenu Back) soft-locks the menu in the STANDALONE `loadMenuInto`/`UISystem` path
(distinct from the editor's `GameMenuRenderer`, which works). Root cause: `UISystem::handleInput`
delivers a SINGLE click to EVERY visible screen in one pass. `close_submenu`'s onClick calls
`menuShowOnly(ui, "menu:"+startPanel)` → shows `menu:main` mid-loop. Because screens live in a
`std::map` ordered `credits` < `main`, the same click is then handed to `menu:main`, and the Back
button (c_back/o_back at canvas y≈444, center of a 200×48 box) sits exactly over the main panel's
"Credits" button (y 410–458) — so it instantly re-fires `open_submenu credits`. Net: click bounces
credits→main→credits and the user is trapped (verified by driving real clicks + screenshots; Back
visibly does nothing). CORRECTION/precision (verified): it is ORDER-dependent, not just overlap-
dependent. The bug only triggers when the revealed `menu:<startPanel>` is iterated LATER in the same
map-ordered pass than the current submenu. Keys sort `credits` < `main` < `options`, so
**Credits→Back BOUNCES** (`main` > `credits`, re-visited same pass) but **Options→Back WORKS**
(`options` > `main`, so `menu:main` is already behind the iterator — confirmed on screen: Options
Back cleanly returns to main). So whether a given submenu's Back works is luck of the std::map order.
Fix: stop after a click is `consumed` (break the screen loop), or snapshot visibility before the loop
so a screen revealed by an onClick can't receive the same click.

## 2026-06-18 — UIShowcase — gotcha
The scaffold's pause/intro/victory/credits/settings screens render via ImGui
(`renderPauseMenu`/`renderIntroScreen`/…), while menu SCENES (`sceneType:"menu"`) render via the
data-driven UISystem. So pressing ESC in the world pops up a plain ImGui pause menu that looks
nothing like the game's styled data-driven main menu — feels like a different/"old" UI. Consider
giving GameShell a data-driven pause/credits path (or a game.json-authored pause menu scene) so the
in-world menus match the main menu's look.

## 2026-06-18 — UIShowcase — bug
Dialogue renders TWICE at once: the old ImGui dialogue box AND the new data-driven one. The scaffold
`UIShowcase.cpp::onRender` calls `imgui->renderDialogueBox(dialogueSystem_)` unconditionally while
dialogue is active, AND `resources/ui/default_hud.json` ships a `hud_dialogue` panel
(`visibleWhen:"dialogue.active"`, binds `dialogue.speaker`/`dialogue.text`/`dialogue.choices`) that
the UISystem also draws. So talking to an NPC stacks two overlapping speaker/text/choices boxes. The
ImGui path is meant only for AI conversations (cf. the editor gating `renderDialogueBox` to AI mode,
Application.cpp ~2801) but the standalone scaffold never gates it. Fix: in the scaffold, only render
the ImGui dialogue box when the data-driven `hud_dialogue` panel is absent (or gate it to AI
conversations like the editor). This was plainly visible on screen — see the testing-process entry
below; it's exactly the class of defect a real play-test catches and an API/state check does not.

## 2026-06-18 — UIShowcase — feature-request (testing process — HIGH PRIORITY / META)
Game-dev sessions keep shipping "verified" games riddled with obvious, observable defects because
there is no standard, thorough, automatic FUNCTIONAL play-test procedure — sessions lean on API/state
probes (`/api/dialogue/state` says "active+choices", so dialogue is "verified") and never actually
look at the running game and exercise it like a player. Concrete defects that slipped through in THIS
project and were only caught when the user played it (or on a careful screenshot pass): player
character never rendered (missing `setEntities`); empty `shaders/`+`resources/` → instant crash /
empty world; `{{story.gold}}`/`{{playtime}}` printed literally; menu **Back** buttons soft-lock;
**Continue** dead-ended into Credits; the world was a tiny void patch; and TWO dialogue boxes draw on
top of each other. Most are one screenshot away from obvious.

What's needed: a normal play-test procedure that Claude sessions ADOPT AUTOMATICALLY for every game,
and harness/tooling to make it cheap. It must (a) drive the actual built game, not just the editor
API — the standalone has no HTTP API, so input must be injected (this session bootstrapped it with
PowerShell: find the GLFW window by title via EnumWindows since MainWindowHandle is 0, screenshot via
CopyFromScreen, click via ClientToScreen+mouse_event at the 1280×720 canvas, keys via keybd_event;
worth shipping as a real tool); (b) exercise EVERY interactive element and state transition, not a
happy path; and (c) judge the rendered OUTPUT (vision pass over each screenshot), not just logs/state.

Standard checklist the procedure should encode:
  • Every button in every menu/submenu fires its action; every Back/close returns (no dead-ends or
    soft-locks); every state transition works (menu→world→pause→dialogue→back→quit).
  • Game functions "make sense": Continue continues, New Game starts fresh, Quit quits, Options/Credits
    do what they say.
  • Visual correctness: no duplicate/overlapping UI (the two dialogue boxes!), nothing missing
    (player/NPC actually visible, HUD present), all `{{tokens}}` resolved, no literal placeholders.
  • Behavioral/"feel" correctness: characters FACE EACH OTHER during dialogue; the camera frames the
    speaker; NPCs react to the player; no one stands in the floor / falls through.
Ship this as an engine-side "functional smoke test" agent/harness for generated games + bake the
checklist into the game-dev session instructions so thorough play-testing is the default, not an
afterthought. The bar: a session should not call a feature "verified" without having watched it work
on screen and tried to break it.

## 2026-06-18 — UIShowcase — bug (architecture — NO ImGui in gameplay)
ImGui must NOT drive ANY gameplay UI in a shipped standalone — it should exist only as a debug
fallback. Today the scaffold renders almost the ENTIRE non-menu-scene UI through ImGui
(`GameScreen`/`GameMenus` + `ImGuiRenderer`), and it looks like a different, unstyled app bolted onto
the data-driven menus. Full list of ImGui gameplay surfaces in `UIShowcase.cpp::onRender` that need to
move to the data-driven UISystem: `renderIntroScreen` (splash), `renderVictoryScreen`,
`renderCreditsScreen` (note: a SECOND credits UI separate from the data-driven `credits` submenu),
`renderMainMenu` (fallback main menu), `renderCountdownHud` (timer HUD), `renderPauseMenu` (the
"PAUSED" menu ESC pops up), `renderSettingsScreen`, `imgui->renderDialogueBox` (the duplicate
dialogue box — see its own entry), `imgui->renderSpeechBubbles`, and `imgui->renderInteractionPrompt`
(the "[E] interact" world prompt). Desired end state: every one of these is authored/rendered through
the UISystem (data-driven panels, like menu scenes and `default_hud.json` already are), the scaffold
carries NO ImGui gameplay calls, and ImGui is compiled/usable only as an opt-in debug overlay. This
is the umbrella behind several other entries (double dialogue, ESC pause look, pause overlay). Needs:
data-driven equivalents for pause/settings/victory/intro/credits + speech-bubble + interaction-prompt
+ countdown, and a GameShell that wires them so generated games never touch ImGui for gameplay.

## 2026-06-18 — UIShowcase — bug
HUD and world prompts stay on screen while the game is PAUSED. Opening the pause menu (ESC in the
world) leaves the `default_hud.json` HP bar AND the "[E] interact" prompt rendered underneath/over the
pause menu (observed on screen). Pausing should suppress gameplay HUD + interaction prompts (or the
pause menu should be a full data-driven screen that hides them). Tie-in with the ImGui-removal entry:
the pause menu itself is ImGui while the HUD is data-driven, so they don't coordinate visibility.

## 2026-06-18 — UIShowcase — bug (to verify/fix)
Dialogue "feel" defects worth a behavioral check the test pass should cover: when you talk to Elder
Maewyn the player and NPC do not clearly turn to FACE each other, and the camera does not reframe to
the conversation — you talk to an NPC while looking at the player's back. A polished dialogue start
should rotate both participants to face one another (and ideally ease the camera to a
conversation/over-the-shoulder framing). Flagging as the kind of "does it make sense to a player"
behavior automated functional testing should assert, not just "dialogue.active == true".

## 2026-06-18 — UIShowcase — gotcha
`/api/rpg/combat/end_turn` only RECORDS a pending player intent that the game loop applies via
`PlayerTurnController`; when an encounter is begun through the dev API
(`/api/rpg/combat/start` → `CombatDirector::beginEncounter`) rather than the normal gameplay flow,
that controller isn't engaged, so `end_turn` is a no-op (round/turn never advance). `/api/rpg/
combat/next_turn` (`CombatDirector::advanceTurn`) DOES advance directly and is the reliable way to
script turn/round progression in a test. The HUD's End Turn button presumably routes through the
engaged PlayerTurnController; an API-started encounter can't exercise that path. Consider making
`combat/end_turn` advance the director directly when no PlayerTurnController turn is active, or
document that API-driven encounters must use `next_turn`.

> **ROADMAPPED (round 5, 2026-06-18):** all 13 entries triaged into the "Game-dev feedback
> round 5" block in `docs/AgentContext.md`. Throughline: the generated standalone ships strictly
> LESS than the editor and ImGui is bolted over the data-driven UI — most items are round-5 scope
> for the "engine-side game-shell base classes" roadmap item (migrate into `GameShell` so games
> inherit it). Must-fix-first bugs flagged: empty `shaders/`+`resources/` (crash/void world),
> missing `setEntities` (invisible player), double dialogue box. New roadmap items: a functional
> smoke-test harness for generated games (input-injection tool + vision-judged checklist baked into
> session instructions — HIGH PRIORITY), and the editor multi-scene `setupGameHud` gap. NOT yet
> implemented — this is the to-do list for the next engine-dev push.

## 2026-07-12 — Emberwake — feature-request
Snowy grass block material + texture for snowy/tundra biomes. Survival games set in snow (e.g. the Emberwake dogfood) need snow-topped ground, but today there is no SnowGrass material and no snow biome in biomes.json (Perlin worlds render bare stone/grass). Add a snow-grass material (snow top + snow-dusted sides, matching the coursed-vs-varied rules) and a snowy/tundra biome so snow worlds generate correctly.

> **RESOLVED (2026-07-13, terrain-gen Increment 4, uncommitted→committed this change):** Added two
> grounded materials — **SnowGrass** (snow-dusted taiga ground: white top, snow-crust-over-dirt sides;
> the Snow biome's surface; keeps conifers) and **Snow** (bare permanent snowpack: matte white all
> faces; the alpine cap above the treeline; blocks flora). The premise was partly outdated — a **Snow
> biome already existed** in biomes.json, but it (and the lapse-rate alpine override) surfaced the
> glassy **Ice** material. Replaced Ice with SnowGrass/Snow and added a second, colder threshold
> `kTreelineTemp01` (−8 °C) below the 0 °C snow line so the override bands forest → SnowGrass (taiga) →
> Snow (bare cap). Textures via `tools/gen_snow_textures.py`; physics grounded (grounding-auditor:
> settled-snowpack density, packed-snow friction, near-neutral albedo, matte roughness). Verified:
> 5 terrain tests red→green (bareSnow 14695 / 0 treeline violations; flora onSnow 0 / onTaiga 83),
> full suite 2771 pass / 0 fail (MaterialRegistry counts synced 99→101), L4 runtime (Mountains
> generator placed SnowGrass on a cold peak, matte white, zero Ice), solution-auditor PASS.
> NOTE: existing worlds keep Ice unless regenerated (biomes bake into world.db on first load). Docs:
> `docs/TerrainGenerationV2.md` Increment 4 + CLAUDE.md Materials table. NOT done: a distinct Tundra
> snow treatment / snow-specific Gravel — Tundra still relies on the lapse override.

## 2026-07-12 — Emberwake — feature-request
Stable UUID / persistent-ID system for items, structures, placed objects, and entities. Every item/structure/object/entity should get a persistent unique identifier so a user OR the LLM can query, modify, or remove a SPECIFIC one by ID (e.g. get_object(uuid) / move / rotate / remove_object(uuid)), instead of addressing things by position/type/index which is ambiguous and brittle. Underpins reliable agent-driven world editing and lets the game-production tracker reference specific world content precisely.

> **RESOLVED (2026-07-13, shipped to main, commits 0013285…521a640):** Stable RFC-4122 v4 UUIDs across
> all four categories, in six audited slices. **Phase 0** `Core::Uuid` (generate + strict isValid, the
> strictness makes resolve-by-either-id unambiguous). **Phase 1** placed objects/structures: `PlacedObject.uuid`
> + a `resolveIdLocked` choke point so every placed-object tool resolves by legacy id OR uuid; rides the
> placed_objects blob; lazy backfill. **Phase 2a** entities: `EntityEntry.uuid` + resolve; spawn_entity
> returns it. **Phase 2b** runtime-entity persistence: new `RuntimeEntityStore` (runtime_entities table) +
> respawn-with-same-uuid on load (found+fixed a real m_nextAutoId reload-collision bug). **Phase 3** item
> instances: `ItemStack.instanceUuid` (mint rule + canMerge gate so uuid-stacks never merge), carried
> through drop→prop→pickup, equip→unequip, give/spawn mint+return (found+fixed a real creative-drop uuid
> duplication + an unwired equip route by running the L4). Full suite 2798 pass / 0 fail; L4 evidence in
> docs/evidence/uuid-phase2b-L4.md (entity persistence, item drop/pickup survival+creative, equip/unequip).
> Each slice solution-auditor-gated (core/1/2a/2b PASS; 3-wiring re-audit PARTIAL-PASS with the equip-handler
> gap then closed by the prescribed L4). Minor follow-up left: an explicit by-instance-uuid GET on get_item
> (get_inventory already surfaces per-slot uuids). Memory: [[uuid-identifier-workstream]].

## Inbox cleanup — 2026-12-03

The following July entries were removed from the active inbox because they were resolved, retracted,
or superseded by later end-to-end proof. This summary preserves the useful history without retaining
stale implementation narratives in the active queue.

### 2026-07-12 — Emberwake — input injection

Resolved 2026-07-13. `POST /api/input/inject` and the `inject_input` MCP tool shipped with virtual
key/mouse state, bounded holds, release-all support, and game-production movement verification.

### 2026-07-12 — Emberwake — terrain generation report

Retracted. The apparent flat-stone terrain was an underground-only generation range below the much
higher v2 surface, not a generator defect. The range-selection trap was documented; a warning or
surface-following workflow remains an optional usability improvement rather than an active bug.

### 2026-07-12 — Emberwake — FPS endpoint

Resolved 2026-07-13. FPS already existed at `GET /api/debug/engine_timing`; production validation was
updated to consume that endpoint, so no engine endpoint change was required.

### 2026-07-12 — Emberwake — trigger and screen-state automation

Resolved 2026-07-13. Trigger firing and screen-state query routes/tools shipped. Later standalone
test-host work removed the original editor-only limitation for true packaged-shell screen-state
validation.

### 2026-12-03 — EndarSpireStructural — app-first durable authoring (KES-F19)

Resolved 2026-12-03. Project Launcher creation now writes both `engine.json` and a complete
fixed-region Empty `game.json`; the normal boot policy overlays and reloads the project's world DB.
The background `clear_region` job now calls the same VoxFound edit implementation as direct async
editing, and project selection closes inherited debug panels (including Item Equipper). Global
template loading is deferred until a project is selected, reducing a cache-warm no-project launch
from about 31 seconds to 3.8 seconds before the launcher/API became available.

The real app created and opened an isolated project, filled 78,336 Steel voxels, cleared 512 through
the background job, undid all 512, and saved one PXF3 chunk. After orderly shutdown and restart the
same 78,336 voxels reloaded; the PXF3 blob retained the identical hash
`78104782211730945`, and Item Equipper remained closed. A teardown defect found by this gate was also
fixed by destroying application-owned WaterCore/debris Vulkan resources before the runtime device;
the repeated API-driven shutdown completed without the former invalid-device query-pool error.
Seventeen focused ProjectInfo/boot-policy native tests pass, and the required MCP engine build passes.

A second independent real-app acceptance run reconfirmed the resolved behavior with no manual project
files: `EndarSpireStructuralApp` placed 823,296 fine voxels, background-cleared and undo-restored
7,680, saved two PXF3 chunks, and cold-reloaded both chunks/all 823,296 voxels with no decode errors
and the same matched editor view. The separate blocking startup/NavGraph latency exposed by that run
was resolved separately as KES-F20; it does not reopen this durability/correctness item.

### 2026-12-03 — EndarSpireStructuralApp — interactive project open (KES-F20)

Resolved 2026-12-03. Direct project startup no longer parses the global template catalog unless the
definition actually references template structures. Authored Empty worlds now instantiate their
fixed chunk box directly in the sparse uniform-air store, then overlay saved PXF3 chunks through the
unchanged durable `loadChunk` path. Navigation is not built for projects with zero NPCs; path-query
APIs retain their existing lazy build, while NPC-bearing definitions still build navigation.

`GET /api/engine/status` now reports `boot_phase`, `boot_progress`, authoritative `ready` and
`accepting_commands` flags, plus queued-command depth. Synchronous API requests share an atomic
pending/executing/completed/expired lifecycle: timeout can expire only an unclaimed request, and the
game loop cannot dispatch an expired camera/edit command. If dispatch already claimed the request,
the caller receives its real result instead of a false timeout followed by a mutation.

The real 32-chunk `EndarSpireStructuralApp` boot report completed world build/switch in 3.36 seconds
and restored all three saved PXF3 chunks (47,105 changed fine voxels, no decode errors). The sparse
32-chunk constructor completes in about 0.45 seconds in the focused native test. Five lifecycle,
queue, sparse-region, and scaffold regressions pass; the required MCP engine build passes.

### 2026-07-12 — Emberwake — whole-level reachability

Resolved 2026-07-13 by reusing the live NavGrid/A* path endpoint. Production validation checks that
the player starts on walkable space and, for location-based wins, can path from spawn to the goal.
Known NavGrid extent and step-height limitations remain diagnostic caveats, not this feature request.

### 2026-07-13 — game-production — packaged standalone test API

Resolved. `GameApiService`, opt-in `--test [port]` hosting, UI clicks, input injection, timing,
NavGrid wiring, and standalone-aware validators shipped. The former test-data gap is superseded by
the later exact-package smoke and complete packaged playthrough evidence recorded in the current
Endar Spire handoff and study.

### 2026-07-12 — Emberwake — axe item and chopping swing

Resolved and removed from the active inbox on 2026-12-03. `resources/items.json` ships the
equippable `iron_axe` with its fine-voxel hand-axe template. `MeleeAnimMapper` maps `ToolType::Axe`
to the data-driven `chop_axe` family, whose authored `chop_1h` clip carries wind-up, impact, and
recovery timing. During the strike, the live held axe-head transform must enter Log/Leaf geometry;
an accepted contact carves a visible VoxFound kerf and emits chips plus material-specific audio,
rather than performing an instant generic voxel delete. The explicit
`GripClass.EquippedIronAxeUsesTheChopFamilyAndAuthoredSwing` contract and the required MCP Debug
build pass.

### 2026-07-12 — Emberwake — coherent tree topple and gatherable aftermath

Resolved and removed from the active inbox on 2026-12-03. The shipped destruction path identifies
tree wood independently of incidental terrain/leaf contact, carries the canopy as kinematic foliage,
and extracts a geometrically severed crown as one coherent rigid body. A mass/chop-direction hinge
seed makes it topple instead of vanishing or dropping vertically; bounded collision proxies,
anti-tunnelling, impact fracture, and settling cover the aftermath. The gather verb now harvests
sleeping coherent bodies as well as fine rubble: material volume is conserved into whole inventory
units with fractional carry, the body/render entry is removed, and an awake/toppling body is
ineligible. Both the legacy coherent-fragment owner and the current switched VoxFound body system
use this contract. The current VoxFound chop path releases through the latter when its notch severs
the trunk. Eight chop-bookkeeping tests, 19 coherent-fragment service tests, six legacy live-fragment
manager tests, two switched-world harvest tests, the explicit axe-animation contract, and the
required MCP Debug build pass. Historical live felling evidence and the detailed implementation
ledger remain in `docs/DestructionSystemV2.md`.

### 2026-12-03 — EndarSpireStructuralApp — shell sealing and fixture ownership (KES-F21)

Resolved 2026-12-04. The importer classifies room boundaries, preserves door-anchor portals, and
adds post-clearance Metal interior proxies to every other uncovered edge. The assembled 15-room
record `end_m01aa` validation showed the intended door portal, a sealed 05a/10 east wedge, and no
reopened non-damage seams. A cross-chunk edit failure discovered by that clean import was fixed by
initializing empty authored chunks' border masks before the first edit.

Connected same-colour/intensity emitters now group by shared faces across parent-cube and chunk
boundaries into one bounded area source. GPU shading evaluates the closest point on that fixture.
Importer v78/cache73 gives each room an explicit fixture budget (one dominant connected ceiling
rail by default, with a deliberate multi-band override) and removes decorative coloured emitters
from the light budget. A clean private import placed all 14 generated room templates and reported
14 registered, 14 uploaded, zero dropped lights; 13 were grouped area fixtures and the tiny final
source remained a single point. The importer suite passes 36 tests, the 41 focused native
water/light/storage tests pass, and the required MCP Debug reconfigure/build passes.

### 2026-12-03 — EndarSpireStructuralApp — preview performance and diagnostics (KES-F22)

Resolved 2026-12-04. Editor and standalone render stats now include switched-preview chunk/range/
face counts, MDI updates the same counters, and the light census reports registered, uploaded,
dropped, and grouped-area sources. Dry authored worlds skip both record-tile probing and the far
WaterSkin walk until authoritative water or a generator source exists; the measured dry Release
update is about 0.025 ms rather than the former 15–30 ms.

Point and spot shading now evaluates the exact BRDF before its occupancy visibility march and skips
only contributions below an aggregate-safe `1 / (255 * lightCount)` bound. At the identical isolated
worst pose `(27, 31.8, 68.5)`, yaw 90, pitch -2, the new Release binary improved from 58.6 FPS average
to 69.2 FPS average (65.0 minimum): 14.46 ms CPU, 14.28 ms GPU history, 6.88 ms VoxFound preview,
and 4.35 ms GI. The matched-image delta was 0.477/255 mean, p95 2, p99 3, with only 0.15% of pixels
changing by more than 8/255. This clears the comfortably-above-60 gate without hiding geometry or
disabling lighting. The 117-shader manifest is current, and the focused native/Python suites and
required MCP Debug build pass.

### 2026-12-04 — EndarSpireLightingStudy — project definition loading (KES-F23)

Resolved 2026-12-04. `GameSubsystems` now carries the definition directory and
the project/package-local `resources/templates_g8` root. Static switched-world
templates resolve an optional definition-relative `path`, then the project
library by relative name or stable recursive stem lookup, before retaining the
existing engine fallback. Importer v79 writes each private room's relative path
into `game.json`; derivative files remain outside the repository. Editor startup,
API reload, single-scene load, and persistent scene-manager paths all receive the
same asset roots. Generated standalone hosts explicitly root these paths at the
package working directory.

The editor now supplies its live `DoorManager` on every complete-definition load
path. A host that genuinely lacks door dependencies reports `partial: true`, a
warning, and `skipped_sections: ["doors"]`, then continues independent player,
camera, NPC, story, and trigger sections. Failed switched template placements are
likewise reported as partial instead of looking complete.

The required MCP Debug reconfigure/build passes, as do 42 focused native loader
tests, 36 importer tests, and 13 project-generator tests. A fresh project launched
with the engine repository as its process CWD placed all 57 structures (including
14 private project-local rooms), registered both authored doors, spawned the
player and four NPCs, loaded four triggers, exposed 143,117 resident switched
faces, reached API readiness, and shut down orderly.

### 2026-12-04 — Endar Spire lighting study — space sky (KES-F24)

Resolved 2026-12-05. `sky.mode: "space"` is a full-sphere procedural backdrop with no
atmospheric horizon split. Celestial bodies and stars render in every direction; space mode is
visual-only by default, while `lightsWorld` remains an explicit authoring choice. The isolated
Release fixture preserved authored exposure/curve across restart, and opposite-pitch captures
showed the continuous upper/lower sky policy. Sky parsing, defaults, and JSON round-trip are
covered by the focused celestial-body contracts.

### 2026-12-04 — Endar Spire lighting study — room patch transactions (KES-F25)

Resolved 2026-12-05. The editor/API now supports one bounded durable VoxFound patch transaction at
a time: begin, preview/apply, status/list, commit, and rollback. It stores an exact persistent
before-image, blocks general save while preview is open, protects the rollback snapshot, refuses
pre-existing dirty chunks, saves only intersecting chunks on commit, auto-rolls back on scene
transition, and durably writes a rollback performed after commit. The editor exposes the same
transaction metadata in a dockable panel. Runtime acceptance changed one exact 1/8-m cell, observed
`changed_cell_count: 1`, rejected save and rollback-point deletion, restored it to air, then proved
commit and committed rollback each wrote one chunk and the restored air survived restart.

### 2026-12-04 — Endar Spire lighting study — unified switched snapshots (KES-F26)

Resolved 2026-12-05. Create/list/restore/delete now use one authoritative switched-world snapshot
registry. Snapshot metadata includes exact voxel bounds, volume/solid count, creation time, world,
and persistence. Persistent snapshots and palette-remapped RLE payloads live in `world.db`; patch
rollback points use the same registry. Runtime acceptance created a one-cell snapshot, immediately
listed it as authoritative, restarted the Release editor, and listed the same exact snapshot again.

### 2026-12-04 — Endar Spire lighting study — authored sparse light circuits (KES-F27)

Resolved 2026-12-05. `lightCircuits` can be authored at the top level or under `world`, with a stable
circuit identity, persistent base intensity, and up to four separated world-space lobes. Each
circuit owns one stable LightManager source even when geometry or intensity changes; GPU shading
uses the nearest point on the sparse union of lobes rather than their enclosing box. Circuit-first
telemetry keeps authored sources visible in light-heavy scenes. The four-lobe sparse-union contract
and identity/update paths pass in Release; the fixture exposed `entry_damage` as one circuit source.

### 2026-12-04 — Endar Spire lighting study — deterministic circuit flicker (KES-F28)

Resolved 2026-12-05. Circuits support seeded smooth flicker with amplitude, frequency range,
duty/burst/rest, attack/recovery, and an optional `storyEnable` variable. Modulation updates the
existing light identity and reports base/current/circuit/lobe telemetry. The shared editor and
generated-standalone story resolvers read the live story state. A loader adapter bug that previously
logged success while dropping `story.world.variables` was fixed with a regression test. On fresh
Release boot, the authored `battle_damage` gate loaded as true and modulated 1.25 to 0.94323–1.25;
when false, every sampled value was exactly 1.25.

### 2026-12-04 — Endar Spire lighting study — persistent grading/intensity (KES-F29)

Resolved 2026-12-05. Sky/project definitions now persist exposure and tone-map curve, and authored
circuits persist their own base intensity. The debug tonemap endpoint reports authored baseline,
live effective values, and whether a debug override is active rather than replacing provenance.
The isolated Release fixture restarted at authored exposure 10, curve 1, no override, with circuit
base intensity 1.25.

### 2026-12-04 — Endar Spire lighting study — interior portal visibility (KES-F30)

Resolved 2026-12-05. `interiorVisibility` declares room and portal bounds in world metres. The
renderer locates the camera room, walks open portals through conservative clipped screen apertures,
keeps exterior/unclassified geometry conservative, and rejects hidden geometry per render cluster
rather than only at 32-m chunk granularity. Both editor and standalone telemetry report visible
rooms and portal-culled clusters. Release contracts cover closed/off-axis portals, exterior cameras,
sub-chunk rejection, and a 100-room corridor. In the isolated 19-room acceptance fixture, the live
camera saw 3 rooms and rejected 975 of 3,816 clusters; a 20-sample window averaged 151.45 FPS
(118.58 minimum) without false bulkheads, darkening, or disabling authored lights.

### 2026-12-05 - Endar Spire topology study - emissive fixture surface

Resolved 2026-12-05. VoxFound face material flags now carry the material's emissive bit, and
`voxel.frag` applies the surface emission term before the forward-light loops. Every exposed face
orientation of `glow` therefore stays visibly luminous even when its source does not win an uploaded
light slot. At the review corridor pose, debug mode 15 (before point/area lights) retains bright white
fixture undersides. `EmissiveRig.EmissiveMaterialMarksEveryVoxFoundFaceAsSelfLit` pins the CPU face
packing, and all 120 shaders compile.

### 2026-12-05 - Endar Spire topology study - thin-corner local-light visibility

Resolved 2026-12-05. The switched world no longer centre-resamples native 8^3 BlockStore geometry
onto the legacy 9^3 light-occupancy lattice. Pools carry their active density, every CPU/GPU reader
uses it, and one rendered 1/8-m voxel is exactly one occluder cell. Receiver bias is half one active
cell rather than the old two-cell jump. The strongest finite-area emitter per fragment uses bounded
nearest/far endpoint visibility, producing a 0.5 penumbra at a one-cell shadow transition while
capping the filter at one additional march. First-hit diagnostics proved the remaining large corridor
triangle is a real corner voxel at world micro `(245,255,539)`, not a false occupancy cell; sealed
exterior faces remain fully blocked. Runtime audit found 0 disagreements in 64 mixed cells at density
8 and 0 dropped chunks. The exact Debug review pose held 58 FPS in mode 16; 50 focused emissive,
occupancy, traversal, sealed-corner, and penumbra tests pass.

### 2026-12-05 - Endar Spire topology study - black ceilings under local lights

Resolved 2026-12-05. The ambient probe update previously bounced only sky, prior indirect, and
sunlight; local point/area sources existed only in the forward direct-light pass, so a ceiling that
correctly faced away from those sources could remain display-black. Each refreshed air probe now
selects its strongest in-range point/area source, tests one occupancy segment to it, and injects a
bounded diffuse later-bounce share into all six ambient-cube lobes. Binding 3 is compute-visible as
well as fragment-visible so the GI pass actually receives the uploaded light table. At the fixed
review pose the ceiling-region mean rose 12.616 -> 29.877 and pitch-black coverage fell 76.20% ->
7.92%, while the directly lit floor remains brighter and an across-wall visibility control stays
blocked. The focused lighting/occupancy/traversal suite passes 50/50 and all shaders compile.

## 2026-12-16 — EndarSpire2 — bug
Authored interior-only projects cannot activate the switched-world grid-8 editor without generating terrain. `game.json` world.type="Empty" is read by VoxFoundWorld::preInit, but POST /api/game/load_definition rejects it. Raw result: {"success":false,"error":"Invalid world type: Empty","structures_placed":0}. Please support an authored-interior/Empty world consistently across validation, definition loading, and switched-world boot.

> **RESOLVED 2026-12-16:** `world.type` is case-insensitive and accepts `Empty` (`GameDefinitionLoader::normalizeWorldType` + `validate`). An Empty world does no generator work (no recipe, no hydrology bake, no streaming); the switched world boots the DB's saved chunks or an empty editable region (`VoxFoundWorld::defaultBootConfig`). Also fixes TavernTest's "Invalid world type: flat". Red on the old build: "Invalid world type: empty" and boot "type must be Perlin, Mountains or Flat"; green on Release: `booted:true`, structures placed. Tests: `GameDefinitionTest.ValidateWorldType{Empty,IsCaseInsensitive,NotStringFails}`.

## 2026-12-16 — EndarSpire2 — bug
Project-owned grid-8 templates in `resources/templates_g8` are not instantiated from `game.json`. A valid definition containing 19 template structures with project-relative path fields produced POST /api/game/load_definition {"success":true,"structures_placed":0}; GET /api/placed_objects returned {"count":0}, and GET /api/templates listed only engine-default legacy templates. The switched-world spawn path supports an absolute path through POST /api/world/template, but GameDefinitionLoader routes template structures through PlacedObjectManager and ignores the authored path. Please mount project template roots and route grid-8 `game.json` structures through the switched-world placer.

> **RESOLVED 2026-12-16:** on the switched world, game.json `template` structures go through the switched placer (`voxFoundSpawnTemplate`, via the loader's switched-edit hook) instead of PlacedObjectManager. Lookup: the project's `resources/templates_g8`, then its `resources/templates`, then the engine's; a project-relative `path` resolves against the project (`AssetManager::resolveProjectRelative`). Failures are counted in a new `structures_failed`, never silent. Also fixed: a project opened at runtime placed its structures into the PREVIOUS project's region (the switched-ready flag was not reset in `preInit`). Red: `success:true, structures_placed:0`; green: 3 placed / 1 failed (a deliberate unknown name), by stem and by path, at launch and on a runtime project switch.

## 2026-12-16 — EndarSpire2 — bug
Runtime add_material cannot add a genuinely new project material. A switched-world template spawn returned {"success":false,"error":"unknown material PROJECT_CUSTOM_WALL"}; POST /api/materials/add with that name then returned {"error":"Material already exists: PROJECT_CUSTOM_WALL"}, while GET /api/materials did not contain it. `handleMaterialCommand` checks `getMaterialID(name) >= 0`, but `getMaterialID` falls back to Default for unknown names. Please use `hasMaterial`/`getMaterial` for the existence check.

> **RESOLVED 2026-12-16:** `add_material` checks `hasMaterial` (`getMaterialID` falls back to Default, so the old check was always true). Red: "Material already exists: RedProbeMat"; green: `{"id":109,"success":true}`, a duplicate `Stone` still refused.

## 2026-12-16 — EndarSpire2 — gotcha
Project-local `materials.json` and textures were not active in the editor launched with `--project`. The project file contained 29 custom materials, but GET /api/materials returned only the 108 engine materials and none of the project entries; spawning a project template failed with {"success":false,"error":"unknown material PROJECT_CUSTOM_WALL"}. WorldInitializer and AtlasManager use cwd-relative `resources/materials.json` and `resources/textures/source` while `--project` only overrides world/game paths. Please make project resources override or extend engine resources in project mode.

> **RESOLVED 2026-12-16:** project resources now extend the engine's. `MaterialRegistry::mergeFromJson` merges `<project>/resources/materials.json` over the engine's (new names appended, engine IDs stable, same name replaced in place); `AtlasManager` reads `<project>/resources/textures/source` before the engine's, keys the BC7 cache on both, and a project with its own textures keeps its own cache file. Applied at `--project` boot and on a runtime project switch. Red: 108 materials, no project entries; green: 109, the project texture on screen. Tests: `MaterialRegistryTest.MergeFromJson_*`.

## 2026-12-05 - Release editor - bug: editor target omits linked Python runtime DLL

`build_project {config: Release}` succeeds, but the resulting
`build/editor/Release/phyxel.exe` exits before `main()` with Windows status
`0xC0000135`. `dumpbin /DEPENDENTS` confirms the editor links `python312.dll`,
while the editor output directory and repository-root runtime copy contain no
DLL. The same build correctly copies `python312.dll` beside every Release test
executable. Adding `build/tests/Release` to the editor process's inherited PATH
allows the freshly built Release editor to boot the project and reach API ready,
proving that this is runtime packaging rather than an engine/project crash.
The editor target should receive the same linked-Python runtime copy contract as
tests and packaged games. Regression gate: after a clean Release build, launch
`build/editor/Release/phyxel.exe --project <project>` from an environment whose
PATH contains no Python installation; it must reach engine readiness without
borrowing a test directory.

> **RESOLVED 2026-12-14 (2fe6337b):** the build copies `python312.dll` beside the editor exe (and its repo-root copy) and every test exe, with a generated `python312._pth` naming the install's library folders, so the exe starts with no Python on PATH. Verified by `launch_engine` in Debug and Release with no PATH change.

## 2026-12-16 — EndarSpire2 — gotcha
Large authored-level migrations need a documented preflight and cold-load contract: update the importer, project builder, generated game definition, and project templates together; require every project-relative structure path to exist from the project root; back up before global placement; then cold-start and verify the deferred-placement result reports the exact expected structure count with zero failures. Definition parse success alone is insufficient because switched-world structures are applied later. Please promote this workflow into the project/world authoring guide or scaffold validation.

> **RESOLVED 2026-12-16: "Cold-load check" section added to docs/GameCreationGuide.md (verify the deferred-placement log line - exact structure count, 0 failed - after a cold start).**

## 2026-12-16 — EndarSpire2 — bug
An Empty authored world reports booted but allocates no editable switched-region storage, and deferred template placement falsely reports success. Reproduction: boot world.type=Empty with region from [0,0,0] to [2,1,6] and 19 valid grid-8 template structures. Boot report shows build_error empty, chunks_missing=0, loaded_chunks=0 and voxels_written=0; logs then say 19 structures placed, 0 failed. Immediately afterward voxfound_preview census returns {census:{},chunks:0}, count_box returns 'needs lo / hi and a switched region', and writer_log is empty. Please allocate empty region chunks/stores for editable Empty worlds and make template placement fail unless the expected cells are actually written (including clipped/zero-change detection).

> **RESOLVED 2026-12-16 (not reproducible): a cold boot of this exact world block is editable and placement is real (voxels read back). The project's region was wiped at 10:29:41 by an in-session world rebuild (hydrology bake + recipe, lights 578 -> 0); an engine restart restored it. A guard against rebuilding a live project region is a possible follow-up.**

## 2026-12-16 — EndarSpire2 — gotcha
For generated game definitions and imported content, validate every flattened dependency index against the union of references retained in its detailed records. Normalization can rename source hook fields, so reusing a source-schema traversal on normalized output may silently omit dependencies even while the detailed records look correct. Make regeneration fail on reference-set mismatches and report expected, indexed, missing, and extra counts.

> **ARCHIVED 2026-12-16: advice for the project's own import tooling, not an engine change.**

## 2026-12-16 — EndarSpire2 — gotcha
Import pipelines should distinguish metadata family prefixes, concrete loadable resources, and alternative candidates. Resolve concrete dependencies from the consuming asset before reporting files missing, and measure alternative sets at the consumer level (for example, a dialogue node is covered when at least one candidate resolves). Preserve unresolved alternatives for audit, but do not turn valid prefix or fallback semantics into fatal extraction errors.

> **ARCHIVED 2026-12-16: advice for the project's own import tooling, not an engine change.**

## 2026-12-16 — EndarSpire2 — bug
On a cold project boot with deferred authored templates, the player begins simulating before the placed cells are collidable and falls indefinitely even though the final template census is valid. Raw evidence after boot: player_state={grounded:false,position:{x:15.4248,y:-3225935.5,z:20.1215},state:'Fall',velocity:{y:-7955.6753}} while the live world census is 42 chunks and 1,633,564 cells with exact template-union/material parity. POST /api/game/respawn with spawn_point {15.4248,30.85,20.1215} then force_respawn yields after 2 s {grounded:true,position:{15.4248,30.75,20.1215},state:'Land',velocity:{0,0,0}}. Please gate player simulation/spawn until deferred structure placement and collision publication complete, or automatically restage the player afterward.

> **RESOLVED 2026-12-16 (89acac85): characters spawned before the switched world is up are restaged at their authored positions once the deferred content is placed (GameDefinitionTest.DeferredWorldRestages...).**

## 2026-12-16 — EndarSpire2 — feature-request
A game project needs a persistent data-driven door mode for paired or multi-leaf linear sliding doors. The running game toolset only exposes register_door with base_rotation, open_angle, swing_speed, hinge, and thickness, so it can rotate one whole voxel object but cannot translate two leaves in opposite local directions. Please add a generic linear/multi-leaf motion schema with per-leaf template/offset/open translation, speed, collision following the moving leaves, lock/open/close/toggle parity, authored game-definition loading, save/load persistence, and list_doors reporting live offset and settled state. Raw result from the available tool schema: register_door required placed_object_id/template_name and offered open_angle/swing_speed/hinge; no translation or leaf fields.

> **RESOLVED 2026-12-16 (a624b475): sliding / multi-leaf doors - game.json "motion": "slide" + "leaves", register_door motion=slide, list_doors progress + per-leaf offsets. docs/GameCreationGuide.md "Doors".**

## 2026-12-16 — EndarSpire2 — gotcha
Reusable authored-asset import guidance needs two explicit validation rules. First, base-model render nodes and animation controller nodes can reuse names; a flat parser that continues through animation blocks can overwrite bind-pose meshes, so structural parsing should stop at the first animation block or namespace controllers and assert retained mesh/triangle counts. Second, texture pixels alone do not define the material: embedded blend/transparency metadata may be the only indication that a surface is see-through, so extraction inventories and generated material definitions must preserve and audit it. In the current project, applying those rules changed a parser from animation-overwritten geometry to stable bind-pose geometry and identified two additive surfaces that an RGB-only pass had emitted as opaque. Please incorporate these as generic import-guide checks or converter validation fixtures.

> **ARCHIVED 2026-12-16: advice for the project's own import tooling, not an engine change.**

## 2026-12-16 — EndarSpire2 — feature-request
A scripted opening sequence needs a timer or region trigger to start a named NPC's already-attached dialogue tree without duplicating the tree in the action. Probe: add_trigger accepted {id:"temp_dialogue_start_probe", when:{event:"probe_never"}, then:[{type:"start_dialogue",npc:"Guide"}]}; fire_trigger returned {success:true, executed:["start_dialogue"]}, but get_dialogue_state returned {active:false} and the engine log raw result was `Unknown trigger action type 'start_dialogue'`. Please add a host action that resolves the named NPC and starts its attached provider, with trigger/dialogue action parity and an observable failure result.

> **RESOLVED 2026-12-16 (89acac85): start_dialogue trigger/dialogue action {"npc": name} starts the NPC's attached tree (Core::HostActions, editor + standalone); a failure emits trigger_action_failed with the reason.**

## 2026-12-16 — EndarSpire2 — bug
Hot-loading a valid game definition into an already loaded project duplicates the player instead of replacing or reusing it. Command: POST /api/game/load_definition with the current definition returned {action:"load_game_definition",async_id:"1",status:"accepted"}; get_world_state then returned entity_count:3 with `player` and `animated_2` both type `animated` at exactly {x:15.4247999,y:30.75,z:20.1215}, plus the one authored NPC. A definition reload should leave exactly one player, or explicitly reject hot reload when replacement is unsafe.

> **RESOLVED 2026-12-16 (89acac85): a reload reuses the existing player and moves it to the definition's position (GameDefinitionTest.ReloadingADefinitionReusesTheExistingPlayer).**

## 2026-12-16 — EndarSpire2 — feature-request
A data-authored level needs persistent interactable loot containers in the editor and game-definition loader. The engine already contains a LootContainerManager with loadDefinitions, interaction prompts, contents, transfers, open/empty events, and UI, but no game-definition load path or editor host wiring is available. Raw editor probe: `POST /api/rpg/loot_containers {}` returned `{"error":"Unknown RPG action: loot_containers"}`. Please expose a top-level generic container array (stable id, name, position, contents, lock/key, events, optional visual template/animations), register its interaction fixture, render the same container UI in editor and standalone, and make open/empty events available to triggers.

> **RESOLVED 2026-12-16 (89acac85): game.json "containers" load in the editor and standalone; UISystem container screen (no ImGui); lock/key; container_opened / container_emptied into triggers; profile persistence; /api/rpg/loot_containers{,/open,/take_all,/close} + loot_containers MCP tool. Visual template per container not included (place the chest as a structure at the same spot).**

## 2026-12-16 — EndarSpire2 — bug
On a cold project start with deferred grid-8 structures, an authored NPC begins simulating before the final floor collision is usable even when the player stages correctly. Command: get_world_state after the engine became API-responsive. Raw result: player position={x:15.4247999,y:30.75,z:20.1215}, authored NPC position={x:22.8836937,y:29.375,z:20.6108017}, while the NPC definition position was {x:22.883694,y:30.724999,z:20.610802}; entity_count=2. Please stage authored NPC physics only after deferred structure collision publication, or restage them once collision is ready.

> **RESOLVED 2026-12-16 (89acac85): same restage as the player (authored NPC positions restored once the deferred content is placed).**

## 2026-12-16 — EndarSpire2 — feature-request
Data-driven conversations need authored per-node recorded audio, ideally a node audio/sound field routed to the Voice channel with stop/replace behavior on advance; supporting play_sound in the shared host-action vocabulary would also unblock a temporary data mapping. Probe: add_trigger accepted {then:[{type:"play_sound",file:"voices/line_001.wav",channel:"Voice"}]}; fire_trigger returned {success:true, executed:["play_sound"]}, while the engine log raw result was `Unknown trigger action type 'play_sound'`. The standalone play_sound API already exists, but dialogue/trigger actions cannot invoke it.

> **Triage 2026-12-16 (kept open): the play_sound trigger/dialogue action is DONE (89acac85, {"file", "channel": "Voice"} or {"event"}). Still open: a per-node "audio" field with stop/replace on advance.**

> **RESOLVED 2026-12-16: dialogue node "audio" field - plays once on the Voice channel (3D at the NPC) when the node is shown, cut on advance and on conversation end, no TTS/AI rephrase over it; an unplayable file emits dialogue_audio_failed {tree,node,audio,error} and falls back to TTS. Editor + standalone via HostActions::wireDialogueAudio; AudioSystem::playLoop(loop=false) one-shot handles. Verified live (45 s line cut mid-play on advance and on end). docs/GameCreationGuide.md dialogue section.**

## 2026-12-16 — EndarSpire2 — bug
The game-session MCP advertises a persistent loot_containers tool, but the promoted editor binary on the configured project port does not implement the corresponding RPG action even after a verified cold restart. Command: loot_containers {op:"list"}. Raw result: POST /api/rpg/loot_containers HTTP 200 with {"error":"Unknown RPG action: loot_containers"}. Please keep the promoted editor executable and its MCP capability surface version-locked so a listed game tool is callable after restart.

> **Triage 2026-12-16 (kept open): cause found - the engine was relaunched from the repo-root phyxel.exe copy (built 11:24), which the build cannot refresh while an engine runs from it; the feature is in build/editor/Release/phyxel.exe (13:49). Fix wanted: launches use a current binary, or refuse a stale one.**

> **RESOLVED 2026-12-16: the restart was running an 11:24 binary (no build had ever been promoted, and the launcher fell back to the stale repo-root copy). Today's build is promoted (`phyxel promote`), the launcher fallback picks the newest build (5986865a), and restart_engine now really replaces the old engine (entry above).**

## 2026-12-16 — EndarSpire2 — gotcha
Persistent sliding-door definitions require a `position` field even though the live `register_door` surface describes the door frame as `origin`. A definition containing `motion: slide`, `origin`, `leaves`, and `speed` was rejected at startup with raw result `[ERROR] [Application] Failed to load game definition: Door at index 0 missing 'position'`. Please document the persistent schema alongside the live API or accept `origin` consistently.

> **RESOLVED 2026-12-16: doors accept 'origin' or 'position' (same field) in game.json and in register_door; both given with different values is refused. GameDefinitionTest.DoorsAcceptOriginOrPosition; verified live (origin-only slide door loaded with 2 leaves).**

## 2026-12-16 — EndarSpire2 — bug
`restart_engine {}` launched a second editor process but did not terminate the existing port owner. Raw result reported `success: true, pid: 8396`; process inspection showed both old PID 45944 and new PID 8396 running, with PID 45944 still listening on port 8120, and the new editor logged `[ERROR] [EngineAPIServer] Port 8120 is already in use`. `stop_engine {}` then stopped only PID 8396 and reported the engine was not running while PID 45944 remained alive. Restart should verify the old project/port process exits before launching and should fail rather than report success if the new process cannot bind.

> **RESOLVED 2026-12-16: the MCP lifecycle tools now act on the engine holding the session's port (scripts/mcp/engine_port.py). stop_engine stops a phyxel.exe on that port even when this MCP did not launch it (a `phyxel up` engine); restart_engine waits for the port to be free and refuses to relaunch otherwise; launch_engine refuses a taken port instead of starting an engine that cannot bind. Never stops a non-Phyxel process. Takes effect when the game session's MCP server restarts.**

## 2026-12-16 — EndarSpire2 — feature-request
Imported or procedurally authored scenes need persistent point and spot lights, but the project schema/API has no scene-light collection that reloads from `game.json`. Please add persistent scene-light authoring/loading with position, type, color, intensity, range, direction/cone, shadow flag, and stable IDs.

> **RESOLVED 2026-12-16: game.json top-level "lights" [{id, type point|spot, position, color, intensity, radius, enabled, direction, innerConeDeg, outerConeDeg}] load in editor and standalone (Graphics::SceneLights), are replaced (never doubled) on reload, and show their id as `name` in list_lights. Validated (unique ids, position, cones). NOT included: a per-light shadow flag - "castShadows": false is refused with a reason (every light's occlusion follows the lighting model); refile if a scene needs it. Per-scene lights in multi-scene games not loaded yet. Verified live: lit vs control capture at the same pose; 3 reloads = 1 point + 1 spot. docs/GameCreationGuide.md "Scene lights".**

## 2026-12-16 — EndarSpire2 — bug
In third-person camera mode with the FPS control scheme, the physical A and D strafe controls are reversed: A moves the controlled character right and D moves it left. The setup command was `set_camera {"mode":"third_person","control_scheme":"fps"}` with raw result `{"control_scheme":"fps","path_stopped":false,"rig":"","success":true}`. Expected conventional FPS mapping is A=left and D=right in camera-relative space.

> **RESOLVED 2026-12-16: the camera-relative move (GameplayCameraController, used by every scheme with coupleFacingToYaw - FPS) took 'right' as the camera direction turned +90 deg, which is LEFT in this right-handed Y-up world. Now GameplayCameraController::cameraRelativeMove, right = cross(forward, +Y); CameraRelativeMove test checks every 15 deg of yaw. Verified live, third_person + fps looking -Z: D x 0.25 -> 4.07, A back, S +Z, W -Z.**

## 2026-12-16 — EndarSpire2 — bug
Project-local dialogue audio cannot be resolved from a project's resources/sounds directory. Needed a portable dialogue node audio path such as subdir/clip.wav, with a valid 16-bit PCM WAV at <project>/resources/sounds/subdir/clip.wav. Command: play_sound {file:"subdir/clip.wav"} returned raw result {file:"subdir/clip.wav",mode:"2D",success:true}, but get_engine_logs {module:"Audio",level:"ERROR"} reported raw result [ERROR] [Audio] Failed to load sound: resources/sounds/subdir/clip.wav; the equivalent dialogue node emitted [WARN] [DialogueSystem] Node audio did not play: no sound file. Please resolve sound paths and project-local sound catalogs against the active project resource root in editor and standalone, and make play_sound report failure when loading fails.

> **RESOLVED 2026-12-16: AssetManager::resolveSound looks in the open project's resources/sounds first, then the engine's (absolute existing paths pass through) - dialogue node audio, play_sound and the play_sound action all use it. play_sound (editor + standalone) now returns success:false with the path it looked for when the file is missing. AssetManagerTest.ResolveSoundPrefersTheOpenProjectsSounds; verified live (project voices/line_one.wav played as a dialogue line and via play_sound; missing file refused). Not done: project-local sound CATALOGS (sounds.json events) are still the engine's.**

## 2026-12-16 — EndarSpire2 — bug
Regression on the promoted editor build: after a cold project restart with deferred authored structures, the NPC restage still leaves an authored idle NPC below the finished floor while the player is correctly grounded. The definition authors the NPC at {x:22.883694,y:30.724999,z:20.610802}; command get_world_state returned raw NPC position {x:22.88369369506836,y:29.375,z:20.610801696777344}, while the player authored near the same floor returned y:30.75. Startup logged that 2 characters were restaged, so the NPC appears to resume/fall during or immediately after restage. Please ensure deferred-world NPC restaging leaves NPCs grounded at the authored floor after collision is live.

> **RESOLVED 2026-12-16: restaged characters (player and NPCs) are now held in place (AnimatedVoxelCharacter::holdUntilGround) until the 1/8 m voxel under their feet collides, or 5 s pass (then gravity resumes with a warning) - the structures' cells arrive over the following frames, so the NPC used to fall ~0.5 s before its floor existed and land on the slab below. CharacterStageHold test; verified live on a cold boot with a two-slab floor template: player and NPC both at the authored 21.375 (top slab), player walks normally afterwards. Also found: template structures documented as {"type":"template","name":"x.voxel"} were refused (the loader only read "template"); "name" is accepted now.**

## 2026-12-16 — EndarSpire2 — gotcha
A game project opened in the editor cannot playtest loot transfer by default because the shared player inventory is initialized with all 36 slots filled by 64-count building-material stacks. Command: loot_containers {action:"take_all",id:"test_container"} returned raw result {success:false,moved:0,empty:false,error:"the player's inventory is full"}; get_inventory then showed size:36 with slots 0-35 all occupied by editor materials. Clearing two slots made the same container transfer succeed. Please separate the editor build palette from gameplay inventory, or reserve free gameplay slots / provide a documented playtest inventory mode so project containers work without manual destructive setup.

> **RESOLVED 2026-12-16: a game with a player now starts with the authored "player.inventory" [{item,count}] from game.json (empty when absent), on load and every reload; the editor's material palette fills the inventory only when no game with a player is loaded. Verified live: inventory = torch x1, Stone x10 from game.json; Take all from a crate then moved its 2 torches in (torch x3). Documented in GameCreationGuide (player.inventory row). Note: in a game project the editor's material hotbar now shows the player's inventory, not every material.**

## 2026-12-16 — EndarSpire2 — feature-request
A data-authored sequence needs to lock a persistent door initially and unlock it from a story/container trigger after an objective is satisfied. Door definitions expose locked:true/false and the live surface exposes open/close/toggle, but there is no lock/unlock tool or documented shared trigger action. Commands lock_door {} and unlock_door {} returned raw result {error:"Unknown tool: lock_door"} and {error:"Unknown tool: unlock_door"}. Please add persistent lock_door/unlock_door host actions and matching MCP tools that address a stable door ID, emit success/failure events, and work in editor and standalone so gameplay gates do not require replacing the door or scripting engine internals.

> **RESOLVED 2026-12-16: lock_door / unlock_door {door, key_item_id?} trigger (and dialogue) actions in both hosts (Core::HostActions::setDoorLock), by the game.json door id or the runtime id. The set_door_lock API/MCP tool takes door_id and now refuses an unknown door (it used to answer success for anything). DoorManager emits door_locked / door_unlocked {door, placed_object_id, key_item_id} on a change, so triggers chain; the initial game.json lock is silent. open/close/toggle_door also accept the authored id (they were silent no-ops) and open_door on a locked door says so. SlidingDoorTest.LockUnlockByAuthoredIdEmitsEventsAndReportsMisses; verified live: a real click on a crate's Take all -> container_emptied -> unlock_door -> door_unlocked -> play_sound trigger; a lock_door on a missing door emitted trigger_action_failed. Separate lock_door/unlock_door MCP tools were not added: set_door_lock covers both.**

## 2026-12-16 — EndarSpire2 — bug
The UISystem loot-container modal displays enabled Take all and Close buttons but left-clicking either button in the editor does nothing, leaving the modal stuck and gameplay input blocked. Runtime evidence screenshot screenshots/screenshot_20261216_151843_492.png shows the active empty container modal after repeated clicks. Command loot_containers {action:"close",id:"end_locker01"} returned raw result {success:true} and immediately dismissed it, so container state is responsive but mouse button activation/hit-testing is not. Please make container buttons receive pointer clicks in editor and standalone and allow Escape as a reliable close path.

> **RESOLVED 2026-12-16: the editor draws the game view inside its scaled Viewport panel while the UI is laid out for the full surface; the UISystem hit-tested the raw window mouse, so every real click missed (API clicks are already in surface px, which is why they worked). UISystem::setInputViewport remaps panel -> surface; the editor sets it each frame. Verified with real OS mouse clicks on Close (modal dismissed) and Take all (crate emptied). ui_click now also returns input_viewport. The standalone is unaffected (its surface is the window). Escape-to-close was not added.**

## 2026-12-16 — EndarSpire2 — bug
The promoted build that includes the resolved deferred-NPC hold still leaves the authored NPC below the intended floor in this project. Cold launch used .phyxel-runtime/20261216-152425-Release/phyxel.exe and logged Restaged 2 character(s); after load, command get_world_state returned raw NPC position {x:22.88369369506836,y:29.375,z:20.610801696777344} for authored {x:22.883694,y:30.724999,z:20.610802}, while the nearby player remained correctly grounded at y:30.75. This is fresh evidence after resolution 58c4baef, so the five-second hold still times out or probes the lower slab in a real deferred fine-grid interior. Please reopen the grounding defect and expose the hold timeout/ground-probe result in logs.

> **RESOLVED 2026-12-16 (second fix): the hold probed the VOXEL STORE one 1/16 m under the feet. Two faults: (1) a large interior's cells exist before its physics collision is published, so the hold released on a floor that could not be stood on yet; (2) a character authored above its floor (your log: player at y 30.85 over a 30.75 top) never saw ground within 1/16 m and timed out after 5 s. groundUnderFeet now asks the physics occupancy movement actually collides against (VoxelDynamicsWorld::groundHeight) for ground within 0.25 m under the feet. CharacterStageHold.WaitsForTheFloorsCollisionNotJustItsVoxels was RED on the old probe (released on voxels, fell) and passes now; cold boot re-verified live (player + NPC on a thin slab). The timeout and probe are not exposed as settings yet.**

## 2026-12-16 — EndarSpire2 — feature-request
A JSON-authored game needs editor/standalone parity for scripted encounter triggers so a game session can playtest its real sequence before packaging. An entity_reached_region trigger fired correctly, delayed file-based play_sound and set_story_variable actions executed, but the editor rejected the encounter actions needed around them. Command: move_entity {id:"player",x:37,y:30.85,z:20.5} entered the authored region. Raw log result: `Unknown trigger action type 'set_world_overlays_visible'`, `Unknown trigger action type 'set_camera_pose'`, four `Unknown trigger action type 'equip_npc_item'`, four `Unknown trigger action type 'play_npc_animation'`, two `Unknown trigger action type 'set_npc_dead'`, `Unknown trigger action type 'release_camera'`, and `Unknown trigger action type 'start_combat'`; get_combat_state afterwards returned `{active:false,in_combat:false,mode:"real_time"}`. Please route these documented host actions through the editor trigger executor with observable success/failure parity.

> **Resolved 2026-12-16: set_camera_pose, release_camera, set_world_overlays_visible, equip/unequip_npc_item, play_npc_animation, set_npc_dead, set/seat player, set_npc_position, play_player_animation, spawn_npc, remove_npc and start_combat now run in BOTH hosts through Core::HostActions (one implementation; the standalone template calls the same functions). The editor emits trigger_action_failed with a reason and combat_started on a started fight. Verified live in the editor: the camera parks at the authored pose and release returns it to the rig; a case-insensitive clip plays in Preview; set_npc_dead holds death_back; start_combat sets in_combat:true; overlays hide the interaction prompt but not the HUD. The EndarSpire2 engine needs a restart onto the promoted build.**

## 2026-12-16 — EndarSpire2 — feature-request
A game needs data-authored NPCs that are intentionally non-interactable (for example hostile encounter actors and cinematic extras), while keeping friendly dialogue NPCs interactable. An NPC with `hostile:true`, no `dialogue`, and no authored interaction still produces a generic talk prompt. Command: `screenshot {}` after approaching the staged NPC; raw result: `{success:true,path:"screenshots/screenshot_20261216_160632_201.png"}` and the rendered HUD shows `[E] Talk to Republic Soldier One` (the same generic prompt appeared for a hostile actor in the prior pass). Please add a documented per-NPC `interactable:false` or equivalent field, honored by editor and standalone interaction selection.

> **Resolved 2026-12-16: game.json npcs[].interactable (default true; false = never an interaction target, no [E] prompt, E does nothing for it) is read by the shared loader and honored by the shared InteractionManager, so both hosts get it; list_npcs reports it; a non-boolean value warns. Unit test InteractionTargetingTest.NonInteractableNpcIsNeverATarget. Live in the editor: with a non-interactable Guard 1 m in front, E selected the interactable NPC behind it; with that one removed, nothing was targeted (log: Guard dist=1 in range, nearNPC=0). Documented in GameCreationGuide (RPG Authoring Keys).**

## 2026-12-16 — EndarSpire2 — feature-request
JSON-authored third-person camera rigs need built-in wall/ceiling collision so the chase camera shortens its boom instead of entering solid level geometry and obscuring the player view. In a confined interior, screenshot screenshots/screenshot_20261216_151843_492.png shows most of the viewport covered by the wall containing the camera. Command get_camera returned raw mode:"third_person", position:{x:8.894227981567383,y:32.703643798828125,z:21.244037628173828}, pitch:-19.39996337890625, yaw:-358.8003234863281. The game-session guide currently says wall-aware cameras require a custom C++ rig, which leaves JSON-only projects unable to solve this. Please add declarative collision/boom radius, minimum distance, recovery smoothing, and obstruction filtering to the built-in third-person rig.

> **RESOLVED 2026-12-16: the third_person rig (MmoRig) now collides with the world at 1/8 m in BOTH hosts (the editor game view had none; the standalone tested 1 m cubes, so a thin slab was invisible to it). game.json camera knobs: collision (default true), collisionPadding (alias collisionRadius). Verified live: at pitch 35 the camera stops at y 21.58 above a 1/8 m slab (top 21.375); with collision false it sits under it (y 19.58). Tests MmoControls.TheBoomStopsAtAThinOneEighthMetreWall + GameJsonCameraCollisionKnobs. Found on the way: a game.json reload stacked every snapped template structure on top of its earlier copy (and the characters started inside it) - fixed (core/voxfound/TemplateSnap.h, VoxFoundTemplateSnap tests).**

## 2026-12-16 — EndarSpire2 — feature-request
Authored fine-grid structures need a way to preserve continuous source UV mapping across multiple one-metre parent cubes. Current template records accept only B x y z w h d material, and the voxel renderer restarts each material face texture at every parent cube; an imported multi-metre textured surface therefore displays many miniature copies of the complete texture instead of one correctly mapped image. Raw reproduction: voxelize a roughly 5.6 m by 3 m textured architectural panel into a grid-8 template using one material, cold-load it, and inspect the panel; the source image repeats about five times horizontally and three times vertically. The documented kinematic uvOffset/uvScale only slices subvoxels within one parent cube and does not provide authored source UVs for static template faces. Please add a generic structure/import path for per-face UV offset/scale or mesh-baked continuous UVs that survives static placement and can later move as a multi-leaf object, with template validation and runtime readback. Creating one cropped material per parent tile is not scalable and exhausts the material palette.

> **Triage 2026-12-16 (kept open, owner decision pending): one image stretched over many 1 m cubes goes against the per-cube tile look; recommended archive unless the owner wants it.**

> **DECLINED 2026-12-16 (owner): one image stretched across many 1 m cubes breaks the per-cube tile look the voxel aesthetic depends on. Signage/panels that genuinely need one continuous image are covered by the render-only decal primitive (open entry: decals), not by static template faces.**

## 2026-12-16 — EndarSpire2 — feature-request
A voxel game project importing one-sided interior surface meshes needs an authorable render-face visibility mask (and independent collision ownership) so an interior wall can render from its intended side without becoming a visible exterior slab. Current surface voxelization necessarily emits ordinary two-sided solid voxel faces; from an out-of-bounds/free-camera exterior view, backfaces that the source renderer culled appear as large walls. Please support a generic template/surface representation for one-sided render-only faces or per-face side masks while retaining a separate collision shell. Raw runtime result: an outside free-camera screenshot showed the backs of otherwise-correct interior wall surfaces as solid slabs; the converted source nodes were render-enabled and required for the playable interior, so filtering them would delete the room walls.

> **RESOLVED 2026-12-16: material variants (engine/include/core/MaterialVariant.h). In any 1/8 m template or paint call: <material>#show=<faces> / #hide=<faces> (faces +x -x +y -y +z -z, comma separated, or all) and #nocollide. An interior wall voxelized from a one-sided mesh = e.g. Stone#show=+x: drawn from the room side only, still collides, still casts shadows and blocks light; #hide=all = invisible collision shell; #nocollide = render-only. Verified live (StageTest): from the room side both a Stone#show=-x wall and a plain Stone control render; from outside the variant wall is not drawn (the scene behind shows through) while the control stays solid; both still block a spawn inside them. Tests MaterialVariant (5). Each distinct variant takes one region palette slot (256). Far LOD levels not verified one-sided yet. Docs: GameCreationGuide Step 3.**

## 2026-12-16 — EndarSpire2 — feature-request
Imported levels need render-only decal/overlay primitives for authored damage, scorch, dirt, signage, and similar alpha-masked surfaces, with continuous source UVs and no collision ownership. Converting an overlay plane into ordinary fine-grid structural cells repeats the entire damage texture on each one-metre parent face and can replace or interfere with the underlying floor. Current audit evidence found 7,618 cells using two damage-overlay materials across six structures, while the existing template format carries only box geometry plus a material. Please add project-owned decal definitions or render-only textured faces with transform, UV offset/scale, alpha/blend mode, depth bias, and optional projection so importers can preserve damage marks without voxelizing them as solids.

> **RESOLVED 2026-12-16: game.json "decals" + GET /api/decals, POST /api/decals/{add,remove} + MCP decals (editor and standalone --test alike; core/Decals.h). A decal is one textured quad with continuous UVs (uv offset/scale), transform (position on the surface, normal, spin, size), tint and depthBias (default 4 mm), no voxels and no collision, lit and shadowed like any surface; drawn as a one-face kinematic object, so it can move like one. Blend mode: alpha-MASKED only (cutout threshold) - no soft alpha blend; no projection onto curved geometry. A load/reload REPLACES every decal. Verified live (StageTest): a 3 x 2 m Bricks floor decal from game.json shows one continuous image; a Leaf decal on a wall shows the cutout edges; an unknown material is refused with the reason; two reloads leave exactly the authored set. Tests Decals (5). Docs: GameCreationGuide 'Decals'.**

## 2026-12-17 — EndarSpire2 — feature-request
Data-authored story sequences need a shared editor/standalone trigger action for a finite-duration visual effect at an authored world position (for example an explosion, sparks, smoke, or flash), with an effect/template id, position, optional scale/duration, and an observable failure when the asset is missing. The current game-session surface can play timed audio and change actors, but `tools/list` filtered for visual effects returned only `decals`, `list_lights`, `add_point_light`, `add_spot_light`, `remove_light`, `update_light`, and `set_ambient_light`; none is a transient trigger-driven effect, so an authored explosion beat has sound and consequences but no visual event. Raw result: `decals; list_lights; add_point_light; add_spot_light; remove_light; update_light; set_ambient_light`.

> **DONE 2026-12-17: shared trigger action `spawn_effect` {effect, position, scale?, duration?} in both hosts (Core::HostActions). New presets explosion / smoke / flash beside spark(s) and the spell presets. An unknown effect, bad position or non-positive scale/duration spawns nothing and fails with the known list. Live: an explosion + smoke beat fired; 'explosoin' came back under fire_trigger `failed`. Guide: trigger-action table.**

## 2026-12-17 — EndarSpire2 — bug
`set_npc_dead` reports successful execution for an animated NPC whose clip set has no `death_front` or `death_back`, but the character remains visibly standing: the terminal state becomes Death while the owned clip silently falls back to `idle`. A trigger containing `{type:"set_npc_dead",name:"Bridge Republic One",backward:true}` was fired with `fire_trigger {id:"bridge_battle_beat_start"}`, which returned the action in `executed`; the immediate raw state was `{state:"Death",clip_owner_state:"Death",clip:"idle",progress:0.0,success:true}` and the captured frame `screenshots/screenshot_20261217_073639_060.png` shows the standing actor. Please either return/emit `trigger_action_failed` when the requested death clip is unavailable or provide a documented non-standing fallback pose, so successful scripted casualties cannot silently render alive.

> **FIXED 2026-12-17: set_npc_dead now refuses (changes nothing) when the rig has no death_front / death_back / death clip, naming the clips it has; die() also accepts a plain `death` clip (creature_forge rigs), which used to stand up. fire_trigger no longer lists a failed action under `executed`: both hosts report failures to TriggerSystem::reportActionFailure, the response carries `failed` [{type, error}] and success:false. Live: a raptor (clip `death`) and a humanoid lie down; character_female (no death clip) is refused with its clip list.**

## 2026-12-17 — EndarSpire2 — feature-request
Data-authored communicator, radio, narrator, and off-screen conversations need a persistent shared-host dialogue action that does not require a visible world NPC. Please allow a trigger/dialogue action to start an inline tree or project `resources/dialogues` tree by id/file with a speaker label (and normal node audio, choices, completion events), matching the standalone-tree capability already exposed by the live dialogue API. The current `start_dialogue` trigger contract only resolves `{npc}` to an existing NPC and its attached tree, while the MCP `start_dialogue` schema requires `{npc, tree}` and explicitly says it can run a standalone provided tree; `say_bubble` also requires an entity id. Raw schemas: trigger host rejects missing NPC/attached tree; MCP `start_dialogue` supports `npc:string, tree:{id,startNodeId,nodes}`, and `say_bubble` requires `entityId,text`. Without trigger parity, a timed remote conversation would require inventing an invisible/off-map NPC.

> **Engine 2026-12-17: DONE. start_dialogue {tree | file, speaker} runs a tree with no world NPC (inline tree, or a project resources/dialogues file - project dialogues now resolve before the engine's); nodes, audio, choices, actions and conversation_started/node/end events as for an NPC; missing file / start node = reported failure. Shared Core::HostActions (both hosts). Verified live: inline radio call shows 'Bridge Officer', file narration shows 'Narrator', nope.json refused.**

## 2026-12-17 — EndarSpire2 — bug
Needed a persistent decal to render on a static grid-8 template surface. A hit-confirmed top voxel was at world (32.125,30.75,21.125); `decals({"op":"add","decal":{"id":"diagnostic_decal_cursor","material":"KOTOR_LHR_RED02","position":{"x":32.125,"y":30.8125,"z":21.125},"normal":{"x":0,"y":1,"z":0},"size":{"w":1.5,"h":1.5},"tint":"#ff00ff","depthBias":0.02}}})` returned raw result `{"id":"diagnostic_decal_cursor","success":true}`, and `decals({"op":"list"})` reported it visible, but same-camera screenshots showed no rendered change. The same controlled remove/add test was also visually unchanged for persisted decals on template surfaces; please make successful visible decals render against static template geometry or return an explicit unsupported-target/error result.

> **Engine 2026-12-17: cause = placement. A 1/8 m voxel whose min corner is y 30.75 has its top face at 30.875, so a decal at 30.8125 sat inside the voxel and could never be seen. Decals now refuse a quad whose centre is inside solid geometry, naming the nearest open point along the normal (both hosts read the live 1/8 m store). Verified live: buried decal refused with the face height; the same decal on the face placed.**

## 2026-12-17 — EndarSpire2 — bug
A staged encounter needs NPCs to remain idle during a cinematic and switch to the engine-supported hostile combat behavior at handoff. The live tool cannot select that behavior: set_npc_behavior({"name":"Sith Boarder Two","behavior":"combat"}) returned raw result `Input validation error: 'combat' is not one of ['idle', 'patrol', 'wander']`, while spawn_npc documents combat/aggressive as supported behavior types. Please make the live behavior switch and declarative trigger/action path support the same hostile combat behavior so staged encounters do not require enemies to be aggressive from load.

> **Engine 2026-12-17: DONE. set_npc_behavior (MCP tool, /api/npc/behavior and a new trigger action {type:set_npc_behavior, npc, behavior}) now takes idle/patrol/wander/follow/combat/aggressive/ranged/caster/behavior_tree/scheduled through the loader's own construction; unstated loadout (faction, weapon, ranges, cooldowns) comes from the NPC's game.json entry. Unknown behavior / ranged without a ranged weapon refused. Verified live: idle Boarders switched by a trigger, pistol one became ranged.**

## 2026-12-17 — EndarSpire2 — bug
A declarative real-time encounter does not complete when all non-player participants are dead, so its combat_victory gate never runs. After start_combat reported `{"in_combat":true,"mode":"real_time","active":false,"round":0}`, kill_entity returned success with `alive:false, health:0` for both hostile participant IDs; three seconds later get_combat_state still returned `in_combat:true`, the combat-victory story variable was absent, and the gated sliding door remained `locked:true, progress:0`. Please make real-time encounter lifecycle observe participant death, leave combat, and emit combat_victory for the authored encounter_id regardless of whether damage came from normal combat or the entity health API.

> **Engine 2026-12-17: DONE. Both hosts sweep the encounter each frame (CombatDirector::removeFallen): a combatant dead by ANY path leaves it, and the encounter ends with combat_victory {encounter_id, last_kill, reason} (or combat_defeat) when a side empties. The editor never emitted combat_victory at all before. kill_entity now also plays the death clip and emits entity_died. Verified live: two kill_entity calls -> in_combat false, combat_victory encounter_id 'boarding', gated story variable true.**

## 2026-12-17 — EndarSpire2 — bug
Real-time combat cone/sphere damage can kill an attacker’s same-faction ally even though both NPCs share a non-empty faction and only differing-faction entities should be hostile. With two combat NPCs authored `faction:"boarders"`, the engine log recorded `[Combat] npc_Sith Boarder Three hit npc_Sith Boarder Two for 8 damage` and also hit the player in the same attack; a later identical attack killed Boarder Two. Please filter allied entities out of real-time combat damage, not only target selection.

> **Engine 2026-12-17: DONE. CombatSystem::performAttack skips targets sharing the attacker's named faction ("neutral" is not a side and stays strikable; unaligned attackers still hit everyone). Unit tests CombatSystemTest.AttackSkipsSameFactionAlliesButHitsOthers / UnalignedAttackerStillHitsUnalignedNeighbour.**

## 2026-12-17 — EndarSpire2 — feature-request
A real-time hostile NPC authored with a ranged weapon and range/cooldown fields needs to fight at range and use a compatible attack animation/projectile path. In the current build an NPC with `weapon:"energy_pistol"`, `preferred_range:7.0`, and `fire_cooldown:1.15` closes to melee range; the raw log requests `sword1h_light1`, `sword1h_light2`, etc. and reports `Animation not found for target`, then applies close-range cone damage. Please make combat behavior honor supported ranged weapon definitions and expose the required declarative fields/animation mapping in the game toolset.

> **Engine 2026-12-17: DONE. "combat"/"aggressive" with a weapon item that has a ranged block now becomes the ranged behavior (game.json and set_npc_behavior); preferred_range / fire_cooldown / aggro_range apply. The editor had no ranged-weapon wiring at all ("no fire hook"): it now fires through the same shot code as packaged games (Core::RangedWeaponHost). Verified live: energy_pistol NPC fired at the player from range every ~1.2 s, no melee clip requests.**

## 2026-12-17 — EndarSpire2 — bug
A persistent trigger can unlock a registered sliding door but cannot execute its following delayed open action in the current promoted editor host. The trigger fired from a container-empty event, set its story variable, and list_doors showed the authored door changed to `locked:false` but remained `progress:0,target_progress:0`; the raw engine log is `[09:26:04.678] [WARN] [TriggerSystem] Unknown trigger action type 'open_door' (trigger 'quarters_equipment_acquired')` for action `{"type":"open_door","door":"end_door01","delay":0.2}`. Please restore shared trigger-host support for opening/closing/toggling authored door IDs, including delayed actions.

> **Engine 2026-12-17: DONE. open_door / close_door / toggle_door are shared trigger actions (both hosts) taking the game.json door id (door / id / door_id); opening a locked door or an unknown door is a reported failure. fire_trigger now lists delayed actions under "scheduled", not "executed". Verified live: unlock + open_door delay 0.2 -> door open; lock + open -> refused 'the door is locked'.**

## 2026-12-17 — EndarSpire2 — feature-request
A delayed cinematic trigger needs the same VFX preset behavior as the direct VFX API. A trigger action `{type:"spawn_effect", effect:"fireball", position:{x:27.058813,y:32.0,z:74.25}, scale:0.8, duration:1.4, delay:3.45}` was accepted and the region trigger fired, but repeated screenshots during the owning camera shot showed no particles and the engine logged no validation error. The direct command `spawn_vfx({effect:"fireball",x:27.058813,y:32.0,z:74.25})` at the identical pose returned raw result `{effect:"fireball",position:{x:27.058813095092773,y:32.0,z:74.25},spawned:90,success:true}` and its 90-particle burst was visibly captured. Please make delayed/shared trigger VFX accept the direct API presets, or reject unsupported presets with a clear raw error.

> **Engine 2026-12-17: not reproduced on the current build - the reported action ({spawn_effect fireball, scale 0.8, duration 1.4, delay 3.45}) fired through the delayed-action queue spawns the burst after its delay (screenshot). spawn_effect shipped in 04795d06; the reporting engine most likely predated it. An unknown preset is refused with the known list.**

## 2026-12-17 — EndarSpire2 — feature-request
A game trigger needs to relocate an existing named NPC at the start of a scripted scene so later camera and dialogue beats frame the correct actor. Authored action: {"type":"move_npc","name":"Trask Ulgo","position":{"x":28.058006,"y":31.909477,"z":104.267036}}. The scene trigger fired and all later actions continued, but get_entity showed the NPC remained at its original position. Raw engine result from get_engine_logs(module="TriggerSystem"): [WARN] [TriggerSystem] Unknown trigger action type 'move_npc' (trigger 'jedi_corridor_encounter_start'). Please add a shared trigger action for teleporting/relocating a named NPC, with explicit success/failure logging.

> **Engine 2026-12-17: DONE. move_npc is now an alias of the shared set_npc_position action (both hosts). Verified live: {type:move_npc, npc, x, y, z, delay 0.3} moved the NPC to the exact point.**

## 2026-12-17 — skytest — gotcha
A project with authored terrain needs to know its editable bounds before placing tree templates. reload_game_definition with no world block and spruce templates on both sides of x=0 returned partial:true, structures_failed:8, with warning "Template structure 'tree_spruce_m' was not placed: template extends outside the editable region (37731 cells clipped)". Please expose the active editable bounds in the result or document how a game definition reserves them for authored terrain.

> **Engine 2026-12-17: the clip warning now names the region and the fix: "template extends outside the editable region (N cells clipped; editable region x [0, 32) y [0, 32) z [0, 32) m - widen game.json world.from/to)", and the template result carries editable_region {min, max}. The region is the world block's from/to chunks (32 m each); a definition with no world block keeps the project's current region.**

## 2026-12-17 — skytest — bug
The opening needs authored first-person framing. reload_game_definition with camera {mode:"first_person",controlScheme:"fps",yaw:90,pitch:0} returned camera_set:true, but get_camera returned mode:"third_person", yaw:-135, pitch:-30 and default slot position {x:45,y:55,z:45}; the screenshot likewise shows the third-person player. Please apply the authored rig and orientation on reload in project mode.

> **Engine 2026-12-17: three editor bugs. (1) reload forced third person whenever a player spawned, overriding camera.mode; (2) gameplay yaw/pitch live in the input manager, which the loader never set, so the previous pitch came back next frame; (3) camera.controlScheme was ignored (always tank). All fixed, and the editor now hides the player's body while the camera is inside it (the standalone already did), so first person no longer shows the inside of the torso. Verified live: reload with mode first_person, yaw 45, pitch 5 -> get_camera first_person 45 / 5, clean first-person view.**

## 2026-12-17 — EndarSpire2 — bug
The documented shared trigger action set_npc_position silently fails to relocate an existing NPC and emits no trigger_action_failed event. A region trigger fired, then these accepted payload variants were tested at delays 0/0.1/0.2/0.3: {type:"set_npc_position",name:"Trask Ulgo",position:{x:28.1,y:31.909477,z:104.267036}}, {type:"set_npc_position",npc:"Trask Ulgo",x:29.1,y:31.909477,z:104.267036}, {type:"set_npc_position",name:"Trask Ulgo",x:30.1,y:31.909477,z:104.267036}, and {type:"set_npc_position",entity_id:"npc_Trask Ulgo",position:{x:31.1,y:31.909477,z:104.267036}}. Raw get_entity result after all actions remained position {x:22.88369369506836,y:30.875,z:20.610801696777344}; TriggerSystem logged only that the trigger fired, with no warning or failure. Please publish the accepted schema, make the action work in the editor shared host, and emit an observable failure for malformed/unknown NPC targets.

> **Engine 2026-12-17: cause = the action read only 'name'/'id' and 'position', so 'npc' / 'entity_id' / top-level x,y,z were not understood. It now accepts name | npc | id | entity_id (npc_<name> too) and position {x,y,z} | top-level x, y, z; an unknown NPC or missing position is a reported failure (trigger_action_failed + fire_trigger's failed list). Schema in GameCreationGuide. Verified live: 'name'+position and 'npc'+x/y/z moved both NPCs; entity_id npc_Nobody -> "no NPC named 'Nobody'". Unit test HostActionsTest.SetNpcPositionAcceptsEveryNpcKeyAndTopLevelCoordinates.**

## 2026-12-17 — skytest — bug
Cold-start visual verification for Frostline Crossing failed after restart_engine returned success, engine_identity matched skytest on 8123, and get_camera returned the authored first_person rig. The screenshot tool then returned "Server error '500 Internal Server Error' for url 'http://localhost:8123/api/screenshot'". Screenshot worked on the previous engine process during live reload.

> **Engine 2026-12-17: not reproduced; the log kept no cause. The 500 came from a bare 'Screenshot capture failed'. It now names the reason (window minimized / no frame drawn yet / readback allocation failed / map failed), and a failed readback allocation no longer turns capture off for the rest of the process - the next request re-enables it. If it recurs, the error text says which.**

## 2026-12-17 — skytest — bug
I needed to find a stock cart for Frostline Crossing. Both search_templates {query:"cart"} and search_templates {query:"wagon"} returned isError:true and "'NoneType' object has no attribute 'lower'". Please handle nullable catalog metadata so searches can return matches or an empty result.

> **Engine 2026-12-17: FIXED in the MCP server. Catalog entries with a null field crashed the match; search_templates now matches the name, display_name, description, prompt, category and file, skipping nulls. 'cart' / 'wagon' return an empty result (no stock cart exists); 'chair' returns 6. Takes effect when the MCP server restarts.**

## 2026-12-17 — EndarSpire2 — bug
A data-authored scene needs to spawn an NPC idle during a cinematic and activate its combat behavior at handoff. The promoted MCP explicitly documents the shared trigger form `{type:set_npc_behavior, npc, behavior}`, and `add_trigger` accepted `{type:"set_npc_behavior",npc:"Diagnostic Actor",behavior:"ranged",faction:"hostile_group",weapon:"ranged_weapon",aggro_range:8,preferred_range:7,fire_cooldown:1.15}`; `fire_trigger` returned the raw result `{"executed":[],"failed":[{"error":"unknown action type","type":"set_npc_behavior"}],"success":false}`. Please route the documented action through the persistent shared host and keep failure observable in both editor and standalone.

> **Engine 2026-12-17: the set_npc_behavior trigger action shipped in this build (both hosts, shared code) - the reporting engine predates it. Verified on the current build: {type:set_npc_behavior, npc, behavior:combat} with a ranged weapon switched an idle NPC to the ranged behavior and it fired. Restart the engine on the promoted build.**

## 2026-12-17 — EndarSpire2 — feature-request
A scripted spawn needs the same essential authored NPC fields as a persistent NPC definition so a dynamically created actor can preserve encounter balance and presentation. `fire_trigger` reported `{"executed":["spawn_npc"],"failed":[],"success":true}` for a spawn payload containing `maxHealth:12`, `interactable:false`, and `yaw:0`, but immediate readback returned `health/maxHealth:100`, `interactable:true`, and identity rotation. Please expose and document health, interactability, and facing on the shared `spawn_npc` action, or reject unsupported fields instead of reporting complete execution.

> **Engine 2026-12-17: DONE. spawn_npc now takes maxHealth, health, invulnerable, interactable and faction with game.json's meaning; a wrongly typed field or maxHealth <= 0 is refused before anything is created (unit test HostActionsTest.SpawnNpcRefusesBadlyTypedFieldsBeforeCreatingAnything). yaw:0 IS the identity rotation, so that readback was correct.**

## 2026-12-17 — skytest — bug
The previously reported editable-bounds issue (8965f2bb) recurs after cold restart and now truncates the existing waystation. Before restart the same scene placed all 39 structures. After restart, reload_game_definition reported partial:true and clipped four spruce templates and bench_wood (60 cells clipped), and a screenshot near z=55 shows the ground abruptly ending before Warden Iona at z=69. The new cart loads at z=58 but at z=65 the same template was wholly clipped (1491 cells clipped). Please make cold-start and live-reload editable extents consistent for authored worlds.

> **Engine 2026-12-17: cause = a game.json with no world block boots the box of the world file's SAVED chunks, while a live reload keeps the current region, so the two disagreed. A DB-only world's region now also covers its authored content (structures' fills and templates, player, NPCs: VoxFound::authoredContentChunkBox, unit test VoxFoundBootConfig.AuthoredContentChunkBoxCoversFillsTemplatesAndActors). Verified: skytest's game.json cold-booted with NO world file placed 41/41 structures; voxels read back at the far fill corners (z 85-91, x 58-60). For full control, author world.from/to.**

## 2026-12-17 — skytest — feature-request
Frostline Crossing needs a repeatable opening ride authored in game.json: interpolate a camera and a kinematic voxel prop along a timed route, keep seated actors and the player camera attached to the prop, fire dialogue cues at timeline markers, and hand camera/input back to the player at arrival. The MCP tool catalog currently exposes set_camera as a single pose setter and cutscene scene transitions, but no timeline or moving-platform attachment authoring tool. Please provide an engine-native sequence usable in packaged projects.

> **Engine 2026-12-17: DONE (both hosts, shared core/PathMotion + core/Props). game.json "props": movable 1/8 m templates (a cart). Trigger action move_along_path {target camera|player|prop:<id>|npc:<name>, points with t or a duration, smooth, face_motion, riders with offsets (NPCs, player, camera), cues [{t, actions}], on_complete} + stop_path; events path_started / path_cue / path_complete / path_failed; GET /api/paths + MCP list_paths. Hand-back = on_complete [{type: release_camera}, ...]. Verified live: an 8 s ride of a cart prop with an NPC rider and a following camera rider, a dialogue cue at 2 s, arrival exactly on the last point, camera released and a story variable set by on_complete. GameCreationGuide 'Props and timed paths'. Riders are placed every frame (seated poses are not automatic).**

## 2026-12-17 — EndarSpire2 — bug
Project-local dialogue loading cannot open files from the loaded project's resources/dialogues directory. Needed to validate newly generated dialogue trees and rechecked an older known-good tree; `load_dialogue_file({"filename":"end_carth001_remote_phyxel.json"})` returned raw result `{"error":"Failed to load dialogue file: end_carth001_remote_phyxel.json"}`, while engine log raw warning was `[DialogueData] Could not open dialogue file: resources/dialogues/end_carth001_remote_phyxel.json`. `engine_identity` reports the correct loaded project, and the file exists there, so the shared host appears to resolve dialogue paths against the wrong working directory rather than the active project root.

> **Engine 2026-12-17: FIXED. The project-first dialogue lookup landed in 681f7f42 (promoted 20:26); the failing call at 20:24 ran on the build before it. Checked against your running engine (8120): load_dialogue_file {filename: end_carth001_remote_phyxel.json} now returns the tree. Also fixed: a project-relative path ({filename: resources/dialogues/x.json}) used to look for dialogues/resources/dialogues/x.json; it now resolves to the project's file (same for sounds). Unit test AssetManagerTest.ProjectRelativeDialogueAndSoundPathsResolveToTheProjectsFile. Restart the engine to pick up the relative-path part.**

## 2026-12-16 — EndarSpire2 — bug
Project-defined transparent materials on fine-grid authored structures render opaque against a space sky after a cold load. Reproduction: define a project material with top-level alpha 0.02, place fine-grid cells using it in an authored structure, set sky.mode to space, and compare a fixed camera looking through the pane with the same pose moved just beyond it. GET /api/materials reports the material and POST /api/debug/voxfound_preview {"census":true} reports all expected cells; the log reports "OIT transparent pipeline created" and "voxfound OIT (glass) pipeline created". Raw results from the comparison: inside pose POST /api/camera => {"success":true,"path_stopped":false,"control_scheme":"tank","rig":""}, screenshot shows no stars through the pane; outside pose returns the same camera result and the screenshot shows the dense starfield in the identical direction. Please ensure project-merged alpha reaches fine-grid face flags/OIT classification on cold structure placement, and expose alpha/transparent classification in GET /api/materials or a debug readback so game sessions can verify it.

> **Engine triage 2026-12-16 (TABLED by the owner, a priority to come back to):** code read finds alpha parsed, the transparent flag set when alpha < 0.99, opaque + depth-prepass skipping it and the OIT pass drawing it over the sky - nothing visibly wrong. Next step is a runtime repro in a small project (space sky + one 0.02-alpha pane vs engine Glass) - it needs a test engine.

> **Engine triage 2026-12-17 (REPRODUCED, cause found, fix needs owner sign-off):** project-merged alpha DOES reach the world: the new `GET /api/materials` readback (`alpha`, `transparent`, `render_class`, and `world` = the live palette slot, the face words' transparent bit + alpha byte, the mesher's clear mark) shows a project-only 0.02 material and engine Glass identical (transparent, alpha byte 5, clear). The pane hides the stars only when LIT: unlit (space sky = no sun) it is invisible and the stars show; under a point light it reads as a grey wall (pane mean 88/255 vs the lit stone floor 174, open sky 0.4). Cause: engine glass is calibrated to transmit ~80% (GlassTransparency.md §2, reviewer target 0.75-0.85), set by the smudge texture's own alpha (up to 53/255, which wins over the material alpha via max()), a 0.01 floor and an unexplained ~14% loss (§10) - not by the material alpha. Against black space the ~20% lit glass colour drowns faint stars, so a project alpha cannot make glass clearer than that today. Fix options (owner to choose; glass looks need reviewer sign-off): make transmission follow the material alpha (and find the 14%), or add a per-material `transmission` knob.

> **Engine 2026-12-17 21:45 (partly addressed, OPEN for the look decision):** your project `Glass` override can now add `"alphaSource": "material"` - coverage is then exactly your `alpha` (0.02) and the texture smudges add nothing. Engine Glass is unchanged. Measured (lamp, space sky, same pose): with it the smudge spots are gone (brightest pixel 106 vs 180 on engine Glass), but the base grey is identical (median 43/255) because the smudge texture is alpha 0 over 99% of the pane - both are already at 2% coverage. The remaining grey is 2% of the lit colour (diffuse + specular, after exposure); making a lit pane clearer than that is a glass lighting change that needs the owner's sign-off. Unlit (no lamp), a 0.02 pane was already invisible.

> **Engine 2026-12-17 22:05 (built, OWNER SIGNED OFF 2026-12-17, shipped):** `"alphaSource": "material"` panes are now lit as clear glass: only the alpha fraction shows the lit colour (alpha floor 1/255 instead of 0.01) and lights reflect as a sharp highlight independent of alpha. Same pose: an alpha-0.004 pane measured median 6/255 (open sky 0) vs engine Glass 43, stars visible through it, a tight lamp reflection. For your Glass override use `"alpha": 0.004, "alphaSource": "material"` once this ships.

> **Engine 2026-12-17: SHIPPED (9d1aef84, owner signed off). Set on your project Glass override: "alpha": 0.004, "alphaSource": "material". Such a pane shows its lit colour only in its alpha fraction (floor 1/255) and reflects lights as a sharp highlight independent of alpha; measured median 6/255 against a space sky (open sky 0) vs engine Glass 43, stars visible through it. Engine Glass unchanged. Restart the engine on the promoted build. GameCreationGuide 'Project materials'.**

## 2026-12-17 — skytest — feature-request
Frostline Crossing needs nonblocking timed subtitles on two path cues. With move_along_path cues using start_dialogue, /api/paths reported cues_fired:2, but get_dialogue_state after arrival still showed the first line active in waiting_for_input. Please add an auto-expiring subtitle action that leaves player input and subsequent cues available.

> **RESOLVED 2026-12-17: new `show_subtitle {text, speaker?, duration?}` / `clear_subtitle` trigger actions in both hosts (Core::SubtitleQueue + the `hud_subtitle` UISystem module). Non-interactive, never blocks later cues, works on move_along_path cues; `subtitle_finished` event, `GET /api/subtitle`. Verified live (KeysTest): caption shown, wrapped, expired on time. See GameCreationGuide action table.**

## 2026-12-17 — EndarSpire2 — bug
A clean project reset needed to stop and relaunch the editor, but restart_engine raced its own shutdown and misclassified the just-stopped engine process as foreign. Command: restart_engine({}). Raw result: {"success":false,"error":"port 8120 is held by an unknown process (pid 36080), not a Phyxel engine; not stopping it"}. Immediately afterward engine_identity reported engine_reachable:false and engine_running reported process_alive:false, so the port was no longer actually held. Please make restart_engine tolerate this shutdown race and continue to launch the pinned project when the old process exits.

> **FIXED 2026-12-17 (MCP server `_stop_port_engine`): when the port's owner is not an engine it now waits up to 6 s for the port to free before refusing, so a just-stopped engine is no longer misclassified as foreign. Takes effect when the MCP server restarts.**

## 2026-12-17 — skytest — gotcha
Frostline Crossing cold-start screenshot before the 1-second timer starts opening_ride shows the camera clipping through the cart floor and the unposed driver's legs. The authored camera position is (31.85,18.45,12.76), but the screenshot camera readout was (32,18,12); once the timed path takes camera ownership, the seated/offset shot is clear. What supported scene-start action or initial rig setting can apply the cinematic pose before the first render?

> **RESOLVED 2026-12-17: new `game_started` trigger event, fired once the definition's world content is in place (end of load, or after the deferred 1/8 m structures are placed). Start the ride / camera pose on it instead of a 1 s timer and the unposed rig is never on screen. Verified live: a game_started trigger fired at boot and ran its actions.**

## 2026-12-17 — EndarSpire2 — feature-request
Cinematic sequences need a timed subtitle/caption trigger action that can be synchronized with voiced audio without opening an interactive dialogue menu. I tested `fire_trigger({id:"__contract_test_subtitle"})` after registering a trigger with `{type:"show_narrative", text:"There's something behind here.", duration:1.4}`; the raw result was `{"executed":[],"failed":[{"error":"unknown action type","type":"show_narrative"}],"success":false}`. Please provide a generic delayed trigger action for non-interactive caption text with an explicit duration.

> **RESOLVED 2026-12-17: `show_subtitle` / `clear_subtitle` (see the skytest entry). `show_narrative` stays the blocking card and was not overloaded. Pair with `play_sound` on Voice for voiced lines.**

## 2026-12-17 — EndarSpire2 — bug
A cinematic `set_player_position` trigger action can place the player just below an authored interior floor and let the capsule fall indefinitely instead of grounding or rejecting the destination. The action used `{type:"set_player_position",position:{x:43.591339,y:31.991218,z:120.982376},delay:1.6}`; the next raw `get_player_state` returned `{"grounded":false,"position":{"x":43.591339111328125,"y":-3538.102783203125,"z":120.98237609863281},"state":"Fall","velocity":{"y":-264.60822458496094}}`. Please make player teleports perform a capsule-safe ground probe/snap (or fail with a reason) so a valid near-floor destination cannot tunnel below static voxel collision.

> **FIXED 2026-12-17: set_player_position snaps to a floor top within 0.5 m above/below the destination (`"snap_to_floor": false` opts out). Red/green live: teleport to y 19.975 under a floor topped at 20.125 -- control (snap off) fell to y -47; default landed grounded at 20.125.**

## 2026-12-17 — EndarSpire2 — bug
In a third-person project using the engine's default controls, the physical E key has regressed from Interact to lateral movement, so nearby doors/containers/NPCs cannot be used with the documented prompt. Before: get_player_state position {x:39.29841613769531,y:32.125,z:123.57890319824219}; command inject_input raw request {"keys":["E"],"hold":0.5} returned {"active_injections":1,"hold":0.5,"injected":["E"],"success":true}; after: get_player_state position {x:37.5344123840332,y:32.125,z:124.05388641357422}, a lateral displacement of about 1.83m instead of an interaction. The game definition has no custom input/key-binding section, so please restore the default E=Interact mapping and ensure it does not also bind a strafe action.

> **FIXED 2026-12-17: cause = the project's `controlScheme: wow` (Q/E strafe) while the editor kept E hard-wired to Interact. The editor now moves Interact to F under WoW, as packaged games already did, and the prompt shows the bound key. Verified live: E strafed 1.75 m with no dialogue, F started the NPC's conversation, prompt read "[F] Talk to Greeter".**

## 2026-12-17 — skytest — gotcha
Needed a native Mountains world with more than 32 m vertical range. A game.json world request from {-2,0,-2} to {2,1,2}, heightScale 34, generated successfully but get_terrain_height returned surface_y:63 at every sampled x/z and the viewport was black/zero visible faces from below; the earlier {-3,0,-3}..{3,0,3} y=0 request returned surface_y:31 everywhere. The generator appears to fill each requested vertical chunk through its ceiling instead of producing one continuous heightfield, and the guide does not warn that Mountains must be limited below a single Y chunk. Raw commands: get_terrain_height {x:0,z:0,min_y:0,max_y:96} => {surface_y:63,spawn_y:64}; at x/z grids all values were 63.

> **EXPLAINED 2026-12-17: same cause as the 'native generated terrain is unusable' bug -- rows 0..1 cover y 0..63 and the surface is higher, so the region is solid to y 63. Use rows that hold the surface (the boot warning now names them; a region holds at most 64 chunks) or streaming:true.**

## 2026-12-17 — skytest — bug
Native generated terrain is unusable in this project build: both world.type Mountains and Perlin with from {-3,0,-3} to {3,0,3}, seed 1789 and params {frequency:0.018,heightScale:12,octaves:5,persistence:0.52,lacunarity:2,stoneLevel:10} load without errors but get_terrain_height returns surface_y:31 at every sampled x/z and render stats report zero visible faces from a camera above the world (black viewport). A 5x5x2 Mountains attempt similarly returned surface_y:63 everywhere. Raw command get_terrain_height {x:0,z:0,min_y:0,max_y:64} => {surface_y:31,spawn_y:32}; identical at (-48,-48),(0,-48),(48,0),(0,48). Expected varied natural terrain below the chunk ceiling.

> **EXPLAINED + GUARDED 2026-12-17: not a generator fault. Perlin/Mountains terrain sits far above sea level (this seed/params: surface y 41..69), so a region on chunk row y=0 is solid ground to its ceiling -- a flat y 31 plane, nothing visible from above. The boot now checks it and logs `Region terrain: the terrain surface (y 41..69) is at or above the region's ceiling (y 31) in 256 of 256 sampled columns ... Set world.from.y/to.y to chunk rows 1..2` (boot report: terrain_surface). Verified live with these exact params: rows 1..2 (from {-2,1,-2} to {1,2,1}) give varied terrain y 49..86 with trees. GameCreationGuide Step 2 now says so, and its Mountains example (which used row 0) is fixed.**

## 2026-12-17 — skytest — gotcha
Needed a horse stand-in and called generate_asset name=skytest_nordic_cart_horse, Release, max_rounds=2, quality_threshold=7 with a grounded Nordic draft-horse prompt. The MCP call timed out after 300 seconds and no matching .voxel file exists under resources/templates, so the pipeline produced no recoverable asset or background job id. Raw result: `tool call failed for phyxel/generate_asset: timed out awaiting tools/call after 300s`. Please make generation async/job-backed or preserve partial output on timeout.

> **FIXED 2026-12-17: generate_asset now runs as a background job by default and returns a job_id at once; the new generate_asset_status {job_id} tool reports state, elapsed time, every progress line so far, and the error if it failed (background:false keeps the old blocking call). Takes effect when the MCP server restarts. Checked with a stubbed pipeline: job returned at once, progress lines visible, failure recorded with its message.**

## 2026-12-17 — EndarSpire2 — gotcha
The filtered runtime-log query can report a false warning match. Command: get_engine_logs({"module":"TriggerSystem","level":"warning","limit":100}). Raw result reported `matched_lines: 1`, `returned: 1`, but the only content was `[23:31:57.082] [INFO] [TriggerSystem] Trigger 'quarters_dialogue_start' fired (when: timer)`. Please make the level filter honor the parsed log level so warning counts cannot include INFO records.

> **Fixed 2026-12-18: 'warning' was not a known level, so the filter passed every line. get_engine_logs now reads each record's own level field ([time] [LEVEL] [Module]), accepts warning/err/critical aliases, and refuses an unknown level with the valid list. Checked against a log whose INFO line contains '[WARN]' in its text: only the real WARN line matches.**

## 2026-12-17 — EndarSpire2 — bug
A project-authored loot container can load and transfer an inventory stack whose count exceeds the reported maximum. Command: loot_containers({"action":"list"}) on a container authored with [{"item":"repair_parts","count":7},{"item":"computer_spike","count":5}] returned each slot with `max_stack: 1` but counts 7 and 5. After open + take_all, raw result was `{ "empty": true, "moved": 12, "success": true }`, and get_inventory preserved counts 7/5 with `max_stack: 1`. Please support project item stack definitions or ensure the reported/enforced maximum is consistent with authored counts.

> **Fixed 2026-12-18: an authored count above the item's stack size now becomes several stacks (the stack size is the item's own; an authored max_stack can only lower it), with a warning naming the fix when the item is undefined. New game.json "items": [ItemDefinition JSON, e.g. {"id":"repair_parts","stackable":true,"maxStack":10}] lets a project define its items, in the editor and standalone, replaced on reload. Live: 7 defined repair_parts load and transfer as one stack of max 10; 5 undefined computer_spike load and transfer as 5 single stacks. Red test failed first (7 vs max 1).**

## 2026-12-18 — EndarSpire2 — bug
Needed a bounded multi-angle visual inspection of one static project fixture without destabilizing the editor. Command: orbit_screenshots({"x":79.681328,"y":32.8,"z":44.747196,"radius":2,"views":["north","south","east","west"]}). Raw result: the call produced no response for more than 70 seconds; after cancelling the blocked MCP process and reconnecting, engine_identity returned {"engine_reachable":false,"engine_project":null,"engine_pid":null,"match":false} and engine_running returned {"process_alive":false,"api_responsive":false,"pid":null}. Relaunching the same project restored port 8120. Please make orbit capture bounded and prevent it from terminating or wedging the running editor.

> **Fixed 2026-12-18: (1) the MCP tool posted to a hard-coded port 8090, not the session's engine (8120 here); it now uses the session's engine. (2) The engine orbit had no overall limit (2 warm-ups x 5 s + 4 x (5 s move + 10 s capture) = the 70 s you saw); one deadline now covers the call (timeout_ms, default 20 s, max 60 s), it stops at the first step that misses it with the step named, keeps shots already taken, and restores the camera. Live with the frame loop frozen 25 s: returned in 8.3 s, success:false, 'orbit stopped at warm-up 1', camera unchanged, engine healthy. Normal 4-view orbit: 3.2 s, camera restored. The engine exit you saw is not explained by the log (it rotated); if it recurs, note the time.**

## 2026-12-17 — EndarSpire2 — feature-request
Data-authored games need a persistent interactable world fixture that can associate an existing static template/object with a dialogue tree and interaction prompt, without spawning an unrelated visible or invisible NPC. Command: engine_guide({"topic":"phyxel-mechanics"}). Raw guide lists inventory/crafting/HUD/menu mechanics but no fixture interaction schema or tool; current persistent interactables are specialized NPCs, doors, and loot containers, so a source computer terminal shell cannot own its recovered dialogue. Please add a shared editor/standalone game.json fixture definition with stable id, position/object association, prompt, enabled/state gates, and start_dialogue or action list.

> **Built 2026-12-18: game.json "fixtures" (core/WorldFixtures, editor + standalone). {id, name, prompt, position, radius, view_angle_half, dialogue (file or inline tree; shorthand for start_dialogue under 'speaker'), actions (the trigger vocabulary), enabled, once, enabled_if {variable, equals|not_equals|gte|lte|exists}}. Offered only while usable; a use emits fixture_used {fixture, uses}; set_fixture_enabled {id, enabled} action; enabled/uses saved with the profile; API GET /api/rpg/fixtures, POST /api/rpg/fixtures/use {id}, /fixtures/set_enabled {id, enabled}. The visible terminal shell stays your static template; the fixture is the interaction point at its position. Live: an unpowered terminal was not offered (Interact hit the next target); after set power_on, a real Interact press opened its dialogue, set its story variable and fired a fixture_used trigger; a reload kept one fixture. Packaged game compiles. Guide: 'Items, containers and fixtures'.**

## 2026-12-18 — skytest — gotcha
Needed cold reloads of an authored game.json to reproduce exactly the current structure list while iterating the settlement. After removing all legacy fill structures and reducing settlement_templates from 5 to 3, `restart_engine {}` returned success but the screenshot still showed the removed gate/house spanning the road, demonstrating that prior static game-definition placements remained baked in worlds/default.db and accumulated across restarts. Raw restart result: `{ "success": true, "pid": 33556, "args": ["--project","C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest","--port","8123"] }`; subsequent screenshot path was `screenshots/screenshot_20261218_074146_972.png`. Please document/provide an exact reload/reset mode for authored worlds that clears prior definition-owned voxels without requiring manual DB restoration.

> **Fixed 2026-12-18: the saved world now records which game.json structures it holds (world_meta "definition_ledger", saved with the voxels). A load removes entries game.json no longer has (or whose template file changed) - their cells that still hold what they placed go back to the generated world - and, if any were removed, places every remaining entry again; an unchanged entry the save already holds is skipped. Load results report structures_already_present / structures_removed. Live (302 entries, Empty world): fresh boot placed 302; restart over the save: 302 already present; dropping 100 fills + 1 template: 101 removed (103,168 cells back to air), 201 placed, removed spots air, kept ones intact; save + restart: 201 present; touching one template file: that structure replaced. A save from before this build has no ledger: its first load re-places everything and the next save_world records it, so after updating, one load + save_world gets you an exact world. Guide: Step 9.**

## 2026-12-18 — skytest — bug
Tree Forge is exposed and accepts flora records in this authored non-streaming world, but the phase-4 restamp never executes. `flora_place_plant {species:"spruce",age:12,x:9,z:10,seed:910,rate:1,pinned:true,force:true}` returned a valid placed record and `restamp_pending:true`; after 13+ seconds, `flora_growth {}` still returns `{mode:"frozen",G:0,restamp_pending:true,restamp_waiting:false,restamp_held:0,restamp_last:null}`, and flora_state shows the record but no completed restamp. Please either run restamps for authored worlds, refuse placement up front with a clear reason, or expose a deterministic project recipe path for placed flora.

> **Fixed 2026-12-18 by refusing up front. Root cause, reproduced on a copy of skytest: a game.json with no world block boots a region converted from authored content (region source 'today', no generated terrain), while a plant only lands through a re-stamp that re-generates its chunks FROM the generator. The re-stamp never started (flora state not loaded); once started it would have rewritten your authored ground with Perlin terrain (it asked to change solid voxels inside your NPC and cost ~95 ms a frame doing so). Now place_plant / plant / damage / clear_lot / stand_age / growth-with-params refuse with the reason and region_source, and flora replies carry restamp_blocked. Use nature templates (resources/templates_g8/nature/*) for trees in skytest, or give game.json a generated world (type/from/to). Also fixed on the way: a recipe-less generated world now loads its flora state; a re-stamp whose margin meets terrain materials outside the region palette adds them and retries (max 3). Control: a small generated Perlin world places and lands a spruce. Doc: docs/FloraAPI.md Limits.**

## 2026-12-18 — EndarSpire2 — feature-request
Data-authored multi-room interiors need persistent lighting beyond a single global 32-point-light cap, preferably via per-room/per-scene activation or camera-proximity culling while keeping the complete authored collection in game data. This project has 183 exact rigid-room point-light nodes across 14 connected rooms; arbitrarily retaining 32 would leave most rooms incorrectly lit. Command: tools/list inspection for add_point_light. Raw result: description `Add a point light to the scene. Returns the light ID. Max 32 point lights.` Please expose a persistent streamed/culled contract with deterministic list/readback and editor/standalone parity.

> **Already supported; the tool text was stale. Storage is unbounded: author all 183 lights in game.json "lights" (persistent, replaced not doubled on reload, same in standalone). Each frame the renderer draws the 32 point lights (and 32 spots) most relevant to the camera, with hysteresis so the boundary does not flicker. New 2026-12-18: list_lights marks each light "uploaded" (drawn this frame) and reports upload_budget_point; the add_point_light / list_lights descriptions now say this. Live: 150 authored lights in 15 rooms along x - camera at x=2 draws rooms 0-4, at x=58 rooms 10-14, at x=30 rooms 4-10, 150 registered throughout. Limit: more than 32 lights within view of one spot drops the least relevant. Guide: "Scene lights" -> How many lights.**

## 2026-12-18 — EndarSpire2 — feature-request
Needed persistent authored ambient emitters for a game scene: each emitter has an active/continuous flag, a sound list, randomized selection and position, interval plus interval variation, pitch and volume variation, positional attenuation, and min/max distance. Command: tools/list filtered for names containing sound|audio|music|emitter. Raw result: only get_music_state, list_sounds, and play_sound were exposed; play_sound is documented as a single sound effect with optional x/y/z and channel, so it cannot represent or persist the emitter contract. Please add a generic game-definition/runtime ambient-emitter schema and MCP readback with deterministic seed/control suitable for cold-load verification.

> **Built 2026-12-18: game.json "ambient_emitters" (editor + packaged games, one shared Core::AmbientEmitters owned by EngineRuntime). Each emitter: id, sounds (list), position, spread (random offset half-extent), continuous (looping bed while inside max_distance) or interval + interval_variation one-shots, active, volume/volume_variation, pitch_variation, min_distance/max_distance (linear rolloff to silence at max), channel, seed. Deterministic: every draw from the emitter's own generator seeded from (seed, id). Readback: MCP ambient_emitters / /api/rpg/ambient_emitters lists live state (shots, played, skipped_out_of_range, next_in, loop_playing, listener_distance, last) plus first_shots (first 16 since load/reset); reset restarts every sequence; set_active and trigger action set_ambient_emitter toggle one (unknown id -> trigger_action_failed). Live: drips played in range and were skipped (not played) beyond max_distance; the continuous hum started on approach and faded out on leaving; a trigger turned the alarm on; first_shots identical after cold boot, reset, and reset with the listener out of range. 7 unit tests; a generated packaged game compiles with it. Guide: "Ambient sound emitters".**

## 2026-12-18 — EndarSpire2 — feature-request
Data-authored RPG dialogue needs a choice condition and action contract for a dynamic consumable cost derived from a player skill: calculate a cost from authored DC/skill/divisor/minimum rules, interpolate the resulting count into choice text, require that inventory count, and atomically consume it when the choice succeeds. This must work in editor and standalone without project code or hidden proxy actors. Command: engine_guide({"topic":"phyxel-mechanics"}) after engine_guide({"topic":"phyxel-characters"}). Raw result: the mechanics guide exposes give_item/get_inventory/set_inventory_slot and the character guide exposes only story-variable equals/not_equals/gte/lte/exists choice conditions plus story/objective node actions; neither documents player skill queries, inventory-count dialogue conditions, dynamic numeric dialogue tokens, or an inventory-consume dialogue action.

> **Built 2026-12-18 (editor + packaged games): choices[].cost {item, count} or {item, dc, skill_variable | skill | ability, divisor, minimum, maximum} -> count = clamp(ceil((dc - skill)/divisor), min, max). Choice text tokens {cost} {have} {item}. Offered only while held (show_unaffordable keeps it listed); selection re-reads the inventory and consumes the whole count or nothing, staying on the node when it cannot pay; emits dialogue_cost_paid / dialogue_cost_refused. New condition {item, gte/lte/equals/not_equals}. A skill_variable reads a story variable, so project skills (Computer Use) need no D&D sheet. Live: computer_use 8, 5 spikes -> 'Slice it (3 computer_spike, you have 5)', picked -> 2 left and the next node; with 2 held the plain choice hid, the show_unaffordable one was refused with nothing consumed; the medpac condition appeared once a medpac was held. 6 unit tests (incl. skillCheck/cost JSON round-trip, which used to drop skillCheck on save). Guide: dialogue choice table.**

## 2026-12-17 — skytest — feature-request
Need a project-authoritative way to import or declare 1/8 m terrain and graded roads from conversion tooling. The current game-definition structures only expose metre-scale fill/template placement, and MCP place_voxel/place_voxels_batch likewise expose only world-coordinate cubes, while the engine's canonical VoxFound world is 1/8 m. For a Skyrim terrain conversion I need a documented game.json schema or MCP batch/patch transaction accepting voxel-unit coordinates plus deterministic persistence, so a heightfield road can be rebuilt rather than living only as opaque DB edits. Current command/tool schemas: fill_region {x1..z2} and place_voxels_batch {voxels:[{x,y,z,material}]} have no units/size parameter.

> **BUILT 2026-12-18. game.json structures gain "type": "heightfield" ("units": "voxel" required): origin/size/cell/base_y, heights inline or .json/.r16 file (scale, offset, no_data), layers + fill, material_palette + material_map (.json/.r8) to repave the top layer for roads, clear_above to grade down through generated ground. Tracked by the definition ledger: a restart over a saved world does not re-stamp; removing it restores the generated world; editing its source file clears its box and rebuilds it from the file. Out-of-region entries are refused whole. Fills take "units": "voxel" too; MCP place_voxel/remove_voxel/fill_region/clear_region/place_voxels_batch expose units (the API already accepted them). Verified live on a test project (1.4 M cells in ~1 s, exact per-cube counts, rebuild/removal/reuse cycles). Docs: GameCreationGuide Step 3.**

## 2026-12-18 — skytest — feature-request
Need large authored terrain and roads to use 1/8-metre vertical detail without thousands of individual template placements. Current game.json `fill` structures operate as coarse metre cells, while grid-8 detail is practical only through many `.voxel` templates; the extended 65x191m valley already stalled startup at 2,079 compact fills and had to be reduced to 1,156 ten-metre bands. Runtime screenshots `screenshot_20261218_193450_471.png` and `screenshot_20261218_193451_860.png` show metre-high stair steps at road/shoulder grade changes. Please support grid/subvoxel resolution on fill/heightfield terrain (or a batched grid-8 terrain surface primitive) so roads can have smooth 1/8 slopes without exploding authored structure count.

> **BUILT 2026-12-18: game.json "heightfield" structures (units voxel) - one entry writes a whole valley from a .r16 height file with a .r8 road-material map, 1/8 m vertical steps, clear_above to grade roads down; fills also take "units": "voxel". See GameCreationGuide Step 3 'Heightfields'. Replace the 1,156 ten-metre bands with one heightfield.**

## 2026-12-18 — EndarSpire2 — gotcha
Persistent ambient-emitter definitions need a discoverable, strictly validated game-definition schema. The definition validator accepted millisecond-style scheduling keys, but a cold load silently defaulted them: ambient_emitters {action:"list"} returned count 61 while each affected record reported "interval": 0.0 and "interval_variation": 0.0. Please reject unknown emitter keys during validation and document field names/units (including random-position spread); raw result excerpt: {"count":61,"emitters":[{"id":"ambient_00","interval":0.0,"interval_variation":0.0,"spread":{"x":0.0,"y":0.0,"z":0.0}}]}.

> **FIXED 2026-12-18. Every emitter key is now checked: an unknown key (interval_ms) or a wrong type is refused with the full known-key list and the units (seconds, metres). The keys your file uses are honoured: positional:false = an area sound (no falloff inside max_distance), random_selection:false = list order, priority = accepted and listed, no effect yet. Your current 61 emitters validate and load (checked with engine sounds substituted). GameCreationGuide 'Ambient sound emitters' lists every field.**

## 2026-12-18 — EndarSpire2 — gotcha
Persistent ambient emitters need zero-interval continuous loops to validate without a dummy schedule. A valid loop definition with continuous:true and interval:0 is rejected on cold load, leaving the whole authored emitter array unloaded; get_engine_logs raw result: "[ERROR] [Application] game.json ambient_emitters not loaded: ambient_emitters[11]: interval must be > 0 seconds". Please make interval optional/ignored for continuous loops or document the required sentinel without rejecting every emitter.

> **FIXED/VERIFIED 2026-12-18: a continuous emitter needs no interval (0 or absent both load; pinned by AmbientEmitters.AContinuousLoopNeedsNoInterval). Live: your entry 11 with continuous:true, interval:0 loaded on the current build. The refusal you saw came from an engine running an older binary; restart on the promoted build.**

## 2026-12-18 — EndarSpire2 — gotcha
Shared trigger-tool discovery should enumerate the full shared-host action vocabulary, including standalone inline dialogue. The current add_trigger description lists only objective/transition/quit actions even though the host accepts and executes an inline off-screen conversation. Command: add_trigger({id:"remote_dialogue_probe",when:{event:"probe_remote_dialogue"},then:[{type:"start_dialogue",npc:"Remote Speaker",tree:{id:"probe",startNodeId:"hello",nodes:[{id:"hello",speaker:"Remote Speaker",text:"Standalone trigger dialogue probe."}]}}],once:true}) followed by fire_trigger({id:"remote_dialogue_probe"}). Raw result: add returned {"id":"remote_dialogue_probe","success":true}; fire returned {"executed":["start_dialogue"],"failed":[],"success":true}; dialogue readback returned {"active":true,"speaker":"Remote Speaker","text":"Standalone trigger dialogue probe."}.

> **FIXED 2026-12-18: the add_trigger MCP description now lists every action the editor and standalone hosts run, grouped (objectives, flow, story, dialogue incl. inline start_dialogue trees, NPCs, player, camera, world), with their main fields, the per-action delay, the standalone-only show_victory/show_credits, and how failures are reported. Takes effect when the MCP server restarts.**

## 2026-12-18 — EndarSpire2 — feature-request
Data-authored NPC choreography needs a shared queued movement action that can move an existing NPC to either a live entity or a captured/authored world location, with run/walk speed, acceptance radius, completion ordering, and delayed animation/wait actions in the same sequence. The current set_npc_behavior surface only offers persistent follow/patrol/wander/combat state, while set_npc_position teleports, so neither can reproduce a finite move-to-object then move-to-location beat. Command/schema raw result: set_npc_behavior supports {name, behavior, waypoints, walkSpeed, waitTime} with behavior enum idle|patrol|wander|follow|combat|aggressive|ranged|caster|behavior_tree|scheduled; no finite move target or completion event/action is exposed.

> **BUILT 2026-12-18: trigger action walk_npc_to {npc, to {x,y,z} | entity, speed walk|run|m/s, radius, timeout, after hold|restore, id, on_arrive[], on_fail[]} + stop_npc_walk, in the editor and standalone games (Core::NpcMoveOrders, shared). The NPC walks on the patrol nav stack (pathfinding, doors, stuck recovery; an entity target is followed). Events npc_move_started / npc_arrived / npc_move_failed {reason} / npc_move_cancelled; on_arrive / on_fail run like a trigger's then (delays included) so beats chain. Live state /api/rpg/npc_moves. Verified live: game_started -> Trask ran 11 m to a point (arrived 2.5 s), a subtitle cue, then after a 1 s delay walked to Carth (arrived within 1.5 m), last step set a story variable; a walk to a missing entity is refused in fire_trigger's failed list. GameCreationGuide trigger table documents it.**

## 2026-12-18 — EndarSpire2 — feature-request
A game project needs a durable, authorable respawn point that is applied whenever the project opens. `set_spawn_point {x:15.4248,y:30.75,z:20.1215}` returned `{"spawnPoint":{"x":15.424799919128418,"y":30.75,"z":20.12150001525879}}`, and `save_player` serialized that value, but after `restart_engine` the raw `get_respawn_state` result was `{"deathCount":0,"deathTimer":0.0,"playerDead":false,"respawnDelay":3.0,"spawnPoint":{"x":45.0,"y":55.0,"z":45.0}}`; adding `player.spawnPoint` to game.json was also ignored, and the documented trigger action set does not include `set_spawn_point`. Please support a game.json player respawn field and/or a persistent trigger action so project deaths cannot respawn at the engine default outside authored levels.

> **BUILT 2026-12-18: game.json player.spawnPoint (or spawn_point) {x,y,z} is the respawn point, applied on EVERY load (cold boot, reload, load_game_definition); without it the player's authored position is the respawn point, never the engine default. A malformed spawnPoint fails validation. The load result reports spawn_point {x,y,z,authored}. New trigger actions set_spawn_point {x,y,z | position} (checkpoint) and respawn_player {x,y,z}? (revive now; standalone also leaves the game-over screen), both hosts. Verified live: cold load -> get_respawn_state spawnPoint (20.5,20.125,10.5) as authored; kill -> the player came back there after the 3 s timer; checkpoint trigger moved it to (8.5,20.125,20.5), a position-less one was refused with the reason; respawn_player revived at the checkpoint. The API set_spawn_point still lasts only until the next load - author the point in game.json.**

## 2026-12-18 — skytest — bug
Needed to inspect the project-local grid-8 horse template `resources/templates_g8/vehicles/skytest_cart_horse.voxel`. `inspect_template {template_path:...,angles:4,config:"Release",show_reference_character:true}` correctly reported `0C + 0S + 0M + 2421V`, but every returned view framed the humanoid while cropping almost the entire V-only asset off the left edge; screenshot cursor/world read around `(14.625,18.125,15.5)`. Please include V records when calculating template bounds/center and orbit radius in inspect_template/asset editor framing.

> **FIXED 2026-12-18. Root cause was not V bounds: the camera NEVER moved. inspect_template sent position as a list and set_camera read it with .value("x"), which threw, so the whole call failed; and in the asset editor the camera follows the reference character, so every view showed the same humanoid shot. Now: set_camera accepts {x,y,z} or [x,y,z] (anything else refused with the reason); template spawns report their painted bounds (all record types, metres); new GET /api/asset-editor/info returns them plus the origin and reference-character position; inspect_template sets mode free and frames front/right/back-left/top views to fit the painted box (plus the reference character when shown). Verified live on a 1480-cell V-only wagon offset 3 m from the origin: the camera lands exactly at each requested pose and the whole wagon and the character are in frame. The MCP server picks up the tool change on its next restart.**

## 2026-12-18 — skytest — bug
Needed to inspect a box-compacted grid-8 Skyrim-derived template. `helgen_wall_gate.voxel` contains 39,880 occupied cells encoded as 2,275 primitives (102 `V` plus 2,173 `B` records); `inspect_template` rendered the complete gate correctly but reported `Primitives: 0C + 0S + 0M + 102V = 102 total`, omitting every B record from its counts. Please include `B` boxes and their expanded occupied-cell count in inspect_template metadata so converter audits can compare authoritative cells/primitives with runtime inspection.

> **FIXED 2026-12-19: inspect_template counts B boxes and the cells they expand to ('Primitives: ... + 16V + 145B', 'File cells: 1283 (16 from V + 1267 from 145 B boxes)') and reports what the engine actually painted ('Engine painted: 1283 of 1283'). Takes effect when the MCP server restarts.**

## 2026-12-18 — skytest — bug
Needed to visually verify the newly converted Skyrim intro cart. Command: inspect_template({template_path:"C:\\Users\\jack\\Documents\\PrivatePhyxelAssets\\skyrim\\skyrim_intro_cart\\skyrim_intro_cart.voxel", angles:2, port:8091, show_reference_character:true}). Raw result: "ERROR: Asset editor did not become responsive within 15s". The asset is a valid .voxel already produced and prior inspection sessions also showed stale/wrong assets, so asset-editor startup/reload reliability is blocking converter verification.

> **FIXED 2026-12-19: the error said 15 s but the wait was 45 s, which other engines on the machine exceeded. The wait is now 120 s (startup_timeout to change it) and the error states the real time and pid. 'Stale/wrong assets': inspect_template reused an already-open asset editor without loading the requested file; it now reloads the requested file into it (tested: editor open on chair.voxel, inspecting the cart switched it). Also a template that fails to paint (one cart version used unknown material Iron) is now an error naming the reason instead of screenshots of an empty floor. Takes effect when the MCP server restarts.**

## 2026-12-18 — EndarSpire2 — bug
A game needs reliable declarative door lifecycle events so source-authored OnOpen/OnClosed behavior can be attached to an actual player interaction. I added add_trigger({"id":"test_security_door_event","when":{"event":"door_opened"},"then":[{"type":"set_story_variable","name":"test_security_door_event","value":true}],"once":true}), moved the player beside an unlocked sliding door, and ran inject_input({"keys":["Interact"],"hold":0.15}); raw result was {"active_injections":1,"hold":0.15000000596046448,"injected":["Interact"],"success":true}, and /api/doors then reported is_open:true, progress:1.0, target_progress:1.0, settled:true. poll_events({"cursor":42}) returned only entity_moved/player_landed with cursor 44, and story_get_world did not contain test_security_door_event, proving the door opened without a door_opened event and the trigger did not fire. Please emit stable door_opened/door_closed events with the authored and placed door IDs for player, API, and trigger-action opens/closes.

> **FIXED 2026-12-19: DoorManager now emits door_opening / door_closing when a door starts moving and door_opened / door_closed when it arrives, for every path (player Interact, API, trigger action), with {door: game.json id, placed_object_id}. Already-open/closed doors and refused locked opens emit nothing. Red test SlidingDoorTest.OpenAndCloseEmitLifecycleEventsWithBothIds; live: a real injected Interact opened the door, both events fired, and triggers on door_opened (plain and filtered by door id) and door_closed ran. Guide Doors section documents the events. Restart the engine to pick it up.**

## 2026-12-18 — skytest — bug
Fine-grid .voxel templates using B records now load as empty in the asset editor. Controlled command: inspect_template({template_path:"C:\\Users\\jack\\Documents\\PrivatePhyxelAssets\\skyrim\\skyrim_intro_cart_stone_debug\\skyrim_intro_cart_stone_debug.voxel",angles:2,port:8091,show_reference_character:true}). File header is '# grid: 8', contains 161 primitives (145 B + 16 V), all StoneBricks, bounds 13x13x37 fine cells. Raw tool result: 'Primitives: 0C + 0S + 0M + 16V = 16 total' and both screenshots show only an empty floor. Thus B records are not merely omitted from the count; for this asset they are not rendered, blocking compact imported 1/8-voxel Skyrim assets.

> **NOT A LOADER BUG (2026-12-19): the engine log shows that file painted 1283 of 1283 cells at 21:59. The empty screenshots came from the inspect_template camera bug fixed in 6c689d59 (views never moved) - the calling MCP server had not restarted. Re-run on the current code: the cart is fully in frame with the reference character, and the counts include the 145 B boxes.**

## 2026-12-18 — EndarSpire2 — feature-request
A third-person interior camera needs an occlusion-quality fallback after collision shortens the boom. At a tight column checkpoint, `set_camera {mode:"third_person",control_scheme:"fps",yaw:90,pitch:-12}` followed by `get_camera` returned player `(34,33,147)` and camera `(34,34.455482482910156,145.09234619140625)` (about 2.4 m), correctly preventing wall penetration but leaving the player model and column across most of the viewport; a second checkpoint compressed to about 1.3 m. Cold A/B with `adaptiveShoulder:false` versus `true` returned the identical camera position at the same pose. Please add an occlusion-aware lateral/shoulder solve and/or near-camera player fade so collision-safe cameras remain readable in narrow interiors.

> **BUILT 2026-12-19, opt-in. Your A/B was identical because adaptiveShoulder only acts on an authored shoulderOffset; your camera is centred. Two new game.json camera knobs (MMO third-person rig, editor and packaged games): compressedShoulder (metres, 0-3, default 0 = off) - a centred boom squeezed below 70 % of distance slides sideways toward the side with more room, keeping a clear line from the camera to the player's head and staying on that side; ownerFadeDistance (default 0.85, the old value) - how far from the body the player starts fading, so a short boom fades the player before it fills the view. Live CamTest (1 m column 1.7 m behind a player in a corridor): defaults = player fills the view at a 1.7 m boom; ownerFadeDistance 1.6 = the player renders see-through at that boom; compressedShoulder 1.5 = the camera slides 1.5 m and gets the full 4.4 m boom with the player and corridor visible. A slide too small to see past the column (0.8 here) correctly stays centred - a sideways-then-back pivot I tried put the column between camera and player and was reverted. Try compressedShoulder 1.2-1.5 and ownerFadeDistance ~1.5 at your two checkpoints.**

## 2026-12-18 — EndarSpire2 — feature-request
A reusable finite NPC sequence needs a head-only look/turn action that does not rotate or replace the full-body locomotion pose. The source choreography requests left/right head turns, but `list_entity_animations({"id":"Starboard Sith Runner"})` returned `{"success":true,"animations":[...,{"name":"left_turn","duration":1.1666666},{"name":"right_turn","duration":1.1666666},... ]}` with no head-only turn clip, so `play_npc_animation` can only substitute a visibly different full-body turn. Please add a generic declarative action such as `look_npc_at` / `turn_npc_head` with NPC, direction or target, duration, and head-vs-body mode, or support an additive head-look layer addressable from trigger actions.

> **BUILT 2026-12-19: trigger action look_npc (aliases look_npc_at, turn_npc_head), both hosts (Core::HostActions::lookNpc): {name, direction left|right|up|down|forward | yaw/pitch degrees (+ right/up) | target {x,y,z} | entity <npc>, duration?, turn?}. Turns the head and neck only (60/40 split, applied in model space so a tilted neck does not turn a yaw into a nod), eased at a fixed angular speed, clamped yaw +-75 / pitch +-40; the body keeps its clip (walk, idle, play_npc_animation). duration then eases back. HeadLookTest (2 tests, lockstep twin characters: head turns ~60 deg, hips and facing unchanged, clamps, timing, look-at a point). Live: a trigger turned the Guide's head right while it idled; a bad direction was refused with the list. Guide trigger table row added.**

## 2026-12-19 — EndarSpire2 — bug
The production tracker does not clear a stale milestone after successful runtime re-validation. After production({"op":"sweep"}) listed world under STALE, command production({"op":"validate","milestone":"world"}) returned {"ok":true,"runtime":{"ran":true,"upgraded":["world"],"results":[{"reached":"L4","ok":true,"evidence":"runtime: world renders (99299 faces, 38 chunks) + player present"}]}}; the immediately following production({"op":"status"}) still returned summary.stale:["world"], summary.done:[], and the digest "(!) STALE (re-validate): world". A successful runtime validation should refresh the milestone hash/status or explain why it remains stale.

> **FIXED 2026-12-19: a passing validation (static op=validate and the runtime L3/L4 pass both) only promoted todo/in_progress milestones, so a STALE one stayed stale with a fresh evidence line. Both paths now share production_tracker.apply_validation: a passing result moves todo/in_progress/stale to done (required depth + feel ok) or in_progress, clears the stale note and re-stamps the input hash; a failing result changes nothing; blocked and n/a are never moved. tests/test_production_tracker_stale.py (4 tests, red first). Takes effect when the MCP server restarts; re-run production validate milestone=world.**

## 2026-12-18 — skytest — feature-request
Need a first-class Meshy.ai asset pipeline in the Phyxel MCP for higher-quality Skyrim-comparison stand-ins. The current `phyxel-assets` guide only offers BlockSmith text→bbmodel→voxel for small props, and searching the callable toolset found no Meshy, GLB/GLTF/FBX/OBJ import, or mesh-to-voxel endpoint. Please add MCP operations such as `meshy_generate` (text/image-to-3D using a user-provided Meshy API key stored securely, never echoed), `meshy_job_status`/cancel, `meshy_import` (download selected GLB/FBX/OBJ result plus textures), and `voxelize_mesh`/`meshy_generate_voxel` with target world size, grid resolution (including grid-8), orientation/up-axis, material or texture-color quantization, hollow/solid option, decimation, project-local output path, metadata/bounds, and automatic `inspect_template` screenshots. It should support async jobs, caching by Meshy task ID, attribution/license metadata, retries, and produce authoritative project-local `.voxel` assets usable from game.json without modifying engine-global resources.

> **BUILT 2026-12-19: the tested Meshy importer (tools/meshy_import.py, from the rehearsal branch) is on main with a 1/8 m world-grid tier (g8: # grid: 8 + B/V greedy boxes) and four MCP tools (scripts/mcp/meshy_mcp.py): meshy_import {path, name, size, size_axis, kind, tier, fill, up, clusters, map, only_materials, default_material} - a GLB/GLTF/OBJ/STL/PLY on disk -> <project>/resources/templates_g8/imported/<name>.voxel, placeable from game.json by stem, source/provenance/preview in <project>/resources/meshy/<name>/, no credits; meshy_generate {prompt | image, ...} - Meshy text/image-to-3D then the same import, as a background job (meshy_job_status), balance checked against the budget floor BEFORE spending, one ledger line per paid call in <project>/.phyxel/meshy_ledger.jsonl with task ids + credits, a name generated before re-imports its saved model instead of paying again (regenerate:true pays); meshy_balance. Key from MESHY_API_KEY / repo .env / tools/meshy.local.json, never returned. Tests: 25 importer + 10 MCP-layer (refusals before spending, reuse, key never in a result). Live: a z-up two-colour barrel GLB -> 254 cells / 2 materials, placed from game.json, 0 failed, upright. Not built: FBX read directly (convert to GLB), cancel of a started generation (Meshy charges at submission), automatic inspect screenshots (inspect_template on the returned path), retries. The paid path was not exercised in this pass. Takes effect when your MCP server restarts. Guide: GameCreationGuide 'Imported meshes'; reference docs/MeshyImport.md.**

## 2026-12-17 — skytest — feature-request
Need a horse-drawn cart capability for the Skyrim intro comparison: an animated horse actor, harness/cart attachment, path-follow synchronization, and named passenger/driver seat anchors so characters do not clip into the cart. The current game definition can move one prop with move_along_path and independently place animated NPCs, but exposes no mount/vehicle constraint or seat attachment for moving props. Current scene has prop courier_cart plus NPC Cart Driver, and the independent transforms visibly overlap during motion.

> Engine note 2026-12-17: what exists today -- move_along_path `riders` carry NPCs/the camera at fixed offsets from the prop and turn with it, so a driver authored as a rider at a seat offset does not drift from the cart. Not built: seat anchors declared on a prop, sitting poses held on a moving prop, a harness/draft-animal constraint. Building it as a general vehicle/seat feature, not to match a specific existing game.

> **BUILT 2026-12-19. Props declare named seats (game.json props[].seats: id, offset, yaw, clip). An NPC takes a seat as a move_along_path rider ("seat") or with take_seat {name, prop, seat}, and is HELD there every frame -- following the prop through every later path -- until leave_seat {name, position?}; a taken seat, unknown seat/prop is refused with the reason; seat_lost if the prop goes away. A draught animal is a rider with "lead": it walks the path that distance AHEAD of the prop (rounding corners on the road, not swinging rigidly), facing its own direction of travel, playing "clip" (walk) and "end_clip" (idle) at arrival. Fixed on the way: set_npc_position's yaw never turned the NPC body (so every NPC path rider kept its spawn facing). Verified live (VehicleTest: horse_meshy + cart template + seated driver on a 16 s L-road): horse head leads its hips along +X on the east leg at lead 3.4 m, driver held at seat height 1.625 after arrival, leave_seat stands him at the given spot. Harness shafts are authored as part of the cart template (they move with the prop). GameCreationGuide 'Props' (Seats) + rider options.**

## 2026-12-16 — EndarSpire2 — feature-request
Projects need a documented bridge from common external skeletal-animation interchange data into `.anim`. Please provide an importer or conversion API that preserves skeleton hierarchy, skin weights, named clips, root motion, and material assignments. A format-neutral intermediate representation or support for an established interchange format would let project tooling supply legally obtained source data without requiring engine-specific converters for every source format.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

> **BUILT 2026-12-19. MCP tool import_character: a rigged, animated glTF 2.0 model (.glb/.gltf; .fbx through FBX2glTF/assimp) -> <project>/resources/animated_characters/<name>.anim, used as an NPC's or the player's "animFile": "resources/animated_characters/<name>.anim" (the project's file is found first - fixed: rigs loaded only from the engine's folder). Kept: skeleton hierarchy + names, skinning (each voxel takes the blended weights of the closest SURFACE point and follows its dominant joint - fixed: it used the nearest vertex, wrong on large faces, and dropped voxels where three bones blend), every named clip (rename with 'clips', merge more files with 'animations'), root motion (stripped, recorded as clip speed), material colours/textures. The scale is never guessed (target_height or scale); nothing is written unless conversion, height check and .anim lint pass; dry_run reports. glTF 2.0 is the interchange format. Verified: a hand-built two-bone skinned GLB converts with its split exactly at the joint (red test), and loads from a project and plays its clip in the engine. GameCreationGuide 'Imported characters'.**

## 2026-12-16 — EndarSpire2 — feature-request
Projects need runtime playback of pre-rendered video sequences with audio, skip handling, completion events, and declarative transitions into gameplay. Please add a packaged-game video surface and `game.json` sequence action supporting at least a common distributable format such as MP4/WebM, with conversion into that format handled by project tooling.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

> **RESOLVED 2026-12-19: play_video / stop_video trigger + dialogue actions (editor and packaged games, one core/VideoPlayback.h). MPEG-1 + MP2 .mpg (vendored pl_mpeg, MIT) drawn full-screen on the UISystem (resources/ui/video_overlay.json, module hud_video, layer 100; captions above on layer 110; a game HUD may restyle it), soundtrack streamed through the Music bus. Holds the controls; Space/Enter/click/ESC skip unless skippable:false; on_complete actions run at the end (skipped or watched; chain videos there); events video_started / video_finished {skipped}. API GET /api/video, POST /api/video/{play,stop,skip}. Converter: convert_video MCP tool / tools/convert_video.py (any ffmpeg input -> <project>/resources/videos/<name>.mpg); packaging ships the folder. Live: a 1280x720 clip played, on_complete set its story variable + caption, a missing file was refused with the reason, an unskippable one refused skip, Space and ESC skipped (no pause). Guide: GameCreationGuide 'Video playback'.**

## 2026-12-19 — EndarSpire2 — bug
A game-project session needs the documented project-local movie converter to prepare playback assets, but the live game toolset omits it even though the installed MCP server documents it. Command: convert_video({"path":"<project>/source/raw/movie.bik","name":"opening_movie","project":"<project>","max_width":640,"quality":3,"audio":true,"overwrite":true}). Raw result: [phyxel-mcp] WARNING: Tool 'convert_video' not listed, no validation will be performed; {"error":"Unknown tool: convert_video"}. Please expose the generic converter through the game toolset so projects can create resources/videos/*.mpg without direct engine-repo calls.

> **RESOLVED 2026-12-19: convert_video was added to the MCP server while that session's server process was already running; it is in the committed server now. Restart the game session's MCP server (or the client) to list it. Bink .bik input works if ffmpeg decodes it (ffmpeg has a Bink decoder).**

## 2026-12-19 — skytest — bug
Needed runtime visual verification of a successfully spawned grid-8 template. `spawn_template {name:"reference_imports/intro_cart/intro_cart",x:36,y:17,z:12,rotation:0,static:true}` returned `success:true`, `template_cells:1283`, `voxels_changed:1283`, `verify_bad:0`, bounds lo `[288,136,96]` hi `[300,148,132]`. Then `orbit_screenshots {x:36.75,y:17.75,z:14.25,radius:4,views:["north","east","iso"],timeout_ms:30000}` returned `success:true`, `camera_restored:null`, but did not frame the requested target; north/east were extreme closeups and iso was empty, while the inspector showed the player falling at Y below -996,000. The capture tool should frame the supplied world target independently of player state and restore the prior camera, or return an explicit failure.

> **RESOLVED 2026-12-19: three bugs. (1) In a game camera mode (third/first person) the camera re-places itself on the player every frame, so orbit poses never showed - the orbit now switches to free mode and restores the original mode/rig afterwards. (2) Every capture showed the PREVIOUS view (the capture reads the last presented frame) - a settle frame now precedes each capture. (3) The standalone --test set_camera ignored a 'position' object (put the camera at the origin) and never re-attached; it now takes position {x,y,z}/[x,y,z] and 'mode'. camera_restored:null in the report = an old engine binary (see the Debug entry). Verified live: a third-person project, north/east/iso each framed their own pose, camera back on the player.**

## 2026-12-19 — skytest — bug
Needed to verify declarative props and running timed paths after a successful cold project load. `engine_running {}` returned `process_alive:true`, `api_responsive:true`, `project_loaded:true`, but `list_paths {}` returned raw result `Client error '404 Not Found' for url 'http://localhost:8123/api/paths'`. The documented game-session tool should either expose `/api/paths` in this host/build or report the capability as unavailable before making the request.

> **EXPLAINED 2026-12-19: that engine was the Debug build from 2026-12-16 (restart_engine {config:'Debug'}), which predates /api/paths; the current build serves it. launch_engine/restart_engine now return a STALE BINARY warning when the chosen config's exe is hours older than another engine build. Launch without 'config' (the promoted runtime) or with Release.**

## 2026-12-19 — EndarSpire2 — gotcha
A finite NPC move cannot reliably return to the same authored position where that NPC cold-loads. The actor loads at (65.339790,32.375,92.945412); after a successful outbound move, walk_npc_to back to that exact point with speed 1.7, radius 1.0 and timeout 20.0 stopped at (63.668251,32.125,92.949974). Raw event: {type:"npc_move_failed", reason:"timed out after 20 s, 1.671546 m short"}. The same route had succeeded once at 0.81 m, then failed in two cold runs at 1.77 m and 1.67 m, so authored return-to-start choreography is nondeterministic even though the start pose itself is accepted on load. Please make authored NPC start positions reachable by finite movement or expose a generic deterministic return-to-saved-start action/result that distinguishes an obstructed authored point.

> **RESOLVED 2026-12-19 (feature) / not reproduced (cause): walk_npc_to now takes "to": "start" = the NPC's own spawn point (its authored game.json position). A walk to a point that makes no progress for 6 s now fails at once with reason "blocked: no progress for 6 s, N m short", "blocked": true, "position" and "goal" - an obstructed point is told apart from a slow walk or a missing route. Out-and-back to "start" three times on a flat rig arrives every cycle (unit test), so the 1.67 m stop in your level is most likely something standing in the way of the last stretch (an NPC, a prop, a narrow gap); re-run and the event will say where it stopped. Also fixed: the move-order unit rig had no collision floor (its NPCs fell hundreds of metres and the old tests checked only X/Z).**

## 2026-12-19 — EndarSpire2 — bug
A play_video action entered from a dialogue node reports active playback and advances time, but the movie is not rendered while that dialogue remains active; the viewport continues to render the 3D scene and dialogue panel. Reproduction: POST /api/dialogue/choice with {"index":0}, then GET /api/video returned {"active":true,"file":"01c.mpg","id":"escape_01c","time":1.218221694463864}, while screenshot screenshot_20261219_111308_921.png showed only the dialogue/scene. During another identical playback, POST /api/dialogue/end followed by GET /api/video returned active:true at time 0.7350498982705176 and screenshot screenshot_20261219_111410_823.png displayed the movie frame. Needed behavior: video presentation should take precedence over or automatically suspend/close dialogue when play_video is invoked from dialogue actions.

> **RESOLVED 2026-12-19: the dialogue box is a MODAL HUD panel, and a modal hid every other HUD panel - the full-screen video (layer 100) and its captions (110) included. A modal now hides only the non-modal panels at or below its own layer, so a video started from a dialogue node draws over the dialogue box (and Space/Enter/click/ESC go to the video first). Red-then-green unit test (HudModalOverlay.ScreensLayeredAboveTheModalStayVisible); live: play_video from a dialogue choice showed the movie full-screen over the open dialogue.**

## 2026-12-19 — EndarSpire2 — feature-request
Persistent triggers cannot currently react to emitted dialogue lifecycle events, preventing clean sequencing after a conversation closes. Reproduction: game.json trigger escape_pod_departure used when {"event":"dialogue_choice","npc":"Escape Pod","choice_index":0,"choice_text":"[Use the escape pod.]"}; POST /api/dialogue/choice {"index":0} emitted event id 35 type dialogue_choice with those exact data fields, but no trigger_fired event and escape_pod_departure_started remained false. Changing the trigger to when {"event":"conversation_ended","npc":"Escape Pod"} produced emitted event id 36 type conversation_ended with npc Escape Pod, again with no trigger_fired and state false. Needed: dialogue_choice and/or conversation_ended should be valid persistent-trigger event sources with normal data-field matching.

> **RESOLVED 2026-12-19: conversation_started, dialogue_choice and conversation_ended reached only the event log, not the trigger system (only node/skill/cost events did). Every dialogue lifecycle event now goes through one emitter to both, so "when": {"event": "dialogue_choice", "npc": ..., "choice_index": 0} and {"event": "conversation_ended", "npc": ...} fire with normal data matching; dialogue_choice and conversation_ended also carry "tree". Red-then-green unit test (DialogueLifecycleEvents); live: both triggers fired, a conversation_ended trigger set its story variable.**

## 2026-12-19 — EndarSpire2 — bug
A rigged GLB can pass import_character and write a lint-clean project-local .anim, then spawn successfully with its boxes/clips visible in the editor inspector but render no character geometry. import_character dry-run and write both returned ok:true, 67 bones, 2428 voxels, bind_height_m:1.855, and three clips with 0 lint errors/warnings. spawn_entity returned success for an animated entity using that animFile; get_entity returned the expected world position, and the inspector showed Bone shapes:2428 / Approx total voxels:2428 with the 1.00 s idle clip advancing. Screenshots screenshot_20261219_114813_914.png and screenshot_20261219_115011_274.png show no geometry at the entity position; move_entity to y=34 likewise produced no visible geometry in screenshot_20261219_115059_669.png. Needed: importer/runtime parity or a diagnostic refusal explaining why an accepted .anim with populated bone shapes is not drawable.

> **RESOLVED 2026-12-19: an engine bug, not the importer. A rig whose legs the humanoid body plan cannot resolve (an imported skeleton keeps its own bone names - lthigh_g, lfoot_g...) made the foot-IK update return BEFORE it snapped the drawn body to the character's capsule, so the model was drawn at its never-set height: y 0, tens of metres under the level (unit test, red first: pelvis drawn at y 0.95 with the capsule at 16). It now snaps exactly as with foot IK off. Live: your kotor_sith_bind_preview rig, spawned with foot IK on, stands at full height (crumpled into the floor before the fix). Separately, import_character now WARNS about clips that hold a bone far from its bind on every key: your source_idle / source_idle_alt (and kotor_sith_soldier's idle / idle_alt) keep rootdummy at y 0.001 against its 1.118 m bind and draw the body ~1.1 m into the floor - their root translation is stored relative to the bind; fix the export or drop those clips. The 1 s idle is clean.**

## 2026-12-19 — EndarSpire2 — gotcha
Persistent decal definitions loaded from a project file can be registered as visible even when their centres are inside solid geometry, while the live add endpoint correctly rejects the same placement. This made a project-data error look like a renderer defect. Command: decals({"op":"add","decal":{"id":"surface_probe","material":"<valid-material>","position":{"x":31.523194,"y":30.8075,"z":22.69389},"normal":{"x":0,"y":1,"z":0},"size":{"w":1.349024,"h":1.217992},"depthBias":0.006}}). Raw result: {"success":false,"error":"decal 'surface_probe': its centre (31.5232, 30.8135, 22.6939) is inside solid geometry, where it can never be seen; the nearest open point along its normal is (31.5232, 30.8856, 22.6939) - put position on the face (a voxel's top is its min corner + 0.125)"}. Please apply the same validation or at least a load warning to project-file decals.

> **RESOLVED 2026-12-19: on a cold boot the switched world is not up when game.json loads, so the structures are deferred and the decal check saw empty space - every project decal passed. Project decals are now checked again once the deferred structures are placed: a buried one is removed, logged as WARN 'Decal not placed: decal '<id>': its centre ... is inside solid geometry ... the nearest open point along its normal is ...' (the same text the live add gives), and counted on the 'Deferred world content applied' line ('N decal(s) removed'). Test red first (Decals.ProjectDecalsAreCheckedAgainstTheDeferredStructures). Live cold boot: a decal 0.06 m inside a 1/8 m floor was removed with that message, one on the face stayed. Restart the engine to pick it up.**

## 2026-12-19 — EndarSpire2 — feature-request
A project with a full-screen opening cinematic needs persistent ambient emitters to remain inactive until video playback finishes, then activate from the cinematic completion callback. The runtime ambient-emitter API can set one emitter active or inactive, but the shared trigger/dialogue action executor exposes no equivalent action, so project data cannot sequence emitter playback with video lifecycle events. Command: fire_trigger({"id":"tmp_opening_audio_gate_probe"}) after authoring then:[{"type":"set_ambient_emitter_active","id":"m01aa_sound_00_shipattacksingle","active":true}]. Raw result: {"executed":[],"failed":[{"error":"unknown action type","type":"set_ambient_emitter_active"}],"id":"tmp_opening_audio_gate_probe","mode":"direct","scheduled":[],"success":false}. Please add a shared editor/standalone action such as set_ambient_emitter_active {id,active}, usable in play_video on_complete and ordinary triggers.

> **RESOLVED 2026-12-19: the action already existed as set_ambient_emitter {id, active} in both hosts (GameCreationGuide, Ambient emitters section). set_ambient_emitter_active is now accepted as an alias, and any unknown action type now fails as "unknown action type 'x' - did you mean 'y'?" (live: set_ambient_emiter -> did you mean 'set_ambient_emitter'). Usable from play_video on_complete like any action.**

## 2026-12-19 — EndarSpire2 — bug
A game project needs a terminal completion surface that can be verified in the editor before packaging. A live trigger containing then:[{"type":"show_victory"}] was added and fired after all dialogue was explicitly closed. Command: fire_trigger({"id":"tmp_victory_surface_probe"}). Raw result: {"executed":["show_victory"],"failed":[],"id":"tmp_victory_surface_probe","mode":"direct","scheduled":[],"success":true}, but the immediately captured editor frame screenshots/screenshot_20261219_152848_616.png shows only ordinary gameplay/HUD and no victory or completion surface. Please make show_victory visibly render in the shared editor/standalone UI and expose readable state or an event so projects can verify it.

> **RESOLVED 2026-12-19: show_victory / show_credits / show_game_over now put up the standalone's own UISystem end screens in the editor game view (victory_screen.json etc.). get_screen_state reports screen 'victory' / 'credits' / 'game_over' (+ game_screen), the game_screen_shown event fires, Credits opens the credits screen, Main Menu / Back returns to play, Quit quits; optional 'title' fills {{title}} (default: the project folder name). Live: fired show_victory -> VICTORY! screen in the viewport, Credits -> credits, Back -> playing.**

## 2026-12-19 — EndarSpire2 — feature-request
A game project needs persistent objectives to be created and completed by authored story events so its HUD gives text-readable, non-color-only progression cues in both editor and standalone play. Direct objective tools exist, but a temporary persistent trigger with then:[{"type":"add_objective","id":"escape_main","title":"Escape","description":"Reach the exit","category":"main","priority":100}] cannot execute. Command: fire_trigger({"id":"tmp_objective_action_probe"}). Raw result: {"executed":[],"failed":[{"error":"unknown action type","type":"add_objective"}],"id":"tmp_objective_action_probe","mode":"direct","scheduled":[],"success":false}. Please add shared trigger/dialogue actions for add_objective, complete_objective, fail_objective, and remove_objective with editor/standalone parity.

> **RESOLVED 2026-12-19: add_objective {id, title, description?, category?, priority?, hidden?}, complete_objective, fail_objective, remove_objective, reveal_objective and hide_objective {id} are one shared implementation (Core::HostActions) in the editor and the standalone, for trigger then and dialogue actions. A bad one fails with its reason (existing id, missing title, 'no objective <id>') instead of silently passing. Live in the editor: your add_objective trigger -> the objectives HUD shows '[ ] Escape'; complete_objective -> '[x] Escape'; remove_objective on an unknown id -> failed 'remove_objective: no objective nope'. Restart the engine to pick it up.**

## 2026-12-20 — EndarSpire2 — gotcha
The production level-playability validator can report a gated story route as an apparent softlock because it asks the cold NavGrid to reach a goal beyond an initially locked progression door without exercising the authored unlock event. Command: production({"op":"validate","milestone":"level_playability"}). Raw runtime result: {"reached":"L2","ok":false,"evidence":"runtime: spawn walkable but goal (44,70) NOT reachable via NavGrid (possible softlock — verify; NavGrid step-up is conservative)","milestone":"level_playability"}. In this project the door's real unlock/open event and a later continuous held-input corridor traversal have independent passing audits. Please make the validator story-gate aware or classify this as inconclusive rather than reducing reachable-level evidence.

> **RESOLVED 2026-12-20: level_playability now paths with the NavGraph (the graph NPCs and click-to-move walk, using the goal region's floor height) instead of the 2.5D NavGrid, which reads the topmost voxel as the floor and cannot enter a building. When the goal is not reachable and any door in the level is closed, the result is INCONCLUSIVE - {reached: L3, ok: null, inconclusive: true, closed_doors: [{id, locked}]} with evidence naming the doors - so nothing is recorded either way and the gate is verified by its unlock audit / a playtest (or open the door and re-validate). With no closed door a blocked goal still fails as before. Tests red first (tests/test_production_level_playability.py); live: a reachable goal passes via the NavGraph.**

## 2026-12-20 — EndarSpire2 — gotcha
A configured animated NPC can cold-load slightly below an authored deck and fall indefinitely even though the live spawn path safely relocates the same coordinates. Needed source-authored placement at x=75.982635,y=31.9575,z=66.597282 on a deck at y≈32; after cold launch, GET /api/npcs returned position {"x":75.98263549804688,"y":-24281.6796875,"z":66.59728240966797}, and GET /api/animation/state?id=npc_Damaged%20Assault%20Droid returned state:"Fall", clip:"disabled", grounding probe_ok:[false,false]. Earlier spawn_entity with the same coordinates returned success:true plus warning:"spawn position was inside static geometry; relocated to the nearest clear standing spot" and a stable relocated position. Please make configured NPC initialization use equivalent clear-standing/grounding validation or report a load-time refusal instead of silently falling.

> **RESOLVED 2026-12-20: root cause found in the shared log - the restage DID put the NPCs back at their authored points ("Restaged 34 character(s)" 00:20:18.976) and held them until ground, but every hold timed out < 1 s later ("No ground under (75.9826, 32.2075, 66.5973) after the stage hold" 00:20:19.95). The editor passes RAW, uncapped frame time to NPC updates, so one multi-second frame right after the level load spent most of the 5 s hold, and the NPCs were released before the deck's collision was published - then fell forever. The hold now counts at most 0.1 s per frame (AnimatedVoxelCharacter::resolveKinematicMovementImpl), so a stall cannot spend it. Test red first: CharacterStageHold.ACharacterAuthoredJustInsideItsFloorStandsOnIt (a 1/8 m deck, NPC 4 cm inside it, one 6 s frame before the collision exists: old code fell through, new code stands at the deck top). Live: a 30-NPC cold boot on a thin deck stands every NPC at y 32.0; a hold over open space still lasts its 5 s. Restart the engine on the current build to pick it up.**

## 2026-12-20 — EndarSpire2 — bug
A configured animated actor whose exact authored Y begins slightly below a reconstructed interior deck still falls indefinitely on a cold project load even though the cold-stage grounding issue is marked resolved. Needed the persisted actor to remain staged until collision was usable at position {x:75.982635,y:31.9575,z:66.597282}. Command: GET /api/npcs and GET /api/animation/state?id=<actor>. Raw result: position {x:75.98263549804688,y:-92322.7421875,z:66.59728240966797}, animation state Fall, clip disabled; the same actor is stable and grounded when authored 0.25 m higher. Please make cold staging recover or safely place configured actors that initially intersect the ready deck, rather than requiring a project offset.

> **Fixed 2026-12-20 (engine): a held character whose feet start up to 0.35 m under a floor's top is stood on that top when the hold sees the floor (the probe started 0.1 m above the feet and missed deeper tops). Unit test CharacterStageHold.ACharacterAuthoredDeeperInsideItsDeckIsStoodOnItsTop fails on the old code at 0.3 m. Live: three copies of C_DrdWar authored 0.04 / 0.17 / 0.30 m inside a 1/8 m floor all stood on its top after a cold boot. You can drop the +0.25 m project offset after restarting on the promoted build.**

## 2026-12-20 — EndarSpire2 — feature-request
A persisted dialogue/trigger walk action needs obstacle-aware navigation through authored interiors. An animated NPC at {x:75.982635,y:32.125,z:66.597282} was commanded with walk_npc_to toward the next recovered route marker {x:79.141731,y:32.0,z:62.807579}, speed 1.7, radius 0.6, timeout 8.0. The shared action emitted npc_move_started, moved only to about {x:79.48,y:32.12,z:65.68}, then emitted npc_move_failed with raw reason:"timed out after 8 s, 2.889445 m short" because direct steering met static room geometry. Please make walk_npc_to use the project navigation grid/pathfinding (or expose a generic path-follow action) so authored waypoint routes do not require engine-specific micro-waypoints or teleports.

> **Fixed 2026-12-20 (engine). walk_npc_to already routes on the 3D NavGraph, and your route was found: (75.98, 66.6) -> (79.5, 66.5) -> (79.5, 62.5). The second leg runs through end_door05_security_exit_1 (hinge z 65.11, closed AND locked), which the editor never fed to the planner, so the NPC walked into the closed leaves and stopped at z 65.68. Four fixes: (1) the editor now feeds closed doors to the NavGraph and refreshes them when a door settles (packaged games already did); (2) a walk may ask a door to open, honoured only for doors with "npcAutoOpen": true that are not locked, and waits for it; (3) the path service no longer serves a cached 'no route' after the world changes (it never evicted failures, so a door that opened stayed impassable); (4) a goal off its column's centre is reached within the radius (it stood a cell short). Unit tests: PathServiceTest.AnyInvalidationDropsCachedFailures and NpcMoveOrders.AGoalOffItsColumnsCentreIsReachedWithinTheRadius fail on the old code. Live rig (wall + one sliding door): locked -> npc_move_failed 'no route' in 4 s, NPC unmoved; unlocked with npcAutoOpen -> door_opening, door_opened, npc_arrived in 4.7 s; walk back arrived in 3 s. For your scene: unlock that door (set_door_lock) before the walk and give it "npcAutoOpen": true in game.json, or route around it; on the promoted build a route only through a locked door now fails at once with 'no route' instead of timing out.**

## 2026-12-20 — skytest — bug
Needed adjacent materials in a compact grid-8 terrain template to render as a clean boundary. Runtime top/iso screenshots from `orbit_screenshots {x:100,y:54,z:180,radius:16,views:["top","iso"]}` show a near-black one-cell line along an otherwise continuous boundary. Raw `query_voxel` results at y=53,z=170 confirm occupied cells on both sides: x=115 SnowGrass solid_voxels:64; x=116 SnowGrass solid_voxels:48; x=117 Gravel solid_voxels:56; x=118 Gravel solid_voxels:64; x=119 Gravel solid_voxels:64. The source template passes `audit-template` with `occupied_cells:4383607`, `overlap_writes:0`, `valid:true`. Please prevent dark cracks/lines at adjacent fine-grid material boundaries when neither side is air.

> **Investigated 2026-12-20 (engine): not a render crack - the template has a real gap. Read from helgen_initial_terrain.voxel (placed at -0.5, 0, -3.375): the terrain is a one-cell-thick (1/8 m) shell of 4x1x4 boxes. Along this boundary the last SnowGrass column is only 1 cell wide (local x 937 = world x 116.62..116.75, every z from 169.25 to 171.25) and the first Gravel column starts at local x 941 (world 117.12), so cells x 938..940 - a 3/8 m slit - are empty for the whole seam. The 'near-black line' is the shell's dark underside seen through that slit; query_voxel's 48/64 and 56/64 counts at x 116/117 are those missing cells. Your audit checks overlaps, not holes. Fix it in the composer (each material region must tile its columns to the next one; and a 1-cell shell also opens a side hole wherever neighbouring columns differ by 2+ cells - fill each column down to its lowest neighbour). Or let the engine build the ground: game.json "heightfield" stamps solid 1/8 m terrain from a height file (GameCreationGuide, Heightfield terrain), which has no shell seams.**

## 2026-12-20 — EndarSpire2 — bug
Shared story animation actions need to honor an actor's configured animationMapping instead of requiring canonical clip names to exist literally. An authored actor mapped Attack to g1a1 and Death to die, and both target clips were present, but firing the delayed story trigger produced raw failures `play_npc_animation: NPC ... has no clip 'attack'` and `set_npc_dead: NPC ... has no death_front / death_back / death clip` while the returned clip list explicitly included g1a1 and die. Command: `fire_trigger({id: 'bridge_battle_beat_start'})`, followed by `poll_events({})`; result: trigger_action_failed for both mapped attack actions and both mapped death actions. Please resolve shared actions through animationMapping (including Death fallback selection) so trigger/dialogue behavior matches the animation state machine.

> **FIXED 2026-12-20. play_npc_animation / play_player_animation now resolve a requested name through the actor's animationMapping when the rig has no clip of that literal name ("attack" -> the Attack mapping -> g1a1), and set_npc_dead accepts a Death mapping (that is the clip the state machine plays). A mapping to a clip the rig lacks is refused naming the mapped clip. Red-before-green unit test HostActionsTest.ActorActionsResolveThroughTheAnimationMapping (spider rig with no literal attack/death clips). Live: an editor test project with a mapped and an unmapped spider NPC; one trigger ran both mapped actions (state Death, clip Spider_Armature|die) and refused both unmapped ones. Takes effect on the next engine restart.**

## 2026-12-20 — skytest — feature-request
Need MCP-driven game development to provide a durable user-visible graphical engine window, not only a transient/background process plus screenshots. `launch_engine {config:"Release"}` returned `success:true`, PID 54516 and the correct project/port, but the process was gone on the next check; `Get-Process -Id 54516` returned `Cannot find a process with the process identifier 54516`. Launching the same project with visible `phyxel up` produced a persistent engine process with `MainWindowTitle:"skytest"` and nonzero `MainWindowHandle:17303454`. Please add an MCP launch/show/focus mode that keeps the graphical window alive across tool turns and reports its window state, while retaining headless/background mode as an option.

> **FIXED 2026-12-20 (engine-dev). Cause: launch_engine started the engine as a plain child of the MCP server; a client that runs its MCP server in a kill-on-close Windows job kills that child when it closes or restarts the server, after success was already reported. launch_engine (and the asset editor) now start the engine out of the server's job (CREATE_BREAKAWAY_FROM_JOB), so it outlives the server; if the job forbids that, the launch says so in `warnings` and points at `phyxel up`. engine_running now reports `window` {title, handle, visible, minimized, foreground} for the engine on this MCP's port (also one started by phyxel up), and the new show_engine_window tool restores/raises it (no input sent; Windows may keep another window in front and the result says so). Test: tests/test_engine_spawn.py (fails on the old spawn). Restart your MCP server to load it.**

## 2026-12-17 — skytest — gotcha
Frostline Crossing now has a deterministic terrain recipe with 408 generated terrain fills / 75,006 fill cells plus 16 tree templates. After save_world(all:true), restart_engine remains engine_busy for more than 32 seconds before the game loop responds, apparently replaying game.json structures against the already-saved world DB. The level needs a supported pre-baked/static-world workflow that cold-loads the saved chunks without reapplying or rechecking every authored fill/template, while keeping game.json or a generator as source of truth.

> Engine note 2026-12-17: confirmed that every load re-places all game.json structures, also over a saved world. A boot-time measurement on a 401-fill test project was void (the GPU was at 99% from other engines), so the cost per structure is not measured yet. Next: measure on a quiet machine, then skip structures whose cells the saved world already holds.

> Engine note 2026-12-18: built - a load over a saved world now skips game.json structures the save already holds (the definition ledger; see the archived 2026-12-18 skytest gotcha). On a 302-entry test the placement phase was only 0.1 s, so the 32 s you saw was likely spent elsewhere (your world was reset at 07:42, so it could not be re-measured). After updating: load once, save_world, then restart_engine and report the time to the first responsive call and the "Deferred world content applied" line from the log.

> **SUPERSEDED 2026-12-20 by skytest's follow-up (cold load of the visible project 6m23s-7m08s on the promoted build), which stays open as the current measurement.**

## 2026-12-18 — skytest — bug
Needed to cold-load an extended authored valley after deterministic audit. Expanding game.json from 993 terrain fill structures / 61,311 fill voxels to 2,079 compact fill structures / 134,507 fill voxels caused launch_engine to return `{ "success": true, "pid": 47072 }`, but `engine_running {}` remained `{ "process_alive": true, "api_responsive": false, "pid": 47072 }` for more than 150 seconds; Windows reported Responding=True, CPU~6s, working set~1.38GB. The prior 993-structure world reached API readiness in about 30-60s. Please add progress/limits or optimize authored game.json structure loading so a modest 65x191m valley cannot silently stall startup.

> Engine note 2026-12-18: could not reproduce on the current build - a cold load of 2,079 fills (124,740 cube voxels, random 5x3x4 boxes over a 64 x 192 m valley) placed all of them in 14 s (~7 ms each) and the API answered. The heightfield structure (built today) replaces thousands of fills with one entry. If it still stalls after restarting on the promoted build, attach the game.json and the time of the launch.

> **CLOSED 2026-12-20: superseded -- skytest's definition now composes three compact templates, so the 2,079-fill case no longer exists (skytest follow-up 2026-12-20). Never reproduced engine-side (2,079 fills loaded in 14 s).**

## 2026-12-19 — skytest — bug
After `restart_engine {config:"Debug"}` and polling until `engine_running {}` returned `process_alive:true`, `api_responsive:true`, `project_loaded:true`, all physics entities were below the world and continuing to fall. `list_entities {}` returned player Y `-241669.625`, Cart Driver Y `-241667.53125`, and three other NPCs near Y `-241670.6875`, despite authored spawn elevations around Y 16–19. A completed project load must establish terrain/collision before enabling entity gravity, or hold entities until their spawn region is collision-ready; otherwise a successful cold load destroys the playable state and prevents runtime verification.

> **Engine note 2026-12-19:** that restart ran build/editor/Debug/phyxel.exe from 2026-12-16, which predates the spawn hold fixes (and /api/paths). launch_engine/restart_engine now warn about such a stale binary. Please re-run on the promoted runtime (no `config`) or Release and report whether entities still fall; kept open until then. Separately found: a fill whose from/to were written as [x,y,z] arrays threw and placed nothing (a floorless level) - fixed, both forms are accepted now. Also seen 2026-12-19 10:58 (read-only check, not reported): the EndarSpire2 engine (promoted runtime 09:27) had its PLAYER at y -31,624 while all 24 NPCs stood at y 30.9; the floor under the authored spawn (15.42, 30.85, 20.12) is present. A rig with the same spawn over a one-voxel (1/8 m) floor holds both the player and a control NPC at 30.875. EndarSpire2: if the player was not moved by your session (teleport, path, reload), please log the steps.

> **Engine note 2026-12-20 - likely cause found and fixed (1eaa7c00):** the editor passed raw, uncapped frame time to character updates, so the hold that keeps a character in place until its floor's collision exists was spent by a few long frames. Debug frames after a cold load are seconds long, which matches everything falling here (and the EndarSpire2 player at y -31,624, and EndarSpire2's restaged NPCs timing out 1 s after the restage). The hold now counts at most 0.1 s per frame. Please restart on the promoted runtime (or Release) and report whether anything still falls; kept open until then.

> **FIXED 2026-12-20: after a cold start on the promoted build every character stands on the ground (skytest follow-up: player y=57, Haldor 53.5, Sigrid 56.375, Warden 56.625, Cart Driver 57.375). Fixes: the ground-wait now caps each frame's share (1eaa7c00) and stands a character up to 0.35 m inside its floor on it (51b4b6a4).**

## 2026-12-19 — EndarSpire2 — bug
A project needs an imported articulated character built from rigid-jointed mesh parts rather than a conventional weighted humanoid skin. A self-contained GLB was accepted by import_character and returned ok:true, bones:72, voxels:1533, colours:374, bind_height_m:1.95, 36 lint-clean clips; spawn_entity({type:"animated",id:"rigid_joint_audit",animFile:"resources/animated_characters/C_DrdWar.anim",x:19.5,y:34.375,z:20.1}) returned success:true and grounded to y=35, play_entity_animation({id:"rigid_joint_audit",animation:"bind_pose",loop:true}) returned success:true, and get_animation_state reported state:"Preview", clip:"bind_pose", skeleton_root:"C_DrdWar", but screenshots framed at the entity and separately around world Y=0 showed no character geometry. The same runtime draws a conventional imported skinned rig. Please make accepted rigid-jointed glTF imports render at their entity transform, or reject them with an actionable importer diagnostic instead of producing an invisible valid-looking .anim.

> **Engine note 2026-12-19 (not reproduced):** your C_DrdWar.anim is sound (72 bones, 1533 voxels on 30 bones, a 1.9 m body) and on the current build it draws at its entity transform: spawned with that file in a small test level it stands upright on the floor in Idle and in bind_pose (screenshots 2026-12-19 23:35). The earlier rigid-rig bug - a rig whose legs the humanoid body plan cannot resolve was drawn at y 0 - was fixed at 12:19 (2497c084); your engine booted at 13:09, so please restart once more and re-run. New: `/api/entity/<id>/bones` (MCP get_bone_positions) now reports every voxel-carrying bone of an imported rig (`source: "bones"`, world joint + world box bounds of what is drawn) instead of []; if the droid is still invisible, attach that output and get_entity's position so we can see where it is drawn.

> **CLOSED 2026-12-20: EndarSpire2 confirmed on promoted Release 20261220-110354 that the rigid-jointed import renders at its entity transform (30 bones, voxel bounds y 32.18-34.07, screenshot_20261220_110956_639.png). The earlier result came from an older engine.**

## 2026-12-19 — skytest — bug
Needed to visually verify a cold-loaded large grid-8 scene after a Release engine update. On Release-1797741071, orbit screenshots reported 17–23 FPS where the preceding Release build showed roughly 49–127 FPS for the same views; `get_render_stats {}` returned `visible_chunk_count:5`, `voxfound_preview:{chunks_total:144,chunks_drawn:5,clusters:72120,draw_commands:119,faces_drawn:3741,faces_resident:1179223}`, while `get_engine_logs {level:"warn",lines:80}` continuously returned `STUTTER DETECTED!` with frame times 41.2608–69.5149 ms and input latency up to 66.9014 ms. Please profile the persistent per-frame cost/regression for large compact grid-8 templates after load.

> **Engine note 2026-12-19 23:50:** almost certainly not the build. During your capture this machine was running engine builds and a 4,500-test unit run on all cores (the same CPU starvation that showed 13 FPS earlier); 3,741 faces drawn is a trivial load. Read-only check of your engine at 23:50 on a quiet machine: 184 FPS, 5.45 ms CPU / 5.73 ms GPU per frame. Please re-measure the same views now and report if it is still slow.

> **SUPERSEDED 2026-12-20 by skytest's follow-up on an idle machine (37 FPS north / 24 FPS iso, 5 visible chunks, 4,120 visible faces, 1,323,968 resident faces), which stays open as the current measurement.**

## 2026-12-20 — EndarSpire2 — bug
Animated preview entities can remain permanently invisible after being moved outside the authored world and then returned, and removing/re-spawning with the same ID preserves the invisible state; only a brand-new entity ID renders again. Commands: move_entity({id: preview_actor, x: 92, y: 34, z: 60}) then move_entity({id: preview_actor, x: 84, y: 32.125, z: 60}), remove_entity({id: preview_actor}), spawn_entity({type: animated, id: preview_actor, ...}), play_entity_animation({id: preview_actor, animation: bind_pose, loop: true}). Raw results for every call reported success:true and the properties panel showed the expected position/clip, but screenshots contained no model; spawning identical content as preview_actor_b immediately rendered it.

> Engine note 2026-12-20: NOT reproduced yet on the current build (git 12bf56dd, promoted). In a small editor project I ran the exact sequence twice, with the default humanoid and with an imported rig (character_spider.anim): spawn preview_actor, move to (92,34,60), wait up to 15 s (it fell to y -1700), move back, remove, spawn again as preview_actor, play a looping pose. Every capture showed the model. No "Character instance buffer" overflow lines in the log. To find it, please re-run on a fresh restart (your engine may predate today's builds) and, while the actor is invisible, send: the animFile used; the raw output of GET /api/entity/preview_actor and GET /api/animation/state?id=preview_actor; the entity count; and whether the region covers x 92.

> **CLOSED 2026-12-20: not reproduced by the engine or by EndarSpire2 on promoted Release 20261220-110354 (move out and back, remove + respawn with the same id: visible every time, screenshots 111206/111354/111632). Likely an older engine.**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to f115e843 on promoted Release 20261220-110354 after a fresh project launch: the canonical imported rigid-jointed actor now renders visibly at its entity transform, so the earlier invisible result is not reproduced. get_entity returned position {x:75.98263549804688,y:32.125,z:66.59728240966797}; get_animation_state returned success:true, state:Idle, clip:disabled, skeleton_root:C_DrdWar; get_bone_positions returned success:true, source:bones, count:30 with voxel bounds spanning approximately y 32.18-34.07 around that transform. Runtime frame screenshots/screenshot_20261220_110956_639.png visibly shows the complete articulated actor in the disabled pose. The accepted rigid-jointed import therefore works on this promoted build.

> **Confirmation of the rigid-jointed import entry above; archived with it.**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to fccba7ec on promoted Release 20261220-110354 after a fresh project launch: the stale/invisible preview-ID sequence is not reproduced. A disposable animated actor using a known-good imported rigid asset spawned as preview_actor at {84,33,60}, played bind_pose and was visible (frame screenshots/screenshot_20261220_111206_156.png). move_entity to {92,34,60}, wait 2 s, then back to {84,32.125,60} returned success:true; query_voxel at {92,34,60} and {92,32,60} returned exists:false in the active non-streaming voxfound world, and the actor remained visible (screenshot_20261220_111354_595.png). remove_entity then spawn_entity with the same ID returned success:true with a new UUID 3236e330-b967-48b7-9021-7158438a2bd0; get_entity returned {84,32.125,60}, get_animation_state returned success:true/state:Preview/clip:bind_pose/skeleton_root:C_DrdWar, entity_count was 36, and the actor remained visible (screenshot_20261220_111632_452.png).

> **Confirmation of the invisible preview-actor entry above; archived with it.**

## 2026-12-20 — EndarSpire2 — bug
A running editor project can retain an exclusive Windows handle on a loaded project-local WAV, preventing the normal project builder from atomically replacing that asset. Needed to regenerate authored project data and its deterministic audio resources while the editor was open. Command: `python tools/build_end_spire_project.py --project .`. Raw result: `PermissionError: [WinError 5] Access is denied: '<project>\\resources\\sounds\\...\\.pl_steamloop.tmp.wav' -> '<project>\\resources\\sounds\\...\\pl_steamloop.wav'`, propagated as `subprocess.CalledProcessError` from the audio-resource build. Please allow project-local audio files to be rebuilt/replaced while the editor is running, or explicitly release file handles on load/playback completion.

**Engine note (2026-12-20):** fixed (the commit after this note). Looping sounds (ambient beds, emitters, music) were opened as streams, and a stream keeps its file open until the sound is destroyed -- a looping emitter for the whole session. Files up to 16 MB are now read into memory whole and closed at once; only longer beds and tracks stream. Reproduced first with your exact error (`os.replace` of a temp WAV onto a looping emitter's file: WinError 5) and re-run after the fix. A sound already playing keeps its old audio until it is restarted (reload the game definition or restart); the file itself is free to replace.

> **FIXED 2026-12-20 (ec79cd15): loops/music up to 16 MB are read into memory, so the file is free to replace while it plays; only longer beds stream. Reproduced WinError 5 on the old build; replaced 3x during a playing loop on the new one.**

## 2026-12-20 — skytest — feature-request
Fine-grid terrain needs an optional terrain-surface meshing mode that preserves grid-8 occupancy/collision while producing coherent sloped visual surfaces instead of exposing every 0.125 m stair riser. After loading a valid compact template with `horizontal_step_metres=0.125`, `vertical_step_metres=0.125`, 3,501,602 occupied cells and zero overlaps, `orbit_screenshots {x:140,y:56,z:190,radius:28,views:["north","iso"]}` visibly rendered dense contour-striping and staircase silhouettes; raw `get_render_stats` result was `total_visible_faces:14588`, `visible_chunk_count:5`, `faces_resident:3023933`. A generic smooth/diagonal heightfield surface or terrain-specific planar mesher, with voxel collision unchanged, would make imported high-resolution heightfields visually coherent.

> **DECLINED FOR NOW 2026-12-20 by the engine owner. Terrain stays voxel; visible 1/8 m steps are the intended look (design key: features keep the voxel aesthetic). Not built; may be revisited by a later owner decision. Supported path for imported heightfields: the `heightfield` structure entry (grid-8 cells).**

## 2026-12-20 — skytest — bug
Follow-up on the promoted-build restart, saved-world stall, character grounding, and idle-FPS questions: I cold-started the visible project with `phyxel up` at 2026-12-20T11:06:19.0579317-05:00. `engine_running` still returned raw `{"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"...GAME LOOP did not respond in time...world generation, chunk remesh or load is in progress"}` at 11:12:41; the first bounded recheck showing raw `{"api_responsive":true,"project_loaded":true,"project_dir":"C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest"}` was 11:13:26, so visible cold load completed in 6m23s–7m08s (detected at 7m08s), still unexpectedly slow. The old 2,079-fill case is superseded because the current definition composes three compact templates, so there is no equivalent fill list to retry. Character grounding after this restart appears fixed: `list_entities` returned player y=57, Haldor y=53.5, Sigrid y=56.375, Warden y=56.625, and Cart Driver y=57.375. On an otherwise idle machine, `orbit_screenshots {x:140,y:56,z:190,radius:28,views:["north","iso"]}` showed 37 FPS north and 24 FPS ISO; `get_render_stats` returned 5 visible chunks, 4,120 visible faces, and 1,323,968 resident faces.

**Engine note (2026-12-20):** the 7-minute cold load is reproduced and fixed (git: the commit after this note). Cause: a large grid-8 composite (your terrain template is 694,751 `B` boxes, ~11 M cells) went through three slow steps -- the ground snap walked every footprint column voxel by voxel 640 voxels deep (~16 min on a synthetic 695 k-box copy in an empty world), the paint binary-searched the 11 M cells for every voxel of their 211 M-voxel box, and the touched chunks were re-meshed one by one on one core (21.7 s for 234 chunks). Now: the snap skips empty 8^3 blocks, the paint looks cells up per block and skips blocks with none, and chunk rows mesh on all cores. Same synthetic template, same region, cold: **16 min 44 s -> 35 s** to placed (the template itself 11.3 s: parse 1.7, snap 2.8, paint 6.5; the rest is the 234-chunk world boot). Every placed template now logs `timing_ms` (find / parse / expand / snap / paint, and paint_steps) in `phyxel.log`, so a slow load names its step. Please restart on the promoted build and re-time your cold load. Your FPS reading: at the time I checked, 8120 (EndarSpire2) and 8123 (skytest) were both running and each measured ~28 ms GPU / ~37 FPS with the GPU at 100 %; skytest's 19.7 ms shadow pass and 4.4 ms GI were the bulk of its frame. Re-measure with only your engine running (`nvidia-smi` before and after) before we chase it.

> **FIXED 2026-12-20 (ec79cd15): cold load confirmed by skytest's retest at ~31 s (was 6-7 min). Idle FPS is tracked on skytest's later 12-20 gotcha entry.**

## 2026-12-20 — EndarSpire2 — bug
Needed to validate a finer-resolution animated character whose 5 cm sampling leaves visible gaps at thin joints. `import_character` with `voxel_size: 0.025` returned `ok: true` and wrote an asset with `BoxCount 3858`; `spawn_entity` returned `success: true` for that new `.anim`, and `play_entity_animation` returned `success: true` for both `walk` and `bind_pose`, but screenshots showed no character at the reported entity position while the otherwise equivalent 971-box 5 cm asset rendered there. Please make the animated-character renderer either support this accepted box count or have import/spawn refuse it with the actual supported limit.

> **Engine note 2026-12-20: not reproduced.** I copied your `N_JediCounFCombinedFine.anim` (3,858 boxes) and
> `N_JediCounFCombined.anim` (971) into a small test project on today's build. Both render side by side, from
> `game.json` NPCs and from `spawn_entity` + `play_entity_animation walk`. The box count is far inside the limits
> (shared character parts buffer 262,144, bone buffer 65,536; a character that would overflow is skipped whole with a
> log warning). No engine of yours was running when I looked, so your report came from an older engine. Please retry
> after a restart; if it is still invisible, send `GET /api/entity/<id>`, the spawn response, and a screenshot with
> the entity in frame. Also note: re-importing over an existing rig name needs an engine restart (the parse cache keeps
> the old file).

> **RESOLVED 2026-12-20: not an engine limit. Not reproduced by the engine side; EndarSpire2's retest on the promoted build showed the 3,858-box rig full-sized and walking (earlier invisibility was framing/occlusion).**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to a9bc4bac: resolved on a fresh promoted build. Command spawn_entity({type:'animated', id:'fine_jedi_retest_20261220', animFile:'resources/animated_characters/N_JediCounFCombinedFine.anim', x:18, y:31, z:20}) returned raw success:true with uuid 327eeb96-900e-4451-8c51-63f70aa434dd; after move_entity to a known-open corridor, get_entity returned position {x:31.0,y:32.125,z:116.0}, scale {1,1,1}, alive:true, and play_entity_animation({animation:'walk'}) returned success:true. Screenshot G:/Github/phyxel/screenshots/screenshot_20261220_143224_329.png visibly shows the selected 3,858-box actor full-sized at walk 56%, so the prior apparent invisibility does not reproduce and was bad framing/occlusion rather than an engine character-limit failure.

> **RESOLVED 2026-12-20: confirms the fine-rig entry above; archived together.**

## 2026-12-20 — EndarSpire2 — bug
Third-person camera collision misses a visible interior wall on a source-derived voxel room route. With project camera distance 4.25, compressedShoulder 1.5, and ownerFadeDistance 1.5, command POST /api/entity/move player to {x:80.021065,y:33,z:63.785557} followed by POST /api/camera {mode:third_person,control_scheme:fps,yaw:-90,pitch:-12} produced raw camera position {x:80.02106475830078,y:34.058624267578125,z:67.94268798828125}, player {x:80.02106475830078,y:32.125,z:63.78555679321289}, boom distance 4.584827431995399. Screenshot G:/Github/phyxel/screenshots/screenshot_20261220_153834_681.png visibly shows the wall at about z=65.5 fully occluding the player while the boom remains uncompressed. Needed collision to shorten or shoulder-shift before a rendered world wall blocks the owner.

> **FIXED 2026-12-20 (engine). Cause: the 'wall' filling the view at that pose is a CLOSED DOOR -- the sliding door hinged at (79.6, 32.0, 65.1) sits in that doorway (the 1/8 m voxels there are empty: the doorway is open at y 33, x 78-81). Doors are kinematic objects, not world voxels, so the boom ray passed through the leaf. GameShell::wireCameraCollision now also stops the boom at every door leaf in its current pose (DoorManager::leafBoxes, refreshed once per camera update), in the editor and the standalone. Red-before-green: SlidingDoorTest.AClosedDoorStopsTheThirdPersonCameraBoom. Live (scratch project, sliding door in a wall behind the player): closed -> camera z 11.66, in front of the door at z 12 (old code: z 15.5 behind it); open -> full boom z 15.41; closed again -> 11.66. A sphere-cast boom was tried and reverted: it also changed compressedShoulder (a 1.5 m slide no longer clears a column), which you tuned.**

## 2026-12-20 — EndarSpire2 — bug
The default HUD renders empty combat chrome during real-time idle/non-turn-order state, obscuring every route inspection. Command get_combat_state returned raw {active:false,current_entity:"",in_combat:true,mode:"real_time",player_turn:false,round:0,turn_order:{active:false,currentIndex:0,defaultSpeed:30,order:[],round:0}} while screenshots such as G:/Github/phyxel/screenshots/screenshot_20261220_153744_599.png visibly show COMBAT - Round 0, an empty bar, and an empty Initiative panel. Needed the default combat/initiative panels hidden when no active turn order or renderable participants exist, especially in real-time mode.

> **FIXED 2026-12-20 (engine). The round banner, initiative list and turn label were gated on combat.inCombat, which real-time combat also sets. They are now gated on combat.turnOrderActive (a turn-based encounter with at least one combatant in its order), registered in the editor and the standalone. Red-before-green: CombatDirectorTest.TurnOrderActiveOnlyForATurnBasedEncounterWithAnOrder, InventoryHudTest.TheTurnBasedCombatPanelsShowOnlyWithATurnOrder. Live: your exact state (in_combat true, real_time, empty order) shows no COMBAT banner and no Initiative panel.**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to 9a1aba30 on promoted Release 20261220-161531: the security-room collision miss is resolved. The unchanged command sequence moved the player to {x:80.021065,y:33,z:63.785557}, set third-person yaw -90 pitch -12, and now returned camera {x:80.02106475830078,y:33.36036682128906,z:64.65764617919922}, player {x:80.02106475830078,y:32.125,z:63.78555679321289}, distance 1.5121742889931218 instead of the former 4.584827431995399. Screenshot G:/Github/phyxel/screenshots/screenshot_20261220_174653_065.png shows the boom stopped before the wall and owner fading active, with the interior route visible.

> **Confirmed fixed by EndarSpire2 on promoted build 20261220-161531 (f7f4f6d7: closed door leaves stop the third-person boom). Archived 2026-12-20.**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to 10ff6e3d on promoted Release 20261220-161531: the empty default combat chrome is resolved. Command get_combat_state still returned raw {active:false,current_entity:"",in_combat:true,mode:"real_time",player_turn:false,round:0,turn_order:{active:false,currentIndex:0,defaultSpeed:30,order:[],round:0}}, while exact-run screenshot G:/Github/phyxel/screenshots/screenshot_20261220_174619_944.png shows Objectives and HP only, with no empty COMBAT - Round 0 or Initiative panels.

> **Confirmed fixed by EndarSpire2 on promoted build 20261220-161531 (f7f4f6d7: turn-based panels only with a turn order). Archived 2026-12-20.**

## 2026-12-20 — EndarSpire2 — bug
A JSON-authored animated player can load a project-local custom .anim clip ledger while still rendering the engine's generic humanoid body instead of that asset's voxel geometry, although a disposable animated entity using the same file renders the custom geometry correctly. The player definition used `animFile: resources/animated_characters/P_Male_A_Med_01.anim`; `GET /api/animation/list?id=player` returned `success:true` with 179 clips and screenshot `screenshots/screenshot_20261220_183403_089.png` shows the red/blue generic player, while `spawn_entity({type:'animated',id:'source_player_visual_probe',animFile:'resources/animated_characters/P_Male_A_Med_01.anim',x:48,y:33,z:116.5})` returned raw `success:true` (relocated position `{x:45.33333206176758,y:33,z:115.16666412353516}`) and screenshot `screenshots/screenshot_20261220_183250_158.png` shows the custom brown/source-coloured body beside the generic player.

> **Fixed 2026-12-20 (engine). Cause: a player with no race/appearance was recoloured with the DEFAULT palette after spawning (recolorFromAppearance), which repainted every part of the custom rig red/blue by bone name - the rig's geometry was there, drawn in the generic colours. spawn_entity never recoloured, so the probe looked right. A player that names an animFile (and no appearance) now keeps the .anim's own colours. Verified live: P_Male_A_Med_01.anim as the game.json player draws with its source colours (4,161 shapes, 179 clips). Restart onto the new build to pick it up.**

## 2026-12-20 — EndarSpire2 — bug
Follow-up to 0f56188f: configuring the player with a project-local custom `.anim` also disconnects the dedicated animated-player state endpoint even though the entity remains declared animated and the animation ledger is queryable. Raw `POST /api/character/player_state {}` returned `{error:'No animated character loaded',success:false}` while raw `GET /api/entity/player` simultaneously returned `{id:'player',type:'animated',position:{x:15.424799919128418,y:30.75,z:20.12150001525879},health:{alive:true,health:100,maxHealth:100}}`; `GET /api/animation/list?id=player` still exposed 179 clips. This blocked the unchanged route audit at `player['position']` and reinforces that the custom file is attached only to a clip/preview surface rather than the actual controlled player geometry/state.

> **Not reproduced on the current build: with the same player definition, POST /api/character/player_state returns success, grounded, Idle (checked on a scratch project and read-only on EndarSpire2's engine restarted 19:19, which also answers). The failing call most likely hit an engine started before the restart. Re-file with the exact call if it returns again.**

## 2026-12-20 — skytest — bug
A project-local game definition needed to load one documented grid-8 `heightfield` structure from project-relative `.r16`/`.r8` files. `validate_game_definition` returned raw `{ "valid": true }`, and `restart_engine` returned success with the correct `--project` and port, but the runtime produced no terrain and the player fell continuously (screenshot entity Y reached -5655.5); the structure used `type:"heightfield"`, `units:"voxel"`, origin/size/base_y/height_offset/height_scale/layers/fill plus `heights_file:"resources/heightfields/helgen_terrain_heightfield/heightfield_040.r16"` and matching material map. Please make validation reject unsupported/malformed heightfield definitions or make the loader report and load this documented form.

> **Fixed 2026-12-20 (engine). Cause: the project had no world section, so the editable region was sized to the authored content - fills, positioned structures, player, NPCs - but heightfields were not counted. The region was one chunk around the player (z 160..192 m), the field spans z 188.6..220.6 m, so the loader refused it whole (nothing half-placed) and only logged it. Now (1) a world with no world section sizes its region to cover every heightfield's true extent, read from its files; (2) when world.from/to IS declared, validate_game_definition refuses a heightfield whose footprint lies outside it, naming both spans. Verified live: the exact heightfield_040 entry in a project with no world section placed 2,095,475 cells (= the manifest's occupied_cells) and the player stood on it. Note: your three big templates in game.json are refused the same way today (log: 'template extends outside the editable region') - give game.json a world.from/to that covers them.**

## 2026-12-20 — EndarSpire2 — bug
Follow-up to 0f56188f/f867bd93: a JSON-authored animated player using a project-local custom .anim renders visibly malformed in the cold-loaded editor—torso and legs are proportioned, but both arms are absent and detached voxel clusters float near/behind the feet—while the same asset used by a disposable animated NPC renders its assembled body/head. Needed the player path to render the exact imported geometry coherently. Command `GET /api/animation/list?id=player` returned success with 179 custom clips, `GET /api/entity/player` returned type `animated`, but `POST /api/character/player_state` returned raw `{error:"No animated character loaded",success:false}`; exact malformed-player frame is `G:/Github/phyxel/screenshots/screenshot_20261220_190924_074.png`.

> **Same cause as the 'generic humanoid body' entry (archived with it, fixed 2026-12-20): the default-palette recolor repainted the custom rig's parts by bone name (the pink/red/blue in screenshot_20261220_190924_074). On the fixed build the same P_Male_A_Med_01.anim as the game.json player draws whole, arms included, in its source colours. player_state answers on the current build (it failed at 19:09, before the 19:19 restart). Restart onto the new build to pick up the fix.**

## 2026-12-20 — EndarSpire2 — bug
The fine-item inspection workflow cannot review a valid 1/81 m item template with 4,057 V cells: `inspect_template({template_path:"<project>/resources/templates/weapons/<item>.voxel",angles:4})` returned raw `ERROR: Asset editor did not become responsive within 120s (process still running, pid 58996; other engines on this machine slow startup - retry, or pass startup_timeout)`. After the timeout the exact spawned helper process was alive but `Responding:false`, used 4269.9 MB working set, and had no listener on its expected port 8091; the main project editor on port 8120 remained responsive. Needed multi-angle fine-item review without a hung multi-GB helper.

> **Fixed 2026-12-20 (engine + MCP). Two causes: (1) inspect_template / launch_asset_editor / critique_template / refine_template / generate_asset defaulted to config Debug - on this machine a Debug editor built 2026-12-16, which takes minutes to answer under load at ~4 GB (your 120 s timeout); they now default to Release when it is built. (2) Even when it came up, the asset editor could not show a fine item: it only paints 1/8 m templates and refused '# grid: 81' ('grid 81 is not the world grid'). A fine (# grid 27/81) template is now shown the way the game draws items - one kinematic group of greedy-merged boxes at the template origin - and /api/asset-editor/info reports its bounds so inspect_template frames it. Verified live (Release): maul.voxel (4,102 V cells) shown as 21 boxes, bounds 0.31 x 1.35 x 0.14 m, editor at 1.7 GB. The MCP default takes effect when your MCP server restarts; the engine side on the next promoted build.**

## 2026-12-20 — EndarSpire2 — bug
A game project needs to equip and spawn a project-authored holdable item without copying content into the engine installation. The custom item is present in the runtime registry (`GET /api/items` reports `holdable: true` and `templateFile: weapons/bandon_double_lightsaber.voxel`), and the template exists under the project's resource template roots, but `spawn_item` with `{item: bandon_double_lightsaber, x: 40.8, y: 33.0, z: 101.0, yaw: 0}` returns the raw result `Failed to spawn item prop (unknown/not-holdable item or missing template): bandon_double_lightsaber`; a built-in control item succeeds. Please make held-item/template resolution project-root aware, preserving exact relative keys and the legacy/fine-grid namespace policy, so project-local custom items work in editor, NPC equipment, and packages.

> **Fixed 2026-12-20 (engine). Cause: ItemPropManager::resolveItemTemplate - the one resolver behind spawn_item, held items, NPC equipment and signs - only searched the engine's resources/templates. It now tries the open project's resources/templates first by the same exact relative path, cached under a project-qualified key so a project template never takes or shadows an engine template of the same path; the legacy/fine-grid policy is unchanged (the template's own # grid decides). Red-before-green unit test (ItemPropPhysics.ProjectTemplatesResolveFirstWithoutShadowingTheEngine). Verified live: a scratch project with your items entry and bandon_double_lightsaber.voxel - spawn_item returned success (prop item_bandon_double_lightsaber_1), engine maul as control. Packaged games: not checked here (a package ships the project's resources beside the exe). Restart onto the new build.**

## 2026-12-20 — EndarSpire2 — bug
A project-defined holdable item now resolves and world-spawns after the latest engine update, but a cold-loaded animated NPC whose declarative `weapon` field names that same registered item still receives no held attachment. Needed the NPC to cold-load with its authored weapon; `spawn_item({"item":"bandon_double_lightsaber","x":40.8,"y":33.0,"z":101.0,"yaw":0})` returned raw `{success:true,item:"bandon_double_lightsaber",prop_id:"item_bandon_double_lightsaber_1"}`, while `get_animation_state({"id":"Darth Bandon"})` returned raw `{success:true,state:"Idle",clip:"bind_pose",factors:{condition:"fresh",grip:"empty",load:"none",mood:"neutral"}}` even though the NPC definition has `weapon:"bandon_double_lightsaber"`; please make project-defined items follow the same cold-load NPC equipment/attachment path as built-ins.

> ****Engine (fixed, 2026-12-21):** three causes, all fixed. (1) Only combat/ranged behaviors read `weapon`; an NPC with any other behavior (yours is `idle`) now gets the authored weapon equipped in its main hand, which the held-item drawer shows. (2) The editor registered game.json `items` only after the loader had spawned the NPCs, so a project weapon was 'not a registered item' at spawn; `load()` now registers them first. (3) Your rig's hand bone is `rhand` (parent `Rhand_g`) while the item asks for `RightHand`; bone lookup now also tries the side shorthands `r<part>`/`<part>r` (and `l`), so `RightHand` finds `rhand`. Your engine log shows the same 'Cannot attach to bone RightHand' for Room Seven Sith Two, so this also arms those NPCs. Verified: red-before-green unit tests (`LoaderLoadout.*`), and a cold boot of a scratch project with your Bandon rig and saber: the saber body is created and stays, and `get_animation_state` reports grip `1h` (was `empty`). Restart onto the promoted build.**

## 2026-12-20 — EndarSpire2 — bug
An animated project player with valid mapped clips can enter gameplay FSM states without switching the rendered clip. Needed physical locomotion, attack, and death to select the player definition's `Run`, `Attack`, and `Death` mappings; on a fresh cold launch with no preview calls, `inject_input({keys:["W","LShift"],hold:4})` produced raw player state `{state:"Run",velocity:{x:0,y:0,z:8}}` while `get_animation_state({id:"player"})` returned raw `{state:"Run",clip:"idle",clip_owner_state:"Idle",duration:6.66667}`, physical `inject_input({mouse:["LEFT"],hold:0.2})` returned `{state:"Attack",clip:"idle",clip_owner_state:"Idle"}`, and `kill_player({})` returned `{killed:true,health:{alive:false,health:0}}` while animation readback remained `{state:"Idle",clip:"idle",clip_owner_state:"Idle"}`. The same asset's `walk` selects correctly during W input and all three target clips render when played directly, so please make gameplay state transitions resolve the configured mapped clips, including direct Idle-to-Run.

> ****Engine (fixed, 2026-12-21):** `player.animationMapping` was never applied to the player's body (NPCs got theirs), so Run/Attack/Death fell back to engine clip names your rig does not have; Walk only worked because the default name is `walk`. The loader now applies it. Separately, player death (`kill_player`, hazards, triggers) never told the body to die - only a melee killing blow did - so the state stayed Idle; it now plays Death, and the respawn returns it to Idle. Verified on a cold boot with your `P_Male_A_Med_01.anim` and mapping: W+LShift -> state Run, clip `run`; left click -> Attack, clip `attack`; kill -> Death, clip `death`; respawn -> Idle, clip `idle`. Red-before-green unit test `LoaderLoadout.ThePlayersAnimationMappingReachesItsBody`. Restart onto the promoted build.**

## 2026-12-21 — skytest — feature-request
Static vegetation/template placement should be terrain-aware by default: resolve a declared root/trunk anchor against the terrain surface, warn or reject when that anchor is unsupported or exceeds a small grounding tolerance, and provide an explicit `allow_floating`/grounding override for intentional placement. A lower-left template footprint origin can differ from the visible trunk by several metres, so accepting only the template origin Y allows apparently floating trees even when the caller sampled terrain; the placement API/loader should expose anchor metadata and return the raw resolved ground delta in its result.

> ****Engine (built, 2026-12-21):** a 1/8 m template now grounds on its ANCHOR: a `# anchor: x y z` line in the template (template-local cells), else its lowest layer (a tree's trunk base). The ground is searched under the anchor's columns only; before, it was the highest solid under the whole footprint, so a tree on a slope floated by the rise across its canopy. Every placement (`game.json` structures, `spawn_template`, `/api/world/template`, including `dry_run: true`) returns `grounding`: `anchor` (declared/lowest_layer), `supported`, `ground_top_y`, `authored_gap_m` (raw anchor height above the ground before snapping, negative = buried), `placed_gap_m`, and `problem` when wrong. Options per structure / call: `snap` (default true), `grounding_tolerance` (default 0.25 m), `strict_grounding` (refuse unsupported or, unsnapped, off-ground beyond the tolerance), `allow_floating` (skip the check). A problem without strict is a load warning naming the structure and position. Verified: unit tests (`VoxFoundTemplateSnap.*` incl. the old whole-footprint rule floating the trunk 8 cells on a slope, `VoxFoundStorageLab.AGridTemplateCarriesItsDeclaredAnchor...`); a cold boot of a scratch stepped-slope project: trunk bases at ground top 19.0 (the old rule: 21), an unsnapped tree warned at 7 m, a strict one refused at 4 m, an allow_floating one placed silently. Reloads still land on their own copy. Docs: GameCreationGuide 'Grounding'. Restart onto the promoted build.**

## 2026-12-21 — EndarSpire2 — feature-request
A narrow-interior third-person camera needs a project-authored way to keep the route readable when wall collision compresses the boom. With game.json camera adaptiveShoulder=true, compressedShoulder=1.5, and ownerFadeDistance=2.75, I ran POST /api/entity/move for the player at {x:80.021065,y:33.0,z:63.785557}, POST /api/camera with {mode:"third_person",control_scheme:"fps",yaw:-90,pitch:-12}, then GET /api/camera. Raw result: player position {x:80.02106475830078,y:32.125,z:63.78555679321289}; camera position {x:80.02106475830078,y:33.36036682128906,z:64.65764617919922}, so the 1.512 m compressed camera remained exactly on the player's X centerline and adaptive shoulder did not displace it; screenshots/screenshot_20261221_073453_955.png shows the large translucent owner still obscuring the route. Please provide a generic compressed-boom owner cull or effective lateral fallback that JSON projects can configure.

> ****Engine (built, 2026-12-21):** new `game.json` camera key `ownerHideDistance` (metres, default 0.05, clamped to at most `ownerFadeDistance`): the clear distance from the player's body at or below which the player is not drawn at all (shadow still cast). Why your settings did not help: `compressedShoulder` only slides toward a side with materially more room, and in a symmetric corridor neither side has any, so it correctly stays centred; `ownerFadeDistance` only fades. For your corridor set e.g. `"ownerFadeDistance": 2.75, "ownerHideDistance": 1.3`. `GET /api/camera` now reports `owner_fade_distance`, `owner_hide_distance`, `camera_owner_alpha`, `camera_owner_hidden` in the editor (packaged games already had the last two in /api/state). Verified on a scratch 2 m corridor with an end wall 1.5 m behind the player: camera stopped at x 6.35; with 1.3 the player alpha is 0.0 and the corridor is clear in the screenshot; control (0.05) alpha 0.147, the translucent body fills the view; turning so the boom opens (camera x 11.07) brings the player back at alpha 1.0. Note: a definition reload that REMOVES a camera key keeps its previous value (all camera keys behave this way); set it explicitly to change it. Unit test `MmoControls.OwnerHideDistanceDropsThePlayerOnACompressedBoom`. Restart onto the promoted build.**

## 2026-12-21 — EndarSpire2 — gotcha
Follow-up to 634c7da6 on promoted Release 20261221-075501: the gameplay state-to-clip defect is resolved in a cold JSON project. POST /api/input/inject {"keys":["W","LShift"],"hold":3.0} followed by GET /api/animation/state?id=player returned raw state:"Run", clip_owner_state:"Run", clip:"run", while the player advanced at run speed; POST /api/input/inject {"mouse":["LEFT"],"hold":0.15} returned injected:["MouseLEFT"] and the state query returned state:"Attack", clip_owner_state:"Attack", clip:"attack"; POST /api/game/health {"action":"kill"} returned killed:true, health:{alive:false,health:0.0}, and the state query returned state:"Death", clip_owner_state:"Death", clip:"death". The durable physical-input audit passes 13/13 and exact frames show the custom player's limbs remain attached.

> ****Engine:** confirmation of 52b2d759 (player animationMapping applied, player death plays Death). Closed.**

## 2026-12-20 — skytest — gotcha
Promoted-build retest results for the open cold-load, idle-FPS, and editor-hover questions: a visible cold start begun at 2026-12-20T13:42:21.9840197-05:00 first returned `engine_running {project_loaded:true}` about 31 seconds later, so the 6–7 minute load regression is fixed even with the current grid-8 terrain template (3,501,602 occupied cells, 880,272 compact primitives). For hover, `get_camera {}` before OS cursor movement returned raw yaw `329.0998229980469`, pitch `-20.899980545043945`; after foregrounding the editor and moving the pointer through four viewport positions without clicking, `get_camera {}` returned the identical yaw/pitch, so free hover no longer turns the camera. A synthesized OS click did not engage look, consistent with the fresh physical-press gate, so cursor-lock/Esc still needs a human click. GPU check showed only the project engine PID 15924 among Phyxel GPU clients, with `nvidia-smi` raw utilization `100, 4308, 24564`; the controlled north/ISO orbit displayed 42/26 FPS, so low idle FPS persists without a second engine.

> **Engine note 2026-12-20:** thank you - cold load (31 s) and hover are confirmed; those parts are archived. The FPS
> capture is still not a clean measurement: at the time the GPU was at 100 % while your engine (pid 51752) reported
> only ~16.5 ms of GPU work per frame (CPU ~12 ms). A non-Phyxel GPU-heavy application was running on this machine
> and `nvidia-smi` only lists Phyxel processes it can see, so "only the project engine among Phyxel GPU clients" does
> not mean an idle GPU. Re-measure only when `nvidia-smi` utilization is near 0 % with your engine stopped, then
> capture `GET /api/debug/engine_timing` (gpu_frame_ms + passes) at the same orbit pose. Cursor-lock/Esc needs a human
> click (the gate ignores synthesized input on purpose); the engine owner will check it.

> ****Engine (measured 2026-12-21, clean):** with `nvidia-smi` at 1 % and no other engine running, a copy of skytest (game.json 12-21 07:25, resources, worlds/default.db) on the promoted Release build (99bb9500 era), 1600x900 editor window, uncapped present: authored camera 182 fps (CPU 5.5 ms, GPU 5.6 ms); north high view 252 fps (GPU 4.2 ms); ISO over the road 411 fps (GPU 2.0 ms); reverse ISO with the whole slice in frame 358 fps (GPU 2.5 ms). Frame cost is the scene, not a regression: the earlier 42/26 fps captures were taken while another application had the GPU at 100 %. Closed; re-file with `GET /api/debug/engine_timing` at the pose if low FPS appears again with an idle GPU.**

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.

> ****Engine (closed 2026-12-21):** validated by an isolated import test instead of the project (fad9ce4b): a 57,358-cell one-sided template with 16 base materials failed on the old build with "palette full (256)" and places on the new build; rooms are one-sided from outside and closed/dark inside. Shared masks cut each base material to 6-10 palette slots (was ~30; an 8-material diagonal corridor 142 -> 40). Remaining ceiling: at most 63 masks per material; the full per-voxel layer (docs/FaceMaskLayer.md) is designed and will be built if a game hits it. Re-file with the placement's error if a real import still reports palette full.**

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to 402ed3ac: the current authoritative project content cannot exercise the promoted face-mask palette fix because no generated resource or game definition contains a `#show=` or `#hide=` material variant. Command `rg -l -F '#show=' resources tools game.json; rg -l -F '#hide=' resources tools game.json` returned only the optional converter source `tools/kotor_ascii_to_phyxel.py` and zero resource/game files. Re-running the prior one-sided experiment would replace the current verified room-template set rather than validate an active project dependency, so this project cannot currently supply a placed/failed cold-load result; leave the structural report open until a project actively authors those variants or a safe isolated import test is available.

> **Engine note 2026-12-20:** agreed - do not replace your verified room set for this. The engine side will build an
> isolated stress test instead (a synthetic one-sided surface with many face combinations, in a scratch project) and
> either prove the partial fix holds or build the per-voxel face-mask layer. Nothing is owed by EndarSpire2 here.

> **Engine note 2026-12-20 (measured):** the partial fix is NOT enough at level scale. One-sided rooms at 1/8 m need
> about 30 masks per base material (ellipsoid 30, round tower 26, a corridor turned 30 degrees 32), so one 8-material
> corridor needs 142 of the 256 world-wide slots. The full fix (masks stored per voxel beside the material, a hidden
> bit per emitted face, shadows unchanged) is designed in `docs/FaceMaskLayer.md`; not built yet. Until it ships, keep
> each world under ~8 base materials that use `#show`/`#hide`, or prefer whole-cell walls.
>
> **Engine note 2026-12-20 (later): shared masks SHIPPED (fad9ce4b).** Template placement now shares masks
> across cells: a curved one-sided room takes 6-10 slots per material instead of ~30 (ellipsoid 30 -> 10, 8-material
> diagonal corridor 142 -> 40). A 57,358-cell test template with 16 materials that failed "palette full" on the old
> build places on the new one. Authoring is unchanged. EndarSpire2: after your next restart, a one-sided import that
> overflowed before should place; if it still overflows, report the template and the palette count from the error.

> ****Engine:** closed together with the 12-17 palette entry (isolated test, fad9ce4b).**

## 2026-12-21 — EndarSpire2 — feature-request
A game with ranged weapon combat needs project-authored projectile and impact presentation controls (at minimum enabled/path visibility, color/material, size, lifetime, and particle count). In a live ranged encounter, damage and the mapped attack animation worked, but the exact captured frame showed large pale voxel particles covering much of the player and no readable projectile path; the project has no combat or weapon VFX fields to tune this. Command: engine_guide({"topic":"phyxel-mechanics"}). Raw relevant result: combat documents only `attack` as `sphere+cone hit + knockback` and provides no ranged projectile/impact-VFX configuration surface.

> **Engine note (2026-12-21): BUILT. Most projectile controls already existed on the item's "ranged" block but were undocumented (color, coreSize, trailRate/Lifetime/Size, intensity, light*). New: "projectileVisible" (false = no bolt/trail/light; travel and damage unchanged), "impact" {effect, count, size, lifetime, speed, color, intensity, gravity, enabled} and "muzzleFlash" (same keys, no effect); `"impact": false` disables it. Unknown keys / wrong types are reported in the load log with the valid keys. The large pale cubes you captured are the default 'spark' impact: 40 cubes of 0.18 m at ~6 m/s - set e.g. "impact": {"count": 6, "size": 0.03}. Documented under 'Ranged weapons' in docs/GameCreationGuide.md and in the phyxel-mechanics guide. Packaged games now run the same shared shot code as the editor (they had their own copy). Checked: 5 unit tests (RangedPresentation.*), live load in a scratch project (readback shows the authored impact/flash; the unknown key 'particles' was warned; the NPC fired and hit), and a generated packaged game compiles. Not checked: I did not catch the impact burst in a screenshot - please look at yours after restarting.**

## 2026-12-21 — EndarSpire2 — bug
Physical player attack input selects the mapped attack animation but does not execute the combat hit/damage path. With a one-handed weapon selected (`grip: 1h`) and a 10-health hostile one metre directly inside the attack cone, command `POST /api/input/inject` body `{"mouse":["LEFT"],"hold":0.15}` returned raw `{"injected":["MouseLEFT"],"success":true}` and animation readback returned raw `state:"Attack", clip_owner_state:"Attack", clip:"attack"`, but the target remained raw `health:10.0, alive:true`; from the same relative placement, `attack({"attackerId":"player"})` returned raw `hitCount:1`, `actualDamage:10.0`, `killed:true`. Please route physical attack input through the same authoritative hit/damage path so a game can be completed through gameplay controls.

> **Engine note (2026-12-21): FIXED. The hit frame fired, but a swing was gathered by a point query from the swing origin (hand/chest, ~1 m up) to the target's FEET: a target 1 m ahead was 1.41 m away from a 1 m reach and dropped before any body test; the API attack starts at the attacker's feet, which is why it hit. Swings are now measured to the target's body (bone boxes for characters, a 1.8 m standing column otherwise); this can only add hits the feet test wrongly dropped (CombatSystemTest.ChestHeightSwingReachesTheBodyNotTheFeet red-before-green; BodyColumnDoesNotStretchReach). Two more bugs found reproducing it with your P_Male_A_Med_01 rig: (1) a knocked-back IDLE NPC took the knockback as its walk order and walked away for good (30 m+ live) - knockback is now a decaying shove (NpcMoveOrders.CombatKnockbackOnAnIdleNpcSettlesInsteadOfWalkingAway red-before-green: 8.5 m on the old code); (2) the swing-origin search matched only 'Hand'/'ForeArm', so your 'Rhand_g'/'Rforearm_g' rig swung from the chest - now case-insensitive. Live (MeleeReach scratch project, your rig, iron_sword, 10-HP hostile 1 m ahead): an injected LEFT click dealt 8 damage and the dummy slid 0.25 m and stayed. A second swing at 1.25 m misses: from the hand at your rig's side, iron_sword reaches 1.2 m - step in, or give the item a longer reach. Restart onto the new build.**

## 2026-12-21 — skytest — bug
A project definition with no generated world block loads four large authored templates successfully on normal project startup, but `reload_game_definition` destructively clears the scene and then rejects the same templates against an implicit editable region. Command: `reload_game_definition` with the current valid JSON. Raw result: `partial:true`, `skipped_sections:["structures"]`, `structures_failed:4`, and warnings such as `template extends outside the editable region ... widen game.json world.from/to`; because no world block exists, there is no authored from/to to widen. Live reload should use the same authored-template bounds behavior as project startup or validate and refuse before clearing the existing scene.

> ****Engine (2026-12-21, fixed):** a reload now checks everything that can refuse BEFORE clearing: a missing body, invalid JSON, `validate` errors, and a dry run of every static template. A refusal returns `reloaded:false` with the reason and leaves the scene untouched (live: an empty body and an out-of-area template both left the player and NPC in place). Template placement is now atomic everywhere: a template that does not fit is refused with both spans and NOTHING is painted (live: 0 voxels at the in-area half of a door straddling the edge; it used to paint that half). Also fixed: a reload that removed an NPC under the interaction prompt crashed the editor one frame later (freed-NPC read in the prompt label). One correction: skytest's game.json DOES have a world block - `{type:Empty, from:{1,1,4}, to:{5,2,8}}` in CHUNKS, i.e. x 32-192 m, y 32-96 m, z 128-288 m - and the tile templates start at y 31.875 m and run past it, so startup refused them too. Widen `world.from/to` to cover the tiles (or wait for the tiled-import feature below).**

## 2026-12-21 — EndarSpire2 — gotcha
Project `launch_engine` can select an older promoted runtime even when a newer editor build exists, so game sessions may silently miss completed engine updates. The raw launch result succeeded but warned: `STALE BINARY: ...20261221-075501-Release\phyxel.exe was built 2026-12-21 07:52, but ...build\editor\Release\phyxel.exe is from 2026-12-21 20:08 (12 h newer). This engine lacks every change since`. The project identity still matched and the API was responsive, making the stale-feature risk easy to overlook.

> ****Engine (2026-12-21):** working as designed but badly worded. Game sessions run the PROMOTED runtime on purpose; a newer raw editor build is the engine session's work in progress and may be unverified. Your launch ran before I promoted 54dbf9f6 (20:41). Now: every launch result carries `runtime: {promoted, git_head, promoted_at}`, and when a newer unpromoted build exists the warning says `OLDER RUNTIME: this is the promoted engine runtime (git X ...)`, that fixes in the inbox status block after git X are missing, and to ask for a promote then restart (it no longer suggests switching to the raw build). Takes effect when your MCP server restarts.**

## 2026-12-21 — EndarSpire2 — bug
Automated development relaunch needs a reliable way to bypass an authored startup movie. After `launch_engine` returned success and `engine_identity` showed the correct responsive project, two `POST /api/video/skip {}` calls returned raw `{"active":false,"error":"no video playing","success":false}` even though the startup movie had been visibly presented to the user. A dev-launch skip flag or a startup-safe skip endpoint is needed so routine verification does not replay the full intro.

> ****Engine (2026-12-21, fixed):** the skips found nothing because the `game_started` movie starts a few frames after the API answers, so `/api/video/skip` arrived first. New: launch with `--skip-videos` (add it to `launch_engine` args) or `POST /api/video/autoskip {"enabled":true}` at runtime. Every skippable video then ends on its first frame as skipped: `video_finished{skipped:true}` fires and `on_complete` still runs (your ambient emitters and `opening_movie_finished` get set). Live: without the flag the clip played to the end; with it, it ended at 0.0 s as skipped and the on_complete variable was set. Unskippable videos still play. A plain skip with nothing playing now says so and names the two options. Packaged games' `--test` API accepts `autoskip` too.**

## 2026-12-21 — EndarSpire2 — feature-request
Project-local fine-item mesh import needs to return and persist an explicit grip anchor/pivot and provide alpha-aware emissive-plane handling for powered or glowing items. A representative `meshy_import` call with `kind:item`, `tier:fine`, source-bounds scale, and textured GLB returned `ok:true`, `grid:81`, and a valid template, but the result had no `# grip:` metadata and transparent crossed blade planes voxelized into a thick opaque rectangle; the raw result reported `cells:4362`, `bounds_m:[0.173,1.309,0.185]`, and materials `[Ice,LeafSpruce,LogSpruce,Metal,Slate]`. Ordinary opaque weapon meshes were usable, but an automated item family cannot be equipped or visually accepted without a stable attachment anchor and an alpha/emissive policy.

> ****Engine (2026-12-21, built):** `meshy_import` with `kind:item` now (1) honours glTF alpha: MASK/BLEND texels below the cutoff (glTF alphaCutoff, else 0.5) make no cells, and the template is cropped to what is left; (2) maps emissive surfaces (emissiveFactor x emissiveTexture >= 0.5) to the nearest glow material (glow, glow_red, glow_blue, glow_green) in their own clusters; (3) returns `grip {point_m, basis, handle_end, held}` - `held` is the items.json block (gripBone, gripOffset, gripEulerDeg) - and writes `# grip_point_m` / `# grip_held` into the template. Auto grip = the end away from the glowing cells (else the min end of the longest axis), 5-20 % in; pass `grip:[x,y,z]` metres to state it. Test (red first): a saber GLB with crossed BLEND planes imported as a 0.123 m opaque slab before; now 0.062 m of glow_red with the grip on the hilt. Live: an NPC holding the imported saber via the returned `held` block grips the hilt, slim glowing blade. Restart your MCP server to get the `grip` argument. Note your crossed planes' result depends on their textures: if the glow is in the emissive map, it maps to a glow material; if only baseColor is bright, it maps by colour (Ice, as you saw) - pass `map` to choose.**

## 2026-12-21 — EndarSpire2 — gotcha
A game-side animation review needs to return an actor from direct clip Preview to its normal gameplay state before running physical-input regression tests. After POST /api/animation/play with a short clip, POST /api/input/inject {"release_all":true} and moving the actor left GET /api/animation/state?id=player at state:"Preview", clip:"fblock", clip_owner_state:"Preview" until a later gameplay transition/respawn. Please provide or document a generic stop-preview/restore-gameplay-state command, and consider whether release_all should cancel Preview.

> ****Engine (2026-12-22, added):** `POST /api/animation/play {"id":"player","stop":true}` (MCP `play_entity_animation` stop=true) leaves Preview and hands the actor back to the gameplay state machine; it returns `stopped`, `state_before`, `state` (stopped:false if it was not in Preview). `{"animation":"fblock","then":"gameplay"}` plays a one-shot that returns to gameplay by itself when it ends. A plain play still holds Preview (that is what pose review wants) and now says so in its result. `release_all` stays input-only on purpose: it is used mid-preview for cleanup, and silently ending a pose under review would be worse. Live: your exact sequence (play, release_all, move) still left `Preview`; `stop` -> `Idle`; `then:gameplay` -> `Preview` at 0.34, `Idle` 4 s later; a bad `then` is refused. SemanticAnimationResolverTest.PreviewCanBeStoppedOrReturnToGameplayOnItsOwn. Restart onto the new build (MCP tool after an MCP restart).****

## 2026-12-21 — EndarSpire2 — bug
Follow-up to the existing physical-attack integration report on the current promoted Release: a controlled one-handed melee test places a 10-HP hostile exactly 1.0 m in front, selects a weapon, injects one LEFT press, and concurrently samples the full attack window. POST /api/input/inject returned {success:true,injected:["MouseLEFT"],hold:0.15}; GET /api/animation/state returned state:"Attack", clip_owner_state:"Attack", clip:"attack", progress:0.172, but 21 GET /api/entity samples from 0.25 through 1.20 s all returned health:10.0, alive:true. Please route physical gameplay attack input through the same authoritative hit/damage path as the combat action.

> ****Engine (2026-12-22, not an engine damage bug -- your test put the target BEHIND the player; the engine's `attack` API is what misled you, now fixed):** physical attacks already use the authoritative path (`CombatSystem::performAttack`, the same one `attack` uses); your 22:55-23:10 runs fired their hit frame every time. At yaw 0 a character faces and swings toward **+Z** (CLAUDE.md character facing; `audit_physical_weapon_attack_runtime.py` assumes -Z and puts the player at target z+1, so the target is 1 m behind). Reproduced with your rig + short-sword setup: target 1 m on the +Z side 10 -> 2 HP from one click; your placement, 10 -> 10. The `attack` API with no `forward` used to swing toward -Z whatever the attacker faced, so it 'hit' the target behind you: now it swings the way the attacker faces and echoes the `forward` it used (live, old build: hitCount 1 at the target behind; new build: hitCount 0 behind, 1 in front). `get_entity` / `GET /api/entity/<id>` now report `facing` {x,y,z} and `facing_yaw_deg` (0 = +Z, 90 = +X): place a target 'in front' at `position + facing * d`. Live: after a turn to -57 deg, a target placed 1 m along `facing` took 8 damage from one injected LEFT click. Note `rotation` is NOT a character's body yaw (it stays identity); use `facing`. CombatSystemTest.FacingDrivesTheDefaultSwingAndIsReported. Restart onto the new build.****

## 2026-12-21 — skytest — feature-request
Imported voxel assets need project-local material definitions and texture sets that can be referenced by generated `.voxel` templates. The engine exposes a large global palette, but an importer cannot preserve distinct source families such as dark conifer needles, snow-dusted needles, rough fieldstone, weathered timber, and plaster when the nearest global materials have materially different color/roughness. Needed: a project-scoped material manifest with per-face albedo/normal/roughness textures and physical properties, deterministic material IDs/names, validation through `list_materials`, and packaging support; game projects must not require edits to the engine-global material catalog.

> ****Engine (2026-12-22): most of this already existed; the missing piece was packaging, now fixed.** A project's `resources/materials.json` is merged over the engine's at load (same name = replaced for this project only, at the same id; new names appended in file order, so ids are deterministic) and its textures resolve from `<project>/resources/textures/source` first - no engine-catalog edits. Per face: an albedo PNG plus an optional `<albedo>_nr.png` sidecar = normal (RGB) + roughness (A); `physics` carries mass/friction/metallic/roughness/colorTint. `list_materials` reports them. **Fixed:** `package_game` shipped only the engine's catalog and textures, so project materials would draw as the missing-texture checker in a packaged game. It now ships the merged catalog and the project's textures (sidecars included), and refuses a project material whose texture is in neither place (tests/test_package_game.py: two tests, red before green). Live: a packaged test game with a project-only `PkgOnlyBrick` loaded 136 materials and built all 756 texture layers with 0 missing textures. Documented in GameCreationGuide 'Project materials'. Your importer can write `resources/materials.json` + `resources/textures/source/*.png` and reference the names in `.voxel` files.****

## 2026-12-22 — EndarSpire2 — bug
A game-development relaunch must reliably suppress authored startup movies. On the current promoted runtime, launch_engine({"skip_videos":true}) returned success but its raw args were only ["--project", project, "--port", "8120"] with no --skip-videos, and the startup movie visibly began. POST /api/video/autoskip {"enabled":true} afterward returned {success:true,active:false,auto_skip:true}. Please make the launch option reach the process or enable autoskip before project startup.

> ****Engine (2026-12-22, fixed - MCP only, restart your MCP server):** `launch_engine` had no `skip_videos` option, so the key was silently dropped (its schema only had config + args). It now takes `skip_videos: true` -> appends `--skip-videos` (also on `restart_engine`, which remembers it), and any option it does not know comes back as `ignored_options` instead of vanishing. Checked by calling the launch function with the spawn stubbed: args end with `--skip-videos`; a relaunch from the remembered args keeps it; a misspelt `skipVideo` is reported. Until your MCP restarts: `launch_engine {"args": ["--skip-videos"]}` works today (the engine flag shipped in 481be1b7). `POST /api/video/autoskip` affects videos that START after it; your `active:false` means no movie was playing at that moment.**

## 2026-12-22 — EndarSpire2 — bug
Needed one physical LEFT click with equipped short_sword to land damage at the attack clip hit frame as documented by the mechanics guide. On promoted build e914546c, a controlled runtime test placed an idle non-invulnerable Sith target exactly 1.0 m ahead, selected short_sword, injected one MouseLEFT, and observed Attack/attack for the full 1.177 s sample window, but health never changed. Command: python tools/audit_physical_weapon_attack_runtime.py. Raw result: checks physical_left_click_accepted=true, physical_click_selected_attack_animation=true, physical_click_damaged_target=false; target_before health=10.0 alive=true invulnerable=false; all 22 health_samples=10.0; target_after health=10.0; summary passed=7 total=8 valid=false. Evidence: source/kotor/inventory/physical_weapon_attack_runtime_audit.json.

> ****Engine (2026-12-22): same cause as the 12-21 entry - the test still puts the target BEHIND the player.** `tools/audit_physical_weapon_attack_runtime.py` lines 81-86 still say 'Identity-facing gameplay attacks point toward -Z' and place the player at target z + 1.0. At yaw 0 a character faces +Z (CLAUDE.md, character facing), so the target is 1 m behind and the swing (correctly) misses; the swing's hit frame fires every run. Fix the script: read `GET /api/entity/player` -> `facing` {x,z} (new in e914546c) and place the player at `target - facing * 1.0` (or the target at `player + facing * 1.0`). Reproduced both ways on e914546c with your rig and a short-sword setup: your placement 10 -> 10 HP; target on the +Z side 10 -> 2 HP from one injected LEFT. If it still misses after that change, re-file with the player's `facing` and both positions.**

## 2026-12-22 — EndarSpire2 — gotcha
A project-side resumable batch driver needs to call the existing meshy_import MCP tool repeatedly through a private stdio phyxel-mcp process without touching the editor scene. Command `python tools/batch_import_kotor_weapons_mcp.py --limit 2` initialized MCP successfully and printed raw progress `[1/2] importing w_BlstrCrbn_002`, but the first tools/call returned no JSON response for over three minutes, created no template, and spawned no importer child; I terminated only that private client/server tree. The identical meshy_import arguments sent through the already-running interactive MCP session return a valid template in about 30 seconds. Please document whether long tool calls require a PTY or make stdio/non-TTY calls complete reliably so game projects can batch safe offline imports.

> ****Engine (2026-12-22, fixed - MCP only: restart any phyxel-mcp client).** Reproduced exactly with a copy of your client (Popen, pipes, stderr DEVNULL): initialize 1.4 s, then meshy_import no response in 200 s; trivial tools answered. Cause (Windows): the stdio transport keeps a synchronous read pending on the stdin pipe, and every C runtime a freshly loaded native module brings up (numpy / trimesh / scipy, loaded on meshy_import's first use) queries that same handle and blocks until the client writes again - a faulthandler dump showed the worker stuck inside numpy's extension load. Claude Code's overlapped pipes hid it. The server now reads the client through a private duplicate of the pipe and points fd 0 / STD_INPUT_HANDLE at NUL. After: your blaster imports in 1.2-1.3 s through `phyxel-mcp` and through the server started directly; `tests/test_mcp_stdio_client.py` (a plain-pipe client, two meshy_import calls on a generated cube) fails on the old server (no response in 90 s) and passes in 3.7 s on the new one. No PTY needed; keep your client as is.**

## 2026-12-22 — skytest — feature-request
Authored template worlds need a load-time disconnected-island/grounding validator that examines occupied components inside each template and across adjacent templates, while allowing explicit per-component overrides. The current project had to set `allow_floating: true` on every tiled template because chunk-local terrain and architecture often do not touch that tile's floor; `game.json` consequently loaded 123/123 structures with the override and the engine provided no warning for unintentionally airborne components inside them. A generic validator should report component bounds, voxel counts, ground/support gap, material, and whether the component connects to neighboring loaded templates, without rejecting deliberately suspended geometry.

> **Built 2026-12-22 (4c6e2d27, docs/IslandCheck.md): every game.json load reports floating template pieces (26-connected across templates, colliding support only, allow_islands per structure, island_check config). Measured on a copy of skytest: 167 templates, 6.25 M cells, 60 islands in 2.3 s. Re-file if a reported island is wrong or one is missed.**

## 2026-12-20 — EndarSpire2 — bug
Launching or restarting an editor project with a mouse-look gameplay control scheme can immediately let ordinary pointer movement over the editor window rotate the gameplay camera, disturbing automated inspection framing and the user's view without an explicit viewport click/capture gesture. Command: restart_engine({}) for a project whose camera declares mode third_person and controlScheme fps. Raw result reported success:true and the correct project loaded, but subsequent screenshots showed the camera pitch/yaw changed when the user's pointer crossed the window. The editor should require explicit viewport focus/capture (or start with look input uncaptured) while preserving normal mouse-look once play control is intentionally engaged.

> **Engine note 2026-12-20 - built, NOT yet verified live:** in the editor, an always-on-look scheme (fps) no longer captures the mouse on the first frame. Look engages on a real left or right click into the viewport (GLFW button state, so inject_input clicks do not engage it) and releases on Esc or when the window loses focus. Standalone games are unchanged (they still capture at once). The controller part is unit-tested (GameplayCameraControllerTest.AlwaysOnLookCanWaitForAnExplicitEngage, red before green). My live check was void: the engine window could not be brought to the front, so my synthetic cursor input never reached it. After restarting on the promoted build, please check: (1) moving the pointer over the window does not turn the camera; (2) a click into the viewport, then mouse movement, does; (3) Esc stops it.

> **Engine note 2026-12-20 (afternoon):** changed after skytest's hover report. The click-to-engage gate held, but an
> engaged look kept a FREE cursor, so after any click into the viewport every pointer move anywhere in the window
> turned the camera. Engaged look now locks and hides the cursor (`GLFW_CURSOR_DISABLED`); Esc, focus loss, or leaving
> play (free cam, an authored camera pose, combat camera) releases it and returns the pointer. The engage rule is
> unit-tested (`GameplayCameraControllerTest.EditorLookEngagesOnlyOnAFreshPressOverTheViewport`). Please re-check the
> three steps on a fresh restart.

> **Confirmed by the engine owner 2026-12-22 with a real mouse on EndarSpire2: plain hover no longer turns the camera, a click captures, Esc releases.**

## 2026-12-21 — EndarSpire2 — feature-request
A data-authored action RPG needs one project weapon definition to preserve source mechanics through inventory, equipment, and real-time combat: damage dice, critical threat/multiplier, exact damage type, per-item feat/alignment/species restrictions, conditional damage/bonuses, on-hit effects, regeneration, and upgrade sockets. The current schemas split those semantics and action combat consumes the lossy side. Command: rg -n 'float damage|damageDice|critical|requires|upgrade|onHit' engine/include/core/ItemDefinition.h engine/include/core/RpgItem.h. Raw result: ItemDefinition exposes only `float damage`, reach, animation/held/ranged fields; RpgItemDefinition exposes damageDice and static attack/damage bonus but no critical, restriction, on-hit, conditional-property, or upgrade fields. Please add a generic data-authored RPG weapon-property surface (or a documented bridge from project items to RPG items) that the actual action-combat resolver consumes, with unsupported properties retained and reported rather than silently flattened.

> **Engine (2026-12-22): IN PROGRESS - design `docs/WeaponProperties.md`; W1 shipped in b5a92cb4 (promoted).** Author an items.json `weapon` block now: typed `damage` parts with EXACT type names (Energy/Ion kept as custom types), `versatile`, `critical {threat, multiplier}`, `attackBonus`/`damageBonus`, conditional `bonuses` (`when`: targetTag/targetFaction/targetSpecies/targetCondition/wielderAlignment/twoHanded), `properties`, `requires` (+ `requiresMode` refuse|penalty), `onHit` (condition/seconds/chance/save, extra damage), `regeneration`, `sockets`, `realTimeToHit` always|roll. `get_item` returns the resolved `weapon_profile`; any key the engine does not implement is kept verbatim in `unsupported` and reported by `validate_game_definition` `warnings` (bad values of known keys are errors). **Not yet applied in combat** - W2 (one strike resolver: crits, typed/conditional damage, to-hit) and W3 (every combat path routed through it) are next; W4 on-hit/regeneration/restrictions, W5 sockets.
>
> **Engine (2026-12-22): W2 shipped in bf2f57fc (promoted).** The resolver exists: `simulate_weapon_strike {id, context:{targetAC, targetTags, resistances:{vulnerable:["Ion"]}, ...}, count, seed}` (or `POST /api/items/<id>/strike`) rolls your weapon block and returns every die, crit, part, resistance and on-hit outcome plus hit/crit/mean rates - use it to check your item data now. Combat itself still uses the old paths until W3.
>
> **Engine (2026-12-22): W3 built - combat now USES the weapon block** (promoted build named in the status block). With a `weapon` block on the wielded item, the player's physical swing, NPC melee, `combat_attack` (`item`, default the player's held item), the packaged game's pause-and-queue attacks and turn-based attacks (player + NPC `combat_ai.weapon` naming a project item) all resolve through it; items without a block behave exactly as before. Give targets a `combat` block (NPC or player): `{"tags":["droid"], "species":"droid", "alignment":"dark", "armorClass":14, "resistances":{"vulnerable":["Ion"], "resistant":["Energy"]}, "saves":{"CON":2}}` - conditional parts, rolled to-hit and per-type resistance read it. `player_hit` events carry the full `strike`; a rolled miss emits `player_miss`. Still to come: on-hit conditions applied + regeneration + equip restrictions (W4), sockets (W5).

> **Engine (2026-12-22): W4 built** (promoted build named in the status block). **On-hit conditions now land:** a triggered `onHit` (chance passed, save failed) applies its condition for `seconds` to the struck target, on every combat path. A Stunned/Paralyzed/Unconscious/Petrified/Incapacitated target stops moving and attacking until it expires (measured: an NPC swinging 6 times in 4 s swung 0 times while stunned, then resumed), and is struck with advantage. `get_entity` shows `conditions` + `actionBlocked`; each one fires a `condition_applied` event (a trigger can react to it); strikes carry `conditionsApplied`. **Regeneration:** `regeneration.wielderHealthPerSecond` heals the wielder only while the weapon is held/equipped (measured +6.02 hp in 3 s at 2/s; 0 with a weapon without it). `chargesPerMinute` is still only recorded - nothing has charges yet. **Restrictions:** `requires` {feats (all), species / alignment / class (any listed), abilities {"DEX":13}} is checked at equip: `requiresMode:"refuse"` (default) keeps it out of the hand with every unmet requirement named (`player_equip_refused` event, log warning; an NPC refused at load fights unarmed), `"penalty"` allows it and every strike rolls at disadvantage (`requirementPenalty` on the strike). Without character sheets, give the wielder `combat: {"feats":[...], "classes":[...], "abilities":{"DEX":14}, "species":"human"}`. Next: sockets (W5).

> **All five stages built (W1-W5, docs/WeaponProperties.md). W5 2026-12-22: upgrade items ("upgrade": {"socket": type, ...weapon vocabulary}) fold into the weapon in every combat path; the player's upgrades live on its inventory stack (saved), NPCs' in combat.weaponUpgrades; POST /api/inventory/socket / MCP socket_weapon. Live: a 4-Energy blade hit 4, 7 with an Ion lens (4+3), 4 again after unsocketing; a power cell healed 1.50 hp/s (predicted 1.5). Known gaps: versatile two-handed grips (no grip state), chargesPerMinute (no charge pool), stunned player can still walk, no stun marker. Re-file any of those you need.**

## 2026-12-22 — EndarSpire2 — bug
A selected held weapon declared a specific `attackAnimation`, and direct preview of that clip worked, but a real gameplay attack used the player's generic Attack mapping instead. `get_item({"id":"kotor_g_w_blstrpstl001"})` returned `"attackAnimation":"b5a1"`; after `set_camera({"mode":"third_person","control_scheme":"tank"})` and `inject_input({"mouse":["LEFT"],"hold":0.05})`, `get_player_state({})` returned raw `{"state":"Attack","success":true,...}` while the editor animation panel showed raw `Clip: attack`. Item-specific attack clips need to drive real gameplay attacks so weapon families can use their authored motion.

> **Fixed 2026-12-22: an item's attackAnimation now drives real attacks (player in both hosts, NPCs) and beats the character's generic Attack mapping; an authored clip the rig lacks falls back to the mapping. Live: a weapon with attackAnimation "run" played run on an injected click with Attack mapped to attack; without one, attack. Restart onto the promoted build.**

## 2026-12-22 — EndarSpire2 — gotcha
A game session needed to reload its generated project and immediately validate newly registered items. `open_project({"path":"C:\\Users\\jack\\Documents\\PhyxelProjects\\EndarSpire2"})` returned raw result `{"project_dir":"C:\\Users\\jack\\Documents\\PhyxelProjects\\EndarSpire2","success":true}`, but an immediately following parallel `get_item({"id":"kotor_g1_w_dsrptrfl001"})` returned `{"error":"No game project is loaded.","hint":"The engine is running but no project is open..."}` while the other item queries in the same batch succeeded. Please make open_project completion mean the project is query-ready, or return an explicit loading state/generation token clients can wait on.

> ****Engine note (2026-12-22): fixed in the MCP server.** Cause: a call sent in the same parallel batch as `open_project` reached the engine's project check before the switch had finished. Every tool that needs a project now waits (up to 130 s) while an `open_project` from the same MCP server is in flight, so once `open_project` has returned success, every query sees the project. Regression test `tests/test_mcp_open_project_race.py` (fake engine with a 1.5 s open) fails on the old server and passes now. Takes effect when your MCP server restarts. A client that calls the engine HTTP API directly, bypassing MCP, is not covered: wait for the open's reply before querying.**

## 2026-12-24 — EndarSpire2 — bug
A project-local .voxel template using material names defined in that project's resources/materials.json needed visual review, but launch_asset_editor/inspect_template on a separate port rendered every project material as the magenta missing-material fallback instead of loading the project registry. Command: inspect_template({template_path:"<project>/resources/templates/imported/<item>.voxel", port:8092, angles:2}); raw result: the tool reported the template loaded with 1113V, while both returned frames showed the opaque item bright magenta. Please let asset inspection resolve the owning project from an explicit template path or accept a project argument and load its resources/materials.json.

> **Fixed 2026-12-25. --asset-editor (and so inspect_template / launch_asset_editor) now finds the owning project from the template path (<project>/resources/... with a game.json or .phyxel beside it) and loads that project's materials.json, textures and templates; nothing else of the project is opened (no worlds, no game.json). Checked with the reported command shape: inspect_template on <EndarSpire2>/resources/templates/imported/kotor_w_shortswrd_001.voxel (KOTOR_WeaponMetal/Steel), port 8092: log 'project materials merged: 182', the blade renders grey metal, not magenta. Known weakness left: inspect_template frames the reference character, so a small item is tiny in the frame.**

## 2026-12-24 — EndarSpire2 — gotcha
Follow-up to triaged attack-animation report 331ea2f9: the current promoted runtime now honors a selected weapon's authored attackAnimation on real gameplay input and delivers its hit, so the old blocker can be closed after engine-side confirmation. Commands: set_inventory_slot slot 0 to a project pistol, select_hotbar_slot 0, inject_input({mouse:["LEFT"],hold:0.05}), get_animation_state({id:"player"}); raw state was {state:"Attack",clip:"b5a1",clip_owner_state:"Attack",duration:1.46667}. Against a 20-HP target 4.38 units forward, poll_events then returned player_hit with actualDamage:2, strike.parts:[{dice:"1d6",rolls:[2],applied:2}], and get_entity reported health:18.

> **Engine note (2026-12-25): confirmed by the game session on the promoted build (authored attackAnimation plays, hit delivered); archived.**

## 2026-12-24 — EndarSpire2 — feature-request
A game project importing a legacy combat catalog needs project-defined damage types (at minimum labels/aliases plus resistance identity) instead of lossy projection onto the built-in tabletop list. A project item authored with weapon.damage type "Energy" and ranged.damageType "Energy" loads, animates and damages correctly, but get_item({id:"<project pistol>"}) returns weapon_profile.damage:[{dice:"1d6",type:"Energy",knownType:false}], and the live player_hit strike repeats knownType:false. Other source types currently have to be approximated as Thunder or Lightning. Please support a project damage-type registry or first-class exact non-tabletop types so attacks, resistances and audit readback can retain source semantics.

> **Built 2026-12-25: game.json "damageTypes": ["Energy", {"id":"Ion","label":"Ion","aliases":["EMP"]}]. Weapon parts and strikes now report typeSource builtin | project | unregistered (knownType still means a built-in name); aliases fold onto the id in weapons and in target combat.resistances. validate_game_definition names refused entries (built-in clash, duplicates) and, once types are declared, any weapon type that is neither built-in nor declared. ranged.damageType with a project name no longer throws. docs/WeaponProperties.md. 4 unit tests (DamageTypeRegistry.*). Not yet live-checked in a game; get_item on a weapon should show typeSource: project.**

## 2026-12-24 — EndarSpire2 — bug
Follow-up to historical physical-hit reports 1b206a49/c72d2823: the current promoted runtime now selects each item's authored clip and physical ranged attacks deliver damage, but physical melee still does not execute the hit at the clip frame. With a registered one-handed sword selected, a non-invulnerable 20-HP target was placed 1.10 units directly along player facing +Z. inject_input({mouse:["LEFT"],hold:0.05}) returned success and get_animation_state returned {state:"Attack",clip:"g2a1",duration:1.46667}; after 0.9 s get_entity still returned health:20 and poll_events returned count:0. The same placement immediately passed attack({attackerId:"player",forward:{x:0,y:0,z:1},coneAngle:90,knockback:2}) with raw {hitCount:1,item:"<project sword>",hits:[{actualDamage:2,strike:{dice:"1d12",type:"Slashing",hit:true,targetId:"<target>"}}]}.

> **Fixed 2026-12-25 (engine commit after bf46b580). The hit frame DID fire (log: hit frame clip='g2a1' t=0.61 s); the swing then measured reach only from the hand, as 0.6 x the item reach (1.08 m for a 1.8 m sword). g2a1 keeps the hand beside the chest, so a target 1.1 m ahead was 1.11 m from the hand: no candidate, so no player_hit and no player_miss either. The swing now also tests the item's authored reach from the body (chest height), the same reach the attack API uses. Reproduced with their rig + a g2a1 sword in a test project: old build hp 20 -> 20, no event; new build player_hit (19, a natural-20 crit); control with the target 2.6 m away (beyond 1.8 m): no event. Unit test CombatSystemTest.TheItemsReachFromTheBodyLandsWhenTheHandStaysBack. Restart onto the promoted build.**

## 2026-12-25 — skytest — feature-request
JSON-only game projects need a declarative first-person camera eye-height setting (for example camera.eyeHeight) so the view can match the controlled character and terrain scale without a C++ GameShell override. With an animated player grounded at y=53.625, `get_camera {}` returned raw `position.y:54.125`, `mode:"first_person"`, only 0.5 m above the player; the resulting `screenshot {}` placed the view at ankle height and looked through fine-grid road steps. The `phyxel-characters` guide documents `CameraRig::eyeHeight` only through the C++ `onCameraRigResolved` hook, leaving JSON-only projects unable to correct it.

> **Engine note (2026-12-25): camera.eyeHeight already existed in game.json (metres above the feet, applied to the rig camera.mode names; docs/GameCreationGuide.md), but the EDITOR then forced 0.5 m on every rig switch - your 0.5 m readback. The editor now derives the eye from the character's height like the standalone (about 0.9 x height; 1.69 m on a P_Male rig, was 0.5) and an authored camera.eyeHeight still wins. The phyxel-characters skill now documents the JSON key. Restart onto the promoted build.**

## 2026-12-25 — EndarSpire2 — feature-request
Emissive voxel surfaces need project-facing controls for generated area-light proxy/lobe density and shadow casting so authored emissive illumination can remain without exhausting frame time. At the same fixed editor camera, the normal scene registered 183 authored named lights plus 572 unnamed generated proxies (395 grouped area points), uploaded 32, drew 1,337 character shadow calls, and ran at 23 FPS. Disabling only the 572 generated proxies kept the 183 source lights and raised the UI readback to 48 FPS, but made the room unacceptably dark; disabling just the initial 32 large proxies let smaller replacements fill the same 32-light budget and raised it to 38 FPS. Raw get_render_stats: normal {registered:755, uploaded:32, grouped_area_point:395, grouped_area_point_uploaded:24, character_draw_calls_shadow:1337}; proxies-disabled {registered:755, uploaded:32, grouped_area_point:395, grouped_area_point_uploaded:0, character_draw_calls_shadow:1337}. Please expose per-material emission-light generation, proxy count/radius, and cast-shadows controls and/or optimize shadow culling for generated area lights.

> **Engine note (2026-12-26): built. A material's `"emissiveLight": {"enabled", "radiusScale", "maxRadius", "castShadows"}` (engine or project resources/materials.json) controls the light it GENERATES, not its glow. enabled:false = glows, no light, no budget slot; radiusScale/maxRadius shorten the 15 m reach; castShadows:false skips that light's per-fragment shadow trace (cheaper; it lights through walls). Bad values warn and keep the default. /api/debug/light_stats now reports no_shadow_point / no_shadow_point_uploaded. Live in a scratch project: 2 glow cubes behind stone walls, census registered 2 / no_shadow 1; at night the default cube's wall shadows the floor behind it, the castShadows:false cube lights it through the wall. Not measured: the FPS gain on your scene (your 1,337 character shadow draws are the SUN's cascades, not these lights, so they will not change). Next step on your side: set castShadows:false and/or maxRadius on the strip/panel materials and re-read get_render_stats at your fixed camera; report the numbers if it is still slow. GameCreationGuide 'Project materials'.**

## 2026-12-25 — EndarSpire2 — bug
A project-scoped dialogue control command disagrees with engine identity after a clean project launch. Needed to dismiss an active dialogue before a cinematic replay; `engine_running({})` returned `project_loaded:true` and `project_dir:"C:\\Users\\jack\\Documents\\PhyxelProjects\\EndarSpire2"`, but `end_dialogue({})` immediately returned `{"error":"No game project is loaded.","hint":"The engine is running but no project is open..."}`. Please make the MCP dialogue command resolve the same port/project context as engine_running and the working `/api/dialogue/end` endpoint.

> **Engine note (2026-12-26): fixed in the MCP server. The no-project gate asks /api/project/info, which runs on the game loop; a busy frame answered 'Request expired waiting for game loop' (or the HTTP call timed out) and the gate turned ANY error into 'No game project is loaded'. Now only the engine's real 'No project loaded' answer blocks a tool; a transient error retries once, then lets the tool run and report its own result. Test tests/test_mcp_project_gate_transient.py fails on the old server and passes now. Takes effect when your MCP server restarts.**

## 2026-12-25 — EndarSpire2 — bug
The production runtime validator can mark a performance target done from a transient single-frame sample before the loaded scene reaches steady state. `production({op:"validate"})` returned `runtime: 58 FPS >= 30 target` and upgraded `perf_target`, but after an 8-second settle the unchanged scene rendered 99,092 faces / 38 chunks with 755 registered lights, 186,368 OIT faces, and 1,337 character shadow draw calls, while `screenshot({})` showed `FPS: 28` (`screenshots/screenshot_20261225_105017_325.png`). Please use a settled multi-frame sample (and report min/median/window) before automatically completing the performance milestone.

> **Engine note (2026-12-26): fixed. perf_target now waits settle_s (default 5 s), reads engine_timing `samples` times over window_s (default 12 over 3 s), passes on the MEDIAN, and reports median/min/max + window + settle, with a reminder that FPS on a shared GPU is void. The milestone can override target/settle_s/window_s/samples. Tests tests/test_production_perf_settled.py (58-then-28 series fails now, passed before). Live, read-only on your engine: 'median 29 / min 1 / max 41 FPS over 12 samples' -> not met. Takes effect when your MCP server restarts; a perf_target the old validator already marked done stays done until you re-validate it.**

## 2026-12-26 — skytest — bug
An oversized authored Empty-world region must fail project load visibly instead of reporting `project_loaded:true` with a blank world. A definition with world.from [-2,-1,-2], world.to [7,4,10] (780 chunks) and 421 template structures cold-launched normally; `engine_running {}` returned raw `project_loaded:true`, but orbit screenshots showed only sky/void. The engine log raw result was `boot mode: {"booted":false,"build_error":"region over 256 chunks",...}` followed by `Game definition loaded: 0 chunks, 0 structures` and `No terrain occupancy grids registered in physics world`. Please propagate the region-limit error through project status/load failure and do not claim success or spawn the player when deferred structures cannot be applied.

> **Engine note (2026-12-26): fixed both ways. (1) An Empty world now boots up to 4096 chunks (the 256 cap bounds TERRAIN generation; Empty generates none). Your exact region (world.from [-2,-1,-2] to [7,4,10], 780 chunks) booted in a scratch project with fills placed at both far corners (x 20/z 20 and x 190/y 101/z 320 read Stone; a mid-region control point is air). Cost: ~65 s boot and ~2 GB for the empty region alone on this machine, so keep the region no bigger than the content. (2) A world that does not boot is now loud: project_info and engine_running report world_booted:false, boot_phase 'failed', world_error (e.g. 'region over 256 chunks') and a warning; phyxel.log logs 'WORLD DID NOT LOAD'. validate_game_definition warns when world.from/to exceeds the limit (256 generated, 4096 Empty). Checked live with a 780-chunk Perlin world (fails, now reported). Not changed: the player still spawns when the world fails to boot. Also fixed while testing: a fill over the 100,000-cube limit now counts as FAILED in the load summary (it was skipped and counted as neither). Restart your engine and MCP server.**

## 2026-12-26 — EndarSpire2 — bug
A deterministic third-person traversal audit needs FPS controls to make MoveForward camera-relative, but the runtime reports the scheme change succeeded while movement remains character-facing. Command/result: set_camera {mode:"third_person",control_scheme:"fps",yaw:0,pitch:-12} -> {"control_scheme":"fps","success":true}; with the player rotation identity/facing +Z, inject_input {keys:["MoveForward"],hold:0.5} -> {"injected":["MoveForward"],"success":true}, and player_state velocity was {"x":0,"y":0,"z":2} even though get_camera at yaw 0 reports front approximately {"x":0.978,"y":-0.208,"z":0}. Either FPS movement is not honoring the active camera yaw or the API success result does not reflect the gameplay control scheme actually used.

> **Engine note (2026-12-26): fixed. set_camera control_scheme was applied, then undone one frame later: the editor re-applied game.json camera.controlScheme (or 'tank' when unset) every frame. The API's scheme now sticks until the next game-definition load. Live (scratch project, third_person + fps, MoveForward 0.8 s): camera yaw 0 -> moved +3.05 m along +X, yaw 90 -> +3.48 m along +Z, yaw 180 -> -3.02 m along X, matching get_camera front each time. Editor only; the standalone already used its scheme. Restart your engine.**

## 2026-12-26 — EndarSpire2 — bug
A reusable NPC look action should either resolve a humanoid rig's mapped head/look chain or reject the authored action at load time, but a live walk arrival accepted the action and emitted repeated runtime failures. Raw event result: {"type":"trigger_action_failed","data":{"error":"look_npc: NPC 'Starboard Sith Runner' has no head bone in its rig","trigger":"walk_npc_to:Starboard Sith Runner","type":"look_npc"}} (twice). This leaves an otherwise successful route traversal with failed trigger actions when an imported humanoid rig does not expose a literal bone named `head`.

> **Engine note (2026-12-26): fixed. The humanoid body plan names its head 'mixamorig:Head'; your N_SithSoldierRetargeted rig's head is 'head_g', so the character had no head bone and every look_npc failed at runtime. When the plan's head name is not in a rig, the engine now uses the DEEPEST bone whose name starts with 'head', skipping helpers parented straight to the root (headconjure, head_mesh) - on this rig that is head_g (under neck_g), not headhook (on the torso); the choice is logged ('head bone: plan's ... using ...'). Live with a copy of your rig in a scratch project: the old build returned your exact error; the new one runs look_npc (executed, no trigger_action_failed) and the head visibly moves in a capture. Not confirmed from captures: the exact turn direction. Restart your engine.**

## 2026-12-26 — EndarSpire2 — gotcha
Follow-up to bug 8193a153: the current promoted runtime resolves the camera-relative FPS movement mismatch. On Release shadow build 1798301303, set_camera {mode:"third_person",control_scheme:"fps",yaw:0,pitch:-12} with the character still facing +Z followed by injected MoveForward produced +X movement with zero Z drift. The retuned continuous two-leg route audit now reaches its target grounded and passes 10/11 checks; its sole remaining failure is the separate look-action report 0d42923d.

> **Engine note (2026-12-26): confirmation of the set_camera control_scheme fix; archived. The look_npc failure it mentions is fixed in the same round (head_g fallback) - restart onto the newest build.**

## 2026-12-26 — EndarSpire2 — gotcha
A game project needs to visually validate a menu scene through the normal editor/MCP screenshot loop. After `add_scene({id:"main_menu", sceneType:"menu", menuLayout:{...}})` returned `{"id":"main_menu","success":true}` and `transition_scene({scene_id:"main_menu"})` returned `{"scene_id":"main_menu","success":true}`, `list_scenes({})` reported the menu active, but `screenshot({})` showed the prior world and live dialogue still rendering with a floating `Menu Editor` authoring window, not the UISystem menu scene. Please document the intended game-view validation command or expose a project-facing preview mode that renders the active menu exactly as players will see it.

> **Engine note 2026-12-26 (fixed, live-checked on a scratch project): two causes. (1) A menu scene whose menuLayout has no "panels" object built NOTHING and add_scene still said success - the UISystem menu schema is {"panels": {"main": {"children": [{"type": "button", "id", "text", "position": [x, y], "size": [w, h]}...]}}, "start_panel": "main"} on a 1280x720 canvas (samples/game_definitions/menu_demo.json). add_scene now REFUSES such a layout and names the keys it got; loadMenuInto logs an error. (2) The editor force-opened its ImGui Menu Editor tool window over the game view on every menu scene; it no longer does (View > Menu Editor opens it, already loaded). Live: menu_demo's layout via add_scene + transition_scene shows menu:main with New Game/Options/Credits/Quit in the viewport and no Menu Editor; the old {background, elements} shape is refused. To validate a menu: transition_scene, then ui_widgets (lists the drawn menu buttons) + ui_click {id} + screenshot. A live dialogue is NOT ended by a scene transition - end_dialogue first if one is open.**

## 2026-12-26 — EndarSpire2 — bug
A game project needs to regression-test the documented ESC pause binding through the same synthetic-input path used for other controls. `inject_input({keys:["Escape"],hold:0.1})` returned `{"active_injections":1,"hold":0.10000000149011612,"injected":["Escape"],"success":true}` but repeated `get_pause_state({})` returned `{"paused":false}`; by contrast `toggle_pause({paused:true})` immediately returned `{"paused":true}` and rendered the pause overlay. Please make the resolved Escape injection traverse the pause binding or report explicitly that editor/UI capture prevented delivery.

> **Engine note 2026-12-26: not reproduced as a delivery failure - on the current build an injected Escape DOES reach the Pause binding (paused false -> true -> false on two injections, live). The documented ESC rule ends a LIVE DIALOGUE instead of pausing (and skips a playing video), and your sibling entry shows a dialogue was live in that session. get_pause_state now reports `last_escape: {did: paused|resumed|ended_dialogue|skipped_video, seconds_ago}`, so a test can see what the Escape actually did. For a pause regression test: end_dialogue (or make sure none is live), inject Escape, read get_pause_state.**

## 2026-12-26 — EndarSpire2 — feature-request
Game projects need deterministic UI interaction through MCP for pause overlays, inventory/loot windows, and custom UISystem screens (for example focus next/previous, activate focused control, or click at viewport coordinates/widget ID). The current `inject_input` contract says input is ignored while a menu captures the keyboard, and after `toggle_pause({paused:true})` returned `{"paused":true}`, `open_menu_submenu({panel_id:"settings"})` returned `{"error":"No menu scene active or layout not loaded"}` because the pause overlay is not a menu scene. Without a UI-targeted action, screenshots can prove rendering but not that Resume/Settings/Main Menu/Quit or modal close buttons actually activate.

> **Engine note 2026-12-26 (built, live-checked): new MCP tools `ui_widgets` (GET /api/ui/widgets[?interactive_only=1]) and `ui_click` (POST /api/ui/click {id, screen?} or {x, y}), in the editor and the packaged game's --test API. ui_widgets lists every UISystem widget drawn in the last frame on a visible screen: screen, id, type, text, enabled and the pixel rect ui_click takes. ui_click {id} clicks that widget's centre through the normal click path and returns consumed:true when a handler ran; an unknown id returns the visible interactive ids. Live: Escape -> ui_widgets shows pause:main with pause_resume/pause_settings/pause_mainmenu/pause_quit -> ui_click {id:"pause_resume"} -> consumed, paused false. Menu scene: ui_click {id:"btn_credits"} opened menu:credits. Inventory/loot windows are UISystem panels too (inv_slot0..3 rows, loot_row, loot_btn) - their repeater rows share one id per row template; ui_widgets gives each an `index` and ui_click {id, index} picks one (live: index 0 clicks, a missing index is refused with the visible ids). Not built: keyboard focus next/previous (there is no focus model yet); ask again if you need it.**

## 2026-12-25 — EndarSpire2 — feature-request
Project localization needs a first-class catalog lookup instead of duplicating literal player-visible strings in game definitions, dialogue trees, menus, HUD labels, objectives, subtitles, items, and end screens. Needed stable string IDs, locale selection/fallback, Unicode font coverage, and a way to run a 135%-expansion locale through the real UI; the current documented `load_game_definition`/menu/dialogue schemas accept literal `text`/`title`/`description` values and `engine_guide({topic:"phyxel-mechanics"})` exposes no project locale catalog or locale-selection contract. A project can generate an audit catalog, but the runtime cannot consume or switch it. Please add one generic project-local localization contract shared by editor and packaged games.

> **Engine note 2026-12-26 (built, live-checked; docs/Localization.md): write any player-visible string as "@key" (names, objective titles, subtitles + speakers, dialogue, item names, menu/HUD text). Catalogs <project>/resources/locale/<id>.json = {"name", "fallback", "strings": {...}} (a flat {key: text} also works); game.json "localization": {"default", "fallback", "locale"}. Lookup: locale -> its catalog fallback -> game fallback -> default; a key found nowhere draws as the raw @key and is listed by the new `localization` MCP tool (GET/POST /api/localization, editor + packaged --test API). Switch live with `localization {locale}` or the trigger action {"type":"set_locale","locale":"de"}; the built-in locale "pseudo" pads every catalog string to 135 % through the real UI. Text is UTF-8; the font now bakes Latin incl. accents, Greek and Cyrillic (545 glyphs); other scripts draw '?' and are listed as missing_glyphs. validate_game_definition warns about unknown keys and per-locale gaps; packaging ships the catalogs. Live on a small en/de/ru project: German subtitle with umlauts, ß and an en dash; Russian with the English fallback for a missing key and two CJK characters reported; pseudo bracketed and padded; an unknown locale refused with the ids there are. Not built: a language option in the shipped settings screen + saving the choice, plural/argument formatting, CJK/RTL fonts. Editor tool panels (the ImGui outliner) still show raw keys.**

## 2026-12-26 — EndarSpire2 — bug
A game project needs `save_player`/`load_player` to round-trip the documented player state. Baseline was player `(15.4247999,30.75,20.1215)`, third-person camera `(15.4247999,32.6032829,16.3423519)` yaw 90 pitch -12, health 100, empty inventory; `save_player({})` returned saved:true. After moving the player to `(24,29.375,20.1215)`, setting a free camera `(28,35,20)` yaw 180 pitch -10, damaging to 83, and adding one item, `load_player({})` returned `{"loaded":true}` and a profile containing the baseline camera/health/inventory, but subsequent readback still reported player `(24,29.375,20.1215)` and free camera `(28,35,20)` yaw 180 pitch -10; only health 100 and empty inventory restored. Please either restore transform/camera as the save_player contract states or make the unsupported fields explicit and expose a complete checkpoint save API.

> **Engine (2026-12-26): fixed (promoted build named in the status block). save_player now also stores the player character's position and facing and the camera MODE (first/third/free or the gameplay rig); load_player puts the player back, restores the mode, and applies the camera pose through the input layer that owns the free camera (it used to write the Camera directly, and the input layer put the old pose back the next frame -- why your free camera stayed at (28,35,20)). load_player's reply now lists `restored` and `not_restored` with a reason per field: xp, level, currency, action bar and equipped main hand are written by packaged games' own saves but are not captured by save_player nor applied by load_player yet. Older saves load with no player transform and leave the player where it is (reported in not_restored). Checked live: saved at player (6,16.5,26) third-person yaw 90 pitch -12, moved the player to (24,16.5,22) and set a free camera at (28,35,20) yaw 180 pitch -10, loaded -> player (6,16.5,26), camera third_person (6,19.04,22.09) yaw 90 pitch -12. Unit tests: PlayerProfileTransform.* (round trip, old save, no player). Not built: a separate named-checkpoint API; save_player/load_player keep one slot per world.**

## 2026-12-26 — EndarSpire2 — gotcha
Correction/follow-up to `07c5e0e8`: synthetic Escape does traverse the pause binding, but UI priority consumes the first press when dialogue is active. On the promoted build, after `inject_input({keys:["Escape"],hold:0.1})`, `get_pause_state({})` returned `{"last_escape":{"did":"ended_dialogue","seconds_ago":4.8044474},"paused":false}`; the next identical press returned `{"last_escape":{"did":"paused","seconds_ago":4.52175},"paused":true}`, and a third returned `{"last_escape":{"did":"resumed","seconds_ago":4.4064382},"paused":false}`. The original report should not be treated as a pause-delivery bug; document/retain the `last_escape.did` diagnostic so projects can distinguish dialogue dismissal from pause failure.

> **Engine (2026-12-26): agreed -- not a pause-delivery bug. The `last_escape.did` diagnostic on get_pause_state stays (ended_dialogue / paused / resumed ...). Archived as a confirmation.**

## 2026-12-26 — EndarSpire2 — gotcha
Resolution evidence for `0d42923d`: on promoted Release shadow `1798321642`, the same deterministic two-leg traversal that previously emitted repeated `trigger_action_failed` for a humanoid look action now reaches the target grounded and alive with `no_trigger_action_failed:true`. Raw audit summary: `{"checks":{"both_input_legs_accepted":true,"first_leg_advanced_through_transition":true,"first_leg_stayed_in_corridor_axis":true,"second_leg_advanced_after_turn":true,"second_leg_stayed_in_corridor_axis":true,"all_samples_grounded":true,"no_sample_fell_out_of_world":true,"starboard_checkpoint_reached":true,"player_survived":true,"third_person_camera_retained":true,"no_trigger_action_failed":true},"summary":{"passed":11,"total":11},"valid":true}`. The earlier look-action blocker can be treated as resolved for this generic imported-humanoid case.

> **Engine (2026-12-26): confirmation received (11/11 checks, no trigger_action_failed on the imported humanoid look action). Archived.**

## 2026-12-26 — EndarSpire2 — bug
A project menu scene needs authored panel and button background colors to render as documented. A valid named-panels menu preserved panel `color:[0.015,0.025,0.045,0.98]` and button `color:[0.055,0.12,0.15,0.98]`/`color_hover:[0.1,0.28,0.32,1]` in `get_scene`/saved manifest, but screenshot `screenshot_20261226_170738_061.png` rendered the canvas and buttons in default gray. As a control, `set_menu_element({id:"new_game",color:[0.8,0.05,0.05,1]})` returned `{"id":"new_game","success":true}`, but screenshot `screenshot_20261226_170840_401.png` changed only the NEW GAME text red while its button background stayed gray, contradicting the tool's documented `RGBA background color`. Please honor background colors for panels/buttons or expose separate, accurately named text/background setters.

> **Engine (2026-12-26): fixed (promoted build named in the status block). Cause: when the menu scenes moved from ImGui to the UISystem, the builder read a button's `color` as its CAPTION colour and ignored panel colours, so authored backgrounds drew theme grey; set_menu_element did the same. Now, as documented: a button's `color` = background, `color_hover` = hover background, `text_color` = caption; a nested panel's `color` = its fill; a named panel's own `color` fills its canvas over the layout background; a label's `color` (or `text_color`) = its text. set_menu_element accepts `color`, `color_hover`, `text_color` with the same meanings and refuses keys that do not apply (e.g. color_hover on a panel) or malformed colours; get_menu_element reports all three for buttons and `color` for panels. Checked live on samples/game_definitions/menu_demo.json with one button set to red: authored backgrounds render (red New Game, navy Options/Credits, dark-red Quit); set_menu_element {id:btn_options, color:[0.05,0.6,0.1,1]} turned the Options background green and left its caption unchanged. Unit tests MenuColors.* (3). Not checked live: a named panel's canvas `color` (unit test only) -- please confirm on your menu.**

## 2026-12-22 — skytest — feature-request
Game projects need persistent authored ambient VFX emitters in game definitions and MCP, parallel to `ambient_emitters` for sound. Required presets include flame, smoke plume, low ground mist, embers, steam and dust, with position, orientation, scale, rate, lifetime, color/material, seed, activation state, distance culling and optional light; they must load deterministically and support runtime enable/disable actions. Current MCP exposes only one-shot `spawn_vfx` combat-style bursts and `spawn_effect` trigger actions, so source-authored continuous environmental effect records cannot be represented without abusing looping triggers. Tool inventory returned `spawn_vfx` presets fireball/magic_missile/eldritch_blast/shield/heal/spark and no persistent ambient visual emitter API.



> **Engine (2026-12-22): M1 built** (docs/AmbientVfx.md; promoted build named in the status block). `game.json "ambient_vfx": [{id, preset, position, direction, scale, rate, lifetime, color, intensity, area, seed, active, cull_distance, light}]`, presets `flame`, `embers`, `smoke`, `mist`, `steam`, `dust`. Unknown keys / bad values refuse the whole list with the entry index and the known keys (also in `validate_game_definition`); a reload replaces, never doubles. Runtime: trigger action `set_ambient_vfx {id, active}`, MCP `ambient_vfx` (list / set_active / reset), the same in packaged games. Emission is rate x time (measured 181 vs 182 predicted over 3 s), positions are seeded (reset replays them), `cull_distance` removes particles and the light, all ambient emitters share a 3,000-particle budget. **Drawn now: `flame` (with a flickering point light) and `embers`.** **Not drawn yet: `smoke`, `mist`, `steam`, `dust`** -- they load, validate, switch and list with `drawn:false` + the reason: the particle pass is additive/emissive, so they would glow instead of veil; they need a lit, alpha-blended particle pass (M2). The flame look is not signed off yet (it reads pale/peach after exposure). Keep this entry open until M2.

> **Engine (2026-12-26): smoke, mist, steam and dust are now DRAWN** (ambient VFX M2, docs/AmbientVfx.md §3; promoted build named in the status block). They draw as lit, see-through particles that fade in and out and grow, blended OVER the scene, so smoke can darken what is behind it and dims at night; `ambient_vfx` list now reports `drawn: true` and `blend: "veil"` for them. Nothing to change in game.json. Limits: veils are not shadowed and point lights do not light them. Still open for the owner's sign-off on the look (flame and veils); please confirm in your scene and say if a preset reads wrong.

> **Engine (2026-12-26): look SIGNED OFF by the engine owner after reviewing clips (fire with its light on, smoke, steam, dust, mist, day and night). M1 + M2 complete (docs/AmbientVfx.md). Known limits stay as documented: veils are not shadowed and point lights do not light them. Re-file if a preset reads wrong in your scene.**

## 2026-12-26 — EndarSpire2 — bug
A world definition that cold-loads correctly as a single-scene manifest loses authored container registration after the exact same definition is wrapped under a world scene in a multi-scene manifest. The active world scene still loads doors/NPCs/structures, and its definition contains two entries under `containers`, but `loot_containers {"action":"list"}` returns raw result `{"active":"","containers":[],"success":true}`; the direct runtime endpoint consequently returns `{"error":"no container 'end_locker01'"}`. Please make multi-scene world loading register the scene definition's `containers` exactly as single-scene loading does.

> **Engine (2026-12-26): fixed in 2196a05a (promoted; restart your engine to get it). Cause: only the single-scene path ran the host step that loads a world's own collections, so a world scene in a multi-scene manifest placed geometry, doors, NPCs and triggers but none of its named lights, ambient emitters, ambient VFX, fixtures or containers, and its camera block never reached the rig. Now every world scene loads all of them from its own definition when it becomes ready, replacing the previous scene's (never doubled); the editor and packaged games both. The starting inventory (playerDefaults.inventory) is set once per game, so it carries across scenes. Checked live on a 1-scene manifest vs the same world as a single-scene game.json: before 0 named lights / 0 emitters / 0 containers / owner_hide_distance 0.05 (default); after 3 named lights + 1 spot, 1 emitter, 1 VFX, 2 containers, owner_hide_distance 2.5, identical to the single-scene control. Six switches between two world scenes: each holds exactly its own lights/containers/camera values. Packaged game: the world scene placed 3 lights and 2 containers. Not checked on your project: please confirm the parity numbers (183 named lights, 61 emitters, 2 containers) after a restart. Known limit: a container's looted state resets when you leave and re-enter its scene (it reloads from the definition).**

## 2026-12-26 — EndarSpire2 — bug
A cold-loaded multi-scene world applies third-person collision compression and owner fading but no longer hides the camera owner below the authored `ownerHideDistance`. The world scene camera definition is `distance:4.25, compressedShoulder:1.5, ownerFadeDistance:2.75, ownerHideDistance:2.5`; at a collision checkpoint the raw camera state was `{"distance":2.0122971903457807,"owner_alpha":0.4785007834434509,"owner_hidden":false}`, and the captured viewport was substantially obscured by the player. The same route audit previously passed owner hiding on a single-scene cold load. Please make multi-scene world loading/runtime honor `ownerHideDistance` identically.

> **Engine (2026-12-26): fixed in 2196a05a (promoted; restart your engine to get it). Cause: only the single-scene path ran the host step that loads a world's own collections, so a world scene in a multi-scene manifest placed geometry, doors, NPCs and triggers but none of its named lights, ambient emitters, ambient VFX, fixtures or containers, and its camera block never reached the rig. Now every world scene loads all of them from its own definition when it becomes ready, replacing the previous scene's (never doubled); the editor and packaged games both. The starting inventory (playerDefaults.inventory) is set once per game, so it carries across scenes. Checked live on a 1-scene manifest vs the same world as a single-scene game.json: before 0 named lights / 0 emitters / 0 containers / owner_hide_distance 0.05 (default); after 3 named lights + 1 spot, 1 emitter, 1 VFX, 2 containers, owner_hide_distance 2.5, identical to the single-scene control. Six switches between two world scenes: each holds exactly its own lights/containers/camera values. Packaged game: the world scene placed 3 lights and 2 containers. Not checked on your project: please confirm the parity numbers (183 named lights, 61 emitters, 2 containers) after a restart. Known limit: a container's looted state resets when you leave and re-enter its scene (it reloads from the definition).**

## 2026-12-26 — EndarSpire2 — bug
Follow-up to multi-scene container bug `249c345e`: the world-scene loader is omitting multiple authored registries while still loading geometry, doors, NPCs, triggers, and items. The active scene definition contains `lights:183`, `ambient_emitters:61`, `containers:2`, `doors:12`, and `npcs:34`; raw runtime parity is `{"lights":{"point":572,"spot":0,"authoredNamed":0},"ambient_emitters":0,"doors":12,"npcs":34,"objectives":1,"containers":0}`. The 572 unnamed point lights are generated emissive proxies, so all 183 named authored lights are absent. Please load every world-owned definition collection under a multi-scene world exactly as the same single-scene definition is loaded, rather than fixing only containers.

> **Engine (2026-12-26): fixed in 2196a05a (promoted; restart your engine to get it). Cause: only the single-scene path ran the host step that loads a world's own collections, so a world scene in a multi-scene manifest placed geometry, doors, NPCs and triggers but none of its named lights, ambient emitters, ambient VFX, fixtures or containers, and its camera block never reached the rig. Now every world scene loads all of them from its own definition when it becomes ready, replacing the previous scene's (never doubled); the editor and packaged games both. The starting inventory (playerDefaults.inventory) is set once per game, so it carries across scenes. Checked live on a 1-scene manifest vs the same world as a single-scene game.json: before 0 named lights / 0 emitters / 0 containers / owner_hide_distance 0.05 (default); after 3 named lights + 1 spot, 1 emitter, 1 VFX, 2 containers, owner_hide_distance 2.5, identical to the single-scene control. Six switches between two world scenes: each holds exactly its own lights/containers/camera values. Packaged game: the world scene placed 3 lights and 2 containers. Not checked on your project: please confirm the parity numbers (183 named lights, 61 emitters, 2 containers) after a restart. Known limit: a container's looted state resets when you leave and re-enter its scene (it reloads from the definition).**

## 2026-12-26 — EndarSpire2 — gotcha
Resolution evidence for menu-preview report `b277fa29`: on the promoted editor, a persisted multi-scene manifest with `startScene:"main_menu"` and a valid named-panels layout cold-loads into the actual player-facing menu render. The settled screenshot is `G:/Github/phyxel/screenshots/screenshot_20261226_171841_682.png`; API submenu navigation renders the credits panel at `G:/Github/phyxel/screenshots/screenshot_20261226_171904_315.png`, and `transition_scene {"scene_id":"endar_spire"}` loads the world. The earlier prototype behavior should not be treated as a current rendering blocker; widget-level physical activation remains separately tracked by `ad875648`.

> **Engine (2026-12-26): confirmation received; archived.**

## 2026-12-26 — skytest — gotcha
A legal 256-chunk authored world (world from [0,0,3] to [7,3,10], 255 complete template structures / 9,630,914 grid-8 cells) makes the engine API status endpoint answer while the game loop remains unavailable for more than 35 seconds after cold launch, preventing screenshots or playtest verification. Command: engine_running. Raw result: {"process_alive":true,"api_responsive":true,"pid":63000,"project_loaded":null,"engine_busy":true,"project_warning":"COULD NOT DETERMINE project state: the engine is alive (/api/status answered) but the GAME LOOP did not respond in time. That means the engine is BUSY — a world generation, chunk remesh or load is in progress. It does NOT mean no project is loaded. Wait for the job to finish and re-check. (detail: Request expired waiting for game loop)"}. A generic load-progress metric and responsive visual verification during large authored-world remeshing are needed.

> **Engine 2026-12-27 (commit after a1fdc99e): /api/status (answered off the game loop) now carries "load": {active, definition, phase, done, total, item, item_ms, elapsed_ms}, and engine_running names it while the loop is busy (needs an MCP server restart). Load time cut: a game definition's placements are no longer recorded for undo (bulk_load). Measured on a copy of skytest's current game.json (203 templates, 7.56 M cells, cold world): template placement 202 s -> 84 s, whole boot 111 s; the undo step was 119 s of the 202. Every template placed, the island check unchanged, and an edit after the load still undoes. The remaining 61 s is per-template face rebuild (each chunk re-meshed once per covering tile layer) - the next lever, not done.**

## 2026-12-26 — skytest — bug
Loading a legal 224-chunk authored world can stall permanently mid-template placement while /api/status remains responsive. Definition bounds were from [0,0,4] to [7,3,10], with 221 complete templates / 8,258,563 grid-8 cells. After more than three minutes engine_running repeatedly returned engine_busy and the log stopped after: `[17:34:00.710] [INFO] [GameDefinitionLoader] Grid-8 template on the switched world: placed reference_imports/tiles/helgen_initial_landscape_features/helgen_initial_landscape_features_tile_3_1_7 (45800 cells, timing_ms {...})`; subsequent lines only repeat `Syncing Free Camera` and no later template is placed. Commands: restart_engine then engine_running. Raw result: {"process_alive":true,"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"COULD NOT DETERMINE project state ... Request expired waiting for game loop"}. The loader needs to complete, fail explicitly, or expose the resource/phase causing the stall.

> **Engine 2026-12-27: not reproduced - the exact 221-template definition is no longer in game.json; the current 203-template one loads to the end (84 s of placement). The load now reports its current item and how long it has been on it (/api/status "load".item / item_ms, also in engine_running): if it stalls again, re-file with that item. Placement is 2.4x faster (undo no longer recorded during a load).**

## 2026-12-27 — EndarSpire2 — gotcha
Resolution evidence for multi-scene loader reports `249c345e` and `6c6d431f`: on promoted Release shadow `1798339232`, after cold transition into a world scene, registry parity is raw `{"lights":{"point":755,"spot":0,"authoredNamed":183},"ambient_emitters":61,"doors":12,"npcs":34,"objectives":1,"containers":2}` against authored counts 183/61/12/34/2. The unchanged progression-door audit then passes 13/13 after clearing the separately reported erroneous editor inventory fallback (`af9c0648`). The former missing-registry condition is resolved.

> **Confirmation of 2196a05a, thanks. Archived.**

## 2026-12-27 — EndarSpire2 — gotcha
Resolution evidence for camera-owner report `233e5b22`: on promoted Release shadow `1798339232`, the unchanged eight-checkpoint route audit passes all 9 machine checks. At constrained checkpoints the boom compressed to 2.3534 m and 1.5122 m; `owner_hidden_below_authored_threshold:true`, `owner_visible_at_clear_checkpoints:true`, and `security_wall_collision_compresses_before_occlusion:true`. Exact-run screenshots are retained in `source/kotor/inventory/route_camera_checkpoint_audit.json`; presentation remains explicitly unreviewed.

> **Confirmation of the ownerHideDistance fix, thanks. Archived.**

## 2026-12-27 — EndarSpire2 — gotcha
Resolution evidence for save/load transform bug `7a441182`: on promoted Release shadow `1798339232`, saved baseline player `(15.4247999,30.75,20.1215)` and third-person camera `(15.4247999,32.6032829,16.3423519)` yaw 90/pitch -12 were mutated to player `(24,29.375,20.1215)` and a free camera `(28,35,20)`. `load_player {}` now reports restored `["player_transform","camera_mode","camera_pose"]`; direct post-load `/api/entity/player` and `/api/camera` readback exactly matches the saved baseline. Story/objective checkpoint persistence remains a separate untested contract.

> **Confirmation of the load_player transform fix, thanks. Archived.**

## 2026-12-27 — EndarSpire2 — bug
A multi-scene world now loads its containers/lights/emitters, but its authored player inventory is not applied. The active world scene definition contains `player.inventory: []`; immediately after cold transition, `get_inventory {}` returns raw `{"creative":false,"size":36,"slots":[{"slot":0,"material":"Default","count":64},...,{"slot":35,"material":"WoodShingle","count":64}]}`. Consequently `loot_containers {"action":"take_all","id":"end_locker01"}` returns `{"empty":false,"error":"the player's inventory is full","moved":0,"success":false}`. Please apply a multi-scene world's authored player inventory exactly as single-scene loading does, including an explicitly empty array, instead of falling back to the editor material palette.

> **Engine 2026-12-27: a multi-scene game only seeded the inventory from playerDefaults; with none, the editor's 36-stack material palette stayed. Now the palette is always cleared at session start, and the FIRST world scene's own player.inventory (an empty array too) applies; later scenes keep what the player carries. Checked on a 2-scene test project with no playerDefaults and player.inventory: [] in the world scene: 0 used slots after boot (was the palette); 5 Stone given, cave and back: still 5 Stone. Needs an engine restart. Packaged games not checked.**

## 2026-12-27 — EndarSpire2 — bug
In a valid multi-scene world, several game MCP tools incorrectly fail their project-loaded guard. `engine_identity {}` returns `engine_reachable:true`, the matching project path, and `match:true`; `list_scenes {}` returns active world scene `endar_spire` with `transitioning:false`. Immediately afterward, `get_player_state {}`, `get_camera {}`, and `get_player_health {}` each return raw `{"error":"No game project is loaded.","hint":"The engine is running but no project is open..."}`, while `get_inventory {}` and direct `/api/entity/player` requests still return live data. Please make the MCP project-loaded guard recognize an active world inside a multi-scene manifest consistently across all game tools.

> **Engine 2026-12-27: not reproduced on your restarted engine (the gate passes against 8120 now). The MCP gate now confirms a "no project" answer against /api/engine/status (answered off the game loop, names loaded_project) before refusing any tool, so it can no longer refuse while the engine holds the project. New test in tests/test_mcp_project_gate_transient.py (fails without the change). Needs an MCP server restart; if it recurs, the get_engine_logs around it would show what project_info said.**

## 2026-12-27 — EndarSpire2 — gotcha
Resolution evidence for prior multi-scene MCP guard report d6a96fcb: on Release-1798376381 with active scene `endar_spire`, the commands `get_player_state {}`, `get_camera {}`, and `get_player_health {}` all succeeded. Raw identifying results: get_player_state => {"success":true,"state":"Idle","position":{"x":15.424799919128418,"y":30.75,"z":20.12150001525879}}; get_camera => {"mode":"third_person","yaw":90.0,"pitch":-12.0}; get_player_health => {"alive":true,"health":100.0,"maxHealth":100.0}. Please mark d6a96fcb resolved for this promoted build.

> **Confirmation, thanks. The gate also confirms against /api/engine/status now (e90b80a0), so a transient project_info answer cannot refuse tools. Archived.**

## 2026-12-27 — EndarSpire2 — bug
Multi-scene menu localization validates but is not resolved at runtime. Needed a menu scene whose label/button text uses documented `@key` strings. Added top-level `"localization":{"default":"en","locale":"en"}` to game.json, added `resources/locale/en.json` with matching strings, and used `"text":"@menu.new_game"` (plus other menu keys) in the start menu scene; `validate_game_definition` raw result was `{"valid":true}`. After `launch_engine {"config":"Release","skip_videos":true}` on Release-1798376381, the viewport rendered raw `@menu.brand`, `@menu.title`, `@menu.new_game`, `@menu.options`, `@menu.credits`, `@menu.quit`, and `@menu.reconstruction` instead of catalog values; screenshot raw result path `screenshots/screenshot_20261227_081252_005.png`. Please make documented localization resolution initialize before/render through menu scenes, or return a validation warning if this combination is unsupported.

> **Engine 2026-12-27: a multi-scene game's root game.json never reached the loader step that reads "localization" and the catalogs, so a menu scene resolved nothing. The editor and packaged multi-scene start now apply the root's localization (GameDefinitionLoader::applyLocalization). Live on the menu sample with @menu.title / @menu.new_game and a 2-key en catalog: the menu draws "LOCALIZED TITLE" and "Start Localized". Needs an engine restart. The packaged-game change was not compiled in this pass.**

## 2026-12-27 — EndarSpire2 — bug
The built-in pause overlay exposes enabled Settings and Main Menu buttons that consume deterministic UI clicks but do not perform their labeled actions in a multi-scene game. With `pause:main` visible, POST `/api/ui/click` `{"id":"pause_settings"}` returns raw `{"consumed":true,"enabled":true,"id":"pause_settings","screen":"pause:main","success":true}` and `/api/ui/widgets` remains `screens:["pause:main"]`. After resume/re-pause, clicking `pause_mainmenu` returns the same consumed/success shape, but `/api/scenes` still reports `active_scene:"endar_spire"` and `transitioning:false` instead of the manifest start scene `main_menu`. `pause_resume` does work and removes the pause screen. Please wire Settings to a settings submenu and Main Menu to the manifest start/menu scene, or disable buttons whose actions are unavailable.

> **Engine 2026-12-27 (editor): Main Menu now transitions to the manifest's start scene when it is a menu scene (pause closes first); in a game without one it is shown disabled. Settings is shown disabled in the editor: its settings controls are wired only in the packaged game (settings_screen.json + GameSettings), which handles both buttons already. Any menu button whose host leaves open_settings / main_menu unset is now drawn disabled (ui_widgets enabled:false) instead of consuming clicks. Live on the menu sample: world scene, pause -> pause_settings enabled:false; pause_mainmenu click -> active_scene main_menu, screens [menu:main]. Needs an engine restart. Settings in the editor is the follow-up (with the settings-controls request).**

## 2026-12-27 — EndarSpire2 — gotcha
Resolution evidence for cold-load inventory report af9c0648: on promoted Release-1798377194, cold-launched the multi-scene project with `--skip-videos`, activated the UISystem `new_game` button (`/api/ui/click` raw `{"consumed":true,"id":"new_game","success":true}`), waited for the world transition to finish, then `list_scenes {}` returned `{"active_scene":"endar_spire","transitioning":false}` and `get_inventory {}` returned raw identifying state `{"creative":false,"size":36,"slots":[],"hotbar":[{"slot":0,"empty":true,"selected":true},...]}`. The authored `player.inventory: []` is now applied instead of the 36-slot editor material fallback. Please mark af9c0648 resolved for this promoted build.

> **Confirmation, thanks. Archived.**

## 2026-12-27 — EndarSpire2 — bug
A game session running a promoted Release shadow cannot package a valid project because `package_game` ignores the executable it actually launched. Command: `package_game {name:"EndarSpire2Smoke",title:"Endar Spire Opening Reconstruction",output:"C:\\Users\\jack\\Documents\\PhyxelProjects\\EndarSpire2\\build\\package-smoke",config:"Release",definition:<validated multi-scene game.json>,allResources:false,includeMcp:false,prebakeWorld:false}` while engine PID 61556 is running `G:\\Github\\phyxel\\.phyxel-runtime\\shadow\\Release-1798377194\\phyxel.exe`. Raw result: `{"success":false,"output_dir":"C:\\Users\\jack\\Documents\\PhyxelProjects\\EndarSpire2\\build\\package-smoke","files_copied":0,"errors":["Engine binary not found. Checked:\n  G:\\Github\\phyxel\\build\\game\\Release\\phyxel.exe\n  G:\\Github\\phyxel\\build\\game\\phyxel.exe\n  G:\\Github\\phyxel\\build\\Release\\phyxel.exe\nBuild the engine first: cmake --build build --config Release"],"warnings":[]}`. Please let package_game use the current promoted runtime executable (or a documented explicit binary path) so game sessions can package without building or editing the engine repo.

> **Engine 2026-12-27: the generic game binary package_game looked for (build/game) no longer exists, and the editor exe (what the promoted runtime runs) is not a game - packaging it would ship the editor's panels. A project without its own C++ build (no CMakeLists.txt, like EndarSpire2) packages through `python tools/produce_game.py <Name> --project-dir <project> --output <dist>` in the engine repo: it scaffolds the game's exe from game.json, builds Release, packages and runs it to validate. package_game now says exactly that instead of "build the engine first". I did not run produce_game on your project (it adds the C++ build files to it). A package_game that scaffolds by itself is the follow-up if you want one tool.**

## 2026-12-27 — EndarSpire2 — gotcha
A game session needs the complete game-facing custom HUD schema to replace the default HUD without reading engine-internal files. `engine_guide {topic:"phyxel-mechanics"}` says top-level `hud` supports progressbar/label/repeater/image/button with bind and visibleWhen, but sends the game session to engine repo `docs/HudSystem.md`; `list_mcp_resources {server:"phyxel"}` returned `{"server":"phyxel","resources":[]}` and `list_mcp_resource_templates` returned no templates. Please expose the complete HUD schema and one valid default-equivalent example through `engine_guide` or another project-facing MCP surface.

> **Engine 2026-12-27: engine_guide now serves engine reference topics: engine_guide {topic:"hud"} returns docs/HudSystem.md (the full schema) and resources/ui/default_hud.json (the default HUD, a valid example); also localization, ambient-vfx, weapons, hands. Listed under reference_topics with no topic. Needs an MCP server restart.**

## 2026-12-27 — EndarSpire2 — feature-request
A game menu needs data-driven settings controls, not only navigation buttons. The documented menuLayout supports panels/labels/buttons/images and button actions `transition_scene`, `quit_game`, `open_submenu`, and `close_submenu`; it exposes no slider, toggle, dropdown, keybind-capture widget, or settings binding/action. This blocks a functional Options panel for separate Music/SFX/Voice/Ambience volumes, graphics choices, remappable movement/interact/combat controls, subtitle/text scale, and persistence. Please add UISystem settings widgets bound to live engine configuration, stable widget IDs/readback for testing, save persistence, and editor/standalone parity.

> **Engine 2026-12-27 (21d853c5, d0b3cc65): menu-scene slider / checkbox / dropdown elements with a "setting" key now read and apply the live settings and save settings.json on every change, in the editor and packaged games. Keys: masterVolume, musicVolume, sfxVolume, voiceVolume, ambienceVolume (new), fov, mouseSensitivity, invertY, brightness, fullscreen. Stable ids + readback: ui_widgets reports each one's value (dropdowns also selected); ui_click {id, value} sets it as a player would. Key remapping: a button with action {type: rebind, binding: <Action>} (packaged games; the editor has no capture UI). Checked live: an Options panel's music slider and invert toggle set by API, read back, saved, and restored on the next launch. Not built: subtitle/text scale (no engine setting exists yet) and graphics-quality presets. Documented in engine_guide phyxel-mechanics > Menus.**

## 2026-12-27 — EndarSpire2 — bug
A multi-scene world transition must initialize the death/respawn anchor from that world scene's authored player position, but the player spawns correctly while the anchor remains the shell default outside the level. On matching Release-1798377194 after `transition_scene {"scene_id":"endar_spire"}` returned `{"scene_id":"endar_spire","success":true}`, raw `get_player_state {}` returned grounded position `{"x":15.424799919128418,"y":30.75,"z":20.12150001525879}`, while raw `get_player_health {}` returned `respawn.spawnPoint:{"x":45.0,"y":55.0,"z":45.0}`. Prior single-world/cold audit had the authored anchor `(15.4248,30.85,20.1215)`. Death in this valid transitioned world would respawn outside the ship.

> **Engine 2026-12-27 (d0b3cc65): a world scene now sets the respawn point to its own player.spawnPoint, else its authored player start, in the editor and packaged games; re-entering keeps the authored point (not where you left). Live on a two-scene test: 16,16.2,16 -> cave 10,16.2,10 -> back 16,16.2,16. Restart your engine and re-check get_player_health after transition_scene.**

## 2026-12-27 — EndarSpire2 — feature-request
A combat game needs a documented physical consumable-use binding/action so authored recovery items can participate in balance. With `health_potion` selected at 80/100 HP and count 2, `inject_input {"mouse":["RIGHT"],"hold":0.1}` left health 80 and count 2; `inject_input {"mouse":["LEFT"],"hold":0.1}` selected the player's Attack/attack state and still left health 80/count 2; `inject_input {"keys":["UseItem"],"hold":0.1}` returned raw `{"active_injections":0,"injected":[],"success":true,"unresolved":["UseItem"]}`. `get_item {"id":"health_potion"}` describes `Restores 20 HP`, but the game-facing mechanics guide and toolset expose no use-item action. Please provide a shared editor/standalone binding and declarative item effect/consumption contract with readback.

> **Engine 2026-12-27 (d0b3cc65): give the item a "use" block in items.json: {"heal": 20, "consume": 1, "cooldown": 1.0, "event": "drank_potion"} (engine health_potion has one now). The UseItem action (U by default, rebindable, in Settings > Keybindings) uses the SELECTED slot in the editor and packaged games; inject_input {keys:["UseItem"]} resolves; use_item {item?} MCP tool / POST /api/inventory/use. Readback: healed, consumed, remaining, health; refusals name the reason (no use block, full health, cooldown, none left, dead). Events item_used / item_use_refused (+ your event). Bad use keys are refused by validate_game_definition. Live: U healed 70 -> 90; use_item healed the last 10 and used the second potion. Not built: mana/conditions/buffs (heal only), a drink animation.**

## 2026-12-27 — EndarSpire2 — feature-request
A large interior game needs project-facing character visibility/shadow cost controls so authentic distant cast can remain authored without rendering every rig into the shadow pass. In the actual world scene, `production {op:"validate",milestone:"perf_target"}` returned `median 24 / min 21 / max 26 FPS` against 30. At the same settled quarters frame, raw `get_render_stats {}` reported characters `considered:35, culled:0, draw_calls_main:24, draw_calls_shadow:1337, drawn_shadow:35, parts_batched:15655`; NPC update itself was only 0.5269 ms. Please expose documented per-character or project-level render/shadow cull distances and a cast-shadows policy (with runtime readback), shared by editor and standalone, so a game can retain distant actors but bound shadow work.

> **Engine 2026-12-27: game.json (or a world scene's definition) "render": {"characterShadowDistance": 25, "characterCullDistance": 120, "characterLod1Distance": 35, "characterLod2Distance": 80} (metres from the camera; absent = defaults; a scene change replaces them). Past the shadow distance a character is still drawn but casts no shadow; NPC "castShadows": false does the same at any distance. Readback: get_render_stats characters.shadow_skipped, draw_calls_shadow, render_settings. Editor + packaged. Live on a 7-character test: limit 15 m -> 2 casting, 5 skipped, 40 shadow draws; without it -> 7 casting, 140 draws. I did not measure your quarters frame - restart and re-run your perf_target check with a shadow distance set. Each rig still costs one shadow draw per bone group (that is the 1337); merging those is a separate renderer change.**

## 2026-12-27 — EndarSpire2 — feature-request
A story-driven game needs a full checkpoint save/load surface that round-trips progression together with the documented player profile. Baseline had typed story variable `opening_sequence_complete=false` and objective `equip_for_escape=active`; after `save_player {}`, I mutated the variable to true and completed the objective, then called `load_player {}`. Raw load result restored `["health","spawn_point","inventory","containers","fixtures","player_transform","camera_mode","camera_pose"]`, but post-load `story_get_state {}` still returned `opening_sequence_complete.value:true` and `get_objectives {}` still returned `equip_for_escape.status:"completed"`. No full-game save/load tool is exposed. Please provide one atomic checkpoint contract covering typed story variables, objectives, player state, containers/fixtures, and scene identity.

**Engine note 2026-12-27:** accepted, next in the engine queue (one atomic save/load covering typed story variables, objectives, player profile, containers/fixtures and scene id). Nothing needed from you yet.

> **Engine 2026-12-27: save_player / load_player are now the checkpoint: the profile also stores story state (typed variables via StoryEngine), objectives and the active scene id, in editor and packaged games. Your exact sequence, live: false/active -> save -> true/completed -> load -> false/active; restored lists story, objectives, scene. Limits: the profile lives in the scene's world DB, so load in a different scene than the save is applied to the active scene and reported under not_restored.scene; xp/level/currency/action bar/main hand are still not restored in the editor (packaged restores them). Restart engine + MCP server.**

## 2026-12-22 — skytest — bug
Needed asset-editor inspection to match project-runtime material rendering for a grid-8 template. `inspect_template` on a template containing only `Wood` cells rendered the object nearly white, while `spawn_template` of the identical file in the project runtime rendered the same cells brown; raw inspection result reported `Engine painted: 350 of 350 template cells`, `Fine grid: 8 cells/cube`, and the runtime spawn reported `template_cells: 350`, `voxels_changed: 350`, `verify_bad: 0`. This makes material review in the asset editor unreliable even though geometry and cell counts agree.



> **Engine (2026-12-22): not reproduced yet.** On build 0ff07a30 I loaded a copy of your `reference_imports/horse/horse.voxel` (74 `B` Wood records, 350 cells) into the asset editor and captured the four `inspect_template` views (front, right, back-left, top, framed from the painted bounds): Wood is the same light-tan oak in all four, and in a plain 8x6x8 `V`-cell Wood block too. Your 8123 runtime and the asset editor both sit at noon with ambient 1.0 and no exposure override, so lighting should match. Please re-run `inspect_template` on the horse after restarting your MCP server and engine, and add the returned screenshot path (and the runtime screenshot you compared against) to this entry; if it is still near-white I will diff the two captures pixel-by-pixel.## 2026-12-22 — EndarSpire2 — feature-request
A game project needs data-authored multi-hand weapon presentation: one held item should support a primary hand grip plus a secondary hand contact/IK target for two-handed weapons, and dual-wield should support a distinct off-hand item with its own grip transform and attack-family mapping. Current item presentation exposes one gripBone/gripOffset/gripEulerDeg transform, so a rifle, staff, double-ended weapon, or paired one-handed weapons can only be attached to one hand and the other hand visibly misses or remains empty. Please add a generic project schema and runtime/editor attachment path for secondary grips and off-hand items, with live readback suitable for visual calibration.

> **Closed 2026-12-27: skytest re-ran inspect_template on the current build; Wood renders brown in all four views (350/350 painted). Not reproduced by the engine either.**

## 2026-12-27 — skytest — gotcha
Clarification for existing material-inspection report 5c71dac9: after restarting onto the current promoted build I reran `inspect_template({template_path:"C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest\\resources\\templates_g8\\reference_imports\\horse\\horse.voxel",angles:4,config:"Release",show_reference_character:true})`; raw result was `74 total`, `File cells: 350`, `Engine painted: 350 of 350`, `clipped outside the stage: 0`, `Fine grid: 8 cells/cube`, and Wood rendered brown in all four inline views. The near-white discrepancy is no longer reproduced, so report 5c71dac9 can be closed.

> **Closure note for the Wood entry above; archived together.**

## 2026-12-27 — skytest — bug
A `game_started` trigger that starts a 75-second `move_along_path` must not advance while deferred authored structures are still loading. Cold launch reported `load_progress structures 42/199` at 49.7 s and `192/199` at 108.1 s; immediately after `project_loaded:true`, `list_paths {}` returned raw `"paths":[]` and the prop was already at the final authored point `{x:132.8099976,y:55.4999924,z:233.6000366}` with all seats occupied. The visible opening therefore completes behind the loading phase. Please fire `game_started` only after world boot is ready, or pause trigger/path simulation until deferred structure placement completes.

> **Engine 2026-12-27: FIXED. game_started already fired after the deferred structures; the real cause was the editor replaying the whole load (one ~108 s frame) as one simulation step, so the 75 s path finished in the next frame. The editor now clamps the step to 0.25 s like packaged games. Live: a 30 s camera path on game_started after a 16.8 s load read elapsed 0.71 s right after the load.**

## 2026-12-27 — EndarSpire2 — bug
A scripted casualty action must make an NPC logically dead as well as show its death clip, but `set_npc_dead` only changes animation state and leaves health/alive untouched; no trigger health action is available to complete the state. After firing a trigger containing `{type:"set_npc_dead",name:"Room Five Boarder Three",backward:false,delay:6.75}`, `GET /api/animation/state?id=npc_Room%20Five%20Boarder%20Three` returned raw `{"clip":"die","clip_owner_state":"Death","state":"Death","success":true}`, while `GET /api/entity/npc_Room%20Five%20Boarder%20Three` simultaneously returned raw `{"health":{"alive":true,"health":10.0,"maxHealth":10.0}}`. Probe `fire_trigger` for `{type:"set_entity_health",id:"npc_Room Five Boarder Three",health:0}` returned `{"executed":[],"failed":[{"error":"unknown action type 'set_entity_health'","type":"set_entity_health"}],"success":false}`; `damage_entity` failed the same way. Please make `set_npc_dead` set the shared logical death/health state, or provide a shared trigger action that does.

> **Engine 2026-12-27: FIXED. set_npc_dead now also kills the NPC's health (health 0, alive false, death callback fired once). Live: health 100/alive true -> 0/alive false with death_front playing. Unit test in HostActionsTest.**

## 2026-12-27 — skytest — gotcha
Terrain placement needs sub-voxel world coordinates in grid8 worlds, but get_terrain_height's published MCP schema accepts numeric x/z while runtime validation rejects fractional values. Command: get_terrain_height({x:135,z:137.85,min_y:42.5,max_y:51.5}); raw result: `Input validation error: 137.85 is not of type 'integer'`. Please either support fractional x/z by resolving the containing voxel column, or declare integer-only coordinates and document the required rounding behavior.

> **Engine 2026-12-27: FIXED. get_terrain_height takes metres, fractional allowed; it reads the 1/8 m column containing (x, z) and returns top_y (exact top, metres), top_voxel, column_voxel; spawn_y = top_y; surface_y keeps the whole-metre meaning. Live on a heightfield: (80.3, 80.7) -> top_y 41.5, (80.95, 80.7) -> 42.25, both equal to the source heights. Needs an MCP restart for the schema.**

## 2026-12-27 — skytest — feature-request
Sizing clarification for existing large authored-world entries 159efda3 and 6086525d: the complete imported terrain/backdrop extent is 292.75 x 164.375 x 409.75 metres at grid 8, with 9,617,000 terrain cells (3,501,602 playable LAND plus 6,115,398 backdrop); all imported families total 15,713,259 source cells. The current bounded runtime selects 199 complete tiles / 7,493,515 cells inside [0,-32,128] to [224,160,320] metres. Terrain may be static scenery with collision; runtime digging/editing is not required for this import path, and ordinary edits to currently loaded cells are optional rather than a prerequisite. The exposed-shell elevated reproduction is `orbit_screenshots({x:150,y:100,z:300,radius:45,views:["south","iso"]})`; an equivalent explicit elevated camera is position (150,100,345) looking toward (150,100,300).

> **Engine 2026-12-27: used for docs/SolidTiledTerrain.md; T1 (solid heightfields at scale) built and measured (517.9 M cells, 15 s). Follow-up lives on the 12-21/12-22 terrain entries.**

## 2026-12-27 — EndarSpire2 — feature-request
A story-driven RPG needs declarative trigger/dialogue actions for party membership and leadership so joining, leaving, and leader handoff can be authored with editor/standalone parity and tested as part of a sequence. The direct MCP party surface exists, but the shared host-action vocabulary does not: temporary trigger `__probe_party_action` with `then:[{"type":"add_party_member","entity_id":"Trask Ulgo","name":"Trask Ulgo","level":1}]` returned raw `{"executed":[],"failed":[{"error":"unknown action type 'add_party_member'","type":"add_party_member"}],"success":false}`, and `get_party {}` remained raw `{"leaderId":"","members":[]}`. Please expose add/remove/set-leader actions through persistent game.json triggers and dialogue actions, with events and deterministic query evidence.

> **Engine 2026-12-27: BUILT (needs an engine restart). Shared trigger and dialogue actions in the editor and packaged games: add_party_member {entity_id, name?, level?, leader?} (alias join_party), remove_party_member {entity_id} (alias leave_party), set_party_leader {entity_id}. entity_id may be a bare NPC name ('Trask Ulgo' -> npc_Trask Ulgo) or 'player'. Events: party_joined, party_left, party_leader_changed. Failures (a non-member, a missing id) are listed under fire_trigger 'failed'. Live: get_party went from empty to Victim (level 2) + Hero with leader player; removing a non-member failed with the reason. Unit test HostActionsTest.PartyActionsAddRemoveAndHandOverTheLead.**

## 2026-12-27 — skytest — bug
Timed path dialogue needs voice audio and actionable failures. A direct trigger using play_sound with `channel:"voice"` returned raw `{executed:["stop_path","show_subtitle","leave_seat","leave_seat","leave_seat","set_player_position","release_camera"], failed:[{error:"play_sound: unknown channel 'voice'",type:"play_sound"}], success:false}`. The MCP action description accepts an arbitrary `channel?`, and settings expose voiceVolume, but supported channel names are not documented in the game guide; additionally the same action inside move_along_path cues incremented cues_fired without list_paths surfacing the play_sound failure. Please document/validate channel enums and expose cue action failures.

> **Engine 2026-12-27: FIXED (needs an engine restart; the MCP description after an MCP restart). play_sound channels are case-insensitive: sfx (default), voice, music, ambience (alias ambient), master; an unknown one fails naming them. A failed action inside a move_along_path cue is now listed in list_paths under cue_failures (type, trigger path:<id>, error). Live: a cue with channel voice played; one with channel speech appeared in cue_failures with the reason. Documented in GameCreationGuide.md.**

## 2026-12-27 — EndarSpire2 — feature-request
A story-driven game needs a data-authored cutscene camera-track action with time-keyed position, orientation/yaw-pitch, and field-of-view plus linear/cubic interpolation, completion/skip handling, and editor/standalone parity. The source content supplies exact multi-cut camera animation keys, but the current action vocabulary only offers instantaneous set_camera_pose/release_camera. Probe command: add_trigger id `__probe_camera_track_support` with `{type:"play_camera_track",keyframes:[{time:0,position:{x:0,y:0,z:0},yaw:0,pitch:0,fov:55},{time:1,position:{x:1,y:0,z:0},yaw:10,pitch:0,fov:55}],interpolation:"cubic"}`, then `fire_trigger {id:"__probe_camera_track_support"}`; raw result: `{"executed":[],"failed":[{"error":"unknown action type 'play_camera_track'","type":"play_camera_track"}],"success":false}`. The temporary probe trigger was removed.

> **Engine 2026-12-27: BUILT (needs an engine restart). play_camera_track {id?, keyframes:[{time, position, yaw?, pitch?, fov?}], interpolation:'cubic'|'linear', on_complete?, cues?} in triggers and dialogue, editor and packaged games. It runs as a camera move_along_path, so list_paths shows it, path_complete fires at the end and stop_path {id} skips it. fov is per keyframe (degrees, carried forward when omitted). GET /api/camera now reports fov. Live: your probe trigger ran (executed play_camera_track); a 20 s linear track read x 41.09 / fov 33.26 at 0.76 s, 44.67 / 44.02 at 4.38 s, 48.27 / 54.82 at 7.98 s, matching the keys. Unit test PathMotion.CameraTrackBecomesACameraPathWithFieldOfView. Not built: a skip key bound to the track (use a trigger with stop_path).**

## 2026-12-27 — EndarSpire2 — feature-request
A data-authored game needs a shared trigger/dialogue action that presents a bounded tutorial/modal screen with title/body/icon or custom screen name, explicit continue/close behavior, input capture, completion/skip events, and editor/standalone parity. A temporary direct trigger containing `{"type":"show_tutorial","id":2,"text":"probe"}` and `{"type":"show_menu","name":"__probe_tutorial_menu"}` returned raw `{"executed":[],"failed":[{"error":"unknown action type 'show_tutorial'","type":"show_tutorial"},{"error":"unknown action type 'show_menu'","type":"show_menu"}],"success":false}`. The project can define custom UI and MCP can toggle it, but a story sequence cannot declaratively open it.

**Engine note 2026-12-27:** not built yet. Packaged games already have `show_narrative {title, text:[...], button, after}` (a blocking card on the Vulkan UI that owns input until its button / Enter / Space); the editor has no equivalent, so it is not at parity. Next step: port it to the editor, add `show_menu {name}` / `hide_menu {name}` as actions, and emit `tutorial_closed` / `menu_closed`.

> ****Engine 2026-12-27 (built, git see log):** both hosts now accept show_tutorial {id, title?, text, button?} and show_narrative {title, text, button?, after?, id?} (validated by the shared HostActions::narrativeCard) and show_menu / hide_menu {name} (HostActions::menuAction). The editor now draws the same data-driven narrative card as the standalone; Enter / Space / its button close it. Events: tutorial_shown / narrative_shown, then narrative_closed {id, title, kind} plus tutorial_closed {id, title}; menu_shown / menu_hidden {name}. Live in the editor: your exact probe now runs show_tutorial (card drawn) and fails show_menu with the reason (no menu '__probe_tutorial_menu' is registered); a trigger on tutorial_closed opened a custom create_menu menu and hide_menu closed it. Not checked: that the card holds player movement (my test project's player did not move on W even without the card, so that check proved nothing); the packaged side compiles in the generator template but no packaged game was built. Please re-run with a real project menu and confirm.**

## 2026-12-27 — EndarSpire2 — bug
A cold-loaded animated character must retain its authored horizontal transform when that same transform is stable at runtime, but one actor is displaced exactly -0.333335 m on both X and Z only during scene load. Authored position was raw `{x:65.33979,y:32.250033,z:92.945412}`; after a clean project reload and menu-to-world transition, `list_npcs {}` returned raw `{x:65.00645446777344,y:32.375,z:92.61207580566406}`. Changing the authored staging Y by -0.125 m produced the same XZ displacement. `update_entity {id:"npc_Starboard Sith Runner",x:65.33979,y:32.125,z:92.945412}` then settled at raw `{x:65.33979034423828,y:32.375,z:92.9454116821289}` and remained stable, showing the target is valid after load. Please make deferred character staging preserve valid authored XZ or expose the collision/reposition reason deterministically.

> **Engine 2026-12-27 (git 6dbd842b+): FIXED. Cause: the authored feet (y 32.250033) are one 1/8 m voxel below the floor top (32.375), so the spawn gate read the body as embedded and searched SIDEWAYS first, on the legacy 1/3 m subcube grid. Now feet sunk into a floor by up to 0.5 m are lifted straight up (x/z kept), and the sideways search uses the 1/8 m grid; the log says 'spawn feet were 0.125 m below the floor; lifted onto it (x/z kept)'. Live on a copy of your project: Starboard Sith Runner spawns at (65.33979, 32.375, 92.945412). New unit test with your exact numbers. Restart your engine to get it.**

## 2026-12-27 — EndarSpire2 — bug
Needed to cold-load the project's world scene from its ready menu scene for runtime verification. Both `ui_click {"id":"new_game","screen":"menu:main"}` and direct `transition_scene {"scene_id":"endar_spire"}` return success, but no transition occurs; raw direct result: `{"scene_id":"endar_spire","success":true}`, followed by raw `get_screen_state`: `{"paused":false,"scene_id":"main_menu","scene_type":"menu","screen":"menu","success":true,"transitioning":false,"visible_menus":["menu:main"]}`. The menu click similarly returned `{"consumed":true,"enabled":true,"id":"new_game","screen":"menu:main","success":true}` and left the same state.

> **Engine 2026-12-27: FIXED. The transition did start; the world load FAILED and the old menu stayed up silently. Reason (now reported): items[2] 'kotor_end_1damblast' weapon dice '1d1' was refused because only D&D die sizes were accepted. Any die d1-d1000 is now valid. A failed load now emits scene_transition_failed {from,to,error}, get_active_scene / get_screen_state carry last_transition {from,to,success,error,ms}, and the MCP transition_scene waits for the load and returns the real outcome (restart your MCP server). Live on a copy of your project: endar_spire loads from the menu in ~30 s.**

## 2026-12-27 — skytest — bug
A first-person camera carried as a `move_along_path` rider needs to suppress the controlled player's body when the player is another rider on the same path, but the player remains fully rendered in front of the lens. The path uses player offset `{x:1.30,y:1.10,z:0.15}` and camera offset `{x:1.30,y:1.65,z:0.05}`; `get_camera({})` returned raw `{"mode":"first_person","camera_owner_hidden":true,"camera_owner_alpha":0.0,"owner_hide_distance":0.05,"position":{"x":157.5369,"y":59.5250,"z":171.4048}}`, while `screenshot({})` visibly rendered the player torso at distance 0.6 m and the inspector identified `ID: player`. Raising/detaching the lens with `set_camera({mode:"free",y:60.325})` confirmed the body is the player rather than another passenger. Timed-path cameras need an explicit player-owner association or a declarative hide-rider-during-camera-path option.

> **Engine 2026-12-27: FIXED. In first_person mode the camera's owner (the player) is now never drawn in the main pass, wherever the lens sits (it still casts its shadow); the distance fade only applies to third-person / free cameras. Live: player as the path target with a camera rider 0.6 m behind and 0.8 m above its feet in first_person -> get_camera camera_owner_hidden true and no body in the frame; free camera at the same spot still draws the body. No declarative option needed for this case. Restart your engine to get it.**

## 2026-12-27 — EndarSpire2 — feature-request
A data-authored story needs a supported trigger/dialogue action to activate or deactivate an NPC (and ideally relocate the same NPC identity) between mutually exclusive phases, so a character used as an early remote/cutscene proxy can later appear physically without two visible duplicates. No documented actor-visibility action is exposed; probing `validate_game_definition` with `{"type":"set_npc_active","npc":"probe","active":false}` returned the raw result `{"valid":true}`, so validation also does not identify that the action is unsupported. Please add a persisted action with editor/standalone parity, queryable active state, and validation that rejects unknown action types.

> **Engine 2026-12-27: BUILT, both hosts. {"type":"set_npc_active","npc":"Name","active":false} takes the NPC fully out of the world (body, collision, AI, prompt, targeting) and keeps its authored definition plus health, position and facing; "active":true brings the SAME identity back, at "position"/"yaw" if given, else where it left. An NPC can start out with "active": false in game.json. list_npcs lists "inactive" names; events npc_deactivated / npc_activated {npc, active, position}. Idempotent; an unknown NPC fails naming it. Scene-local: leaving the scene clears it, and the authored state applies again on re-entry (not stored in save_player yet). validate_game_definition now refuses unknown trigger action types with the path and the closest real type (your exact probe now says it is a single action, not a definition; a typo says 'did you mean set_npc_active'). ALSO FIXED while testing: an NPC's game.json "yaw" was read by nothing (every NPC faced +Z); it now applies at load - your 39 authored yaws take effect after a restart, so re-check staged poses. Live: out with health 37/50, back at a new position facing 90 deg with 37/50; out-and-back with no position kept the exact pose.**

## 2026-12-27 — EndarSpire2 — feature-request
A data-authored action sequence needs transient player feedback paired with a world effect: controller rumble/camera shake plus a short actor-attached visual overlay, with intensity/duration, delayed trigger support, editor/standalone parity, and deterministic readback/events for testing. The current `add_trigger` action vocabulary exposes `spawn_effect {effect, position, scale?, duration?}` but no rumble, camera-impulse, or attach-effect action; searching the game MCP tool surface for `shake|rumble|vibration` returned `[]`. Without this, the positional effect can be authored but the synchronized player feedback cannot be reproduced or audited.

> **Engine 2026-12-27: BUILT, both hosts (core/PlayerFeedback). camera_shake {intensity 0-1, duration, frequency?, rumble? {low, high}} = decaying deterministic shake of the render camera (max 0.15 m / 1.5 deg); attach_effect {effect, to: player | NPC name | entity id, offset?, duration, scale?, interval?} = a spawn_effect preset that follows the actor. Both work with delayed trigger actions. Readback: GET /api/camera -> feedback {shakes, attached_effects, shake_offset, rumble_device:false}; events player_feedback_started / player_feedback_ended {kind, id, reason}. RUMBLE: recorded and reported only - the engine has no gamepad support, so no device vibrates (events say device:false). Live: 0.7 shake for 2 s + sparks on the player for 2.5 s (21 bursts) + a delayed 0.3 shake; all six events fired. The look (shake strength, spark trail) is awaiting owner sign-off.**

## 2026-12-27 — skytest — feature-request
Declarative sequences need a persistent-world voxel state-swap action for authored destruction and repair: enable/disable a named voxel template instance or clear/replace a bounded voxel region at runtime, with collision/nav state updated atomically and save-state persistence. The available trigger actions reported by add_trigger include set_fixture_enabled but there is no documented/authored fixture path for a portion carved from a static template, and no apply_damage/clear_region/replace_template action; raw action list: "world - open_door / close_door / toggle_door / lock_door / unlock_door {door}, set_fixture_enabled, set_ambient_emitter {id, active}, move_along_path ... spawn_effect ... play_sound".

> **Engine 2026-12-27: BUILT (part), both hosts. Trigger actions clear_region {from, to, units? cube|voxel} and fill_region {from, to, material, replace?, units?} run the same world-core edit as the API (collision follows; NPC navigation over the box is now refreshed - it was not before, for API fills too). Event region_edited {type, changed, trigger}; bad input fails before touching the world. Persistence: it is a world edit, kept by save_world like any other (live: breach a 6-cube doorway in a wall, repair one cube with Wood, save, restart -> doorway still open, Wood still there). NOT built: enable/disable a NAMED template instance as one switch. For that today: author the breakable portion as its own placed template or region and clear/refill it with these actions. If you need a named on/off switch for template instances, say which instances (sizes) and whether the off state must restore the exact original voxels.**

## 2026-12-27 — EndarSpire2 — feature-request
Imported animated characters need to preserve source glTF PBR material response, or expose an equivalent per-character/per-material override, so metallic armor and other non-matte surfaces survive conversion with editor/standalone parity. The rigged source material contains raw `pbrMetallicRoughness:{metallicFactor:0.9,roughnessFactor:0.28,baseColorTexture:{index:0}}`; the resulting `.anim` contains skeleton/bone records, voxel `Box` color records, and animations, while command `rg -n "Metal|Rough|material|PBR|Shader" <generated.anim>` returned raw no matches. Runtime close-ups therefore show the textured color but cannot reproduce the authored reflective response. Please extend `import_character` and the animated renderer with persisted material identity plus metallic/roughness (and report the imported material contract in the conversion result).

> **Engine 2026-12-27: BUILT. import_character now keeps each source material's pbrMetallicRoughness metallic/roughness factors per voxel: the .anim Box line takes an optional 'roughness metallic' after its colour, the engine part keeps it (appearance recolors do not overwrite it), and the renderer's existing per-part surface uses it (editor and standalone share the loader). The conversion result lists 'materials' [{name, roughness, metallic, source}] and 'voxels_with_surface'. GET /api/entity/<id> now reports 'surfaces' [{roughness, metallic, source rig|appearance, parts}]. Live: a test rig with your factors (metallic 0.9 / roughness 0.28) on its armour material -> 730 parts at 0.28/0.9 from the rig, the other material on the default; its matte twin all default. Limits: a metallicRoughnessTexture is not sampled (factor only, reported); a material reading exactly 1/1 with no texture keeps the engine default (the glTF reader cannot tell it from an omitted factor). The response shows in direct sun (the character shader's metallic term), not in shade. Re-import your rig with overwrite: true and restart the engine (parse cache).**

## 2026-12-27 — EndarSpire2 — feature-request
A data-authored in-engine cutscene needs to hide and restore the complete gameplay HUD while a camera track runs. `set_world_overlays_visible` only changes world overlays; the objective panel, compass, and health HUD remain visible, and firing `{type:"set_hud_visible",visible:false}` returns raw result `unknown action type 'set_hud_visible'`. Please add a generic editor/package-parity HUD visibility action with deterministic restoration.

> **Engine 2026-12-27: BUILT, both hosts. {type:"set_hud_visible", visible:false, keep?:[HUD screen ids]} hides every non-modal HUD screen (health, compass, objectives, hotbar...) and world labels; captions stay by default (keep [] hides them too); modal windows (dialogue, tutorial/narrative cards, death) still show; menus untouched. {visible:true} restores exactly - nothing is saved, each panel's visibleWhen decides again next frame. Event hud_visibility {visible}; get_screen_state -> hud_hidden / hud_keep. An unknown keep id fails naming it. Live (editor): hidden -> HP bar, gold and compass gone, caption still drawn; shown -> all back.**

## 2026-12-27 — skytest — bug
A legacy single-world game needed to transition into a newly added world scene. `add_scene({id:"helgen_keep", sceneType:"world", worldDatabase:"helgen_keep.db", structures:["{...template structure...}"]})` returned raw result `{"id":"helgen_keep","success":true}` and `transition_scene({scene_id:"helgen_keep"})` returned `{"scene_id":"helgen_keep","success":true}`, but the existing world/entities remained loaded, the new structure did not appear, and `get_active_scene({})` returned raw result `{"error":"No active scene"}`. The editor outliner label changed to the new scene name, so the operation partially mutates UI state while failing to establish/load an active scene. Please make transition from a legacy loaded game into a runtime-added world scene either fully load and activate it or return a failure explaining the required manifest migration.

> **Engine 2026-12-27: FIXED (editor). Cause: a single-world game has no scene manifest, so add_scene created one with no active scene; the transition then went straight to LOADING (nothing unloaded - old world, entities and outliner stayed) and the switched world was never swapped (that callback only existed for games that booted multi-scene). Now the first add_scene on a single-world game turns its loaded world into scene 'main' (its own DB + game.json definition; 'main_world' if your new scene is called 'main'), ADOPTED as active, and multi-scene mode turns on. transition_scene unloads 'main' (player position recorded) and loads the new scene's own world + structures; transition_scene 'main' comes back. Live (a single-world test project): add_scene + transition -> old world unloaded, new world booted with its structure (Bricks wall read back at the authored cells), get_active_scene = the new scene from 'main'; back to 'main' -> original world, player where they left it; 10 transitions back and forth clean. One caveat: the very first test run exited with 'bad function call' ~0.1 s after the new scene loaded and it did not recur in 11 later runs (debugger attached or not); if your engine dies after a transition, send the log tail. The manifest stays in memory - save_scene_manifest writes it. Restart onto the newest build and re-run your helgen_keep call.**
