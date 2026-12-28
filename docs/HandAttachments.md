# Hand attachments: two-handed and off-hand items

Status (2026-12-24): **H1 built** (two-handed items, every holder). **H2 built** (off-hand items: NPCs in the
editor and packaged games, the player in the editor). **H3 built** (dual-wield strikes alternate hands).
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

## H2: off-hand items (built 2026-12-24)

| What | How |
|---|---|
| NPC data | game.json NPC `"offHand": "<item id>"` (any behavior); at runtime `equip_item {entityId, itemId, hand: "off"}` (`POST /api/entity/<id>/equip {itemId, hand:"off"}`). Validation refuses a non-string `offHand`. |
| Player | `equip_offhand {item}` (`POST /api/inventory/offhand {item}`, `""` empties, `GET` reads) - an item in the player's inventory. Editor only: not saved with the inventory, and packaged games have no player off hand yet. |
| Which items | `EquipmentSlots::equipOffHand`: a hand item (equipSlot MainHand or OffHand; weapon, tool or equippable). A main-hand weapon carried in the off hand adds no damage until H3. |
| Where it is drawn | `held.offGripBone` when authored, else the rig's off hand (the other arm of the grip bone, `AnimatedVoxelCharacter::offHandBoneName`), else `LeftHand`. Offset and rotation: `held.offGripOffset` / `held.offGripEulerDeg`, else the main grip's (rig hand bones are usually mirrored, so the same local offset mirrors). |
| Refused (kept equipped, not drawn) | the main-hand item uses both hands; the off item needs both hands; it has no held model; for the player, the only one carried is in the main hand. The reason is in the readback and the log. |
| Grip class | the main hand owns it: a shield in the off hand gives `1h_shield`, a second weapon `1h` (no dual-wield carry pose yet). The off item sets no moveset and no second-hand pin. |
| Readback | `get_equipment` -> `hands {main {item, bone}, off {item, equipped, bone, refused?}}`; `equip_offhand` returns the same for the player. |

One holder class for both hands: `CharacterHeldItem` in off-hand mode (`setOffHand(true)`), which
`NpcHeldItems` keeps per NPC and the editor keeps for the player.

Measured (HandsLab, P_Male_A_Med_01, 2026-12-24): `dual` (one-hand carbine in each hand) draws the off
carbine on `lhand`; `refused` (two-handed carbine + one-hand carbine) reports "the main-hand item
'lab_carbine' uses both hands" and keeps its left-hand pin on the main carbine; the player's off hand is
refused while the only carbine is in the main hand, drawn once a second is carried, refused again when a
two-handed carbine is selected, and drawn again on switching back.

Found on the way: `GET /api/entity/<id>/equipment` (MCP `get_equipment`) never answered - the greedy
`/api/entity/(.*)` route registered first took it and said "Entity not found: <id>/equipment". Fixed.

## H3: dual-wield combat (built 2026-12-24)

| Piece | Where |
|---|---|
| Which hand swings | `HeldHands::StrikeAlternator`: with a drawn off-hand item that can strike (`HeldHands::canStrike`: flat `damage` > 0 or a `weapon` block), real-time swings go main, off, main, ...; without one every swing is the main hand and the cycle restarts. |
| NPC swings | `CombatBehavior` hit frame (editor and packaged games): the off item is read from the NPC's OffHand equipment on every swing, and must pass the H2 rule (`offHandRefusal`). The off swing uses the off item's flat damage / reach, or its weapon block through `CombatSystem::weaponFor`. |
| Player swings | Editor hit frame: the drawn off-hand item (`m_playerOffApplied`), its weapon block with the player's sockets. |
| API | `attack {attackerId, hand: "off"}` strikes with the drawn off-hand item; refused with the reason when none is drawn ("the main-hand item 'X' uses both hands"); a bad `hand` is refused. |
| Two-weapon rule | `StrikeContext.offHand`: an off-hand strike adds no positive ability modifier to damage unless the wielder has `combat.twoWeaponFighting: true` (game.json) - a negative modifier still applies. The simulate context takes `hand` and `twoWeaponFighting`. |
| Readback | Every `performAttack` event and strike carries `hand: "main" | "off"` (`player_hit`, `player_miss`, `combat_damage`, the attack response); NPC hit logs name the hand. |

Measured live (HandsLab test project, Release): an NPC duelist with `short_sword` + `offHand: "dagger"` hit a dummy
8, 3, 8, 3, 8, 3, 8 (dummy 5000 -> 4959 = 4 x 8 + 3 x 3). The player with the same pair, re-placed beside the target
before each click (knockback moves it out of reach): `player_hit` main 6, off 3, main 6, off 3. `attack hand:"off"`
on an NPC whose main item is two-handed: refused, "the main-hand item 'lab_carbine' uses both hands".

Not covered: queued (pause-and-queue) and turn-based attacks still use the main item only; the real-time strike has
no ability modifier today, so the two-weapon rule only changes results where a damage bonus is supplied (the simulate
tool); there is no dual-wield attack animation (each swing plays the item's own attack clip).
