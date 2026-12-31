---
name: phyxel-playtest
description: Use whenever building, launching, running, or iterating a Phyxel game — the engine lifecycle (launch/stop/restart and polling readiness), the build→launch→act→screenshot verify loop, and the critical project-vs-editor mode rule. Invoke at the start of any game-dev task that touches the running engine.
---

# Playtesting a Phyxel game (engine lifecycle + verify loop)

You drive the engine through the **`phyxel` MCP server**, which is already wired to THIS
project's own engine instance on its dedicated port (from `.phyxel/config.json`).

## Project vs editor mode — the #1 gotcha
The engine auto-launches for this project in **project mode** (`--project <this dir>`), so
`save_world` and all edits target **this project's** `worlds/default.db` and `game.json`.
Never drive a bare editor-mode engine for game work — changes would go to the engine's own
world, not the game.

## Lifecycle (always in this order)
1. `engine_running` — check first. If `process_alive` is false, the SessionStart hook should
   have launched it; otherwise `launch_engine`. (Or `phyxel up` from a shell.)
2. Poll `engine_running` until `api_responsive: true` before issuing commands.
3. **`stop_engine` before any rebuild** — the linker cannot overwrite a running `phyxel.exe`.
4. `build_project` → `launch_engine` again after a rebuild. For a long/full build, use
   `build_project` with `background: true` and poll `build_status` until it reports done, then launch.
5. `restart_engine` for a clean reload.

## Verify by RUNNING, never just "it loaded"
After any change, confirm at runtime: trigger the scenario, then `screenshot` (or
`get_visual_diagnostic`) and `get_engine_logs`. "The definition loaded" is not verification —
look at the result.

## Acceptance: prove the player route, not the state

Setting state through the API (fire a trigger, start a dialogue, give an item) proves the state can exist, not that a player can reach it. `run_acceptance` cold-restarts the engine at the start scene and runs a scenario that may only click/hover UI, inject input, wait/assert on GET state and on the event stream (ordered, with deadlines) and take named screenshots; any other step is FORBIDDEN and fails the run. It writes `<project>/acceptance/<name>-<time>/result.json` (every request + raw response, the event transcript, screenshots). Example step list: `[{"input":{"keys":["E"]}}, {"wait":{"get":"/api/dialogue/state","path":"state","equals":"choice_selection","timeout":8}}, {"click":{"screen":"hud_dialogue","id":"..."}}, {"events":{"types":["dialogue_choice"],"timeout":3}}, {"screenshot":"after"}]`. For CI against a packaged game: `python scripts/mcp/acceptance_runner.py scenario.json --url http://127.0.0.1:PORT --launch Game.exe --test PORT` (exit 0 = pass).

## Picking up new engine tools without a restart

After the engine repo is updated, `reload_mcp_tools` reloads this session's MCP server code in place (connection, engine and background jobs kept) and announces the new tool list. If a tool still looks old, the owner can use `/mcp` -> Reconnect.

## Tight iteration loop
`load_game_definition` (or individual edits) → `screenshot` → adjust → repeat. Use
`set_camera` to frame what you're checking (overview: 30–50 units out, pitch −25° to −35°).
`create_snapshot` before risky edits; `restore_snapshot` to revert.

## Diagnostics work in any mode
`screenshot`, `get_engine_logs`, `get_render_stats`, `engine_running` work even with no
project/world loaded — handy when debugging a launch.

See `docs/GameCreationGuide.md` for the full workflow.
