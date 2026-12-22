# Per-voxel face masks (design, not built)

Status 2026-12-20: **step 1 (shared masks) SHIPPED; the per-voxel layer below is design only.** Replaces the "one palette slot per `material#mask` name" scheme for one-sided
surfaces (`#show=` / `#hide=`, `engine/include/core/MaterialVariant.h`). Origin: EndarSpire2 feedback 2026-12-17
("palette full (256)", 47 of 50 room templates failed to place).

## 1. Why the shipped fix is not enough (measured)

Today a variant is its own palette entry, and the palette is one byte per voxel, world-wide (256 entries, air
included). The 2026-12-17 partial fix normalizes each name and drops mask bits on faces covered by the template's
own solid cells, so a variant only spends a slot when it hides a face that could be seen.

`palette_sim` (scratch script, same rule as `voxFoundSpawnTemplate`) counted the slots one-sided rooms still need at
1/8 m, shell one cell thick, drawn from inside only:

| Room | Base materials | Distinct masks | Palette slots |
|---|---|---|---|
| Ellipsoid 12 x 5 x 9 m | 1 / 4 / 8 / 12 | 30 | 30 / 48 / 80 / 100 |
| Round tower room r 5 m, 4 m tall | 1 / 4 / 8 / 12 | 26 | 26 / 48 / 72 / 96 |
| Corridor turned 30 degrees | 1 / 4 / 8 | 32 | 32 / 86 / 142 |

About 30 masks per base material on any curved or diagonal surface, so a level with a dozen materials needs ~400
slots before terrain and props. The limit is structural: masks must leave the palette.

## 1b. Step 1 shipped: shared masks (2026-12-20)

A face the author hid but that nothing can see is free, so cells of one base material can share ONE mask. Template
placement now picks masks by a deterministic greedy cover (`chooseSharedFaceMasks`, `MaterialVariant.h`): every seen
face the author hid stays hidden, every face the author showed is drawn. Same rooms as above:

| Room | Base materials | Slots, minimal spelling | Slots, shared masks |
|---|---|---|---|
| Ellipsoid 12 x 5 x 9 m | 1 / 8 / 12 | 30 / 80 / 100 | 10 / 20 / 28 |
| Round tower room r 5 m | 1 | 26 | 6 |
| Corridor turned 30 degrees | 1 / 8 | 32 / 142 | 8 / 40 |

Live (Release, scratch project MaskRooms): one template of 57,358 cells (ellipsoid, round tower and three corridors at
15/30/50 degrees, 16 materials) needs 301 slots under the old rule and **failed with "palette full (256)"** on the
old build; on the new build it places, 135 palette entries in the world, rooms one-sided from outside and closed and
dark from inside. Unit test: `MaterialVariantTest.SharedMasksKeepEveryCellsSeenFacesAndNeedFarFewerSlots`.
Limit left: masks are still palette slots (at most 63 per base material), so a world with very many one-sided
materials can still fill the palette; the per-voxel layer below removes that, and is built only when a game hits it.

## 2. Design (per-voxel layer, not built)

- **Storage:** a sparse per-chunk map beside the material store, `RegionEdit` chunk -> `{local voxel index -> 6-bit
  hidden mask}`. Only masked voxels have entries (one-sided shells are thin). A variant name in a template or paint
  call resolves to its BASE material's palette slot plus a mask entry; `#nocollide` keeps its palette variant (it
  changes collision, not drawing, and real levels use few of them).
- **Meshing:** a masked voxel still occupies its cell: it hides its neighbours' faces, collides, blocks light and
  casts shadows, exactly as today. When the mesher emits one of its exposed faces it sets a **hidden bit on that
  face** (`PackedFace.a` bit 27, free today) and never merges a hidden face with a visible one (the bit joins the
  material in the greedy-merge key). Both builders: CPU rows (`planRunsDelta` / `meshRunsPlan` / `meshRuns`) and the
  device rows path (`FaceBuilderGpu`), pinned equal by the existing CPU-vs-GPU face tests.
- **Drawing:** `voxfound_face.vert` / `voxfound_face_mdi.vert` drop a face whose bit 27 is set (the same
  off-screen collapse used today for the per-material flag). The shadow pass ignores the bit, so one-sided rooms stay
  dark. The per-material hidden flag (`kVoxFoundHiddenFaceBit` in `faceTex`) is retired.
- **Save / undo:** a new `world.db` table `voxfound_face_masks (chunk key, blob)`, written and loaded with
  `voxfound_chunk_blobs`; the edit layer's undo records mask changes with the cells. Existing saves with palette
  variants keep loading (a palette variant still works; it just spends a slot).
- **API:** unchanged for authors: `Stone#show=+x` keeps working and stops costing palette slots.
  `query_voxel` reports the mask.

## 3. Feature design keys

- **Pipeline:** template placement + paint (structure content), not generation; terrain is untouched.
- **API:** same names; one new field in `query_voxel`.
- **Visual test:** a scratch project with the three rooms above in 8 materials each (would need ~300 slots today):
  every template places, each room looks one-sided from outside and closed from inside, the same captures as the
  2026-12-17 control wall.
- **Small test world:** one Empty region, three rooms, no terrain.
- **Performance tiers:** masks add no per-frame cost (one bit test in the vertex shader, already paid today). Mesh
  cost: one map lookup per exposed face of a chunk that has masks; zero for chunks without.
- **Chunks invisible:** masks are per voxel; a face's visibility depends only on its own voxel, never on the chunk.

## 4. Validation plan

- Red first: a unit test placing the 8-material diagonal corridor fails today with "palette full".
- Mesh equality: masked faces = the faces the variant scheme drew, cell for cell, on the existing one-sided test.
- CPU rows = device rows with masks present.
- Save, reload, undo: the masks survive and the room still draws one-sided.
- Live: the three-room scratch project, captured inside and outside.

## 5. Open points

- Far LOD levels draw masked voxels two-sided (as today's variants, not verified).
- Debris broken off a masked wall draws every face (as today).
