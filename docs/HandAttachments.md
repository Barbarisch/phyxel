# Hand attachments: two-handed and off-hand items

Status (2026-12-22): **H1 built** (two-handed items, every holder). H2 and H3 are designed, not built.
Request: EndarSpire2 inbox 2026-12-22 (a two-handed blaster carbine carried one-handed; no off-hand item).

## What existed

- One held item per character, attached to `held.gripBone` (default `RightHand`) at `held.gripOffset`.
- An off-hand arm IK pin (`AnimatedVoxelCharacter::setOffHandTarget`, A3): a 2-bone solve of the other arm
  onto a world point, eased over 0.15 s, with readback (`get_animation_state` -> `off_hand`).
- The pin only switched on when the item had a hand-written `held.secondGrip` (from `tools/items_second_grip.py`)
  **and** its grip class was `2h_light`/`2h_heavy`/`staff`. The grip class came only from 5e item data or the id
  (`staff`, `bow`). A project weapon block's `properties` were never read, so a project two-handed weapon was "1h".
- The rule was copied in three places (editor player, NPCs, packaged-game player).
- No visual for an off-hand item; `EquipSlot::OffHand` only changed the grip class (`1h_shield`).

## Design keys

- **Pipeline:** none; this is runtime presentation of authored items.
- **API:** item data (`held.hands`, `held.secondGrip`, `held.secondGripDistance`) validated at load;
  readback in `get_item` (`hands`) and `get_animation_state` (`off_hand.active/target/error_units`).
- **Visual test:** a small Flat test project with two idle NPCs on the same rig holding the same carbine, one
  with `held.hands: 1` (the control); readback first, screenshot second.
- **Performance tier:** one 2-bone IK per two-handed holder per frame (already budgeted by A3); no tier knob.
- **Voxel look:** unchanged; items stay fine-voxel kinematic meshes.

## H1: two-handed items (built)

One rule for every holder, in `core/HeldHands.h`:

| Question | Answer |
|---|---|
| How many hands? | `held.hands` (1 or 2) when authored; else 2 when the weapon block lists `TwoHanded` or the grip class is two-handed; else 1. |
| Where does the second hand go? | `held.secondGrip` `[x,y,z]` (metres, template frame, the same frame as `-held.gripOffset`) when authored. Otherwise, for a two-handed item, a point on the item's longest axis, `held.secondGripDistance` from the grip toward the far end: default 0.16 m (one hand width), 0.30 m for a ranged item, kept 0.05 m inside the end. None if the item is too short. |
| Grip class (carry pose) for a project weapon without 5e data | weapon-block `TwoHanded`+`Heavy` -> `2h_heavy`; `TwoHanded` -> `2h_light`; `Ammunition` -> `bow`; `Heavy` -> `2h_heavy`; `held.hands: 2` -> `2h_light`. |

The point is worked out once when the holder builds the item, from the same voxels it draws, and pinned every frame.
Bad values (`hands: 3`, a 2-element `secondGrip`, a negative distance) are refused by `validate_game_definition`
with the reason; a `secondGrip` on a `hands: 1` item is a warning.

Known gaps:
- There is no rifle carry pose; a two-handed firearm uses the `2h_light` carry layer where the rig has one.
  Imported rigs have no carry layers, so only the arm pin changes how they hold it.
- The derived point assumes the second hand sits on the long axis through the grip. An item that needs a
  side grip (a foregrip below the barrel) should author `held.secondGrip`.

## H2: off-hand items (designed)

- Data: NPC `"offHand": "<item id>"` in game.json; the player's off-hand comes from a new inventory equip
  (`POST /api/inventory/offhand {slot}` / MCP `equip_offhand`), saved with the inventory.
- A second held visual on `held.offGripBone` (default `LeftHand`), mirrored grip offset unless authored.
- Refused, with the reason, when the main item uses two hands (`hands == 2`); the off-hand item is not drawn.
- Grip class: a shield keeps `1h_shield`; a second weapon gives `1h` (no dual-wield carry pose yet).
- Readback: `get_entity` / animation state `hands: {main: {item, bone}, off: {item, bone, refused?}}`.

## H3: dual-wield combat (designed)

- Strikes alternate main/off-hand; the off-hand strike resolves its own `weaponFor(wielder, offItem)` profile
  (sockets included), through the same strike resolver (docs/WeaponProperties.md).
- Optional 5e two-weapon rule (`combat.twoWeaponFighting`): the off-hand adds no positive ability modifier to damage.
- Readback in strike events: `hand: "main" | "off"`.
