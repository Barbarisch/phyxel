---
name: phyxel-mechanics
description: Use when adding gameplay systems to a Phyxel game — player health/respawn, objectives/quests, background music, day/night cycle, combat/equipment, crafting, menus/HUD, and pause. Invoke for "add health / a quest objective / music / a day-night cycle / combat / a menu" tasks.
---

# Gameplay mechanics

Layer these on after the world, characters, and story exist. All are MCP-driven on the live
engine; persist with `save_world` / `save_player`.

## Health & respawn
`set_spawn_point` (where the player respawns), `damage_player` / `heal_player` / `kill_player`
/ `revive_player`, `get_player_health` / `get_respawn_state`. At 0 HP a death overlay + respawn
timer trigger.

## Objectives / quests
`add_objective` (title, description, priority, category), `complete_objective` /
`fail_objective`, `get_objectives`. They appear in the default HUD's **Objectives panel
(top-left)** with `[x]`/`[ ]` markers, priority-sorted; the panel auto-hides when there are none.

## Music
`control_music` with `action`: `add_track` (queue files), `play`, plus Sequential/Shuffle modes
and volume (0.0–1.0). Persists via `save_player`/`load_player`. State: `get_music_state`.

## Day / night
`set_day_night` (time of day, day length, time speed). Dawn 6:00, Day 8:00, Dusk 18:00, Night
20:00; ambient + sun colors animate. `get_day_night`.

## Combat & equipment
`attack` (sphere+cone hit + knockback), `damage_entity` / `heal_entity`, `equip_item` /
`unequip_item` (6 slots), `get_equipment`. Health on any entity: `set_entity_health`.
A player's attack click lands at the clip's hit frame from the swinging hand, with the held item's
`damage`/`reach` (a hit is measured to the target's body, not its feet); knockback is a short shove that settles.
Ranged weapons are items with a `"ranged"` block (travel, `projectileVisible`, `color`/`coreSize`/trail/light,
`impact` and `muzzleFlash` bursts with `count`/`size`/`lifetime`/`speed`/`color`) - see "Ranged weapons" in
`docs/GameCreationGuide.md`.

## Crafting & inventory
`add_recipe` (ingredients → output), `craft_item`; `give_item` / `get_inventory` /
`set_inventory_slot` / `select_hotbar_slot`.
**Using items** (potions etc.): give the item a `"use"` block in items.json,
`{"heal": 20, "consume": 1, "cooldown": 1.0, "event": "drank_potion"}` (all optional; bad keys are
reported by `validate_game_definition`). The player uses the SELECTED slot with the `UseItem`
action (U by default, rebindable); `use_item {item?}` does the same from MCP. Refusals say why (no
use block, full health, cooldown, none left, dead). Events: `item_used` / `item_use_refused`.

## HUD (data-driven UISystem — no ImGui)
The engine ships a **default HUD out of the box** (`resources/ui/default_hud.json`): health bar
(bottom-left), hotbar with item icons (bottom-center), objectives (top-left), the dialogue box,
and the combat HUD — all on the custom-Vulkan `UISystem`. Modules show/hide by live state
(objectives appear only when objectives exist; the combat HUD only during turn-based combat).
**Customize per game** by adding a top-level `"hud"` array to `game.json` (it OVERRIDES the
default): each entry is an anchored panel of widgets — `progressbar` / `label` (supports
`wrapWidth`) / `repeater` (list-driven, e.g. hotbar/objectives) / `image` / `button` — with
`bind` to live state (`player.health`, `combat.turn_order`, `dialogue.text`, …) and `visibleWhen`
gates. Full schema + widgets: the engine's `docs/HudSystem.md`.

## Menus
A **menu scene** (`sceneType:"menu"`) carries a `menuLayout` (1280×720 canvas:
panels/labels/buttons/images; button `action` = `transition_scene` / `quit_game` /
`open_submenu` / `close_submenu`, plus `run_actions` `{"actions":[...]}` / `run_action` `{"action":{...}}`, which run any
trigger action (e.g. `play_video`, `set_story_variable`; shorthand `{"type":"play_video","file":"intro.mpg"}`) in the editor and packaged games; `{{playtime}}` and `{{story.<var>}}` token interpolation in
text). It renders via the UISystem (no ImGui). The live MCP menu tools (`create_menu`,
`add_menu_element`, `set_menu_element`, `show_menu`/`hide_menu`/`toggle_menu`,
`open_menu_submenu`) build UISystem menu screens too.
**Options panels:** `slider` / `checkbox` / `dropdown` elements with a `"setting"` key are bound to the
game's live settings and saved to `settings.json` on every change: `masterVolume`, `musicVolume`,
`sfxVolume`, `voiceVolume`, `ambienceVolume`, `movieVolume` (play_video soundtracks), `fov`, `mouseSensitivity`, `invertY`, `brightness`,
`fullscreen` (slider `min`/`max`; dropdown `options`). `ui_widgets` reads each one's `value`
(dropdowns also `selected`); `ui_click {id, value}` sets it as a player would. Key remapping: a
`button` with `"action": {"type": "rebind", "binding": "<Action>"}` (packaged games).
**Project bitmap fonts:** put an RGBA atlas and its glyph table in `resources/fonts/<name>.png` + `<name>.txi`
and set `"font": "<name>"` on any HUD/menu element, or on a menu panel / HUD panel to use it for everything on it.
The .txi is text: `numchars N`, `fontheight`, `baselineheight`, `texturewidth`, then `upperleftcoords N` and
`lowerrightcoords N`, each followed by N lines `u v z` (0..1; bottom-origin v, as in KOTOR TXI, is detected and
flipped). Glyph i = character code i (Latin-1). Glyphs draw in the atlas colour x the text colour, so a white atlas
takes `textColor`. A missing/malformed font logs one warning and draws in the default font. `"font":"title"` keeps
meaning the title style.
**Save slots (editor + packaged):** `save_player {slot, name}` (or trigger action
`{"type":"save_game","slot":"auto","name":"Autosave"}`) also writes `<project>/saves/<slot>.json` with meta
{name, scene, scene_name, playtime_s, saved_at}. `save_slots` lists them (newest first) or deletes one. Load with
`load_player {slot}`, trigger action `{"type":"load_slot","slot":"<name or index>"}`, or a menu button
`{"type":"load_slot","index":0}` / `{"type":"delete_slot","index":0}`; a slot saved in another scene changes there
first (event save_loaded {slot, scene}). Menu text tokens: `{{save.count}}`, `{{save.<n>.name|scene|scene_name|
playtime|saved_at|slot|exists}}`. A slot holds the player checkpoint (transform, camera, health, inventory, story,
objectives, scene); world voxel edits are shared by all slots.
**Settings-widget skins:** slider `"trackSkin"`, `"fillSkin"`, `"thumbSkin"`, `"thumbSize": [w,h]`,
`"skinSlice": [l,t,r,b]`, `"showValue": false`, `"transparent": true`; checkbox `"skin": {"unchecked","checked",
"disabled"}`, `"boxSize"` (one number: the box is square; `[w, h]` uses w), `"transparent"`, and `"text"` works as its label; dropdown `"skin"` (box) and
`"listSkin"` (open rows). All take `"textColor"` and `"scale"`. Image paths resolve in the project first.
**Label alignment:** `"align"` anchors the text ON `position.x` (center/right); to place text INSIDE a
label's box, as a button centres its caption, give it a `size` and `"textAlign": "left|center|right"` plus
`"verticalAlign": "top|middle|bottom"`.
**Journal (L / ToggleJournal), editor + packaged:** a project HUD screen can bind `journal.entries` (rows:
id, title, detail, category, status, selected, complete), `journal.selectedTitle` / `selectedDetail` /
`selectedCategory` / `selectedStatus`, `journal.anySelected`, `journal.questItems` (inventory items of type
Quest: id, name, detail, count), `journal.sort`, `journal.textMode`, `journal.buttons` (Sort / Text / Close
rows). Repeater buttons act with `actionBind`: `journal.select` (row id), `journal.sort_next`,
`journal.text_mode`, `journal.close`, or `journal.button` (row `action` = close | sort_next | text_mode |
select:<id> | sort:<priority|name|status>). Events: journal_opened / journal_closed / journal_selected /
journal_sorted / journal_text_mode.

**Abilities panel (P / ToggleAbilities):** `spellbook.visible` is 1 while it is open and `spellbook` lists its rows. A project's own Close or toggle button uses `actionBind: "spellbook.close"` or `"spellbook.toggle"` (editor and packaged games).

**Minimap (HUD widget `minimap`):** `{"type":"minimap","size":[136,137],"map":"resources/ui/maps/area.png","mapBounds":[minX,minZ,maxX,maxZ],"radius":30,"frame":"resources/ui/frame.png"}` - north-up, centred on the player with a heading tick; the map image (optional) covers `mapBounds` in world metres (+z = up); markers: hostile / npc NPCs and authored locations (`poi`), colours via `"markerColors": {"hostile": [r,g,b,a]}`; `"background"`, `"playerColor"`, `"markerSize"`. Data: `minimap.player` {x,z,heading}, `minimap.markers` {x,z,kind,label}.

**Dialogue choices by mouse:** the default choice rows are buttons; a project row uses `"actionBind": "dialogue.choose"` inside a repeater bound to `dialogue.choices` (records carry `label`, `text`, `index`); buttons take `"textAlign": "left|center|right"` and `"hoverTextColor"`.

**Voiced lines advance on their own:** `"advanceAfterAudio": true` on a dialogue tree moves each voiced line without choices on 0.4 s after its clip ends (a clip that fails: the node `duration`, else a reading time); a node `"autoAdvance": false` keeps waiting.

**Looted items not held:** game.json root `"holdAcquiredItems": false` keeps new items out of the empty selected hotbar slot, so picking up or looting a weapon does not put it in the player's hand (default true).

**Live 3D character preview (character creation, party screens).** Give a menu (or HUD) `image` a `"preview"` object
and it shows an animated, turnable character drawn off the world:
`{"type":"image","id":"pc_preview","position":[x,y],"size":[w,h],"preview":{"anim":"resources/animated_characters/hero.anim","clip":"idle","yaw":0}}`.
Optional keys: `pitch` (5), `fov` (30), `zoom` (1), `spin` (deg/s), `speed` (clip rate), `light` [x,y,z],
`background` [r,g,b,a] (transparent by default), `resolution` [w,h] (256x384). Yaw 0 shows the face. Change it from a
button with `run_actions` `[{"type":"set_character_preview","id":"pc_preview","anim"?,"clip"?,"yaw"?}]`, and carry the
choice into the next scene with `set_story_variable` in the same list. A bad rig or value fails the action and keeps the
old preview. Readback: `GET /api/ui/previews` (rig, clip, clips available, yaw, boxes, draw ms). The character is
flat-lit voxel boxes from its rig (no textures or shadows), redrawn up to 30 times a second (~2 ms for 1,000 boxes).

## Pause
ESC toggles pause (freezes sim + shows menu); `toggle_pause` / `get_pause_state` (its `last_escape` says
what the last Escape did - a live dialogue is ended instead of pausing). Drive any UISystem screen with
`ui_widgets` (what is drawn, with ids and rects) + `ui_click {id}`.

## Localization (docs/Localization.md)
Write any player-visible string as `"@key"` (names, objective titles, subtitles, dialogue lines, menu and
HUD text, item names). Catalogs: `<project>/resources/locale/<id>.json` =
`{"name": "Deutsch", "fallback": "en", "strings": {"menu.new": "Neues Spiel"}}`. `game.json`:
`"localization": {"default": "en", "locale": "de"}`. Lookup order: locale -> its catalog fallback -> game
fallback -> default; a key nowhere stays visible as `@key`. `"@@x"` is a literal `@x`; `"@a.b"` inside other
text is replaced only when a catalog has it. Switch live with the `localization` MCP tool or the trigger
action `{"type":"set_locale","locale":"de"}`; `localization {locale:"pseudo"}` pads every catalog string to
135 % to test layouts. `validate_game_definition` warns about unknown keys and per-locale gaps. The font draws
Latin (incl. accents), Greek and Cyrillic; other scripts (CJK, Arabic) show `?` and are listed as
`missing_glyphs`. Packaging ships the catalogs.

> A standalone game also has a D&D RPG layer (dice, ability scores, classes, spells,
> conditions, currency, rest, world clock) — see the `resources/rpg/` data + the rpg MCP tools
> if the game needs tabletop rules.
