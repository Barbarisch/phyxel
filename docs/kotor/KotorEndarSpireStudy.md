# KOTOR Endar Spire engine study

This project uses a locally purchased copy of *Star Wars: Knights of the Old
Republic* as private reference material for a Phyxel engine evaluation. The
repository contains the reusable importer and engine changes only. Extracted
or derived room templates, manifests, game data, and packaged builds stay in a
private directory outside the worktree and must not be redistributed.

## Target

Recreate the opening Endar Spire sequence as a voxelized playable vertical
slice: wake in the crew quarters, receive a briefing, leave the room, traverse
the attacked ship, encounter opposition, reach the surviving crew, and finish
at an escape beat. The target is an experiential recreation, not a byte-for-byte
port. Dialogue written for the slice is original rather than extracted.

The completion bar is a Release package whose real executable passes the
standalone smoke contract: boot, rendered world geometry, menu-to-gameplay,
injected horizontal locomotion without falling, visible player-following
third-person presentation when authored, and orderly API-driven shutdown.
Gameplay-specific probes must also exercise the briefing dialogue, objective
progression, traversal, combat, and final victory transition.

## Private import pipeline

`tools/kotor/kotor_import.py` reads a local KOTOR installation through pinned
PyKotor, fingerprints its input archives, and records module layout, entry
pose, walkmesh, and instance metadata. KOTOR's Z-up coordinates map to
Phyxel's Y-up coordinates. Room walkmesh triangles are conservatively
voxelized at eight cells per metre and greedily merged into deterministic
grid-8 template boxes.

The default study covers the two opening ship modules. The current private
analysis finds 20 layout rooms (one visibility connector has no walkmesh),
1,972 walkmesh faces, and 790 walkable faces. The generated dressed structural
layer now contains 817,773 occupied grid-8 cells represented by 24,985 boxes in
19 room templates. Instance metadata includes 36 creatures, 20 doors, 20 trigger
volumes, and 72 waypoints; these records are analysis inputs, not automatically
trusted gameplay semantics.

For the replacement level-greybox review, importer v96/cache89 adds the explicit
`--topology-only` path. Its current private f40 output contains the same 19
physical rooms as 815,715 occupied cells represented by 2,588 boxes. It excludes
all render-mesh cells and every prop, actor, door, furniture, story, and damage
layer; only cleaned floors, boundary walls, flat sealed ceilings, and regularly
spaced flush ceiling lights remain. This alternate output is the current
structural review candidate, while the dressed/gameplay numbers above remain the
historical full-slice pipeline.

The deterministic door pass also resolves each module-first UTD blueprint and
records only its hash and gameplay metadata. All 20 instances resolve. Twelve
are source-locked and key-required, six are unlocked and key-required, and two
are locked without a key requirement. None names a literal key item; several
instead name script hooks. In particular, `end_door02` is a plot door whose
open/open-failed hooks are `k_pend_door18` and `k_pend_door19`. The slice
therefore models this first gate as story-controlled rather than inventing a
key that is not present in the source data.

Importer version 8 turns useful source placements into a complete greybox
escape sequence while keeping every derived coordinate private. At that revision
the generated definition had eight NPCs (Trask, two initial boarders, and five
escape-deck guards), seven chained objectives, eight triggers, and two usable
bulkheads. V38 adds the source-aligned command survivor and required briefing,
bringing the current totals to nine NPCs and eight objectives.
The first and final fights carry distinct encounter identities, the command-
deck beat continues into the second module, Trask leaves at a source waypoint,
and the final pod region requires the normal Interact action. That action now
plays two original catalogued sounds, opens a packaged narrative launch card,
and reaches victory only after the player acknowledges the card.

The fifth revision adds the first authored room landmark: an original grid-8
escape-pod control console. The importer uses only the private pod marker's
centre and bearing, cardinalizes its orientation, places the checked-in console
asset facing the room, and derives a clear interaction volume in front of its
left control bank. No source mesh, texture, or other extracted art is used.
That lateral interaction offset also records a real topology constraint: the
source marker's centre and right side resolve to disconnected top surfaces in
the generated NavGraph, while the left-side deck sample belongs to the route's
interior floor component.

The sixth revision extends the topology-derived art pass with 14,725 overhead
structural-rib cells and 5,046 sparse brass deck-marker cells. Ribs hang at
least 2.75 metres above their local floor and the markers only recolor existing
walkable cells. The rebuilt runtime therefore retains exactly 4,221 walkable
columns and 7,022 graph surfaces: the new art adds rhythm without moving or
growing the navigation graph.

Importer v12 adds 34 sparse red alarm-panel cells across six rooms by
recoloring existing source-derived boundary cells; it adds no collision or
occupied cells. The reusable `glow_red` material makes those panels live
emitters. V12 also authors an interior-scale third-person rig: 4 m distance,
1.4 m upper-torso track height, 55 degree vertical FOV, and -12 degree pitch.

Importer v13 replaces the engine's diagnostic humanoid colors with original,
data-driven character treatments. The player and Trask use a muted slate ship
uniform with distinct proportions, while the boarding parties use a heavier
maroon-and-charcoal armored silhouette. These palettes are authored constants;
the importer does not read or reproduce source character meshes or textures.

Importer v14 adds reusable, declarative `appearance.attachments` to the shared
animated-character path. The crew treatment uses separate collar and back-panel
forms; the boarder treatment adds a helmet, visor, chest plate, paired shoulder
plates, and pack. Each visual detail follows an aliased animation bone but stays
out of character and segment collision. The shapes, placement, and colors are
original authored constants, and no source character mesh or texture is read.

Importer v15 adds room-specific original damage and wayfinding treatment. A
stable hash of the private room name chooses placement for slate ceiling/wall
scars, steel wall bays, one overhead brass service conduit, and a framed blue
status landmark. Across the 19 rendered rooms the pass records 2,931 wall-rib,
1,597 damage, 1,079 conduit, and 607 landmark cells. Only the conduits add
occupancy, and they sit at least 2.25 metres above the local floor; every wall,
damage, and panel detail is a material change on existing geometry. The room
name is only a seed for original shapes and materials, not a source-art lookup.

Importer v16 adds the first broader physical-storytelling pass. It promotes
only source placement position, bearing, and coarse category into 26 instances
of six original checked-in grid-8 assets: five supply crates, one debris pile,
four broken-bulkhead debris forms, three wall terminals, three jumpseats, and
ten shallow scorch plates. Positions snap to the global eighth-metre lattice,
bearings cardinalize deterministically, and per-category caps keep the pass
stable and reviewable. No source model, texture, material, or other extracted
art is read or reproduced by this pass.

Importer v17 opts the slice into the engine's new collision-aware shoulder
camera. The authored +0.45 metre camera-right offset moves the player away from
screen centre while retaining the 4 metre trailing boom. The shared MMO rig
probes the complete diagonal displacement, mirrors to the opposite shoulder
when it has materially more clearance, and eases toward a centred fallback when
both shoulders collapse in a narrow slot. This is a reusable `game.json` camera
policy rather than a KOTOR-specific camera fork.

Importer v18 adds the first large source-aligned industrial silhouettes using
only private marker position, bearing, and coarse purpose. Three power-conduit
markers now place original floor-to-ceiling distribution cabinets, the single
explosion marker places an original damaged passage frame with a three-metre
clear route, and the pod marker places an original pressure shell, launch
cradle, seat, and restraints around the existing console. The three new grid-8
templates are checked-in Phyxel art; no source model, dimensions, material,
texture, or render data is opened or reproduced. The generated slice grows from
46 to 51 structures while retaining a clear interaction point in front of the
pod.

Importer v19 extends the shared appearance attachment contract with optional
bone-local Euler rotation. The crew treatment now uses eight original details:
an angled hair treatment, asymmetric sweep and utility pouch, crossed harnesses,
collar, back panel, and belt. The armored boarder uses ten details, including
canted pauldrons, crossed harnesses, hip guard, and leg holster. Rotation changes
only the rendered attachment transform; the character capsule and segment
collision remain unchanged. These forms and palettes are authored Phyxel art;
no source character mesh or texture is read.

Importer v20 adds a reusable `tapered` appearance primitive to the same shared
bone-attachment path. One logical detail expands into four local-Y voxel slices
whose X/Z cross-section approaches an authored tip scale; the slices share the
existing bone transform, batching/LOD group, detach lifecycle, and visual-only
collision policy. The player hair crown and asymmetric sweep now narrow toward
their tips, while the boarder helmet and chest plate use stepped armor profiles.
The packaged v36 frames confirm the parts follow their characters without
floating or malformed geometry. The resulting silhouettes are less rectangular,
but the deliberate steps, blank face, and flat colors remain visibly provisional.

Importer v37 applies those reusable appearance primitives to the local player
instead of relying on camera work alone to establish the third-person anchor. An
original tapered tunic shell, clustered split hem, tapered forearm cuffs, and
tapered boot tops bring the crew treatment to 15 animation-following details;
slightly narrower player proportions distinguish it from Trask without changing
the capsule, locomotion, or route. The private importer still does not read a
source character mesh or texture. Packaged v57 close and ordinary follow-camera
captures confirm that all new parts resolve on the live rig, remain attached in
motion, and produce a more layered uniform silhouette. The result is clearer but
still deliberately low-detail voxel art rather than a reproduction of KOTOR's
character assets.

Importer v38 closes a narrative gap at the source-aligned command-deck survivor
marker. The private placement now instantiates Carth as a ninth animated NPC with
an original two-branch bridge report; no source dialogue, script, character mesh,
or texture is read. Entering the bridge completes the travel objective but only
reveals `receive_escape_orders`. The escape-deck objective remains hidden until
the player reaches Carth and selects the orders branch. The isolated v58 probe
observes that gate, completes all eight objectives, and captures the live dialogue
with player and survivor visibly separated under the attached third-person
camera. Its approach target is derived from Carth and Trask's source-aligned story
positions, stopping 2.2 metres short instead of overlapping the two characters.

Importer v39 turns Trask's separation into a short runtime confrontation rather
than ending on an unexplained disappearance. A reusable declarative `spawn_npc`
action creates an original-art armored antagonist at the private source-aligned
story axis, Trask faces and attacks him, a slash cue plays, and the two actors are
removed on independent delays. The generated-game action routes through the
normal `NPCManager`; it is not a KOTOR-only scripted entity path. The packaged
v59 playthrough observes the spawned actor, Trask's staging, and cleanup before
continuing through the command deck.

Importer v42 adds a physical escape-pod launch beat. An original six-voxel hatch
starts open across the pod shell, the interaction boards the player at an authored
interior seat anchor, parks a detached camera at a collision-surveyed pose, and
closes the hatch before showing the narrative card. Importer v57-v58 replaces the
old generic animation-preview workaround with a reusable `seat_player` action.
That action cancels locomotion, places the controller at an authored floor anchor,
and gives the normal character seat solver ownership of the integrated seat
surface and yaw. Standalone animation telemetry now exposes `is_sitting` and the
resolved `seat_surface`, so the packaged probe verifies physical seating rather
than inferring it from a clip name. `set_player_position` also accepts optional
yaw for other staging actions. The hatch remains fully open for a 1.25-second
boarding hold, which gives the detached camera a readable view of the complete
seated player before closure. The console and its interaction volume sit to the
side of the opening, avoiding the former foreground obstruction. The reusable
generated actions use normal shell, controller, door, and animation paths rather
than a KOTOR-specific runtime fork.

Importer v43-v53 makes the Trask confrontation deterministic and measurable. A
reusable `set_npc_position` action synchronizes an existing NPC's entity and
animated controller, clears retained locomotion, optionally suspends behavior,
and applies an authored yaw. Trask is placed on the source waypoint facing the
runtime antagonist, whose mark is tightened from 3.5 to 0.5 metres along the
paired source-waypoint axis. A detached side camera frames both complete actors,
then a delayed `release_camera` returns ownership to the normal player-following
rig after cleanup. Importer v45 initially added original blue/red 17-microvoxel
energy blades through reusable `equip_npc_item` actions and the normal
`NpcHeldItems` bone-following/effect path; no extracted weapon art is used. The
current v72 assets replace those coarse 1/9 m cells with 682-cell `# grid: 81`
models and move their point lights onto the same blade-anchored
`ItemEffectSystem` path as torches. Importer v46 moves
the player-observer trigger 1.8 metres to the opposite side of Trask along the
same source-derived actor axis, so the visible player no longer occupies Trask's
silhouette during the detached shot. The v78 exact-package
probe observes the authored actor and camera positions, both animation clips,
both live held meshes and point lights, both removals, camera release back to an
opaque visible player, and the subsequent zero-replan command-deck traversal.
The result reads as one staged beat with three separate silhouettes: the player
observer, Trask, and the antagonist. The measured player/Trask separation is
1.806 metres. The latest exact-package confrontation capture shows a blue core
on Trask's original held item, a red/orange core on the antagonist's, and the
matching colored light on the deck. Reaching that result exposed two general
engine data-loss bugs rather than an asset problem: kinematic faces did not carry
the material emissive flag, and the legacy cube/subcube/microcube conversion in
`ItemPropManager` discarded authored tint. Both paths now preserve those fields
and have focused regression coverage.

The same beat exposed a subtler animation-system shortcoming. The clip metadata
declares impact at progress 0.606383. The old coarse blade first overlapped at
0.323, but that phase depended on oversized microvoxels; the fine production
blade first crosses the victim near 0.05. `NpcHeldItems` now exposes the
held voxel object's world AABB, and standalone animation-state telemetry now
includes the current world AABB for every visible bone. The v78 probe samples
the whole swing, then requires blade/bone overlap and the start of `death_back`
in the same frame. Importer v72 drives impact and fall from the shipped fine
geometry rather than stale metadata or the former coarse envelope. The v107
exact-package run samples synchronized contact at attack progress 0.1649 and
death progress 0.0337, with the blade inside the victim capsule by 0.2455
metres horizontally and 0.1673 metres vertically. The strike now makes physical
and visual contact without making the weapon artificially thick.

Importer v53 also adds reusable cinematic world-overlay control. The
`set_world_overlays_visible` trigger action suppresses world-anchored nameplates,
speech bubbles, and interaction prompts while leaving mission HUD and compass
feedback intact. New Game resets visibility, and the confrontation restores it
alongside the player-following camera. The v78 exact-package capture therefore
keeps the staged actors and measured contact legible without losing navigation
or objective context. `set_nameplates_visible` remains a compatibility alias for
older definitions.

Importer v21 replaces Trask's same-frame disappearance with the first staged
story departure. Reaching the separation waypoint now suspends his Follow
behavior, clears its retained locomotion, plays the existing `point` clip, emits
an original spatial metal-impact cue after 1.1 seconds, and removes him after
1.5 seconds. The timing uses a reusable per-action `delay` field in the shared
trigger system rather than a KOTOR-specific timer. Generated games also expose
standalone animation-list/state queries, so the packaged probe observes the live
`point` clip before accepting the delayed removal rather than inferring staging
from the authored JSON.

Importer v22 fixes a topology-to-lighting mismatch exposed by the v37
third-person frames. Ceiling emitters previously occupied only one line through
the room-wide bounding-box centre; irregular or split walkmesh footprints could
put that line over empty space, leaving large rooms with only 6-9 lamp cells.
The dressing pass now selects one compact, collision-safe fixture per occupied
4 m X/Z tile and groups up to four adjacent grid-8 cells at the same ceiling
height. Every valid tile receives a fixture while source collision still wins.
The private output grows from 382 to 1,157 lamp cells and the worst large rooms
rise to 60-100 cells without changing occupied-cell count or actor clearance.

Importer v23 closes one conservative class of enclosure seam. A source-derived
`Metal` column must already contain at least four wall cells and rise at least
1.5 metres above its adjacent deck before the dressing pass extends it to the
topology-derived ceiling. Low rails, debris, absent walls, and door openings are
never candidates. The private output records 3,048 added cap cells, including
484 in the room where the post-Trask camera first exposed the defect. This
removes some jagged wall-to-roof bands without changing the proven route, but
the broader black gaps remain: walkmesh rooms do not by themselves classify
cross-room portals versus missing render enclosure.

Importer v24-v25 retunes and verifies the exploration view after a user review
correctly identified the old frame as a close debug chase camera. The authored
boom grows from 4.0 to 5.5 metres; the full packaged playthrough now requires an
open-room horizontal separation of at least 82 percent of that value rather
than accepting any generic three-metre trailing view. The measured v42 state is
5.399 metres with a +0.450 metre shoulder offset, visible opaque owner, 55 degree
vertical FOV, and -12 degree pitch both before and after combat. The proof image
is captured at that measured state instead of later beside collision-compressing
wall fragments. V25 also lowers the tracking point from 1.4 metres to 0.95
metres: the physical camera sits 0.45 metres lower, the complete player moves
up into frame, and less of the incomplete roof seam dominates the view. Collision
still shortens the boom in narrow spaces and the owner-fade contract remains
live; this is camera composition, not a collision bypass.

Importer v59 corrects the remaining genre mismatch in that otherwise functional
camera. KOTOR's exploration framing is centred behind the player, while the
previous +0.45 metre adaptive shoulder made the slice read like a modern MMO.
The authored boom remains 5.5 metres with the same 55 degree FOV, -12 degree
pitch, collision shortening, recovery easing, and owner fade, but its lateral
offset is now exactly zero and adaptive mirroring is disabled. The exact-package
probe surveys four headings through the real attached right-drag controls and
keeps the clearest collision-valid axis; it never detaches or bypasses walls.
The v86 representative interior capture measures 4.093 metres of horizontal
separation, effectively zero lateral offset, an opaque visible player, and the
complete centred avatar. A centred composition cannot slip sideways around the
same wall as a shoulder rig, so its proportional interior gate is 72 percent of
the authored maximum rather than 82 percent; both still reject the old generic
three-metre chase fallback.

Importer v60 fixes the party composition exposed by that centred view. The
shared `PatrolBehavior` follow mode now accepts target-relative lateral and
trailing offsets, validates them through `game.json`, and falls back to the
target centre when a requested slot has no navigation surface. Trask uses a
1.25 metre right / 2.5 metre trailing slot instead of following the player's
exact centre. The v93 packaged-camera proof measures a 4.092 metre centred boom,
3.523 metres of horizontal player/companion separation, and 1.728 metres of
camera-right separation. The probe now rejects an absent companion, less than
1.5 metres of world spacing, or less than 0.65 metres of visible lateral spacing
before it captures the third-person evidence frame.

Importer v61 improves the two unarmored crew silhouettes that the attached
camera makes most prominent. The player and Trask now use a smaller tapered
head shell, compact hair masses, narrower shoulder yokes, collar and harnesses,
and a less bulky torso/hip profile while retaining the same animated skeleton,
controller, collision and combat behavior. The generated definition is
`0.52.0-character-silhouette`; the actual v96 trailing-camera frame, rather
than the deliberately detached close-detail pose, is the visual acceptance
view for these proportions.

Importer v62 adds a general, data-driven character surface contract rather than
another Endar-Spire-only render special case. Character appearances, attachments,
and clustered parts now carry normalized roughness and metallic values through
JSON, full-resolution and averaged LOD parts, the cached instance payload, and
the instanced character shader. Omitted values reproduce the old response, while
the original crew treatment can give cloth and skin broad, muted highlights and
reserve tighter metallic response for yokes, harness hardware, and boarder armor.
Palette recoloring no longer overwrites authored attachment colors or surfaces.
The generated definition is `0.53.0-character-surfaces`; v97 close and ordinary
third-person captures verify the new path in the packaged Release executable.
The distant change is deliberately restrained: it improves material separation
but does not solve the still-coarse box-built topology.

Importer v63 addresses the most obvious remaining close-view topology defect
with a reusable engine primitive rather than a one-off mesh. Attachment shape
`rounded` evaluates a fixed 3x5x3 ellipsoid occupancy and emits 21 compact cells
in one animated bone group. Parsing, JSON round-trip, detach, exact cell count,
and collision neutrality are pinned by focused engine tests. The player-side
crew head shell now uses that primitive, giving the v98 close frame a stepped
jaw, narrower crown, and readable side contour while leaving the skeleton,
controller, facial detail placement, and normal 4.09 metre gameplay composition
unchanged. The generated definition is `0.54.0-rounded-character-topology`.

Importer v64 extends that reusable topology vocabulary to limbs without paying
the rounded primitive's 21-cell cost eight more times per actor. Attachment
shape `capsule` emits five symmetric tapered Y slices in one animated bone group;
parser round-trip, exact slice count, detach behavior, and collision neutrality
are covered by the focused character tests. Eight original, source-independent
crew attachments contour both upper sleeves, lower sleeves, trousers, and boots,
adding 40 visual parts per crew member while retaining the existing skeleton,
animation, LOD, and controller contracts. The v99 close and ordinary gameplay
frames show a restrained reduction in constant-width limbs without inflating the
silhouette. The generated definition is `0.55.0-contoured-character-limbs`.

Importer v65 replaces the crew tunic's four-slice rectangular taper with another
reusable engine primitive. Attachment shape `faceted` emits five solid
plus-shaped cross-sections, 25 cells total, and interpolates their X/Z extent
toward the existing `tipScale`. This preserves a solid animated centre plus
front, back, and side planes while removing the continuous cuboid corners; the
same primitive supports shoulder-widened clothing or depth-tapered armor without
special-casing this game. Parser round-trip, exact cell count, taper direction,
detach behavior, one-bone-group ownership, and collision neutrality are pinned
by focused engine tests. The v100 close frame shows stepped shoulder/waist and
corner facets while preserving the original chest panel, harness, belt, and
normal chase-view scale. The generated definition is
`0.56.0-faceted-character-torso`.

Importer v66 reuses that primitive across the hostile boarding force rather than
adding another engine-only shape. The helmet and forward chest plate now use
faceted cross-sections, and a new dark `Spine1` abdomen shell bridges the chest
and hip guard. All seven authored hostiles resolve 12 attachments within the
32-attachment parser limit; the visual layers remain collision-neutral and do
not change the proven navigation census. The v101 standing encounter shows a
narrower stepped helmet crown and better torso continuity while retaining the
red armor read, and the staged duelist still satisfies measured blade/head
contact. The generated definition is `0.57.0-faceted-hostile-armor`.

Importer v67 corrects the confrontation's remaining body overlap at its source.
The antagonist's authored strike distance is now 0.72 metres instead of 0.50;
the strict probe independently resolves the live spawned antagonist, compares
its position with the packaged `spawn_npc` mark, and requires at least 0.65
metres of horizontal actor-centre separation. The v102 capture shows distinct
Trask and antagonist silhouettes and foot placement while the synchronized
blade/head sample still overlaps by 0.145 x 0.075 x 0.136 metres. The generated
definition is `0.58.0-separated-confrontation-staging`.

Importer v68 replaces the victim's looping Preview-mode fall with a reusable
generated-game action, `set_npc_dead`. The action suspends behavior, clears both
movement ownership paths, enters the character FSM's terminal Death state, and
therefore plays once and holds the last frame. The importer gives the packaged
4.6-second `death_back` clip a further one-second ground-pose hold before
cleanup; the prior 4.7-second removal window exposed its final pose for only
about 0.1 seconds. The v103 exact-package probe observes `Death`, `death_back`,
and 4.6 / 4.6 seconds at completion 1.0 before removal, while its new evidence
frame visibly keeps Trask grounded beneath the still-staged antagonist. The
generated definition is `0.59.0-held-confrontation-death-pose`.

Importer v69 stops leaving the antagonist in the looping overhead strike after
impact. A delayed behavior-owned `standing` preview takes over only after the
0.94-second swing completes; the v104 exact-package probe observes that Preview
state alongside Trask's completed terminal Death pose. On this humanoid rig the
clip reads as a low guard rather than a fully upright exit, so antagonist
blocking remains a presentation target instead of being claimed complete. V69
also separates room-template cache compatibility from the importer release:
story-only changes can reuse source/layout-hash-matched private geometry. The
v70 import below reused all 19 room templates and finished in 2.3 seconds.

Importer v71 corrects that literal-clip mistake without hiding the engine gap:
the antagonist recovers to `idle`, whose live bone bounds measure 1.665 metres
high in v107 and visibly produce an upright figure. The need for semantic pose
names, weapon-ready layers, and a reusable cinematic timeline remains recorded
as KES-F02.

Importer v70 makes the controlled character visually unambiguous in the view
the player actually uses. The local player now has a warm flight-suit palette
and a three-part cyan/amber identifier on the rear `Spine2` surface, while Trask
retains the cool ship-uniform palette. The exploration boom tightens from 5.5
to 4.75 metres and the vertical FOV from 55 to 50 degrees. The definition and
probe require at least 0.20 RGB palette separation, 0.30 rear-marker contrast,
and two rear-facing marker parts; v104 measures 0.287, 0.783, and three. A new
opening capture is taken immediately after New Game, before briefing or any
detached camera, and visibly shows the complete centred player. The generated
definition is `0.61.0-third-person-player-identity`.

Importer v26 closes the internal skylight exposed by that wider camera without
guessing across real portals. For each room, the dressing pass flood-fills empty
X/Z cells from outside the padded walkable-floor bounds and roofs only the
remaining enclosed components; components larger than 4,096 grid-8 cells are
left untouched. The private output adds 4,604 ceiling cells in six rooms,
including 1,141 over the first boarding-party room, while the long corridor and
all exterior-connected openings receive none. The matched v42/v44 evidence
changes the pale sky above the visible player into an interior ceiling and the
complete two-module route still traverses with zero replans. Larger black portal
and boundary gaps remain deliberately unfilled until they can be classified
from stronger room-connectivity evidence.

Importer v27 gives the command deck its first source-aligned machinery. Two
coarse `plc_ends` records contribute only position and bearing to two instances
of a new original `ship_command_station` grid-8 asset; the importer never opens
the source model or copies its dimensions, materials, or art. Each station has
a stepped operator desk, tactical display, side diagnostic towers, and small
blue/green/red indicators. The slice now has 53 structures. A deterministic
three-quarter evidence pose selects one station in asset-local space rather
than forcing a symmetrical shot through the source-derived central partition.
The v47 packaged traversal reaches the furnished command deck and preserves the
complete route with zero separation, bridge, or pod replans.

Importer v28 closes a second class of interior ceiling gap exposed only after
the command deck was viewed through the real third-person rig. Some source
walkmesh bays use shallow, non-walkable `Metal` surfaces beside the walkable
`Steel` deck; treating only `Steel` as the room footprint left a pale exterior
opening above one command station. The importer now accepts bounded, one-to-
three-cell-thick `Metal` components that touch the deck at nearly the same
height as roof support. It rejects full-height walls, isolated high fragments,
and unbacked portals. The private output adds 12,048 classified support cells,
including 4,962 in the command room, while the older generic cavity infill
drops from 4,604 cells to 53. These supports receive a ceiling but never become
actor-height collision.

The playthrough now has a separate attached-camera command-deck proof. It walks
the real NavGraph route, moves the player into a geometry-valid three-quarter
lane, and turns the still-owned MMO camera with injected right-mouse input; it
does not use the detached evidence camera. The v48 proof keeps the complete
player visible at 5.399 metres with owner alpha 1.0, turns from -87.2 to -21.0
degrees, frames the command station, and completes the route with zero replans.
The matched v47/v48 images confirm that v28 replaces the pale opening with the
intended dark interior ceiling.

Importer v29 replaces several single-box crew details with a reusable shared
`appearance.attachments[].shape = "cluster"` primitive. One logical animated
attachment can now contain bounded, independently sized, positioned, colored,
and labelled voxel parts which all follow the same bone and remain visual-only.
The original crew treatment uses the primitive for a layered uniform chest and
back, belt with asymmetric utility pouches, and a six-part face. Importer v30
corrects those authored details to the humanoid model's actual local axes after
a close live-player capture revealed that the first face pass had been placed
on the back of the head. Parser, serialization, runtime construction, detach,
collision neutrality, limits, and color inheritance have focused engine tests.
No source character mesh, texture, palette, or extracted art is used.

The v50 evidence set separates three claims that were previously easy to
conflate: the ordinary attached follow-camera frame proves the behind-player
gameplay composition; an attached, input-turned command-deck frame proves camera
ownership and movement at the destination; and a detached close inspection
frame exposes the actual player construction. The last frame now shows facial
pieces, hair, layered uniform panels, belt, and pouches on their intended sides.
It also makes clear that the current result remains deliberately coarse voxel
art rather than a close reconstruction of KOTOR's character rendering.

Importer v31 applies the same evidence-led axis correction to the boarding
force. The older armor treatment had been authored under the opposite local-Z
assumption, putting the bright crossed harness and visor treatment on the rear
of a hostile. The corrected original silhouette puts the backpack on -Z and
all face, chest, pauldron, harness, hip, and holster details on +Z. A five-part
helmet-face cluster adds visor, brow, cheeks, and chin guard; a four-part chest
cluster adds a sternum ridge and plate facets without changing collision. The
v51 live encounter capture verifies the details on the direction both animated
boarders actually face, rather than relying only on JSON sign assertions.

Importer v32 turns the private door census into a source-independent portal-
framing pass. The two modules contain 20 door records, including one coincident
same-axis seam record; deterministic spatial deduplication therefore places 19
original `ship_bulkhead_frame` structures. The pass reads only position,
bearing, and broad portal category, cardinalizes and grid-snaps the result, and
does not infer a moving leaf, lock, script, or source dimensions. The reusable
grid-8 frame keeps a full three-metre clear opening and uses non-emissive status
markers, so it gives legitimate room transitions an authored steel/brass
silhouette without consuming more of the renderer's constrained point-light
budget. Only the two already-authored progression doors remain moving doors.

Importer v33 opts the slice into a reusable collision-recovery policy after a
user review emphasized that the player-following third-person view is part of
the game, not merely a debug camera. The MMO rig still snaps inward immediately
when new solid geometry intersects the boom, but the new data-driven
`collisionRecoverySpeed` limits only its unobstructed outward return. The slice
authors 8 metres per second, removing the one-frame corridor-to-room framing pop
while retaining the 5.5-metre clear-room composition and collision safety. Zero
preserves the engine's previous immediate-restore behavior for existing games.

Importer v34 adds a private render-shell stage after the walkmesh topology pass.
It reads room MDL/MDX geometry, applies the complete node transform plus LYT room
placement, rejects horizontal/background/NULL surfaces, and maps texture-name
semantics only to a small set of original Phyxel materials. No source texture,
UV, lightmap, or audio data is opened or copied. Across 19 physical rooms it
examines 118,051 triangles, emits 77,263, rejects 40,709 horizontal faces, and
rejects 52 oversized faces. The oversized guard is essential: the private
`m01ab_10a` model contains a star-sphere triangle whose candidate AABB would
otherwise span more than 504 million grid cells. Source WOK/MDL/MDX hashes and
the importer version drive a deterministic cache; an unchanged second import is
byte-identical and completes in about two seconds instead of re-voxelizing every
room.

The first render-shell package was deliberately rejected by the exact
playthrough even though strict smoke passed. Conservative wall rasterization
entered the authored route, first causing `no_path`, then collapsing the camera
boom to zero over a thin non-walkable interior ledge and hiding the local player.
Importer v36 now makes the walkmesh authoritative for both actor and camera
clearance: it removes render-only cells through a 2.125-metre volume over
walkable deck and conservatively classified thin connected interior ledges, with
a one-voxel horizontal halo. Tall walls and isolated exterior fragments remain.
The final private shell retains 923,770 render-derived cells, removes 55,411
false interior cells, and compacts 1,687,634 combined cells into 57,584 boxes.

The fourth importer revision also applies a deterministic, original ship-
interior dressing pass derived only from walkable topology. It adds 169,536
ceiling cells at three metres of clearance, 1,157 distributed emissive panel
cells, and 38,480 metre-rhythm floor-trim cells. Existing source-derived collision
always wins, and the pass reads or copies no source render mesh, texture, or
art. The private manifest records per-room dressing counts so the result can be
compared between imports.

The tool refuses to write inside the repository unless explicitly overridden.
Generated output carries a local-only notice and source hashes for repeatable
comparison. It does not copy textures, render meshes, audio, dialogue, scripts,
or other KOTOR resources.

## Current packaged baseline

The current v68 / importer-v68 Release package contains a pre-baked switched-
world database, and renders 7,584 compacted clusters and 86,839 faces in the
database-backed smoke sample. It boots the exact authored non-streaming region,
places all 19 source-derived room templates, 19 original portal frames, the
source-aligned original props, and the original pod shell, console, and moving
hatch, enters
gameplay from the shell, moves approximately 1.9 metres horizontally under
injected input without vertical loss, and exits cleanly through the test API
with process code 0. The current runtime builds 4,841 walkable columns, 7,719 graph
surfaces, and 5,145 walkable NavGrid cells. It registers 523 live
emissive voxel lights, including sparse
alarm strips, localized blue service panels, and the original terminals.
Rendered-face samples vary
materially with the smoke camera's final pose, so cluster count and behavioral
assertions are the stable comparison rather than treating one face sample as a
fidelity score.

The slice now uses the authored `third_person` / `wow` camera in the real
single-scene standalone. The v104 strict live probe measures a 4.163 metre
horizontal camera separation and effectively zero lateral offset in a
representative interior stretch, observes the player in the main render pass, and confirms
the authored -12 degree exploration pitch before and after tactical combat.
`GameShell` applies the documented data-driven rig knobs and reapplies them when
tactical combat recreates the exploration rig; the previous path silently
returned to the MMO rig's 8 m default. Click-to-move opts its externally driven
character velocity into the MMO behind-body follow, so path traversal no longer
leaves a stale, side-on camera. Mouse drag continues to suspend automatic follow.
The controlled v104 third-person evidence frame captures that same 4.163 metre
state at the authored 50 degree FOV and keeps
the complete centred player plus useful forward room context
visible, with Trask in a separately measured party slot: 3.881 metres of
horizontal player/companion separation and 1.723 metres of camera-right
separation. More severe collision fades the local player by camera-to-body
capsule clearance instead of letting the body fill or clip through the view.
Real-time nameplates now exclude the local player: the HUD already owns player
health, and a plate over the camera's visual anchor obstructed the third-person
composition without adding targeting information. User review correctly made
the acceptance rule explicit: a visible, visually distinct avatar and
player-following third-person
view are core gameplay requirements, not optional evidence-camera polish. The
v104 opening frame proves that contract immediately after New Game with a 3.779
metre attached boom and owner alpha 1.0; the later open-room frame independently
proves it after movement and combat. Collision-compressed corridor framing
remains visibly less consistent and is still a presentation-quality target.

The generic standalone smoke gate now enforces that rule instead of relying on
the Endar Spire's deeper probe to notice a regression later. `/api/state`
exposes the live camera mode; for a `third_person` game smoke requires both the
real player and camera to move in the same horizontal direction, a non-collapsed
trailing boom, and an opaque, unhidden camera owner in the main character pass.
The current private Release package passes that stricter gate: its 0.5-second
input injection moved the player from Z 20.122 to 22.162, left a 4.646-metre
horizontal boom as the collision-recovery policy restored the clear-room
distance, reported owner alpha 1.0, and drew five characters in the main pass.

Importer v8 also authors a compact five-panel HUD instead of inheriting the
engine's all-purpose RPG showcase. The exploration view shows a smaller compass,
a 240-pixel health bar, and only the current mission; completed objectives remain
available to the full quest-log binding but no longer accumulate on screen. The
fantasy `gp` readout is absent. This uses new reusable `objectives.active` and
`objectives.activeAny` bindings without changing the default HUD contract.

The gameplay pass adds one animated briefing/following companion, one stationary
command survivor, and seven hostile boarders at private source placements, eight
chained objectives, and eight source-aligned/event triggers. Two source-aligned opening bulkheads use
an original Phyxel voxel design (no extracted art), placed from the private
door center/bearing records. They render as kinematic objects, expose
interaction points, block characters while closed, and swing through the
normal door manager.
The pod shell now has a third authored door: a normally open launch hatch driven
by the same manager and deliberately closed during the escape action.

The packaged-game test API has exercised conversation start, observable choice
state, choice selection, node transition, objective completion, and revealing
the next objective. A deterministic packaged probe walks 58.2 metres through
the imported corridors to the encounter volume. It verifies a three-participant
real-time fight: after the first boarder dies through the damage funnel combat
remains active and the objective remains incomplete; after the second dies,
combat ends, `repel_boarders` completes, and `reach_command` is revealed.

Navigation now builds after deferred grid-8 structures are present. The
dressed empty authored world has 4,221 walkable columns out of the 18,432-
column chunk box (7,022 graph surfaces), rather than treating every column as
walkable through a generated flat plane. The increase from the structural
baseline's 4,578 surfaces includes disconnected top faces on the new ceilings;
the interior route remains on its intended component. A live packaged-game
probe finds the short player-to-
briefing-NPC path in 7 expanded nodes and the opening-to-command route in 903
expanded nodes; the latter smooths to 25 waypoints and traverses both source
modules, including their elevation change.

A packaged-door probe observes both doors closed at 0 degrees. The opening
leaf begins story-locked, and a direct `/api/door/open` request is denied. The
probe starts Trask's briefing, selects the direct departure branch, and verifies
that the node's stable-ID `unlock_door` action removes the lock. Only then does
the API open it to a settled 90 degrees and close it back to 0 degrees. The
Release package still passes the full standalone smoke contract with both
doors registered and 60 kinematic door faces in the render buffer. A cross-door
NavGraph query is honestly blocked while the first leaf is closed (225 nodes
explored), becomes a direct two-waypoint route after it settles open, and is
blocked again after it settles closed.

The repeatable packaged-slice probe in `tools/kotor/probe_kotor_slice.py` reads all
placements from the private generated definition. It confirms the story-lock
and briefing-unlock contract, that the player walker rejects the closed-door
route, accepts it after opening, and that Trask routes through the opening and
reconverges 2.99 metres behind the player. The probe then recloses the leaf
between Trask and the player, observes the blocker
return, and retreats the player without driving the door API. Trask detects the
failed route, requests traversal of the nearby unlocked bulkhead, opens it, and
reconverges to 4.36 metres. The executable then exits through orderly shutdown.

The end-to-end packaged probe in `tools/kotor/probe_kotor_playthrough.py` likewise
contains no source-derived placements. It reads the private definition, takes
the briefing branch, opens both bulkheads, resolves the two-enemy boarding
fight, follows the authored Trask separation beat, reaches the command deck
without an early victory, completes Carth's required orders branch, continues
into the escape module, and resolves the
five-enemy pod-room fight. It verifies that merely entering the pod region does
not win; injecting the bound Interact key completes the eighth objective and
reaches the victory screen. The two combat-victory events advance only their
matching encounter objectives. The Release process then shuts down cleanly.
The latest strict run opens all three doors, defeats all seven boarders, completes
all eight objectives, reaches victory, traverses the separation, bridge, and
pod approaches with zero replans, and exits with process code 0. The pod action
also produces two observable active sounds before victory: an original console
activation cue and a launch/airlock whoosh. It then displays the packaged
`ESCAPE POD AWAY` narrative card and reaches victory after acknowledgement.
Before that card, the v86 run verifies the detached launch camera, exact integrated
seat surface, seat-solver ownership, `sitting_idle` playback, open-hatch boarding
hold, subsequent hatch motion, and fully closed leaf.
The v103 run additionally resolves the runtime-spawned antagonist against its
authored mark and measures 0.720 metres between the live actor centres, above
the 0.65 metre non-interpenetration floor, while preserving synchronized
blade/head contact. It then proves the 4.6-second fall reaches and holds its
terminal Death-state pose before cleanup and returns to the opaque player-owned
gameplay camera.
The v37 run additionally requires Trask to remain present immediately after the
separation trigger, reads `point` from the packaged character animation state,
and observes removal only after the delayed action becomes ready. Its sampled
departure interval was 0.508 seconds after the first animation-state request;
the authored removal delay remains 1.5 seconds from trigger fire.

The v47 probe also records the shipped light census. The distributed panels and
new command stations produce 519 unique emissive-voxel point lights; the
renderer uploads its nearest 32-light budget and reports the other 487 as
intentionally unselected for the current camera. Selection/sort cost measured
0.0078 ms, emitter hashing 0.0049 ms, and the one-time reconcile 0.4850 ms. The
matched v42/v47 captures show the
player, armor, walls, and deck detail reading substantially more clearly while
the complete route still passes with zero replans. Strict smoke cold startup
measured 48.675 seconds on this run and remains dominated by texture-atlas
construction.

That audio pass closed a reusable generated-game gap. Declarative trigger and
dialogue actions can now use `play_sound` with a named sound-catalog event,
optional volume, and optional world position. Generated games route the action
through `SoundRegistry` rather than accepting brittle raw file paths, and the
packaged playthrough reads the live `AudioSystem` pool to prove playback rather
than inferring it from the definition.

The playthrough probe can also capture a private, pre-interaction evidence
frame. It derives a three-quarter camera pose from the generated definition and
the known dimensions of the original console, parks the packaged game's camera
through the detached-camera API, then restores gameplay ownership before using
the pod. This exposed two useful limitations. A straight-on view put the player
between the lens and console, while a wider offset crossed a nearby wall; the
final constrained offset shows the console and room honestly. The v5 console's
stepped desk and raised monitor silhouette read, but its large emissive controls
and display clipped toward white under the room lighting. Version 6 replaces
those surfaces with cyan, green, and brass non-emissive panels plus small
localized emitters; the private Release capture now preserves the intended
color separation. Later review found that the broad cyan/green/brass banks still
read like a generic test panel rather than ship machinery. The current original
asset revision keeps the exact 2.500 x 1.750 x 0.750 metre footprint but rebuilds
the silhouette as an armored cabinet, stepped guarded desk, recessed display,
asymmetric cheeks, and service spine. Its large surfaces are now Steel, Metal,
or Slate, with color limited to sparse status emitters. The v95 pod capture
proves the neutral cabinet and complete player together in the shipped renderer;
more nuanced material response remains an engine/art-system target.

The first-enemy evidence pass exposed a more general detached-camera defect:
detaching during tactical combat inherited the active rig's orthographic
projection and scale, so a nominally close perspective pose still showed most
of the ship. The test API now accepts explicit perspective/orthographic
projection, FOV, and orthographic scale; releasing the camera also reapplies the
unchanged gameplay rig's projection. The corrected private v28 frame is a close
perspective encounter view, while normal gameplay remains the authored moving
third-person camera.

That probe also found and closed a graph/controller parity defect at the
one-metre module transition. The original smoothed route began in an open cell
but entered a centre-only corridor later. Its start waypoint therefore received
the loose 0.5-metre arrival radius, allowing the physical body to advance from
outside the exact line proven by the edge sweeps; one replan happened to insert
an aligning cell-centre waypoint. `NavGraph::arrivalRadii` now inspects each
outgoing smoothed segment and marks its start tight whenever any swept edge in
the segment has restricted lateral slack. The rebuilt Release package traverses
the unchanged route with zero replans, reaches victory, and shuts down cleanly.

Locomotion now resolves translation speed from the clip selected by the current
FSM state before integrating movement. Previously, the first Idle-to-Run frame
read the outgoing `idle` clip, emitted a false missing-speed error, and moved at
the 8 m/s fallback before selecting `run`. A transition-frame regression pins
the authored 3.766 m/s run speed. Release smoke moved 1.90 metres during its
0.5-second input hold, and neither smoke nor the full packaged-slice probe added
a new fallback error to the runtime log.

## What Phyxel is doing well

- Grid-8 switched-world geometry preserves the source level's scale and
  topology compactly enough for a whole two-module greybox.
- The data-driven NPC, dialogue, objective, trigger, HUD, and shell systems are
  sufficient to express the opening briefing without game-specific C++.
- The standalone test API makes packaged-game behavior observable and allows
  failures in shell-only behavior to be distinguished from editor success.
- The same camera rig, MMO controls, wall collision, animated-character render,
  and tactical-camera transitions can support a visible-player KOTOR-style
  third-person loop once the root camera definition reaches the shell.
- The micro-occupancy NavGraph can derive a connected multi-level route from
  the imported walkmesh templates once it is built at the correct lifecycle
  point.
- The package can remain legally clean: reusable code is committed while all
  source-derived data and builds remain private.

## Shortcomings exposed so far

- Static grid-8 template structures originally went through the wrong world
  edit path. The loader now defers them until the switched world exists and
  invokes `spawn_template` explicitly.
- The generic VoxFound action bridge treated unknown actions as fills. Unknown
  actions now fail, and `spawn_template` has an explicit route.
- Authored non-streaming worlds originally booted a hard-coded region and
  clipped the imported level. Boot configuration now retains the definition's
  exact region and streaming choice.
- Packaging did not discover project grid-8 template references and omitted
  animation data. Referenced templates are now resolved project-first and are
  packaging errors when missing.
- The initial door package passed smoke while silently omitting the referenced
  kinematic door template because dependency scanning only inspected static
  structures. Door templates are now boot-critical package references too;
  the corrected package loads one template and registers both authored doors.
- The smoke test once accepted falling as movement and silently force-killed a
  game whose shutdown route was absent. It now requires horizontal motion,
  rejects a multi-metre fall, and verifies accepted orderly shutdown. It also
  used to prove only that some gameplay camera moved, allowing a third-person
  game to pass with a missing, hidden, or stationary avatar. Live camera-mode
  observability now activates the visible-player/following-camera contract for
  third-person packages.
- Standalone dialogue HTTP routes and command names had drifted apart. The
  standalone now implements state, advance, choice, end, and shutdown commands
  used by the public server routes.
- NPC navigation initially built before deferred switched-world structures
  existed. It now rebuilds after the region and templates are live, using the
  routed grid-8 occupancy shared by collision and rendering.
- Authored interiors had no way to request a terrain-free world. Using `Flat`
  created a hidden floor across the full chunk box and made every X/Z column
  look navigable. The reusable `Empty` world type now creates an air-only
  authored region, does not stream, and accepts templates/fills normally.
- The public objective HTTP routes had no standalone command backing. Packaged
  games now wire their own `ObjectiveTracker`, giving the harness editor-parity
  list/add/complete/fail/remove/clear behavior.
- Generated real-time games decided victory by inspecting the turn-based
  initiative order, which is empty by design; any single kill therefore ended
  a multi-enemy fight. Generated games now rely on `CombatDirector`'s shared
  side map and only emit victory after the last enemy-side participant leaves.
- Autonomous 8-metre sight aggro could begin a one-enemy fight just before the
  authored group volume. The importer arms this encounter at 10 metres, and a
  regression probe confirms both source-placed boarders join before combat.
- Kinematic mover boxes originally pushed debris but were ignored by the
  character controller. Character blocking is now an explicit per-object flag:
  doors opt in, while held weapons and animated decoration remain non-blocking.
- Generated games exposed door HTTP routes without standalone command backing,
  so packaged doors could not be deterministically inspected or driven. The
  standalone shell now publishes its DoorManager and supports list/open/close/
  toggle/lock parity. Placed-object prompts also render at their interaction
  point instead of being hidden by an NPC-only prompt branch.
- The imported layer began as collision-oriented walkmesh geometry rather than
  a finished interior. Importer v4 now closes the rooms with original ceilings,
  deck seams, and emissive panels; Release captures read as an enclosed ship
  instead of an outdoor collision shell. Importer v6 adds the first original
  pod-console landmark. V12 adds alarms, and v15 adds deterministic wall bays,
  slate damage, high conduits, and framed service panels. V16 promotes source
  placement anchors into 26 instances of six checked-in original prop assets;
  the encounter capture now includes shallow scorch/debris treatment without
  blocking the proven route. Those physical props shift the runtime graph only
  slightly, from 4,221 columns/7,022 surfaces to 4,224 columns/7,018 surfaces.
  V18 adds the first large power cabinets, breach frame, and pod cradle, but
  furnishing coverage remains sparse and encounter composition is still mostly
  systemic rather than deliberately staged.
- The v37 third-person evidence made the presentation gap unambiguous. V22's
  footprint-aware fixtures materially improve player, wall, armor, and deck
  readability in the matched v38 frames without changing navigation. V26's
  exterior flood-fill now closes the internal ceiling hole above the first
  boarding-party room while preserving exterior-connected portals. Larger wall
  and boundary gaps still expose black voids. V28 classifies shallow deck-
  adjacent non-walkable surfaces and closes the pale opening above the command
  station without sealing portals. Some deck panels remain much
  brighter than adjacent materials. Clustered facial features and layered crew
  clothing now replace the blank-face baseline, but the box-built characters
  still lack nuanced topology and material response. These are current
  shortcomings, not the
  intended visual finish of the recreation.
- Large emissive console surfaces lost hue and surface detail under bright local
  lighting. The v6 asset mitigates this with colored diffuse panels and small
  emitters, but the renderer still needs a reusable tone/exposure treatment for
  games that require broad saturated emissive displays.
- The armed confrontation found two reusable kinematic-material gaps: emitted
  face metadata omitted the emissive flag, and legacy template conversion lost
  tint on cube, subcube, and microcube voxels. The renderer and conversion path
  now preserve both properties, including in shadow input, and focused tests
  cover the packed face metadata and all three legacy template tiers. This makes
  original colored held items viable without game-specific rendering code.
- The staged casualty exposed an authoring-semantic gap: arbitrary
  `play_npc_animation` actions correctly use looping Preview mode, which makes
  them unsuitable for a terminal fall. Generated games now expose
  `set_npc_dead` as a distinct cinematic action backed by the existing Death
  FSM, and the exact-package probe requires the one-shot to reach its held final
  frame before delayed removal.
- Detached evidence cameras are deterministic but not collision- or visibility-
  aware. A mathematically valid framing pose can sit behind a wall or be
  occluded by the player. The console probe now uses a tested, asset-relative
  offset, but a reusable camera-pose validator would make visual regression
  capture safer for arbitrary authored rooms.
- Screenshot-heavy teardown exposed an invalid Vulkan ownership path rather
  than merely variable cleanup latency. The old synchronous capture reopened
  `m_lastImageIndex` after `vkQueuePresentKHR`, transitioned a presentation-
  owned image, and could leave the driver stuck at the later shutdown idle.
  Test/editor mode now records the final HUD-composited image into one host-
  visible buffer per frame slot before presentation; the API only waits for and
  maps that completed copy. Normal player launches do not enable the transfer.
  `VulkanDevice::cleanup()` also waits idle before resource destruction. The
  v95 ten-capture exact-package traversal exits naturally in 0.700 seconds with
  code 0, while both production pre-bake and strict smoke also exit naturally.
- Static collision currently doubles as navigation input. The new ceiling
  layer therefore contributes disconnected, theoretically walkable top
  surfaces to the graph even though the player remains inside the ship. A
  reusable navigation include/exclude contract for authored structures would
  avoid spending graph work on decorative or unreachable surfaces. V28 makes
  the limitation measurable: its classified overhead surfaces increase graph
  surfaces from 7,048 to 7,107 while walkable columns remain 4,230 and the
  controller's NavGrid remains 4,424 cells.
- Closed doors initially blocked characters but remained invisible to the
  NavGraph. Runtime fixtures now expose their exact transformed voxel AABBs;
  the generated shell feeds closed leaves to the non-voxel obstacle overlay and
  incrementally rebuilds only changed columns when a leaf settles. Affected
  cached paths and active NPC paths are invalidated without rebuilding the full
  18,432-column region.
- Follow-mode companions originally stalled indefinitely when a door divided
  an otherwise valid route. A failed route can now make a constrained traversal
  request: only a nearby, unlocked door whose leaf separates follower and target
  may open. The packaged recovery probe confirms this without remote-opening or
  allowing an NPC to bypass a lock.
- Door interaction had no reusable key contract, and declarative dialogue or
  trigger actions could not address a door by its stable `game.json` ID. The
  DoorManager now distinguishes locked/unlocked interaction results, checks an
  authored inventory key when present, resolves source IDs to runtime placed
  objects, and generated games support lock/unlock/open/close/toggle actions.
  The importer uses source UTD evidence to keep `end_door02` story-locked until
  the briefing action; it does not fabricate a key for script-driven KOTOR
  doors.
- The named-NPC test API silently failed in modern generated games: callback
  setup forwarded dialogue handling into `NPCInteractionHandler`, while the
  direct `InteractionManager::interactWith` path checked only the obsolete
  fallback callback. Direct and physical NPC interaction now use the same
  handler, allowing the packaged probe to reach and verify dialogue node
  actions.
- Generated games emitted an undifferentiated `combat_victory`, so sequential
  authored fights could satisfy the wrong victory-shaped trigger.
  `start_combat` now retains an authored encounter ID and includes it in both
  kill and escape victory payloads. The packaged playthrough proves the
  two-enemy and five-enemy consequences remain independent.
- Story departures had no declarative way to coordinate a readable gesture,
  sound, and clean removal. Trigger actions now support independent delays;
  generated games can put an NPC animation into authoritative Preview playback,
  clear stale AI locomotion, and remove the actor through `NPCManager` later.
  The v37 packaged probe observes Trask's live `point` clip before the delayed
  removal and still verifies the entity is absent before the command-deck beat.
- Smoothed-path arrival radii originally considered only the waypoint's own
  cell. An open waypoint could therefore advance loosely into a later tight
  crossing even though the physical body was outside the exact swept line.
  Arrival radii now include the minimum lateral slack of the outgoing segment;
  33 click-to-move/navigation regressions and the strict packaged playthrough
  pass, with zero retries on the previously failing transition.
- Locomotion translation originally sampled the outgoing clip before the
  frame's animation-selection pass. An Idle-to-Run transition therefore used
  the fallback 8 m/s for one frame despite `run` having authored metadata. The
  integrator now resolves the destination clip up front; fallback diagnostics
  also name the intended clip rather than whichever clip played last frame.
- Single-scene generated games had no active `SceneManager` scene, so
  `GameShell` silently ignored their root `camera` block and fell back to its
  first-person defaults. Generated shells now supply that root definition to
  the shared resolver. Tactical combat also preserves and restores the authored
  exploration pitch instead of leaving the camera at its combat elevation.
- Camera rig tuning was documented but, except for `eyeHeight`, ignored by the
  generated runtime; a tactical swap also recreated the 8 m MMO default. The
  shared shell now validates and applies distance/range, FOV, eye height,
  orthographic scale, pitch clamps, and zoom step, then reapplies matching
  exploration settings after temporary rig swaps. The slice uses that general
  path rather than a game-specific camera fork.
- The perspective projection itself was still hard-coded to 45 degrees even
  after the shell applied an authored rig FOV. `Camera` now uses its live FOV
  consistently for projection, shadow fitting, LOD, and picking, and the test
  API publishes it. Importer v12 authors 55 degrees for the ship interior; the
  controlled post-Trask frame keeps the complete player visible with more room
  context even while wall collision shortens the 4 m boom to about 2.75 m.
- MMO camera follow was gated on keyboard-owned locomotion, so click-to-move
  turned the character along its path while the view retained a stale yaw. The
  shared controller can now follow externally driven controller velocity;
  generated click-to-move games enable it only while the path walker is active,
  and held mouse orbit still takes precedence.
- Wall collision previously jumped directly from a fully opaque local player to
  binary suppression only after the camera entered its body capsule. The shared
  renderer now applies a smooth clearance-based owner fade without invalidating
  the cached character blob, retains the player's shadow, and exposes live alpha
  to automation. The packaged v38 playthrough measures alpha 0.618 in the close
  band, 0.0 at the eye point, and 1.0 after restoring gameplay ownership.
- A visible player and moving third-person view are requirements for this study,
  not presentation polish. The corrected camera is functional, and the packaged
  v38 playthrough holds a 3.94 m clear trailing separation and measured +0.45 m
  shoulder offset, preserves the authored 55 degree FOV and -12 degree pitch
  through combat, and draws the complete player. The shared rig now evaluates
  mirrored and centred collision-safe shoulder paths, while the fade prevents the
  local body from obstructing or clipping through a fully collapsed view. Importer
  v19 combines muted original crew/boarder palettes with rotated,
  animation-following visual attachments; a boarder reads as helmeted and
  armored rather than as a recolored crew figure, while the player now has a
  visible hair silhouette, crossed uniform harnesses, belt, and asymmetric
  pouch. The previous axis-aligned-only attachment contract made straps and
  canted equipment especially crude; reusable bone-local rotation is parsed,
  serialized, clamped, transformed, and covered by engine tests. Importer v20
  additionally replaces selected single cuboids with four-slice tapered forms;
  JSON validation, runtime construction/detach, unchanged collision, and the
  packaged v38 player/encounter frames are all verified. Importers v29/v30 add a
  bounded multi-part cluster primitive to that same shared animated attachment
  path, then use it for a layered uniform, utility belt, and simple face. The v50
  close live capture caught and verified a local-axis correction which JSON and
  lifecycle tests could not reveal. The details materially improve recognition,
  but the remaining box construction, rigid head topology, and flat materials
  are still visibly below a high-fidelity character, clothing, or facial
  system. The
  erroneous local player nameplate is removed, and importer v8 replaces the
  dense generic HUD with a compact active-mission layout.
- Packaging previously overlaid an existing output directory. Stale settings,
  logs, screenshots, and world databases could survive into a nominally fresh
  build; in this study a saved tactical pitch overrode the authored camera.
  Packaging now replaces the exact guarded output directory, includes validated
  BC7 texture caches alongside authoritative sources, and smoke-tests an
  isolated copy so the Release directory remains pristine. The full narrative
  probe now offers the same isolation: evidence capture once persisted a
  detached-camera pitch into the deliverable while all progression checks still
  passed. It now asserts the authored pitch itself and can copy the package to a
  temporary directory before traversal. The v47 isolated proof left the final
  909-file package with no settings, log, or screenshot artifacts. Production
  also now rejects a supplied definition that differs semantically from an
  existing project's `game.json`; definitions scaffold new projects and cannot
  silently refresh generated assets in an old project.
- The production path can now pre-bake a generated switched world using the
  packaged standalone itself. `produce_game.py --prebake-world` boots an isolated
  package copy in automation mode, waits for generated clusters, saves through a
  deliberately narrow test-only command, shuts down cleanly, and copies only the
  validated database into the deliverable. This slice saved 30 populated chunks
  (790,937 compressed bytes) to a 1,015,808-byte database. Strict smoke startup
  fell from 80.134 to 75.053 seconds and preserved all 34,567 rendered faces.
  The complete v33 database-backed playthrough then opened both doors, defeated
  all seven hostiles, completed all seven objectives, reached victory without a
  path replan, and exited with code 0. Texture-atlas construction still dominates
  the cold start, so pre-baking is a correctness and packaging improvement rather
  than a sufficient startup-performance solution.
- The current v107 / importer-v72 production run creates a clean 913-file package,
  including both action-referenced held-item templates, and saves 30 populated
  chunks (2,075,861 compressed bytes) into a 2,318,336-byte database. The
  production pre-bake completed with a natural shutdown, and the required
  Release smoke gate exited with code 0; the v72 production smoke reported
  61.497 seconds to API readiness and another 0.130 seconds to the already
  database-backed world. Atlas construction still dominates cold startup. The
  subsequent v107 isolated exact-package traversal opens all three doors,
  defeats all seven hostiles,
  completes all eight objectives, observes Trask's `point` departure, completes
  Carth's newly required command-deck orders branch, observes the staged
  facing confrontation with visibly blue/red 682-cell fine-grid held blades,
  one blade-anchored point light apiece, measured blade/capsule contact
  synchronized to Trask's fall, a
  completed 4.6 / 4.6-second terminal Death pose held before cleanup, observes
  the antagonist in a behavior-owned upright `idle` Preview recovery rather than
  the looping attack, observes physical pod launch, and reaches victory with
  zero separation/bridge/pod
  replans. It verifies seat-solver ownership and the integrated seat surface,
  captures the requested evidence frames, and exits naturally with code 0;
  shutdown itself takes 0.862 seconds. It proves the authored -12 degree pitch,
  50 degree FOV, 3.977 metre collision-valid interior boom, effectively zero
  shoulder offset, 4.018 metre companion spacing, and 1.575 metre camera-right
  companion separation. Its separate immediate-start proof measures a 3.779
  metre attached boom, owner alpha 1.0, and the player-only rear identifier.
  The earlier apparent cleanup-only diagnosis was
  incomplete: a v94 console-art run reproduced the stall at the newly explicit
  device wait. Screenshot capture had been transitioning a swapchain image
  after presentation, outside application ownership. The renderer now records
  the final HUD-composited image into a per-frame readback buffer before present,
  and the synchronous API maps only that completed buffer. Waiting idle before
  resource destruction remains required, but no longer has invalid presentation
  work to wait on. The required smoke and the exact twelve-capture traversal both
  exit naturally. The run also preserves the
  opaque visible player, and
  attached-camera command-station framing after a measured 68.14-degree player-
  owned orbit from a clean package. A separate close
  inspection capture verifies the oriented v70 clustered player details, and
  the encounter capture verifies the oriented v31 hostile armor. All 19 v32
  portal frames load, the light census is 523 registered / 32 uploaded / 491
  unselected. The
  packaged `0.63.0-fine-energy-blade-contact` definition matches the project
  definition byte-for-byte (SHA-256
  `974F21759FC4C2B9A8C14F61818904291C1313F8434A46A8B7B0BDD1C7DC84C7`);
  the private importer definition is semantically identical and differs only by
  LF versus CRLF serialization. All 19 private room templates match
  byte-for-byte. The
  portal-frame asset still matches its private source. Automation shutdown no
  longer saves player/settings state, and detached cinematics cannot replace the
  last gameplay-rig camera in a real profile: the deliverable remains at 913
  files with no settings/log/ImGui debris and zero `player_state` rows after both
  production gates and the isolated exact traversal. A textual package scan finds
  no private KOTOR source path. Release symbols retain expected build-path
  provenance, but no installed-game path.
- Importer v74 advances the first boarding pair to the reusable ranged-weapon
  path and produces definition `0.64.1-ranged-encounter-ordering`. The original
  `energy_pistol` is a 975-cell `# grid: 81` held model with a manifest grip and
  item-authored muzzle anchor. `RangedWeaponBehavior` keeps range, checks
  tactical line of sight, and requests shots through the generated-game host;
  `RangedWeaponSystem` owns travel time, moving-target resolution, blockers,
  hit radius, combat i-frames, damage, and renderer-neutral launch/impact
  events. The shell turns each launch into a red travelling VFX projectile with
  an authored point light instead of routing firearm damage through spells.
  Focused C++ coverage proves delayed travel damage, moving targets, blockers,
  range rejection, and i-frames. Launch telemetry now also carries the spawned
  visual instance ID, so a packaged test can prove that the renderer mirror was
  created rather than inferring a bolt from headless damage alone.

  The first Release attempt exposed a package dependency gap: the packager
  followed cinematic `equip_npc_item` actions but not an NPC's declarative
  `weapon`, allowing an invisible ranged weapon in an otherwise valid package.
  NPC weapons now resolve through `items.json` as boot-critical dependencies,
  with package-copy and missing-reference regression tests. The corrected
  914-file package loads the pistol as 975 fine voxels and attaches it to both
  boarders. A second integration failure showed why autonomous aggro must remain
  inside an encounter's activation region: the initial 18-metre sight radius
  could start combat before the 10-metre group trigger owned the objective.
  V74 restores trigger-first ordering while retaining an eight-metre firing
  acquisition range. A later exact-package run exposed a separate generated-
  shell ownership defect: all NPC behavior was suspended whenever combat was
  active, even in `real_time` mode. Suspension now applies only while the turn-
  based director owns actors. Real-time combat also leaves player locomotion
  and the attached third-person camera in control unless the definition
  explicitly authors a combat camera.

  The required Release production pipeline passes after both fixes. Smoke
  observes 99,181 faces after injected movement, an opaque visible player, and
  a 4.646-metre moving third-person boom. The subsequent isolated exact-package
  traversal opens all three doors, defeats both pistol boarders and all five
  pod guards, completes all eight objectives, reaches victory with zero route
  replans, and shuts down naturally. Before test-only damage advances the
  encounter, `npc_Boarder Beta` naturally fires `energy_pistol` at the player:
  `shot_1` creates renderer visual `proj_1`, carries the authored red point-light
  metadata (3.8 metre radius, 2.3 intensity), impacts, and applies 6 fire damage.
  The player physically approaches to 5.855 metres while that real-time
  encounter is active. Its encounter evidence visibly shows both fine-grid
  pistols; its confrontation telemetry observes one live point light on each
  fine-grid energy blade. The detached evidence-camera path also revealed that
  releasing a camera did not invalidate the gameplay controller's cached FOV.
  Release now reapplies the authored 50-degree projection and restores the
  original -12-degree third-person pitch. The packaged definition SHA-256 is
  `80312ACDFE9FE8826E91E8B94F0244D8350765B4B77DF6BBB7CFD8BE7238DC90`.
- Importer v75 produces definition `0.65.0-real-time-player-combat` and closes
  the slice's test-only player-damage shortcut. A reusable
  `RealTimePlayerCombat` controller owns enemy selection, a bounded attack
  queue, path-assisted approach, animation handoff, attack rolls, damage, and
  tactical pause while leaving ordinary third-person movement and camera orbit
  intact when the queue is idle. Space pauses/resumes and F queues an attack
  against the selected or nearest live enemy. The generated HUD publishes the
  selected target, queue depth, and paused state; the same telemetry is exposed
  to packaged tests without granting them a damage mutation path.

  The player now uses `CharacterHeldItem`, the same grip/template/effect route
  as NPC equipment, and equips the original checked-in `short_sword` as a
  source-independent vibroblade analogue. It loads as 567 fine voxels on grid
  81 and publishes a live mesh ID and world bounds. The first package attempt
  exposed a namespace bug: both `resources/templates` and `templates_g8` held a
  same-named sword, and the packager copied the resampled grid-64 twin even
  though `ItemDefinition.templateFile` resolves only below `templates`.
  Equipped-item dependencies now prefer and preserve that registry namespace;
  a duplicate-name regression test requires the grid-81 source in the package.

  The corrected strict Release pipeline passes build, packaging, world prebake,
  standalone boot, rendered geometry, menu-to-gameplay, injected movement,
  moving third-person camera, and orderly shutdown. The isolated exact-package
  traversal uses only actual Space/F input and health observation. Tactical
  pause freezes both NPC positions and ranged-projectile sequence while still
  accepting one queued attack. After resume, five player actions (four hits,
  20 damage) defeat the first two boarders and nine hits (50 damage) defeat all
  five escape guards. The same run proves the lit pistol bolt and both lit
  energy blades, completes all eight objectives, reaches victory, and exits
  naturally. No `/api/rpg/entity_damage` call remains in the playthrough gate.
- The v18 art pass proves that larger original set pieces can be placed from
  safe semantic anchors without breaking the topology-derived route. The v34
  strict smoke renders 95 additional faces, and the complete database-backed
  playthrough crosses the new breach, clears both encounters, reaches the new
  pod shell and console with zero replans, completes all seven objectives, and
  exits naturally. The v34 database contains 30 populated chunks and 803,278
  compressed bytes in 1,040,384 bytes on disk. Startup measured 50.493 seconds
  on this run; the atlas remains the largest visible boot phase.
- Once teardown was given enough time, a shutdown crash exposed a visualizer
  outliving its Vulkan device. Generated shells now destroy the visualizer in
  `onShutdown`; standalone smoke allows the normal long world teardown and the
  strict Release exits orderly with process code 0.

## Held-weapon voxel and lighting contract

Weapons and handheld props do not use the metre-scale world voxel tier. The
checked-in longsword is the reference: authored items use `# grid: 81` fine
voxels (about 1.23 cm per cell), publish exact dimensions and a grip point in
`items_manifest.json`, and are greedily merged into kinematic boxes by the
shared item renderer. The two original energy blades now follow that contract:
each is 682 fine voxels in a 0.0864 x 1.3951 x 0.0864 metre envelope, contains
no full, sub-, or microcubes, and binds its manifest grip point to the right
hand. Their `glow_blue` / `glow_red` blade cells provide visible emissive
surfaces. A `blade_glow` definition on the same `ItemEffectSystem` path used by
torches provides a moving point light anchored near the centre of the blade;
the packaged probe must observe one live light on each held blade.

The energy pistol follows the same asset gate: 975 fine voxels in a 0.1358 x
0.4444 x 0.0741 metre envelope, a manifest-derived grip, and an authored muzzle
anchor. Its ranged item definition supplies travel speed, hit radius, damage,
cooldown, trail, color, and a lit red bolt. The v22 packaged encounter proves
NPC and ordinary player-input shots with semantic draw/aim/release/recovery,
muzzle flash, firearm audio, renderer visual IDs, live-target tracking, authored
light metadata, impact, i-frames, and damage. Exact muzzle-to-aim voxel tests
prevent low ceilings from falsely blocking shots, while the generated host
advances combat timers and holds releases through transient i-frames. The final
playthrough records 13 launches, 13 impacts, 62 damage, and zero blocks or
misses; the player kills all five escape guards through the normal F-key queue
without test-only damage.

The player vibroblade analogue is the existing checked-in `short_sword`: 567
fine voxels in a 13 x 61 x 5-cell grid-81 design. The exact package observes its
live `held_player_mesh_1` attachment and world bounds. It deliberately has no
light; energy blades use the torch-shared `ItemEffectSystem` contract above and
the package observes one moving point light on each blade.

## Engine and pipeline feature register

This register separates reusable contracts from slice-specific polish. A
content workaround does not close an engine item. KES-F01-KES-F16 now have
implementation and automated package evidence; presentation rows remain bound
to the single KES-F14 human no-`--test` acceptance gate.

### Earlier post-release manual playtest defects (pre-v25)

The automated package gates are not evidence that the current slice is ready
for a player-facing release. An earlier manual playtest found three defects
that the API-driven traversal did not exercise or judge visually. These entries
preserve the fixes and gates that led to v25; the later v25 acceptance result is
recorded in KES-F14 below.

- **KES-B01 — companion-opened doors can trap the player.** Generated games
  wire `PatrolBehavior` follower recovery to `DoorManager::requestTraversal`.
  An unlocked closed door can therefore begin opening for a following NPC before
  the player receives or uses the interaction prompt. The moving leaf remains a
  character-blocking kinematic obstacle and has no sweep/occupancy interlock, so
  it can push or pin the player against the reveal. This is open and release-
  blocking. The reusable fix needs explicit automatic-door policy, ownership
  arbitration between player interaction and NPC traversal, a player/NPC sweep
  test before motion, and a safe recovery if a character enters the leaf volume.
  **Implemented locally, packaged acceptance pending (2026-12-01):** ordinary
  doors now default to `npcAutoOpen: false`; only explicitly authored automatic
  fixtures can honor follower traversal. During either swing direction the leaf
  is non-blocking for characters, and a settled closed leaf restores collision.
  Focused tests prove the default manual policy and moving/settled collision
  transitions. The MCP Release build and the complete `produce_game.py`
  standalone gate pass against the rebuilt private package: boot, rendered
  geometry, menu-to-gameplay, injected third-person movement, and orderly
  shutdown. The exact-package slice also proves the follower does not open the
  manual leaf, the reclosed leaf restores 222 collision nodes, and both actors
  cross after player-authorized opening. Automation still cannot judge sweep
  feel while a player deliberately occupies the leaf volume, so KES-F14 B1-B7
  remain required before this blocker closes.
- **KES-B02 — player sword pose correction is implemented; visual acceptance
  remains.** Held items now use the character's finalized rendered model frame
  and exact bone transform, including smoothed body height, visual lift, teeter,
  draw yaw, and animation rotation. First-frame attachments initialize at the
  rendered grip instead of flashing at the world origin. The exact packaged
  playthrough measured `0.0` grip error while the live counter advanced from 4
  to 4,357 samples through movement and nine player attack actions. Native tests
  cover rendered-frame attachment and live pose telemetry. KES-F13 remains open
  only for the human idle/run/approach/attack visual rows in KES-F14.
- **KES-B03 — light-selection continuity is implemented; visual acceptance
  remains.** The top-32 selector now retains resident lights through a 1-unit
  hysteresis margin and replaces at most four point slots concurrently using a
  deterministic 0.20-second fade-out/fade-in transition. Runtime diagnostics
  expose active transitions, selection churn, and minimum uploaded gain. Native
  boundary/churn tests pass; the exact package reported 523 registered, 32
  uploaded, no active transition or churn, and minimum gain `1.0` at capture.
  KES-F08 remains open only for the human slow/reverse/sprint/orbit visual walk.

These findings also expose an acceptance gap: scripted API traversal can prove
state transitions while missing control affordance, collision feel, and visual
pose quality. Future completion claims require a short manual-player checklist
in addition to deterministic automation, with door approach/interaction,
door-leaf occupancy, held-item idle/run/attack presentation, and lighting-pop
passes recorded against the exact packaged executable.

| ID | Classification | Evidence from this slice | Reusable contract for a dedicated session |
|----|----------------|--------------------------|-------------------------------------------|
| KES-F01 | Engine: player-facing party combat (implementation and automation pass; human control/UI gate pending) | `PartyCommandController` now owns living/controllable selection, bounded independent typed queues, stable cancel/reorder, Manual/Assist/Defensive/Hold policy, persistence, recent/cursor telemetry, and readable outcomes. Generated hosts route player and companion attacks/abilities through authoritative real-time combat, consume/heal real inventory items, suspend companion follow behavior only while a direct command owns the body, and retarget dead enemies at execution time. K/F/Z/H/X/V/O provide packaged selection, attack, ability, item, cancel, promote, and policy input with HUD feedback. Seven controller tests plus Party round-trip tests pass. The fresh 940-file Release probe selected Trask, proved both queues and Assist policy, cancelled/reordered actions, consumed a potion for six health, produced real player/Trask combat outcomes, killed a boarder, and shut down cleanly. Standalone smoke passed, and the isolated regression then killed both opening boarders and five escape guards through normal F input, completed all eight objectives and the escape-pod victory, and shut down cleanly. | Add party-control discoverability, queue/status readability, and companion-policy feel to the final KES-F14 no-`--test` run. Automation proves authoritative state and ordinary input, not whether the controls and feedback are clear to a player. |
| KES-F02 | Engine: animation/cinematics (implementation and automation pass; human pose/cinematic gate pending) | `SemanticAnimationResolver` now maps rig-independent pose names to FSM states or ordered clip fallbacks, applies/restores composition factors, preserves held-item grip layers, and exposes managed one-shot completion. `weapon_ready`, `relaxed`, `point`, and `weapon_attack` are reusable built-ins; definitions can add project semantics without hard-coding a rig. `CinematicTimeline` now executes ordinary host actions and waits on time, matched events, story conditions, or actor animation completion, with timeouts, named owner replacement, cancellation cleanup, completion cleanup, explicit exit states, and telemetry. Generated games load both schemas, temporarily own/restore NPC behavior, forward trigger events, and expose `/api/rpg/cinematics`. Nine focused resolver/timeline tests and fifteen trigger regressions pass. The fresh 940-file Release package converted Trask's last stand to the seven-step `companion_last_stand` timeline: packaged telemetry recorded every step and clean completion with no cancellation; the live scene resolved `sword1h_light1`, synchronized contact with `death_back`, held the terminal death pose, exited the antagonist to `Idle/idle`, removed both actors, and restored the gameplay camera. The same exact package then completed both real-input encounters, all eight objectives, escape victory, standalone smoke, and orderly shutdown. | Add semantic stance/transition readability, additive weapon-ready quality, and cinematic pacing/composition to the final KES-F14 no-`--test` run. Automation proves ownership, waits, animation state, contact, cleanup, and regressions, not artistic pose quality. |
| KES-F03 | Engine: cinematic cameras (implementation and automation pass; human composition gate pending) | `CinematicCameraSolver` now validates perspective/orthographic parameters, fine-resolution lens collision, open-segment target visibility, and padded live actor bounds. Invalid authored poses can deterministically search nearby offsets and widen perspective FOV within authored limits; required shots are rejected rather than silently clipping. Generated hosts resolve live player/NPC bounds after staging, sample the switched world's authoritative 1/9-metre occupancy, apply the solved pose, and expose `/api/rpg/camera_validation`. Five solver tests plus five gameplay-camera release/projection tests pass. The exact 940-file v12 Release package reported the confrontation camera clear, target-visible, projection-valid, and framing both Trask and Bandon; the pod camera was independently clear/visible/valid. The same run restored the 50-degree third-person rig with visible owner, completed both encounters, all eight objectives and victory, and shut down cleanly. Standalone smoke also passed. | Judge composition and shot readability in the final KES-F14 no-`--test` run. Automation proves geometry, projection, actor bounds, and safe release, not cinematic taste. |
| KES-F04 | Engine: navigation authoring (implementation and automation pass) | `NavigationMetadata` now supports per-material and per-structure-volume include/exclude rules with deterministic later-volume precedence. Graph surfaces and traversal probes share the same support oracle; excluded solids still block movement but cannot become floors, deferred world writes retain material identity, and dynamic obstacles never manufacture support. Loader validation, runtime ownership, private import output, and package definitions use the same contract. The importer marks Steel/Metal as support, excludes MetalCeiling, and emits upper-shell exclusion volumes. Four native metadata tests plus loader/importer/package regressions pass, and v22 builds 7,105 intended surfaces while completing the entire route. | Preserve the shared support policy when adding navigation consumers. No remaining implementation item; topology feel is covered by the final KES-F14 traversal. |
| KES-F05 | Engine: character presentation (implementation and automation pass; human visual gate pending) | `CharacterPartRegistry` and `partRefs` provide reusable bounded character parts, per-instance material overrides, and composition into the existing animated attachment path. Registry validation requires `visual_only` collision and automatic LOD, so clothing/equipment cannot silently affect body collision or bypass character LOD. The shipped registry supplies reusable face and soft-boot parts, and the private crew definitions consume them. Three registry/resolver/render integration tests pass; the exact v22 package loads two reusable templates and renders the composed characters throughout the playthrough. | Judge silhouette, face/hand/foot readability, layering, and material response in KES-F14; automation proves reuse, bounds, LOD, collision neutrality, and runtime loading rather than artistic quality. |
| KES-F06 | Engine: interior camera composition (implementation and automation pass; human composition gate pending) | `InteriorCameraPolicy` consumes authored priority volumes and smoothly blends distance, pitch, and safe-heading bias at their edges before the normal deterministic collision solve. Priority then smallest-volume selection is stable. Safe-heading correction is circular and bounded, preserving every manual yaw—including the formerly unreachable opposite band—and returning to exact manual orbit outside a volume. Four policy tests plus definition validation pass. The importer emits the ship volumes, and v22 proves ordinary right-drag orbit, collision compression, owner fade, cinematic release, and exact restoration to the -12-degree exploration pitch. | Judge corridor framing and heading influence during the no-`--test` KES-F14 camera pass; automation proves continuity, reachability, and ownership. |
| KES-F07 | Engine/performance: packaged startup (implementation and production pass) | Production now promotes versioned GPU-ready BC7 atlas arrays into the package with authoritative source hashes, dimensions/layers/mips, file sizes, SHA-256 values, and manifest validation. Runtime cache acceptance is hardened and falls back safely to source rebuild on incompatibility/corruption. v22 packages four arrays (851,479,408 bytes); smoke logs cache hits for 474 512px and 186 1024px layers and skips source decode. Strict Release production, cache verification, and standalone smoke pass with a 17.413-second startup instead of the prior 50–55 seconds. | Preserve manifest compatibility and fallback tests when formats or texture sources change. No remaining feature item. |
| KES-F08 | Engine: emissive interiors (implementation and automation pass; manual visual gate pending) | The 523-to-32 budget now uses resident-selection hysteresis, bounded four-slot replacement, and deterministic 0.20-second cross-fades instead of hard swaps. Boundary/churn native tests pass and packaged diagnostics expose transition count, churn, and minimum gain. The exact package was settled at 32 uploads, zero active transitions/churn, and gain 1.0 when sampled. | Complete KES-F14 D1-D5 on the exact hashed package. A later area/strip-light or baked-baseline layer could improve fidelity and budget efficiency, but is no longer required for the hard-swap correction. |
| KES-F09 | Import pipeline (implementation and automation pass) | The importer now builds deterministic room-boundary classifications, portal records, room connectivity edges/components, and missing-shell reports without copying source render assets. Fixtures cover intentional openings versus absent coverage. The private reports classify `end_m01aa` with 15 portals, 10 connectivity edges, and 173 missing-shell components, and `end_m01ab` with 5 portals, 4 edges, and 86 components; stable ordering makes diffs actionable. Importer contracts pass and the classified private output drives the v22 package. | Review report deltas when source/import rules change. No remaining feature item. |
| KES-F10 | Game/content pipeline (implementation and content-firewall pass) | The private-reference beat-map stage records schema/version, hashed source identity, trigger intent, actors, spatial anchors, source acceptance evidence, and the original distributable output beat that replaces each reference. The generated private map contains 119 source beats, 36 actors, and 8 output beats. Content-firewall/package tests require the map and extracted references to stay under the private workspace and exclude them from distributable output; only original game text/art authored for this study enters `game.json`. | Keep private evidence private and rerun the firewall on content changes. No remaining feature item. |
| KES-F11 | Engine: ranged/blaster combat (implementation and automation pass; human feedback gate pending) | The reusable travelling-shot path now includes semantic stance/draw/aim/release/recovery cues, held-item muzzle transforms, explicit muzzle-flash and firearm-audio cues, authoritative exact muzzle-to-aim voxel clearance, live-target visual tracking, combat damage/i-frames, authored cooldowns, and lit projectile VFX. Generated standalone games advance combat timers on every unpaused gameplay frame and deterministically retarget an obscured sticky target. The v22 exact-package playthrough fired 13 shots with 13 impacts, 62 total damage, zero blocks/misses; ordinary player F input killed all five escape guards in 10 damaging hits, and every observed player shot carried all required cues plus a tracking visual ID. Six ranged native tests and generator/probe contracts pass. | Judge aim/recoil, audio, muzzle flash, projectile readability, targeting feedback, and cadence in KES-F14. Automation proves the normal input path and authoritative effects, not presentation taste. |
| KES-F12 | Engine: door traversal ownership and safety (implementation and automation pass; manual sweep gate pending) | Ordinary doors default to `npcAutoOpen: false`; moving leaves are nonblocking for characters and restore collision when settled closed. Seven native traversal tests pass. The exact package proves the story door reports `npc_auto_open: false`, remains closed through follower recovery, restores 222 closed nodes after reclose, and permits both actors to cross once opened. | Complete KES-F14 B1-B7 with ordinary player input, especially repeated player occupancy of both sweep sides; automation cannot judge perceived pushes or pins. |
| KES-F13 | Engine: held-item pose validation (implementation and automation pass; manual pose gate pending) | Player equipment is attached to the exact finalized rendered bone frame and no longer initializes at the origin. Runtime pose telemetry reports grip points, error, long axis, and frame delta. The exact package held zero grip error across 4,357 samples and nine attacks; native rendered-frame and first-frame tests pass. | Complete KES-F14 C1-C6 to judge readable axis, body intersection, and animation quality at idle/run/approach/attack; telemetry proves attachment integrity, not artistic readability. |
| KES-F14 | Production: player-centered acceptance (automation pass; human gate **failed**) | Checklist 1.4 is bound to the clean 942-file v25 Release package and its executable, definition, world, atlas, private-audio-manifest, and humanoid-animation hashes. The MCP engine build, 131 focused Python contracts, focused native animation tests, strict Release production, pre-bake, atlas verification, isolated standalone smoke, and the complete isolated eight-objective playthrough all pass with orderly shutdown. V25 reauthors `carry_1h` from a subtle seven-bone, 20-degree maximum ready offset and raises/tightens the pod camera; still review confirms those two corrections. The user then ran the unchanged package without `--test` and failed it for undiscoverable inventory/menu controls, no minimap or combat HUD, literal ImGui loot UI, failed final-combat staging/AI, weak combat readability, truncated or out-of-order narrative beats, unclear escape-pod interaction, inappropriate hinged doors, dark/popping/arbitrarily placed lights, and insufficient Endar Spire geometry/dressing fidelity. | Archive v25 as a systems specimen, not a player-ready candidate. Address the failed human rows in a replacement build, then rerun the complete no-`--test` checklist with continuous temporal evidence. Automation and stills do not override this failure. |
| KES-F15 | Engine: stable interaction targeting/focus (implementation and automation pass; human targeting gate pending) | `InteractionManager` now ranks NPC and placed-object points in one deterministic candidate set using view, proximity, priority tie-breaking, authored view cones, and host-provided voxel occlusion. It retains the selected stable identity through hysteresis; Tab/Shift+Tab cycle and lock it, Backspace clears the lock, and the visible HUD prompt is sourced from the same sole candidate that Interact executes. Seven native interaction tests pass. The exact muted Release package passed the door slice twice: with Trask at 1.36 m and 1.41 m, the selected `door_ship_bulkhead_1/latch` remained the door and the bound `F` key opened it. The isolated full playthrough then completed all eight objectives and shut down cleanly. | Add the F15 controls/prompt checks to the next KES-F14 human run and judge target visibility, cycling direction, lock/clear feedback, and prompt stability with overlapping candidates. Automation proves identity/action agreement and companion competition, not visual clarity. |
| KES-F16 | Engine + content: loot containers and opening footlocker (implementation and automation pass; human UI gate pending) | `LootContainerManager` and its interaction handler now provide authored stable IDs, capacity, locked/key/consume-key/open/empty states, explicit contents or loot tables, two-way slot transfer and transfer-all, dynamic prompts, one-shot open/empty events, optional animation/audio metadata, and profile persistence independent of runtime object IDs. Generated games expose the two-sided inventory UI and keyboard F/Space/R flow, save container/equipment state, and restore it after rebinding world objects. The private importer promotes `footlker001` into `opening_footlocker` with one `short_sword` and two `health_potion`s and starts the player unarmed. Strict packaging now follows container-content item dependencies, adding the sword and potion voxel templates instead of shipping an invisible equipped item. Four native container tests, generator/importer/package contracts, Debug/Release builds, and fresh 940-file Release smoke pass. Exact-package automation selected `loot_container_anchor_opening_footlocker_1/loot`, opened with bound F, transferred with Space, equipped with R, observed the rendered `short_sword`, saved, shut down cleanly, relaunched the same package, and recovered the exact inventory plus empty/opened-once/emptied-once container state and equipped sword. The F15 slice still selected/opened the story door with Trask 1.44 m away, and the updated isolated playthrough looted first, completed all eight objectives, advanced weapon pose telemetry from 1 to 5,154 samples, and shut down cleanly. | Add the loot prompt/panel, per-slot transfer, transfer-all, equip feedback, and open/empty visual/audio presentation to the final KES-F14 no-`--test` run. Automation proves the normal input path, exact state, rendered held asset, packaging, and restart persistence; a human still must judge clarity and feel. |
| KES-F17 | Engine: interior navigation and automatic combat approach robustness (implementation and focused proof, 2026-12-03) | `ClickToMove` now detects both no-progress stalls and path-length-exceeding oscillation, replans twice from the measured body position, and terminates as `stalled` when recovery is exhausted. Real-time queued combat applies the same bounded route/stall recovery, refuses a missing path instead of charging through geometry, and emits readable cancellation reasons. A real NavGraph test closes the initially selected lower corridor and proves recovery selects the alternate upper interior corridor; standoff arrival covers trigger-volume goals. Temporary/permanent combat obstruction tests prove recovery-to-attack and bounded failure. Ten walk and seven real-time combat tests pass; six character door-funnel regressions also pass. | Resolved at the reusable controller level. Preserve bounded retries, route-distance accounting, trigger/standoff arrival, and terminal reasons; rerun the packaged Endar Spire route when producing its replacement candidate. |
| KES-F18 | Engine: event-level audio observability and long-form playback policy (implementation and focused PCM proof, 2026-12-03) | The premise was partly stale: `AudioSystem::playMusic`, streaming loops, music crossfade, and `AmbienceDirector` context crossfades already existed. The missing layer now ships: every one-shot/loop/music voice has a stable voice ID plus catalog event, file, channel, kind, and bounded start/stopping/end sequence; `/api/audio/state` exposes active voices and the last 64 lifecycle events. `SoundRegistry` preserves catalog identity into this telemetry. Active Voice playback applies configurable attack/release ducking to Music and Ambience without replacing user category volume. Twelve offline-PCM AudioSystem tests, five catalog tests, and nine ambience/crossfade tests pass, including exact voice lifetime and measured duck/release multipliers. | Resolved at the engine policy/observability level. Preserve the private-audio safety gate; human KES-F14 review still owns artistic mix, transition timing, and dialogue intelligibility. |
| KES-F19 | Editor: app-first project creation and persistent interactive VoxFound authoring (implementation and two real-app restart passes, 2026-12-03) | Project Launcher scaffolding now writes a fixed-region Empty `game.json` alongside `engine.json`, using the normal saved-world overlay/reload policy. Background `clear_region` routes through the authoritative VoxFound edit path; project switches close inherited debug panels; global templates are deferred until project selection. Cache-warm no-project launcher/API availability improved from about 31 seconds to 3.8 seconds. The first real-app gate created a complete project, placed 78,336 Steel voxels, cleared/restored 512, and retained an identical one-chunk PXF3 hash across restart. A second independent gate created `EndarSpireStructuralApp` through the app surface with no manual scaffold, placed an 823,296-voxel corridor, background-cleared exactly 7,680 voxels in 24.2 ms, restored all 7,680 through undo, and saved two PXF3 chunks with hashes `1557418825737560648` and `2191029618118903433`. Orderly cold restart loaded both chunks, all 823,296 voxels, and the matched closed-corridor view with no decode errors; Item Equipper remained closed. The shutdown gate also found and fixed late WaterCore/debris Vulkan destruction. Seventeen focused ProjectInfo/boot tests and the MCP engine build pass. | Resolved for correctness and durability. Preserve complete-project scaffolding, authoritative edit routing, restart evidence, project-local debug state, and deferred launcher work. KES-F20 separately tracks the blocking startup/navigation latency exposed by the second run. |
| KES-F20 | Editor: nonblocking project open and navigation readiness (implementation and focused/live proof, 2026-12-03) | Direct project startup now defers the global template catalog unless the definition references template structures. Fixed Empty regions instantiate sparse uniform-air chunks and then overlay saved PXF3 chunks through the unchanged durable load path. Zero-NPC projects skip the startup NavGraph and retain lazy path-query construction. `/api/engine/status` exposes boot phase/progress, readiness, command acceptance, and queue depth. Synchronous requests share an atomic lifecycle so either the game loop claims a request or its caller expires it; an expired camera/edit command cannot execute later. The real 32-chunk project completed build/switch in 3.36 seconds and restored all three saved chunks / 47,105 changed fine voxels without decode errors; the 32-chunk sparse constructor takes about 0.45 seconds in its focused native test. Five focused regressions and the required MCP build pass. | Resolved. Preserve sparse Empty initialization, lazy no-NPC navigation, explicit readiness, and atomic expiry/dispatch. The unrelated existing Release shutdown crash in WaterCore/RippleGpu cleanup remains separate from this startup contract. |
| KES-F21 | Import/content + engine lighting: sealed spacecraft shells and fixture-owned illumination (implementation and assembled editor proof, 2026-12-04) | The importer preserves classified door-anchor portals, seals uncovered exterior floor edges, and emits one bounded white ceiling circuit per room. Connected same-colour/intensity emitters group across parent-cube/chunk boundaries into area sources. The last accepted v85 14-room placement reported 15 registered / 15 uploaded / 0 dropped sources and 13 grouped area sources. No proximity-switched decorative lights are used. The recovered hybrid editor state has not been re-profiled and must not inherit the rejected v88 census. | Budget/selection stability was demonstrated for v85, but presentation is not resolved: voxel connectivity still exposes the circuit linker as a visible rail. KES-F24 and the feedback inbox record the required non-rendered circuit ownership, authored intensity, and flicker work. |
| KES-F22 | Editor/renderer: VoxFound preview performance and truthful diagnostics (implementation and matched Release proof, 2026-12-04) | Diagnostics report preview geometry and registered/uploaded/dropped/grouped lights. Dry worlds skip water work, and insignificant local-light contributions are rejected before occupancy marches. The grouped-area closest-point path now samples half an occupancy cell inside the solid emitter rather than self-shadowing on its exact AABB, and local point/spot radiance restores the `pi` scale lost when normalized Lambert diffuse was introduced. The safe area sample is shared by opaque voxels, characters, glass, foliage, grass, and coarse leaf mass. At `(27, 31.8, 68.5)`, yaw 90, pitch -2, the final corrected Release scene averaged 62.53 FPS over 10 samples (60.09 minimum, 15.87 ms average GPU). The MCP Release build, full shader build, focused light tests, and 117-shader manifest check pass. | Preserve the fixed pose as a regression gate. Continue optimizing the correctly lit scene; do not recover performance by darkening or dropping required fixtures. |
| KES-F23 | Editor/project assets: project-local grid-8 template resolution and complete definition continuation (resolved with fresh project proof, 2026-12-04) | Loader hosts now provide a definition directory and project/package-local grid-8 root; importer v79 emits each private room's relative path. Editor startup, API reload, single-scene, and persistent scene-manager loads all supply these roots and the live door manager. Missing optional door dependencies or failed switched templates produce explicit partial/warning/skipped-section results while later independent sections continue. A fresh project launched from the engine repository CWD placed all 57 structures, including all 14 private rooms, registered both doors, retained the player/four NPCs/four triggers, exposed 143,117 resident switched faces, reached readiness, and shut down orderly. The required MCP Debug build, 42 focused loader tests, 36 importer tests, and 13 generator tests pass. | Resolved. Preserve definition-relative paths, project/package asset-root precedence, editor/standalone manager parity, and machine-visible partial-load reporting. This is an editor import/load gate, not a replacement for the packaged KES-F14 human acceptance. |
| KES-F24 | Import/content: seamless room joins and regular ceiling-fixture iteration (v88 roof/sky experiment rejected and recovered, 2026-12-04) | The adjacent-room `room_join` work remains useful, but the v88/cache82 planar-roof and project-wide star-sky experiment failed human review: much of the ship appeared open and the Empty-world sky rendered as a starry upper hemisphere over a black lower hemisphere. The experiment is not an accepted baseline. The live editor world was recovered in place by additively overlaying the 14 cached v85 room templates at their existing positions (302,470 changed voxels), removing the custom sky block, resetting to the default sky/paused midday, saving, and visually confirming a covered ceiling from the user's current position. No importer regeneration or world clear was used for recovery. | Hard workflow gate: future critique-driven changes must patch only the named room/visible voxel region in the editor, preserve the user's camera, and be shown before broader application. Do not rerun the importer or swap all rooms for a local visual critique. The full-sphere space backdrop is an engine feature request; the structural study still lacks the five physical `end_m01ab` rooms. |
| KES-F25 | Import/content: topology-only full structural greybox (accepted structural baseline, 2026-12-05) | Broad replacement was explicitly authorized for the new structural goal and was performed only in the isolated `EndarSpireTopologyStudy` project; the original study is backed up and untouched. Importer v96/cache89 emits all 19 physical rooms across both modules from walkable topology only: 815,715 fine cells / 2,588 boxes, zero render-mesh cells, no props/actors/doors/furniture/story, flat sealed ceiling caps, and half-metre structural footprints that remove collision-derived bridge pillars and micro-raster wall fins. The 353 flush world-aligned ceiling panels have zero hidden conduit and zero hanging bezel cells. The live Release corridor registered 336 sources, spatially uploaded 32, and ran at about 82.4 FPS / 11.54 ms GPU; corridor, bridge, and sealed top-view captures were reviewed locally. MCP Release build, 42 importer tests, and zero-error world validation pass. The user accepted the result as the clean starting canvas. It was explicitly saved as 24 PXF3 chunks / 643,835 encoded bytes, copied to the named accepted-baseline backup, and cold-restarted successfully at the corrected entry camera. | This is deliberately only the basic structural layer; gameplay/package completion remains separate. Preserve the accepted backup and do not rebuild the whole project in response to a local critique. Patch a specific room/bounds in place, show it, and save only after acceptance. |

### Private source-audio comparison pass (2026-12-01)

**Safety correction:** the initial conversion was invalid. FFmpeg accepted
KOTOR-obfuscated dialogue and music as ordinary PCM, yielding near-full-scale
broadband static that was then played at excessive event gain. The package
executable was renamed `EndarSpireGame.exe.UNSAFE_AUDIO_DISABLED`, and all
KOTOR `play_sound` actions were removed from both private definitions while the
incident was contained. That first runtime-audio result is invalidated and must
not be cited as success. Safe corrected actions were later restored as described
below.
For containment, stale/build/smoke executables below
`<kotor-private-dir>` were first recoverably renamed with that suffix.
All 50 quarantined executables were later permanently deleted at the user's
request.

`tools/kotor/kotor_private_audio.py` reads the user's own module DLGs and audio tables
instead of embedding dialogue or guessing filenames. Endar Spire resolves area
music `mus_theme_sith`, battle music `mus_bat_sithbs`, ambience
`al_en_shipattack`, the selected Trask/Carth voices, and representative ship
attack/electrical/computer/strain/door SFX. The tool converts the source
containers to ordinary PCM WAV, writes only below the private generated
project, records source hashes and `redistributable: false`, updates private
dialogue text to match the spoken lines, and adds named `play_sound` actions.
The current private project contains 22 decoded files behind 14 named events.

The corrected importer always deobfuscates with PyKotor before FFmpeg, applies
`loudnorm=I=-24:TP=-8:LRA=7`, rejects unsafe peak/RMS/noise-like PCM metrics,
and assigns conservative 0.08-0.20 event gains. Playback wiring now requires
the explicit `--enable-playback` flag and defaults off. All 22 regenerated WAVs
pass the numerical safety gate. The user subsequently confirmed in a packaged
playtest that the corrected audio sounds good; that listening result supersedes
the earlier numerical-only status.

After explicit user direction, the corrected Release game was first rebuilt in
two stages: a playback-disabled production smoke, followed by the private
`EndarSpireGame-fixed-audio` listening candidate. The user confirmed that the
corrected audio sounds good. On 2026-12-03 the importer definition was found to
have lost those actions during a later regeneration; the safe tool was rerun
with `--enable-playback`, restoring 12 authored uses from the 14-event catalog.
Clean v24 then passed strict production, isolated smoke, and the complete
eight-objective playthrough with long-form music active and launch/firearm audio
observed. The package contains 22 WAVs at gains 0.08-0.20; every WAV passes the
numerical safety gate. `kotor.sfx.computer` and `kotor.sfx.door_stuck` remain
catalogued but are not arbitrarily attached to unrelated beats.

V25 regenerated from the durable importer, restored the same safe private
audio wiring, replaced the raised one-handed carry with a relaxed downward
pose, and revised the escape-pod camera. It passed strict Release production,
isolated smoke, and the complete playthrough; the v25 screenshot set resolves
the two still-image presentation concerns recorded against v24.

The standalone packager now merges project-local `sounds.json` and
`SOURCES.json` overlays into the engine catalog while preserving built-in
events. The earlier private-package playback proof is withdrawn because its
audio was corrupt. No KOTOR audio or transcript is stored in the repository.
Music still
runs through the named-event one-shot path, so looping, area/battle cross-fade,
and dialogue ducking remain an explicit engine feature gap.

Before the audio defect was reported, `tools/produce_game.py` succeeded end to end:
Release compilation, a 939-file private package at
`<kotor-private-dir>\dist\EndarSpireGame`, rendered-world startup,
menu-to-gameplay, injected movement with a visible third-person owner, and an
unforced clean shutdown. Its audio acceptance is invalid, the executable is
quarantined, and the run is only production-pipeline evidence—not a substitute
for audio review or the KES-F12/F13/F08 manual visual checklist.

## Next milestones

1. Treat v25 as an archived systems specimen. Its exact-package automation and
   still review pass, but its completed human no-`--test` KES-F14 review failed
   across controls/UI, navigation/AI, combat readability, narrative sequencing,
   escape-pod interaction, doors, lighting, wayfinding, and level fidelity.
2. Exercise the implemented KES-F17 recovery and KES-F18 event/ducking telemetry
   in the replacement package. Remove the probe's movement fallback only after
   the exact Endar Spire route passes through the reusable controller.
3. Build a replacement candidate that includes F15 target cycle/lock/clear
   visibility and F16 loot/equip UI clarity in addition to door interaction,
   weapon motion, ranged feedback, camera/character composition, party controls,
   lighting, story sequencing, escape-pod affordance, and recognizable ship
   geometry; retain continuous video for the next human checklist.
4. After manual acceptance, consider a reusable baked emissive baseline or
   bounded area/strip lights to improve fidelity and reduce the 523-to-32 point
   budget; the immediate hard-swap path already has hysteresis and cross-fade.
5. Preserve the exact rendered-bone held-item convention and pose telemetry as
   weapon-aware stance and animation layers are added.
6. Preserve the recorded v25 KES-F14 failure. Do not call a replacement slice
   player-ready until both the existing automation and a new human run pass.
7. Preserve the KES-F01 party-command controller, live-target retargeting, and
   companion behavior-ownership gates while adding ranged and cinematic actions.
8. Preserve the centred third-person player, companion formation, collision fade,
   camera restoration gates, and KES-F02 semantic/cinematic ownership while adding
   interior composition hints.
9. Continue original character/environment art and portal classification after
   the remaining release gates above are resolved; keep all output original
   and source-independent.
10. Reduce cold-start cost by packaging validated GPU-ready texture arrays; world
   pre-baking is complete, and atlas construction remains the dominant startup
   phase.
