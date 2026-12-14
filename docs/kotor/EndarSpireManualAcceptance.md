# Endar Spire packaged-build manual acceptance

Checklist version: **1.4**  
Gate: **KES-F14**  
Scope: final player-facing acceptance for KES-F01-KES-F16 after all automated gates

This checklist complements automated smoke and scripted playthroughs. It does
not replace them. The slice is not player-ready until the exact same Release
package passes both forms of evidence.

Run this checklist only against a newly produced, safe package. The quarantined
`.UNSAFE_AUDIO_DISABLED` executables are historical artifacts and must never be
renamed or launched. Keep captures and other private generated-game artifacts
below the private workspace; commit only the textual result summary.

## Result header

Complete every field before play. A blank field makes the result invalid.

| Field | Value |
|---|---|
| Date and local time | 2026-12-03, approximately 19:23-19:30 America/New_York |
| Tester | Project owner / user |
| Checklist version | 1.4 |
| Engine commit | `10fefa7eab6966a8061b70a263d4930d73459097` on `feat/matsim-lab` |
| Dirty-worktree identity or patch hash | Package-production tracked-diff hash `f2888d65ed8f202462efb97912d65b3f36731adf` (captured before this evidence update); untracked work is present, so package hashes below are authoritative |
| Package directory | `<kotor-private-dir>\dist\EndarSpireGame-final-v25` |
| Executable SHA-256 | `1D99EE37B7B26D43A13F66CF7A03C2C7EA41B671B67CAA6A2F1286D9B6301F4E` |
| `game.json` SHA-256 | `63D33FBE1D9C0FCE60698BE17021A976F13A832E293BFB1A4E2F681B43115173` |
| World database SHA-256 | `6AC3C18E4E90EB414F7816891EBA8A1004348999E9BF416906BF3D889539302F` |
| Atlas manifest SHA-256 | `0DB3AB1081E889239022DC7D03764F5C676D458A289F280372600C44333E45DC` (four verified files, 851,479,408 bytes) |
| Package-production command/result | PASS — Release, strict, pre-baked, 942 final files, zero warnings/errors |
| Standalone smoke command/result | PASS — isolated copy, port 18244; 7,584 clusters/86,839 faces, menu-to-gameplay, movement, visible third person, clean exit 0 |
| Scripted playthrough command/result | PASS — isolated copy, port 18254; all eight objectives, both encounters, cinematic, launch/victory, and clean exit 0 |
| Audio profile | Safe private KOTOR placeholders enabled; 14 catalog events and 12 authored uses. Launch and firearm audio were observed over the long-form music baseline. Audio manifest SHA-256 `F8E6785EC991FC35FEFDAF5DF9DD5E2214751CED6D54B24A286AE01D9A91C3F3`. |
| Capture file(s), private path | Runtime log and saved profile in the exact package directory; no continuous video was recorded. |
| Display resolution and refresh rate | 1600x900 windowed; refresh rate not recorded. |
| Input device | Keyboard and mouse. |
| Overall result | **FAIL** |

The populated automated rows identify the exact candidate. The owner later ran
the unchanged package normally, without `--test`. This was a failure-oriented
exploratory pass rather than a row-by-row video capture, but its release-blocking
findings are sufficient to fail KES-F14; blank individual rows must not be read
as passes.

Suggested read-only identity commands:

```powershell
git rev-parse HEAD
git status --short --branch
git diff --no-ext-diff | git hash-object --stdin
Get-FileHash -Algorithm SHA256 -LiteralPath '<package>\EndarSpireGame.exe'
Get-FileHash -Algorithm SHA256 -LiteralPath '<package>\game.json'
Get-FileHash -Algorithm SHA256 -LiteralPath '<package>\worlds\default.db'
Get-FileHash -Algorithm SHA256 -LiteralPath '<package>\cache\textures\atlas_cache_manifest.json'
```

## Rules for a valid pass

- Launch `EndarSpireGame.exe` normally, with no `--test` flag. Do not use the
  HTTP API, a detached debug camera, teleportation, direct door commands, or
  injected input during the manual pass.
- Start from the main menu and use ordinary player controls. Do not start from
  a prepared save beyond the point being judged.
- Record one continuous video for each temporal gate: door approach and sweep,
  held-item motion, and the lighting walk. A still screenshot cannot prove
  absence of premature motion, jitter, or light popping.
- Record failures immediately with the elapsed video time, location, player
  action, expected result, and observed result. Do not retry until a failure
  disappears and then report only the retry.
- Mark **N/A** only with a written reason. Any required row marked N/A blocks
  release unless the owning requirement has been removed from the build.
- A pass on a different executable or rebuilt package is not transferable.

## A. Boot, controls, and camera

| ID | Player action | Pass condition | Result / evidence time |
|---|---|---|---|
| A1 | Launch normally from Explorer or a shell, then choose New Game. | Main menu, intro, loading transition, and gameplay appear without automation or a crash. | |
| A2 | Walk, turn, orbit, pause, resume, and interact using the displayed bindings. | Controls respond once per action; prompts name the correct input; pause captures/releases input correctly. | |
| A3 | Walk the opening corridor at normal speed, then sprint and turn through its narrowest section. | Third-person framing remains readable; the visible player is opaque; the camera does not enter walls or snap to an unrelated heading. | |
| A4 | In at least two differently biased interior camera volumes, orbit a full 360 degrees in both directions and cross each volume boundary slowly. | Every heading remains reachable; distance, pitch, and heading influence blend smoothly with no dead band, discontinuity, or loss of manual control. | |
| A5 | Compare crew, companion, and hostile silhouettes at close and corridor distances. | Reusable face/boot/clothing/armor parts remain attached, role-readable, and visually layered; LOD changes do not pop grossly or alter collision. | |

## B. KES-F12 door ownership and sweep safety

Use the opening manual bulkhead. The companion must be following normally.
Begin recording before entering interaction range.

| ID | Player action | Pass condition | Result / evidence time |
|---|---|---|---|
| B1 | Approach the closed, unlocked manual door without pressing Interact. Wait at the prompt while the companion catches up. | The door remains closed. Companion recovery does not operate it, dismiss the prompt, or move the leaf. | |
| B2 | Press Interact once from the prompted position. | The player action starts exactly one opening transition; the companion did not pre-empt it. | |
| B3 | During a fresh opening, stand partly inside the leaf's swept volume and attempt to step both directions. | The moving leaf does not push, drag, pin, launch, or trap the player. The player can leave under ordinary movement. | |
| B4 | Stand in the doorway and close the leaf with ordinary interaction, then move away before and after it settles. | No sweep pin occurs. Once settled closed, the leaf blocks passage consistently rather than leaving a ghost opening. | |
| B5 | Leave the companion on the opposite side of the reclosed manual door and move far enough to trigger follow recovery. Do not interact. | The companion does not open this manual door. The player retains ownership of the interaction. | |
| B6 | Reopen the door normally and cross it in both directions with the companion. | Player and companion traverse after the door settles open; neither becomes embedded or requires teleport/reload recovery. | |
| B7 | Repeat B3 and B4 at least five times, including one approach near each side of the hinge/reveal. | All repetitions remain recoverable; there is no accumulation, one-frame launch, or intermittent collision restore failure. | |

Any involuntary leaf motion or character pin is an immediate KES-F12 failure.

## C. KES-F13 held-item pose and stability

Keep the complete player and sword visible. Record at normal playback speed from
a stable third-person view; use both a rear three-quarter and a side view.

| ID | Player action | Pass condition | Result / evidence time |
|---|---|---|---|
| C1 | Stand idle for ten seconds without camera input. | The grip stays in the right hand; the blade has a readable intentional axis and no frame-to-frame buzz, flips, or discontinuous jumps. | |
| C2 | Walk and run straight for at least ten seconds each, then strafe and turn. | The item follows the visible hand without lagging, springing on a different vertical origin, or intersecting the torso/legs. | |
| C3 | Approach a target until automatic combat approach hands off to attack range. | Locomotion-to-approach and approach-to-attack transitions do not change the grip frame or snap the blade sideways. | |
| C4 | Perform every one-handed light-chain clip present in the equipped moveset. | Each swing begins and ends from a stable grip; the blade remains attached, readable, and free of gross body intersection. | |
| C5 | Perform the heavy attack and block/ready behavior if bound and available. | Weapon-ready poses are intentional and stable; transitions return cleanly to locomotion/idle. | |
| C6 | Repeat idle -> run -> approach -> full attack chain three times. | No intermittent axis flip, accumulated offset, attachment lag, or clip-dependent hand separation appears. | |
| C7 | Observe one semantic ranged draw, aim, release, and recovery sequence from the side and rear three-quarter views. | Pose stages read in order; muzzle flash begins at the visible barrel; recoil/recovery does not break the grip or snap the body. | |

Existence of `held_player_mesh_1` or changing world bounds is not evidence for
this gate. Any visibly detached grip, unstable axis, or repeated body strike is
a KES-F13 failure.

## D. KES-F08 lighting continuity

Use the ordinary gameplay camera and the route with the densest alarm strips,
service panels, and command-station emitters. Preserve exposure and graphics
settings for the full comparison.

| ID | Player action | Pass condition | Result / evidence time |
|---|---|---|---|
| D1 | Walk slowly from the opening room to the command area while looking forward. | Fixtures do not abruptly switch on/off at proximity boundaries. Illumination changes are spatially plausible and temporally smooth. | |
| D2 | Traverse the same route in reverse, then sprint it once. | Selection is not direction-dependent and faster camera motion does not expose hard top-32 swaps. | |
| D3 | Stop at two historically dense boundaries and orbit the camera 360 degrees without moving the player. | Camera rotation/frustum relevance does not cause visible fixture popping or whole-surface brightness steps. | |
| D4 | Pause near a selection boundary for ten seconds, then take one small step forward and back repeatedly. | Lights do not chatter between competing selections; hysteresis/fade behavior remains stable. | |
| D5 | Observe the same nearby fixture before, during, and after combat movement. | Dynamic held/projectile lights do not evict the room baseline in a visibly abrupt way; combat remains readable. | |

An abrupt fixture reveal, disappearance, or oscillation attributable to camera
position/orientation is a KES-F08 failure even when light-budget diagnostics are
internally correct.

## E. Combat feedback and collision recovery

| ID | Player action | Pass condition | Result / evidence time |
|---|---|---|---|
| E1 | Enter the first encounter through normal traversal and defeat it with player input. | Targeting, hit/miss/damage feedback, ranged cadence/projectiles/audio, tactical pause, queued action, and resume are understandable without API state. | |
| E2 | Deliberately brush walls, door reveals, NPCs, and tight corners while moving and attacking. | The player recovers under ordinary input; no collision state requires teleportation, reload, or debug commands. | |
| E3 | Complete the pod-room encounter and escape interaction. | Objective and interaction feedback lead to the intended ending; camera ownership and player visibility recover after authored beats. | |
| E4 | Return to the pause menu and quit. | Shutdown is orderly and the process exits without a crash or forced termination. | |
| E5 | With NPC and object candidates overlapping, use Tab, Shift+Tab, and Backspace to cycle, reverse-cycle, lock, and clear focus before interacting. | Highlight/prompt identity is stable and visible, cycle direction is predictable, lock/clear state is understandable, and Interact always operates the prompted target. | |
| E6 | Open the starting footlocker, inspect both sides of the loot panel, transfer one stack and then all remaining items, equip the sword, save/quit, and continue. | Prompts, quantities, transfer direction, empty state, equip feedback, held asset, and restored inventory/container state are clear and correct. | |
| E7 | During combat, select each controllable party member, queue and reorder/cancel actions, and change the companion policy once. | Selection, per-member queue ownership, outcomes, and policy state are discoverable and readable; commands affect only the intended member. | |
| E8 | Watch the companion last-stand and escape-pod sequences without skipping. | Actor staging, semantic poses, contact, pacing, camera composition, cleanup, and return to gameplay are visually coherent. | |

## Final reconciliation

### 2026-12-03 human playtest result

The manual run reached the escape-pod combat but did not reach launch or
victory. Runtime evidence confirms that the starting footlocker was emptied,
the sword and two potions were acquired, both opening boarders were killed, the
player reached Carth with 76 health and no deaths, received/equipped the energy
pistol, and triggered the five-guard pod encounter. No later damage or guard
kills were recorded. Trask remained stuck at the start through roughly twenty
replans and was eventually teleported about 40 metres to catch up.

The tester reported the following release blockers: inventory and other menus
were undiscoverable; no minimap; final combat did not start correctly; combat
and enemy AI were unclear/near-absent; no adequate gunfight, sword-fight, or
turn/round-based combat presentation; combat UI missing; the footlocker used a
literal ImGui window; the level was too dark, contained arbitrary pillars and
ground artifacts, and did not resemble the remembered Endar Spire closely
enough; proximity-selected lights appeared in arbitrary locations; hinged
doors did not read as sci-fi ship doors; the escape pod could not be found;
Carth dialogue played out of order; and cutscenes were truncated. This result
overrides the earlier automation/still-image optimism.

Automation screenshot review on 2026-12-03 is not a manual pass. It confirms
that the player and third-person camera are visible, the cinematic weapons emit
light, the one-handed sword now rests at the player's side with a downward
blade, and the revised pod camera clearly frames the seated actor. These fix
the two presentation concerns found in v24, but temporal feel still belongs to
the manual run. Private evidence is under
`<kotor-private-dir>\evidence\v25`.

| Evidence | Exact-package result | Notes |
|---|---|---|
| Release engine build | PASS | Phyxel MCP engine build completed after F04-F11 implementation. |
| Focused regression suites | PASS | 131 Python contracts; 39 Release and 7 Debug native tests. |
| `produce_game.py` pipeline | PASS | Exact v25 strict Release package, pre-bake, dependency checks, and atlas validation succeeded. |
| `smoke_test_standalone.py` | PASS | Isolated exact-package copy, port 18244, cache hits, rendered geometry, visible third-person owner, menu/gameplay/movement, unforced exit code 0. |
| Scripted slice coverage | PASS | Superseded by the stricter full playthrough, which traversed and operated the same doors/interactions in the exact package. |
| Scripted full playthrough | PASS | Isolated exact-package copy, port 18254; 8/8 objectives, opening loot/equip, 2+5 combat kills, lit blaster shots, cinematic cleanup, launch/victory, unforced exit 0. |
| Manual sections A-E | **FAIL** | The owner performed a normal no-`--test` exploratory run and found release blockers across UI, navigation/AI, combat, level fidelity, lighting, doors, narrative sequencing, cinematics, and wayfinding. |
| Open severity-1/2 defects | **OPEN** | The human findings above remain unresolved for a replacement game build. KES-F17 navigation recovery, KES-F18 audio policy/telemetry, and KES-F19 app-first editor durability are now resolved at the reusable engine level; KES-F20 separately records blocking editor-project startup latency. |

The overall result is **PASS** only when every required row passes on the exact
hashed package, all automated gates pass on that same package, and no unresolved
release blocker remains. Summarize the completed result beside the current
Endar Spire study; do not commit private screenshots, video, source audio, or
generated package contents.
