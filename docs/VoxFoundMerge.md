# Merging the voxel foundation into main (feat/matsim-lab -> main)

The record of the merge-readiness work: inventory, decisions, rollback, every gate's evidence, the verdict.
Main is not changed until the verdict is GO.

## 1. Inventory (2026-11-28)

Merge-base `1429783c` (2026-11-03). Branch 292 commits ahead of main; main 127 ahead of the branch (almost all
WaterCore section 58 work, 2026-11-23 .. 28). Branch diff vs merge-base: 1,327 files, +504,434 / -34,780.

| Area | Files | What |
|---|---:|---|
| Voxel foundation (`core/voxfound`, editor routes, render paths) | 153 + parts of engine (129) / editor (6) | the switched 1/8 m world (steps F0-F8, D1-D4 deleted the Chunk store, -24k / -9k lines) and the D4 follow-ups S1-S14 |
| MatSim | 29 (+ evidence) | the material / fluid experiment the branch is named for; the switched world's fluid layer (`WorldFluid`, `MatSimWorld.h`) and body code call it |
| Tests | 97 | voxfound unit / integration tests, retired Chunk tests removed |
| Resources | 134 | the 1/8 m template library (`templates_g8`) and generator data |
| Tools | 16 | live drivers (`tools/voxfound_*_live.py`), smoke / package changes |
| Shaders | 13 | voxfound face / body / OIT / mirror / shadow shaders (`.spv` committed) |
| docs/evidence | 735 (433 MB, 85 MB of it MP4) | frames, JSON records, MatSim videos |

**Decisions (owner, 2026-11-28):**
- MatSim rides along (it is entangled with the switched world's fluid and body paths; splitting it is a refactor
  of its own).
- Evidence files ride along as they are. The owner plans to drop all evidence files when the repo is rebuilt clean;
  note that the blobs enter main's HISTORY with the merge either way (deleting them later does not shrink the repo -
  only a history rewrite / the planned fresh repo does).

## 2. Rollback

- Tag `pre-voxfound-merge` = main's head before the merge: `42ba8dfb` (pushed). If main moves before the merge,
  the tag is moved to the new head and this line updated.
- Undo after a merge, without rewriting history (preferred):
  `git checkout main && git pull && git revert -m 1 <merge-commit> && git push origin main`
  (restores main's tree as of its first parent; the branch stays intact for a later re-merge, which then needs
  `git revert <the revert>` first).
- Hard reset (only with the owner's explicit say-so; rewrites shared history):
  `git checkout main && git reset --hard pre-voxfound-merge && git push --force-with-lease origin main`.
- User projects: every gate runs on COPIES; nothing in `Documents\PhyxelProjects` is modified by the rehearsal.
  A world saved by the merged build is NOT promised to reopen in main's build (section 6 states what migrates).
