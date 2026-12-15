# Game-Dev Workflow — Claude Code per-project sessions

> Status: **IMPLEMENTED** (CLI + plugin + feedback loop all built; phased roadmap below is done).
> Architecture for using Claude Code as the game-development front-end for Phyxel: start a session
> in a game project directory and it already knows how to drive the engine, auto-launches the right
> instance, carries the standard game-dev procedures, and feeds lessons/requests back to engine
> development. **New machine / new contributor: do the "Per-machine setup" runbook below ONCE — if
> it's skipped, `.mcp.json`→`phyxel-mcp` and the `phyxel up` hook silently fail and sessions fall
> back to manual launches on port 8090 (collisions).**

## Per-machine setup (one-time, repeatable — do this on every machine)

```sh
# 1. Install the CLI (exposes the `phyxel` and `phyxel-mcp` console scripts on PATH).
pip install -e <engine-repo>/tools/phyxel-cli
# 2. Tell it where the engine lives on THIS machine (writes ~/.config|%APPDATA%\phyxel\config.json).
phyxel init --home <engine-repo>
# 3. Verify (engine_home valid, mcp server + engine bin resolved).
phyxel where
```
Then, in Claude Code (one-time): `/plugin marketplace add <engine-repo>` →
`/plugin install phyxel-gamedev@phyxel` (loads the `phyxel-*` skills + `/feedback` + the
SessionStart `phyxel up` hook). Verify with `/help`.

**Per project:** `phyxel new <name>` (minimal data project) or `phyxel link <dir>` to retrofit an
existing one; `tools/create_project.py` (full C++ project) auto-runs `phyxel link` for you. Each
project gets its own committed port (`.phyxel/config.json`) + path-free `.mcp.json` + `CLAUDE.md`,
so a Claude session opened in the folder drives that project's own engine instance.

## Goal

```
cd C:\Users\jack\Documents\PhyxelProjects\CharacterTestbed
claude        # <- session already knows Phyxel, engine auto-starts on this project's port
```

A session opened in a game project dir should, with zero manual setup:
1. Have the **Phyxel MCP** wired to *this* project's engine instance.
2. **Auto-launch** that engine (with the project loaded) if it isn't already running.
3. Carry the **standard game-dev knowledge** (characters, scenes, menus, assets, dialogue/
   story, playtest/build/package) — distinct from engine-*internals* context.
4. **Log lessons-learned / feature-requests** to a place engine-dev sessions consume.

Most of the heavy lifting already exists: the engine, the MCP server (large tool surface),
`tools/create_project.py`, and the guides. This is the **Claude-facing layer** on top.

## Decisions (locked 2026-06-06)

- **Cross-platform / cross-machine is a hard requirement** (Windows + Linux at least). This
  drives everything: **committed files contain ZERO absolute paths and ZERO OS assumptions;**
  all machine/OS specifics live behind a single per-machine indirection (the `phyxel` CLI +
  per-machine config). See "Portability" below.
- **Packaging:** a **Claude Code plugin committed in the engine repo** (`phyxel-gamedev`).
  Versioned with the engine, travels via git, one update updates all projects, no per-project
  duplication. Per-project files just *activate* it.
- **Ports:** **explicit per-project**, assigned at scaffold time (next free port, reserving
  8090 for the dev/editor default), stored as a plain integer in the project's committed
  `.phyxel/config.json` — portable as-is.
- **Feedback:** **`/feedback` command + log-as-you-go** (a CLAUDE.md instruction to record
  gotchas/requests as they arise) into a git-tracked inbox. No transcript auto-scraping.

## Portability (the load-bearing design choice)

Isolate all variability behind **one per-machine indirection point** so the committed surface
is identical on every machine/OS:

- **A small pip-installable `phyxel` CLI** (Python, `tools/phyxel-cli`) exposing console scripts
  `phyxel` and `phyxel-mcp`. Python + console scripts are the most reliably cross-platform
  option and dodge every path/interpreter trap (`python` vs `python3` handled by the shim;
  `phyxel-mcp.exe` shim auto-created on Windows).
- **One-time per machine:** `pip install -e <engine>/tools/phyxel-cli` + `phyxel init` records
  the engine location in an OS-appropriate user-config dir (`~/.config/phyxel/` on Linux/macOS,
  `%APPDATA%\phyxel\` on Windows) or honors a `PHYXEL_HOME` env var. **This is the only place
  that knows machine-specific paths.**
- The CLI owns every OS branch: engine binary name (`phyxel.exe` vs `phyxel`), detached-process
  spawn, path joining, build invocation.
- **Committed project files are path-free:** `.mcp.json` → `{"command": "phyxel-mcp"}` (project
  defaults to cwd, port read from `.phyxel/config.json`); SessionStart hook → `phyxel up`;
  `CLAUDE.md` → prose only.
- Lighter fallback (if we skip the CLI): `${PHYXEL_HOME}` env-var expansion in `.mcp.json`
  (Claude Code supports `${VAR}`), but the hook still hand-handles `python`/OS branches — the
  CLI is preferred for true multi-OS.

> **Dependency / likely out of initial scope:** actually *running* on Linux needs the **engine
> itself to build+run on Linux** (today: MSVC + PowerShell build, Windows `phyxel.exe`; Vulkan
> is portable in principle but the toolchain isn't proven there). The tooling above is designed
> OS-agnostic so it's ready when that port lands; the engine Linux build is tracked separately.

## Architecture

### 0. `phyxel` CLI + per-machine config (portability primitive)
See "Portability" above. A pip-installable `tools/phyxel-cli` exposing `phyxel` / `phyxel-mcp`
console scripts; `phyxel init` records engine location per machine. Every later piece routes
through it so committed files stay path-free. Build first.

### 1. Multi-instance ports (engine change)
Today `EngineAPIServer` and `scripts/mcp/phyxel_mcp_server.py` are hardwired to
`localhost:8090`. Changes:
- `phyxel[.exe] --port <N>` → `EngineAPIServer` binds `<N>` (default **8090** for back-compat).
  *(Already implemented: `main.cpp` parses `--port` → `setApiPortOverride` → the server.)*
- MCP server (`phyxel-mcp`) reads the port from the project's `.phyxel/config.json` (and project
  dir = cwd), exports `PHYXEL_API_PORT`; `phyxel_mcp_server.py` builds its target URL from it
  (or `PHYXEL_API_URL` full override). Engine location comes from the per-machine config.
- Result: N projects → N engines on N ports → N MCP servers, each pinned to its own engine.

### 2. Per-project bootstrap (`phyxel new` / extend `create_project.py`)
Scaffold (and a `phyxel link`/retrofit command for existing projects) writes, into the project
dir, files that are **path-free and OS-agnostic**:
- **`.mcp.json`** — bare command, no paths:
  ```json
  { "mcpServers": { "phyxel": { "command": "phyxel-mcp" } } }
  ```
  Claude Code auto-loads it from the project root (one-time approval); runs it with cwd = project
  root, so `phyxel-mcp` infers the project; it reads the port from `.phyxel/config.json`.
- **`.phyxel/config.json`** — committed, portable: `{ "apiPort": 8091 }` (+ any project-level
  knobs). Just data, no paths.
- **`CLAUDE.md`** — a *short* game-dev project file: "You're developing a Phyxel game. Engine MCP
  = `phyxel`. Standard workflow → use the phyxel-gamedev skills. Log feedback with `/feedback`."
  **Intentionally separate** from the engine repo's CLAUDE.md (engine internals — wrong audience).

### 3. Game-dev knowledge as plugin skills
Author from the existing guides (`GameCreationGuide.md`, scene/menu docs, the MCP tool list)
as model-invoked **skills** bundled in the plugin (shared by all projects):
- `phyxel-characters` — animated characters, NPCs, dialogue, story arcs.
- `phyxel-scenes` — multi-scene games, transitions, world generation.
- `phyxel-menus` — menus / UI.
- `phyxel-assets` — object templates + Meshy model import (planned) + placement.
- `phyxel-playtest` — the build → launch → screenshot → iterate loop (+ engine lifecycle rules).
- `phyxel-package` — build_game / run_game / package_game.

### 4. Auto-launch (SessionStart hook in the plugin)
The hook command is just **`phyxel up`** (portable — no script paths). The CLI reads the
project's port (`.phyxel/config.json`) → HTTP-pings `/api/status` → if dead, launches the
engine (OS-aware binary, from the per-machine engine location) **detached** with `--project
<cwd> --port <port>` + writes `<project>/.phyxel/engine.pid`. Idempotent (no-op if up).

### 5. Feedback loop
- **`/feedback <text>`** (plugin command, available in game-dev sessions): appends a
  structured entry to the engine repo's inbox — `docs/feedback/inbox.md`:
  ```
  ## 2026-06-06 — CharacterTestbed — feature-request
  <what was needed / what was learned>
  ```
  Types: `bug | gotcha | feature-request`. The project CLAUDE.md also instructs Claude to
  log as-it-goes (same discipline as the memory system).
- **`/triage-feedback`** (engine-dev side): reads the inbox, groups + summarizes, folds items
  into `AgentContext.md`'s roadmap, archives handled entries to `docs/feedback/archive.md`.
- The inbox lives **next to `AgentContext.md`/`docs/`**, exactly where engine-dev Claude
  already looks — closing the loop between the two worlds.

## Plugin layout (in the engine repo)
```
phyxel/
  tools/phyxel-cli/          # pip-installable: `phyxel`, `phyxel-mcp` console scripts
    pyproject.toml           # entry_points + deps (cross-platform)
    phyxel_cli/  __init__.py, cli.py (init/new/link; up=Phase4), mcp.py, paths.py, scaffold.py
  .claude-plugin/
    marketplace.json         # marketplace listing the plugin (install entry point)
  tools/phyxel-gamedev/      # the plugin itself
    .claude-plugin/plugin.json
    skills/  phyxel-playtest/SKILL.md, phyxel-world/, phyxel-characters/, phyxel-assets/,
             phyxel-mechanics/, phyxel-package/
    commands/  feedback.md, triage-feedback.md   # Phase 5
    hooks/  hooks.json  (SessionStart -> `phyxel up`)   # Phase 4
  docs/feedback/  inbox.md, archive.md   # Phase 5
```
Install (per machine): `/plugin marketplace add <repo>` then `/plugin install phyxel-gamedev@phyxel`.
Per machine (one-time): `pip install -e tools/phyxel-cli`, `phyxel init`, install the plugin
via `/plugin`. Per project: `phyxel new <name>` (or `phyxel link` to retrofit) writes the
path-free `.mcp.json` + `.phyxel/config.json` + `CLAUDE.md`.

## Phased roadmap
0. **CLI + per-machine config:** `tools/phyxel-cli` (`phyxel init`, resolves engine location
   per machine/OS). The portability primitive — build first.
1. **Ports:** engine `--port` (already exists) reports the real bound port; `phyxel-mcp` reads
   port from `.phyxel/config.json` and `phyxel_mcp_server.py` honors `PHYXEL_API_PORT`.
2. **Scaffold:** `phyxel new` / extend `create_project.py` — emit path-free `.mcp.json` +
   `.phyxel/config.json` (free port) + game-dev `CLAUDE.md`; `phyxel link` retrofits existing
   projects (e.g. CharacterTestbed).
3. **Skills:** author the `phyxel-*` skill set from the existing guides.
4. **Auto-launch:** SessionStart hook → `phyxel up`.
5. **Feedback:** `/feedback` + `/triage-feedback` + `docs/feedback/`.

Each phase is independently useful; 0+1 unblock everything.

## Open wrinkles / risks
- **Engine on Linux** (the real gate to actually using this off-Windows): MSVC + PowerShell
  build + Windows `phyxel.exe` today; Vulkan portable in principle. Tracked separately; tooling
  is OS-agnostic so it's ready when the port lands.
- **Per-machine setup is manual** (pip install + `phyxel init` + `/plugin`) — not automatic from
  a clone. Document a one-liner in the engine README.
- **Port exhaustion / stale pidfiles:** `phyxel up` must verify liveness (ping), not trust the pidfile.
- **Audit hardcoded `8090`** across docs/tools/MCP before parameterizing.
- **Claude Code MCP cwd assumption:** confirm project-scoped MCP servers run with cwd = project
  root (so `phyxel-mcp` can infer the project); fall back to a `--project` arg if not.

## Interface v2 (2026-12-12, branch `feat/mcp-interface-v2`)

Goal: many games on one machine, one engine-dev session, Claude **or Codex** sessions in each
game folder driving their own engine over MCP. Model kept: **one engine process per project**
(the engine holds one loaded world; a shared editor would serialize sessions and swap worlds
under them).

Survey that motivated it (real machine, 2026-12-12): 34 linked projects; port 8106 shared by 9
(CityBench + copies), 8109 by 3, 8113 by 2 - copying a folder copies `.phyxel/config.json`,
and the MCP server only checked that *a* project was loaded, so a copy's session edited the
source's world. No project had Codex wiring. 307 hand-written MCP tools over 439 C++ routes.

Steps:
1. **Project identity** - DONE. `phyxel-mcp` pins the server to its project
   (`PHYXEL_PROJECT`, linked projects only); every engine-touching tool compares it with
   `GET /api/engine/status` `loaded_project` and refuses on mismatch
   (`scripts/mcp/engine_identity.py`; the `engine_identity` MCP tool reports it;
   `PHYXEL_ALLOW_FOREIGN_ENGINE=1` overrides). The per-machine registry gains `port_owners`;
   `claim_project_port` (run by `phyxel-mcp` / `up` / `link`) re-ports a copy whose port a live
   project owns; `phyxel up` refuses a port held by another project's engine; `phyxel doctor
   [--fix]` reports/separates collisions. `launch_engine` defaults `--project` to the pinned
   project. Tests: `tests/test_phyxel_project_identity.py` (16; 8 fail on the pre-fix code -
   the copy kept port 8091, the old server returned the other project's entities). Live: two
   real Release engines; the copy's session was refused, then re-ported 8091->8092 with its
   own engine, and each session matched only its own engine.
2. **Toolsets** - DONE (safety), context gap open. `scripts/mcp/toolsets.py`:
   `PHYXEL_TOOLSET=game|all` (`engine` = `all`; unknown = `all`). `phyxel-mcp` sets `game` for
   linked projects (`"toolset"` in `.phyxel/config.json` overrides); the unpinned engine-repo
   session gets `all`. `game` hides 32 tools: engine build, engine-global resource edits
   (materials/atlas), the shared-log clear, water/physics internals, animation-pipeline and
   interaction-editor authoring, bestiary/test rigs. Hidden tools are refused at call time,
   not just unlisted. Red run on the old code: a `game` session's `build_project` really
   started a CMake build of the engine repo. Tests: `tests/test_phyxel_toolsets.py` (incl. a
   drift guard that every hidden name still exists).
   **Gap:** 276 tools / 179 KB of schema in `game` vs 308 / 199 KB - ~45k tokens for a client
   that loads every schema up front. Real reduction needs a small core set + a discovery tool
   (`find_tools` returning schemas on demand) or the step-5 manifest; measure Codex first.
3. **Codex parity** - DONE (unit + server level; first real Codex session still to confirm).
   `phyxel link` also writes `AGENTS.md` (agent-neutral instructions) and
   `.codex/config.toml` (`[mcp_servers.phyxel] command = "phyxel-mcp"`; appended to an
   existing file, never clobbered). Codex 0.164 loads it - verified with `codex mcp list` -
   **only for trusted folders** (Codex asks the first time it opens one). Agent-neutral MCP
   tools: `engine_guide` serves the plugin skills (one source of truth for Claude and Codex),
   `engine_feedback` appends to `docs/feedback/inbox.md` in the existing format (so
   `/triage-feedback` is unchanged), `engine_feedback_status` derives open / triaged /
   resolved (+ the resolution note) from inbox + archive (`scripts/mcp/feedback_inbox.py`).
   `phyxel-mcp` uses the nearest enclosing linked project, so a session started in a
   sub-folder still pins correctly. Tests: `tests/test_phyxel_agent_parity.py` (7; 6 fail on
   the step-2 code). **Unverified:** that Codex starts stdio MCP servers in the session cwd
   (`codex mcp list` shows Cwd `-`); check with `engine_identity` (`pinned: true`) in the
   first real Codex game session.
4. **Stable engine for games** - DONE. `phyxel promote [--config Release]` (engine session,
   when a build is good) copies `build/editor/<cfg>/` exe + DLLs to
   `<engine_home>/.phyxel-runtime/<stamp>/` and points `current.json` at it; keeps 3, never
   prunes the current or a running one. `phyxel up` and a game session's `launch_engine` run
   the promoted copy (pass `config` to run a build output); with nothing promoted, behaviour
   is unchanged. Games pick up a new engine when they restart. `phyxel promote --status` /
   `phyxel where` show what games run. Warns when no `python3*.dll` sits beside the exe.
   Scope: the binary only - shaders/resources are still read from the engine home (cwd), so
   a resource change reaches games on their next launch. Tests:
   `tests/test_phyxel_runtime.py` (7; control reproduces the Windows exe lock with a running
   stand-in, promoted run lets the "linker" overwrite). Live: a real `phyxel.exe` promoted
   out of its build tree booted a project (cwd = engine repo) and the build output was
   overwritten while it ran. Motivating sighting 2026-12-12: another session's engine had to
   be stopped and relaunched around a 14:49 relink of `G:\Github\phyxel`'s Release exe.
   **Engine-dev habit:** after a build that games should get, run `phyxel promote`.
5. **Engine-published tool manifest** (later) - `/api/tools` (route + JSON schema) generates
   the MCP tools, ending Python/C++ drift.

Found along the way (not yet fixed):
- All engine instances append to ONE `phyxel.log` in the engine home, and `get_engine_logs`
  reads that file - with two engines up, a session can read the other engine's log. Needs a
  per-instance log (e.g. `<project>/.phyxel/engine.log`).
- `projectDir_` is stored verbatim from `--project` (not absolutized); the identity check
  resolves a relative path against the engine's cwd, but the engine should store it absolute.
- Editor builds without `python312.dll` beside them exit at load with no log (inbox
  2026-12-05); a `phyxel up` launch then just looks like "never came up".
- The per-machine `engine_home` names ONE checkout (here `G:\Github\phyxel`); game sessions
  use its binary and MCP server regardless of which checkout the engine-dev session is in.

