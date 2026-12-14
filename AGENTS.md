# Phyxel agent workflow

Phyxel is a C++17/Vulkan engine with a standalone-game SDK and a local MCP
bridge. The production outcome is a playable packaged executable, not merely a
valid `game.json` or a successful editor preview.

## Build and test

- Use the Phyxel MCP `build_project` tool for engine builds. From a shell-only
  agent, `python tools/call_phyxel_mcp.py build_project` invokes that same tool.
- Run focused Python contracts with `python -m pytest tests/<test>.py -q`.
- Never claim a game is finished until its standalone executable passes
  `tools/smoke_test_standalone.py`: boot, rendered chunks/faces, menu-to-gameplay,
  injected movement, and orderly shutdown.
- Preserve unrelated work in this repository. Do not reset or overwrite a dirty
  worktree.

## Interactive editor transaction contract

User-directed visual iteration is transactional. A critique of one room,
fixture, wall, ceiling, object, or visible area authorizes changes only inside
that target. It does not authorize regenerating the project, rerunning a
whole-level importer, swapping every room template, changing global lighting or
sky, or rebuilding accepted content.

For every editor mutation:

1. Read and retain the user's current camera pose.
2. Identify the smallest affected voxel bounds and owning room/object.
3. Create a named snapshot of those exact bounds before editing. If the edit
   cannot fit safely in a snapshot, split it or ask before proceeding.
4. Perform one logical change only. Do not combine cleanup, redesign, lighting,
   and unrelated fixes in one transaction.
5. Restore the exact camera pose and show the result from that view.
6. Leave the change unsaved while awaiting review. Report the snapshot name,
   bounds, and changed-voxel count.
7. Save the world only after the user explicitly accepts the preview. If the
   user rejects it or says undo, restore the named snapshot immediately and
   verify from the same camera.

Never consume or overwrite the only rollback point. Named editor snapshots are
memory-resident, so before an explicitly approved broad operation also make a
recoverable copy of the project world database. Test importer-wide or global
changes in a scratch project; promote them to the working project only after a
separate visual approval.

## Global structural invariant contract

A request for a level-wide structural property is not a local visual critique.
Examples include one ceiling per room, a sealed spacecraft hull, no duplicate
surfaces, and no wall voxels beyond the retained hull. Before a broad
structural write:

1. Audit every authoritative template and every room join. Report the defect
   count and predicted voxel delta.
2. Express the request as executable postconditions. For a single-ceiling
   spacecraft these include zero redundant caps, zero wall voxels above the
   retained ceiling, one ceiling plane per room, zero stacked world-space
   ceiling columns across overlapping rooms, and zero unsealed join cells.
3. Fix both the source generator and the existing project templates so a
   reload or regeneration cannot restore the defect.
4. Stop the editor, make a complete recoverable project backup, and run the
   transform in dry-run mode before applying it.
5. Cold-reload the project, rerun the invariant audit, and inspect the complete
   playable route at player height. Confirm the loaded world-cell count matches
   the authoritative template union; clean templates do not prove a saved world
   database is clean. Selected screenshots are evidence, not a substitute for
   a global audit.

Use local unsaved patches for subjective or artistic changes. Do not use a
local patch to imply that a global structural invariant has been satisfied.

## End-to-end game production

```powershell
python tools/produce_game.py MyGame `
  --project-dir path/to/MyGame `
  --definition path/to/game.json `
  --output path/to/dist/MyGame
```

The definition is required only when scaffolding a new project. The command
configures, builds Release by default, packages runtime dependencies, launches
the real game with its localhost-only test API, and fails on a broken stage.

## Runtime/package contract

- Generated games subclass `GameShell` and expose test hooks through it.
- `--test [port]` is automation-only and must not be used for player launches.
- A package includes the linked Python runtime, compiled shaders, registries,
  authoritative texture sources, fonts/audio, referenced animation/template
  assets, configs, and any pre-baked world DB.
- Missing referenced or boot-critical assets are packaging errors, not warnings.
- Use Release for distributables. Keep MCP/editor tooling out unless explicitly
  requested with a development packaging option.

See `CLAUDE.md` for architecture and the MCP catalog, and
`docs/GameCreationGuide.md` for the authoring model.
