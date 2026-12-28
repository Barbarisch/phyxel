# Weapon properties — one weapon definition, one strike resolver

Status: **DESIGN (2026-12-22)**, building W1 next. Origin: EndarSpire2 feature request 2026-12-21 (archived in
`docs/feedback/archive.md` once W3 ships). This is a general RPG-engine feature: any data-authored action or tactical
RPG needs it, not one game.

## 1. The problem, measured

A weapon's mechanics are split across two schemas, and the real-time paths read the lossy one.

| Combat path | Where its damage comes from today | What it loses |
|---|---|---|
| Player physical swing (hit frame, `Application::createAnimatedCharacter` / generated games) | `ItemDefinition.damage` (one float) | dice, type, crit, bonuses, on-hit |
| NPC melee (`CombatBehavior`, `combat_attack` API) | `EquipmentSlots::getTotalDamage()` (sum of floats) | same |
| Real-time-with-pause queue (`RealTimePlayerCombat`) | its own `setDamageDice("1d6+2")`, not the weapon at all | everything about the weapon |
| Turn-based (`PlayerTurnController`, `CombatAISystem`) | `AttackResolver` with dice | crit range/multiplier (nat-20 ×2 only), conditional damage, on-hit |

`RpgItemDefinition` (`resources/rpg_items`) has dice, a damage type, 5e properties and flat magic bonuses; it has no
critical threat/multiplier, restrictions, conditional damage, on-hit effects, regeneration or upgrade sockets, and the
real-time paths never read it except to pick an animation family.

## 2. Contract

1. **One definition.** A project item carries a `"weapon"` block in its `items.json` entry. Every property a weapon
   has lives there; nothing about how it hits is spread over a second file.
2. **One resolver.** Every path in the table above resolves a hit through `WeaponStrike::resolve(profile, attacker,
   target, rng)`. Geometry (did the swing touch the body, did the bolt arrive) stays where it is; what the hit DOES is
   decided in one place. The same weapon deals the same damage distribution whichever path delivered it.
3. **Nothing silently flattened.** Keys the engine does not implement are kept verbatim, returned by the readback as
   `unsupported`, and reported by `validate_game_definition` as warnings naming the item and key. An implemented key
   with a bad value is an error, not a default.
4. **Backwards compatible.** An item with no `weapon` block behaves exactly as today (`damage` = a fixed hit,
   always lands in real time). An item with an `RpgItemDefinition` of the same id and no `weapon` block gets a
   profile bridged from it (dice, type, bonuses, 5e properties).

## 3. The `weapon` block

```json
"weapon": {
  "damage": [ {"dice": "2d8", "type": "Energy"},                         // one or more parts
              {"dice": "1d6", "type": "Fire", "when": {"targetTag": "droid"}} ],   // conditional part
  "versatile": "1d10",                    // two-handed dice for versatile weapons (5e)
  "critical": {"threat": 19, "multiplier": 2},      // threat 19 = crits on 19-20; multiplier applies to dice
  "attackBonus": 1, "damageBonus": 0,               // flat, always
  "bonuses": [ {"attack": 2, "when": {"targetFaction": "sith"}} ],            // conditional flat bonuses
  "properties": ["Finesse", "Versatile"],          // 5e WeaponProperty names
  "requires": {"feats": ["weapon_proficiency_lightsaber"], "species": ["human"],
               "alignment": "light", "abilities": {"STR": 13}, "class": ["jedi"]},
  "onHit": [ {"condition": "Stunned", "seconds": 3, "chance": 0.25, "save": {"ability": "CON", "dc": 14}},
             {"damage": {"dice": "1d4", "type": "Poison"}, "chance": 1.0} ],
  "regeneration": {"wielderHealthPerSecond": 0.5, "chargesPerMinute": 1},
  "sockets": [ {"type": "lens"}, {"type": "emitter"}, {"type": "energy_cell"} ],
  "realTimeToHit": "roll"                  // "roll" (d20 vs AC, KOTOR) | "always" (action-game contact = hit)
}
```

An **upgrade** is an item with `"upgrade": {"socket": "lens", ...}` whose body uses the same vocabulary
(`damage` parts, `critical`, `bonuses`, `onHit`, `regeneration`); socketing folds it into the resolved profile.

**Damage type names are kept exactly.** The engine's `DamageType` is a fixed 5e set (no Energy, Ion, Sonic...). A part's
`type` is stored verbatim; a 5e name also maps to the enum (resistances work today), any other name is a **custom type**:
carried exactly in every event and readback, and resisted by exact name (a target's `combat.resistances`).

**Project damage types** (`game.json` `"damageTypes"`, built 2026-12-25, `core/DamageTypeRegistry.h`): a game declares
its own types next to the built-ins, as names or `{"id", "label", "aliases"}`:
`"damageTypes": ["Energy", {"id": "Ion", "label": "Ion", "aliases": ["EMP"]}]`. A weapon part naming a declared id or
alias is stored under the id; every part and strike reports `typeSource`: `builtin`, `project` or `unregistered`
(`knownType` keeps meaning "a built-in name"). Aliases fold onto the id for resistances too, so a target
`resistant: ["EMP"]` resists Ion. Refused entries (a built-in name, a duplicate id or alias, no id) are named by
`validate_game_definition` and in the load log; the rest load. Once a project declares any types, a weapon type that
is neither built-in nor declared is a warning (probably a typo). The registry is replaced on each load that carries
the key. `ranged.damageType` with a project name no longer throws; a `weapon` block resolves it exactly.

`when` conditions (all must hold): `targetTag`, `targetFaction`, `targetSpecies`, `targetCondition`,
`wielderAlignment`, `twoHanded`. An unknown `when` key makes that part **unsupported** (reported, never applied).

## 4. Runtime model

- `WeaponProfile` (engine/core, pure data): parsed + validated block, `unsupported` list, `bridgedFrom` ("items.json",
  "rpg_items", "legacy damage"). `WeaponProfile::resolve(itemDef, rpgDef, sockets)` builds the effective profile.
- `WeaponStrike::resolve(profile, StrikeContext{attacker sheet/tags, target AC/tags/resistances, twoHanded},
  DiceSystem&)` → `StrikeResult{hit, critical, d20, parts[{dice, rolled, type, applied}], total, onHit[], reasons[]}`.
  Deterministic given the RNG; no engine state touched.
- The caller applies it: damage parts through `CombatSystem::applyDamage` (per type, so resistances work), on-hit
  conditions through `ConditionSystem`, extra-damage effects as further parts. Events (`player_hit`, `combat_damage`,
  real-time `hit`) carry the `StrikeResult` JSON, so a harness sees the dice, crit and each part.
- Restrictions are checked at **equip** time (inventory select / NPC loadout): refused with the unmet requirement named.
  `"requiresMode": "penalty"` instead allows the equip and applies disadvantage, KOTOR-style.
- Regeneration ticks only while equipped (one per-frame accumulator per wielder, not per item instance).

## 5. Feature design keys

- **Procedural generation pipeline:** not part of world generation. Loot/encounter builders that already pick items
  (`LootTable`, `spawn_encounter`) get profiles for free because the profile is resolved from the item id.
- **API:** `GET /api/items/<id>/weapon` → resolved profile + `unsupported` + `bridgedFrom`; MCP `get_item` includes it.
  `POST /api/items/<id>/weapon/simulate {target, trials}` → damage distribution (min/mean/max, crit rate) so a designer
  can balance without swinging. Socket/unsocket: `POST /api/inventory/socket {slot, socket, upgradeItem}`.
  `validate_game_definition` reports bad values as errors and unsupported keys as warnings.
- **Visual test:** the result is mostly numeric, so L2 is deterministic unit tests; L4 is a live run where each
  delivered hit's event payload is read back. The visible parts: an on-hit condition's existing VFX/HUD marker
  (Stunned), and a critical's existing hit-react. A capture pair: the same dummy struck by a 19-20 crit weapon vs a
  20-only weapon over N clicks, reading the event log.
- **Small test world:** one Flat chunk, the player, two 100-HP dummies (one tagged `droid`, one not) 1 m ahead, an
  `items.json` with four weapons (plain dice; crit 19-20 x3; conditional +1d6 vs droid; on-hit Stunned 100%).
- **Performance tier:** a handful of dice rolls per hit; no per-frame cost except the regeneration accumulator
  (O(wielders)). Same at every tier.

## 6. Milestones (each red-before-green)

| | Scope | Proof |
|---|---|---|
| W1 | `weapon` block parse/validate/round-trip, `unsupported` retention, RPG bridge, readback API, validator warnings | unit: every field round-trips; unknown keys retained; bad dice refused; bridge from rpg_items |
| W2 | `WeaponStrike::resolve`: to-hit modes, crit threat/multiplier, multi-part typed damage, conditional parts/bonuses, resistances | unit, seeded dice: 19-20 crits at the right rate; x3 multiplies dice not flat bonus; vs-droid part only vs droid |
| W3 | Route all four paths through it (editor + generated game hit frame, NPC melee, RTwP queue, turn-based) | live: same weapon, same dummy, each path's event shows the profile's dice; RTwP no longer uses its own 1d6+2 when a weapon is held |
| W4 | On-hit effects, regeneration, equip restrictions | unit + live: Stunned applied on hit; restricted equip refused with reason |
| W5 | Upgrade sockets + socket API | unit + live: socketing a lens changes the readback and the next hit |

## Status

- **W1 shipped (b5a92cb4):** `WeaponProfile` parse/validate/readback, `unsupported` kept + reported, rpg_items and legacy bridges.
- **W2 shipped:** `WeaponStrike::resolve` (engine/core/WeaponStrike.h) -- to-hit modes (realtime `always`/`roll`, turn always rolls; natural 1 misses; a d20 in the threat range hits and crits), advantage/disadvantage, crit multiplier on dice only, multi-part typed damage, conditional parts + bonuses, versatile two-handed dice, per-part resistances (5e types and custom types by exact name), on-hit chance + save + extra damage (decided, not yet applied). `POST /api/items/<id>/strike` / MCP `simulate_weapon_strike` rolls N strikes against a described target. 11 scripted-dice unit tests (`WeaponStrikeTest`); live: test saber vs AC 10 measured hit 0.551 / crit 0.101 / mean 5.84 against predicted 0.55 / 0.10 / 5.85, vs an Ion-vulnerable droid 10.50 against 10.40.
- **W3 shipped:** every combat path resolves through `WeaponStrike` when the wielded item has a `weapon` block (no block = exactly the old flat damage / dice): the player's physical swing (`player_hit` events carry `strike`; a rolled miss emits `player_miss`), NPC melee (`CombatBehavior` weapon), the `combat_attack` API (`item`, default the player's held item; response `strikes`), the packaged game's real-time-with-pause queue and turn-based player attacks (`setWeaponItemProvider`), and turn-based NPC attacks (`combat_ai` `weapon` naming a project item, else the NPC's combat weapon). Targets read a `combat` block on NPCs / the player: `tags`, `species`, `alignment`, `armorClass`, `resistances {resistant|vulnerable|immune}` (5e or custom type names), `saves`. Real-time to-hit uses the target's `armorClass` (else its character sheet, else 10); turn-based keeps its own AC rule unless `armorClass` is authored. Heavy swings scale the resolved total x1.6 as before. Not yet: versatile two-handed grips (no grip state exists; `twoHanded` is false except on the API), on-hit conditions are decided but not applied (W4). `WeaponCombatTest` (6). Live, `combat_attack` with a constant-dice blade (4 Energy + 3 Ion vs droids): old build 6 / 6 (flat damage), new build 4 on a plain dummy and 10 on an Ion-vulnerable droid, as predicted; a physical click 4 (6 -> 2 HP).
- **W4 shipped:** `CombatSystem` owns the live `ConditionSystem` (ticked in `update`). A delivered hit applies its triggered `onHit` conditions (`applyOnHit`, all paths; `condition_applied` event; `conditionsApplied` on the strike); `decorateStrikeContext` feeds target conditions into `when` gates and melee advantage/disadvantage. An incapacitating condition (`isActionBlocked`) stops the combat behaviours (no move, no swing, a swing in progress deals nothing) and the editor player's blow. `get_entity` reports `conditions` + `actionBlocked`. Regeneration: `tickItemRegeneration` for the held/equipped weapon (player in both hosts, NPCs via CombatBehavior). Restrictions: `core/WeaponRequirements.h` (sheet first, then the `combat` block's feats/classes/abilities/species/alignment); refuse = not equipped, reasons named (editor hand, packaged `equipPlayerItem`, NPC loadout); penalty = disadvantage + `requirementPenalty`. Tests: `WeaponEffectsTest` (6). Not done: `chargesPerMinute` (no charge pool exists), the player's movement while stunned, a visible stun marker.
- **W5 shipped:** an upgrade item carries `"upgrade": {"socket": "<type>", ...}` in the weapon vocabulary. `WeaponProfile::withUpgrades(ids)` folds each fitting upgrade into the weapon: damage parts, `bonuses` and `onHit` are appended; `attackBonus`, `damageBonus` and regeneration add; an authored `critical` widens the threat (lowest wins) and keeps the highest multiplier; `properties` are added. An upgrade of the wrong socket type, an unknown item, a non-upgrade item or one beyond the weapon's sockets is not applied and is named (`socketed[i].problem`, `warnings`). Where the upgrades live: the player's on its inventory stack (`ItemStack::sockets`, saved with the inventory; a socketed weapon is split off its stack and never merges), an NPC's in `combat.weaponUpgrades` in game.json. `CombatSystem::weaponFor` (sockets via the host's `setSocketsProvider`) is what every path reads: the player swing, `combat_attack`, turn-based and RTwP strikes, NPC melee, regeneration. API: `POST /api/inventory/socket {slot, socket, upgrade}` (`""` unsockets; takes the upgrade from the inventory, returns the one it replaces; refusals change nothing), MCP `socket_weapon`, both hosts. Tests: `WeaponSocketsTest` (4).
