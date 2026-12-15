#!/usr/bin/env python3
"""Exercise the private Endar Spire slice from briefing to escape pod.

No extracted game data is checked in here. Encounter participants, trigger
regions, door positions, and quest identifiers are read from the caller's
private game.json, then exercised through the packaged game's localhost API.
"""

from __future__ import annotations

import argparse
import json
import math
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

from probe_kotor_slice import (
    _complete_briefing_unlock,
    _door_state,
    _entity,
    _request,
    _turn_camera_toward,
    _wait_for_door,
)


MIN_CONFRONTATION_ACTOR_SEPARATION_METRES = 0.65


def horizontal_separation(first, second) -> float:
    """Return X/Z distance for two three-component positions."""
    return math.hypot(float(second[0]) - float(first[0]),
                      float(second[2]) - float(first[2]))


def terminal_death_pose(animation_state: dict,
                        tolerance_seconds: float = 0.08) -> dict | None:
    """Return evidence only after a Death-state one-shot reaches its held pose."""
    try:
        state = str(animation_state["state"])
        clip = str(animation_state["clip"])
        anim_time = float(animation_state["anim_time"])
        duration = float(animation_state["duration"])
    except (KeyError, TypeError, ValueError):
        return None
    if (state.casefold() != "death" or not clip.casefold().startswith("death_")
            or duration <= 0.0 or anim_time < duration - tolerance_seconds):
        return None
    return {
        "state": state,
        "clip": clip,
        "anim_time": anim_time,
        "duration": duration,
        "completion": min(1.0, max(0.0, anim_time / duration)),
    }


def authored_preview_pose(animation_state: dict,
                          expected_clip: str,
                          minimum_height: float = 0.0) -> dict | None:
    """Return evidence for a scripted Preview pose with measured body height."""
    try:
        state = str(animation_state["state"])
        clip = str(animation_state["clip"])
        anim_time = float(animation_state.get("anim_time", 0.0))
        duration = float(animation_state.get("duration", 0.0))
    except (KeyError, TypeError, ValueError):
        return None
    if (state.casefold() != "preview"
            or clip.casefold() != expected_clip.casefold()):
        return None
    lows = []
    highs = []
    for bone in animation_state.get("bone_bounds", []):
        try:
            lows.append(float(bone["min"][1]))
            highs.append(float(bone["max"][1]))
        except (KeyError, IndexError, TypeError, ValueError):
            continue
    measured_height = max(highs) - min(lows) if lows and highs else None
    if minimum_height > 0.0 and (
            measured_height is None or measured_height < minimum_height):
        return None
    result = {
        "state": state,
        "clip": clip,
        "anim_time": anim_time,
        "duration": duration,
    }
    if measured_height is not None:
        result["measured_height"] = measured_height
    return result


def _rgb(color: object) -> tuple[float, float, float] | None:
    if isinstance(color, dict):
        try:
            return tuple(float(color[channel]) for channel in ("r", "g", "b"))
        except (KeyError, TypeError, ValueError):
            return None
    if isinstance(color, list) and len(color) >= 3:
        try:
            return tuple(float(value) for value in color[:3])
        except (TypeError, ValueError):
            return None
    return None


def distinctive_player_identity(definition: dict,
                                companion_name: str) -> dict | None:
    """Prove the attached-camera avatar has a rear-facing NPC-distinct read."""
    player_appearance = definition.get("player", {}).get("appearance", {})
    companion_appearance = next((
        npc.get("appearance", {})
        for npc in definition.get("npcs", [])
        if npc.get("name") == companion_name
    ), {})
    player_torso = _rgb(player_appearance.get("torsoColor"))
    companion_torso = _rgb(companion_appearance.get("torsoColor"))
    marker = next((
        attachment
        for attachment in player_appearance.get("attachments", [])
        if attachment.get("label") == "player_back_identifier"
    ), None)
    if player_torso is None or companion_torso is None or marker is None:
        return None
    marker_colors = [
        color
        for part in marker.get("parts", [])
        if (color := _rgb(part.get("color"))) is not None
    ]
    palette_distance = math.dist(player_torso, companion_torso)
    back_contrast = max(
        (math.dist(player_torso, color) for color in marker_colors),
        default=0.0,
    )
    rear_facing_parts = sum(
        1 for part in marker.get("parts", [])
        if len(part.get("offset", [])) >= 3
        and float(part["offset"][2]) < -0.1
    )
    if (marker.get("bone") != "Spine2" or palette_distance < 0.20
            or back_contrast < 0.30 or rear_facing_parts < 2):
        return None
    return {
        "attachment": marker["label"],
        "palette_distance": palette_distance,
        "back_contrast": back_contrast,
        "rear_facing_parts": rear_facing_parts,
    }


def trigger(definition: dict, trigger_id: str) -> dict:
    """Return one authored trigger by stable id."""
    return next(
        item for item in definition.get("triggers", [])
        if item.get("id") == trigger_id
    )


def region_center(item: dict) -> tuple[float, float, float]:
    """Return the centre of a trigger's private authored region."""
    region = item["when"]["region"]
    low, high = region["from"], region["to"]
    return tuple(
        (float(low[axis]) + float(high[axis])) * 0.5
        for axis in ("x", "y", "z")
    )


def pod_screenshot_pose(definition: dict, pod_trigger: dict) -> dict:
    """Frame the original checked-in pod console from its interaction side."""
    console = next(
        item for item in definition.get("structures", [])
        if item.get("template") == "ship_escape_console"
    )
    origin = console["position"]
    rotation = float(console.get("rotation", 0.0))
    angle = math.radians(rotation)

    # The checked-in console is 2.5 x 1.75 x 0.75 metres and faces local +Z.
    # Rotate its local visual centre around the authored structure origin.
    local_x, local_y, local_z = 1.25, 0.875, 0.375
    target_x = float(origin["x"]) + local_x * math.cos(angle) + local_z * math.sin(angle)
    target_y = float(origin["y"]) + local_y
    target_z = float(origin["z"]) - local_x * math.sin(angle) + local_z * math.cos(angle)

    # Back the camera farther into the room and shift to a three-quarter view.
    # The player remains at the interaction point, so a straight-on view would
    # put their body directly between the lens and the console.
    interaction_x, _, interaction_z = region_center(pod_trigger)
    front_x, front_z = math.sin(angle), math.cos(angle)
    right_x, right_z = math.cos(angle), -math.sin(angle)
    camera_x = interaction_x + front_x * 1.4 + right_x * 1.2
    camera_y = target_y + 0.65
    camera_z = interaction_z + front_z * 1.4 + right_z * 1.2
    dx, dy, dz = target_x - camera_x, target_y - camera_y, target_z - camera_z
    horizontal = math.hypot(dx, dz)
    return {
        "detach": True,
        "projection": "perspective",
        "fov": float(definition.get("camera", {}).get("fov", 45.0)),
        "x": camera_x,
        "y": camera_y,
        "z": camera_z,
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, horizontal)),
    }


def right_command_station(definition: dict) -> dict:
    """Return the station farthest along the asset-local right axis."""
    stations = [
        item for item in definition.get("structures", [])
        if item.get("template") == "ship_command_station"
    ]
    if not stations:
        raise RuntimeError("definition has no ship_command_station structures")

    rotation = float(stations[0].get("rotation", 0.0))
    angle = math.radians(rotation)
    right_x, right_z = math.cos(angle), -math.sin(angle)
    return max(
        stations,
        key=lambda item: (
            float(item["position"]["x"]) * right_x
            + float(item["position"]["z"]) * right_z
        ),
    )


def command_station_screenshot_pose(definition: dict) -> dict:
    """Frame one authored command station from a readable three-quarter view."""
    station = right_command_station(definition)
    rotation = float(station.get("rotation", 0.0))
    angle = math.radians(rotation)
    front_x, front_z = math.sin(angle), math.cos(angle)
    right_x, right_z = math.cos(angle), -math.sin(angle)

    # Prefer the rightmost station in asset-local space. In the Endar Spire
    # bridge this avoids a source-derived central partition that honestly
    # separates the two work bays; a forced symmetrical shot made the pillar,
    # rather than either station, the subject.
    target_x = float(station["position"]["x"])
    target_y = float(station["position"]["y"]) + 0.95
    target_z = float(station["position"]["z"])

    camera_x = target_x + front_x * 6.5 - right_x * 3.125
    camera_y = target_y + 0.6
    camera_z = target_z + front_z * 6.5 - right_z * 3.125
    dx, dy, dz = target_x - camera_x, target_y - camera_y, target_z - camera_z
    return {
        "detach": True,
        "projection": "perspective",
        "fov": min(50.0, float(definition.get("camera", {}).get("fov", 45.0))),
        "x": camera_x,
        "y": camera_y,
        "z": camera_z,
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, math.hypot(dx, dz))),
    }


def command_station_gameplay_target(definition: dict) -> tuple[float, float, float]:
    """Stand the player in front of the right station for a real follow-camera view."""
    station = right_command_station(definition)
    rotation = float(station.get("rotation", 0.0))
    angle = math.radians(rotation)
    front_x, front_z = math.sin(angle), math.cos(angle)
    right_x, right_z = math.cos(angle), -math.sin(angle)
    origin = station["position"]
    # A straight-on pose puts this bay's full-height source partition directly
    # behind the trailing camera and correctly compresses its boom. Stand to the
    # asset-local left instead: player, boom, and station then fit under verified
    # walkable/roofed cells in a natural three-quarter gameplay composition.
    # The +1 m Y sample matches the authored trigger-region walk convention.
    return (
        float(origin["x"]) + front_x * 1.5 - right_x * 4.5,
        float(origin["y"]) + 1.0,
        float(origin["z"]) + front_z * 1.5 - right_z * 4.5,
    )


def command_briefing_target(definition: dict, previous_trigger: dict,
                            distance: float = 2.2) -> tuple[float, float, float]:
    """Stop short of the survivor along the real route for readable dialogue."""

    survivor = next(
        npc for npc in definition.get("npcs", [])
        if npc.get("name") == "Carth"
    )
    position = survivor["position"]
    previous_x, _, previous_z = region_center(previous_trigger)
    toward_previous_x = previous_x - float(position["x"])
    toward_previous_z = previous_z - float(position["z"])
    length = math.hypot(toward_previous_x, toward_previous_z)
    if length < 1e-4:
        raise ValueError("command survivor and previous story beat overlap")
    return (
        float(position["x"]) + toward_previous_x / length * distance,
        float(position["y"]),
        float(position["z"]) + toward_previous_z / length * distance,
    )


def wrapped_yaw_delta(target: float, current: float) -> float:
    """Return the shortest signed camera-yaw delta in degrees."""
    return (target - current + 180.0) % 360.0 - 180.0


def _turn_attached_camera_toward(
        base: str, target: tuple[float, float, float]) -> dict:
    """Turn the live MMO camera with its real right-drag input path."""
    state = _request(base, "/api/state")
    player = _entity(state, "player")
    if not player:
        raise RuntimeError("player is absent while turning command-deck camera")
    position = player["position"]
    desired = math.degrees(math.atan2(
        target[2] - float(position["z"]),
        target[0] - float(position["x"]),
    ))
    initial = float(state.get("camera", {}).get("yaw", 0.0))
    delta = wrapped_yaw_delta(desired, initial)

    # InputManager's clean-package sensitivity is 0.3 degrees/pixel. The first
    # move after capture deliberately latches the cursor without integrating it;
    # the second is the actual right drag. This exercises the player-facing MMO
    # controls and keeps the gameplay camera attached throughout.
    pressed = _request(
        base, "/api/input/inject", {"mouse": ["RIGHT"], "hold": 2.0},
    )
    if not pressed.get("success"):
        raise RuntimeError(f"right-drag injection failed: {pressed}")
    time.sleep(0.15)
    _request(base, "/api/input/inject", {"mouse_move": [0.0, 0.0]})
    # Authored composition volumes may gently bias the effective rig yaw toward
    # a safe interior heading.  Drive the ordinary drag control as a small
    # closed loop so the *rendered* camera, rather than merely the raw manual
    # orbit value, ends up facing the requested subject.  On an unbiased rig
    # the first move still converges exactly as before.
    final_state = state
    correction = delta
    for _ in range(6):
        moved = _request(
            base, "/api/input/inject",
            {"mouse_move": [correction / 0.3, 0.0]},
        )
        if not moved.get("success"):
            raise RuntimeError(f"camera-drag injection failed: {moved}")
        time.sleep(0.15)
        final_state = _request(base, "/api/state")
        correction = wrapped_yaw_delta(
            desired, float(final_state.get("camera", {}).get("yaw", 0.0)),
        )
        if abs(correction) <= 3.0:
            break
    _request(base, "/api/input/inject", {"release_all": True})

    if abs(correction) > 3.0:
        raise RuntimeError(
            "timed out turning attached camera toward the command station; "
            f"target={desired:.3f}, final="
            f"{float(final_state.get('camera', {}).get('yaw', 0.0)):.3f}, "
            f"remaining={correction:.3f}"
        )
    return {
        "initial_yaw": initial,
        "target_yaw": desired,
        "final_yaw": float(final_state["camera"]["yaw"]),
        "drag_degrees": delta,
    }


def _combat_move_toward(base: str, target: tuple[float, float, float],
                        hold: float = 1.8) -> dict:
    """Advance through the real attached-camera movement path during combat."""
    before = _request(base, "/api/state")
    player_before = _entity(before, "player")
    if not player_before:
        raise RuntimeError("player is absent before combat movement")
    turn = _turn_attached_camera_toward(base, target)
    injected = _request(
        base, "/api/input/inject", {"keys": ["W"], "hold": hold},
    )
    if not injected.get("success"):
        raise RuntimeError(f"combat movement injection failed: {injected}")
    time.sleep(hold + 0.25)
    _request(base, "/api/input/inject", {"release_all": True})
    after = _request(base, "/api/state")
    player_after = _entity(after, "player")
    if not player_after:
        raise RuntimeError("player is absent after combat movement")
    a = player_before["position"]
    b = player_after["position"]
    moved = math.hypot(float(b["x"]) - float(a["x"]),
                       float(b["z"]) - float(a["z"]))
    if moved < 1.0:
        raise RuntimeError(
            f"injected combat movement advanced only {moved:.3f} m: "
            f"before={a}, after={b}"
        )
    return {
        "distance": moved,
        "before": a,
        "after": b,
        "target": {"x": target[0], "y": target[1], "z": target[2]},
        "turn": turn,
    }


def _turn_to_clearest_centered_axis(base: str) -> dict:
    """Find an honest open-room view for a centred collision-aware boom.

    A shoulder camera can slip around a wall that correctly shortens a centred
    KOTOR-style rig. Sample the four cardinal view axes with the real player
    orbit control, retain the axis with the longest live boom, and leave the
    camera there for the visual/metric gate. This does not disable collision or
    detach the camera.
    """
    state = _request(base, "/api/state")
    player = _entity(state, "player")
    if not player:
        raise RuntimeError("player is absent while surveying centred camera axes")
    p = player["position"]
    x, y, z = (float(p[axis]) for axis in ("x", "y", "z"))
    axes = (
        ("+x", (x + 10.0, y, z)),
        ("+z", (x, y, z + 10.0)),
        ("-x", (x - 10.0, y, z)),
        ("-z", (x, y, z - 10.0)),
    )
    samples = []
    for label, target in axes:
        turn = _turn_attached_camera_toward(base, target)
        # Collision contracts immediately but recovery is intentionally eased.
        time.sleep(0.6)
        live = _request(base, "/api/state")
        samples.append({
            "axis": label,
            "target": target,
            "distance": camera_distance_from_player(live),
            "shoulder_offset": camera_shoulder_offset_from_player(live),
            "turn": turn,
        })
    best = max(samples, key=lambda sample: sample["distance"])
    if samples[-1]["axis"] != best["axis"]:
        _turn_attached_camera_toward(base, best["target"])
        time.sleep(0.6)
    return {
        "axis": best["axis"],
        "distance": best["distance"],
        "samples": [
            {
                "axis": sample["axis"],
                "distance": sample["distance"],
                "shoulder_offset": sample["shoulder_offset"],
            }
            for sample in samples
        ],
    }


def encounter_screenshot_pose(definition: dict, encounter_trigger: dict) -> dict:
    """Frame an encounter from behind its authored player-approach vector."""

    player_pos = definition["player"]["position"]
    px = float(player_pos["x"])
    pz = float(player_pos["z"])
    target_x, target_y, target_z = region_center(encounter_trigger)
    toward_x, toward_z = target_x - px, target_z - pz
    length = math.hypot(toward_x, toward_z)
    if length < 0.01:
        toward_x, toward_z, length = 0.0, 1.0, 1.0
    toward_x, toward_z = toward_x / length, toward_z / length
    side_x, side_z = -toward_z, toward_x

    camera_x = target_x - toward_x * 3.4 + side_x * 1.0
    camera_y = target_y + 1.0
    camera_z = target_z - toward_z * 3.4 + side_z * 1.0
    dx, dy, dz = target_x - camera_x, target_y - camera_y, target_z - camera_z
    return {
        "detach": True,
        "projection": "perspective",
        "fov": float(definition.get("camera", {}).get("fov", 45.0)),
        "x": camera_x,
        "y": camera_y,
        "z": camera_z,
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, math.hypot(dx, dz))),
    }


def player_detail_screenshot_pose(state: dict, definition: dict) -> dict:
    """Frame the live player from the front at a readable three-quarter angle."""

    player = _entity(state, "player")
    if not player:
        raise RuntimeError("player is absent while framing character detail")
    position = player["position"]
    yaw = float(state.get("player", {}).get("yaw", player.get("yaw", 0.0)))
    forward_x, forward_z = math.sin(yaw), math.cos(yaw)
    right_x, right_z = math.cos(yaw), -math.sin(yaw)
    target_x = float(position["x"])
    target_y = float(position["y"]) + 0.98
    target_z = float(position["z"])
    camera_x = target_x + forward_x * 2.35 + right_x * 0.55
    camera_y = target_y + 0.12
    camera_z = target_z + forward_z * 2.35 + right_z * 0.55
    dx, dy, dz = target_x - camera_x, target_y - camera_y, target_z - camera_z
    horizontal = math.hypot(dx, dz)
    return {
        "detach": True,
        "projection": "perspective",
        "fov": min(40.0, float(definition.get("camera", {}).get("fov", 45.0))),
        "x": camera_x,
        "y": camera_y,
        "z": camera_z,
        "yaw": math.degrees(math.atan2(dz, dx)),
        "pitch": math.degrees(math.atan2(dy, horizontal)),
    }


def encounter_participants(item: dict) -> list[str]:
    """Return enemy ids from a start_combat trigger action."""
    action = next(
        action for action in item.get("then", [])
        if action.get("type") == "start_combat"
    )
    return [
        participant["entity_id"]
        for participant in action.get("participants", [])
        if not participant.get("player_side", False)
    ]


def trigger_action(item: dict, action_type: str) -> dict:
    """Return one declarative consequence by type from an authored trigger."""
    return next(
        action for action in item.get("then", [])
        if action.get("type") == action_type
    )


def trigger_cinematic(item: dict) -> dict:
    """Return the inline cinematic timeline started by an authored trigger."""
    action = trigger_action(item, "start_cinematic")
    timeline = action.get("timeline")
    if not isinstance(timeline, dict):
        raise KeyError("start_cinematic.timeline")
    return timeline


def cinematic_actions(timeline: dict) -> list[dict]:
    """Flatten only step actions; completion/cancellation cleanup is separate."""
    result = []
    for step in timeline.get("steps", []):
        actions = step.get("actions", step.get("action", []))
        if isinstance(actions, dict):
            actions = [actions]
        if isinstance(actions, list):
            result.extend(action for action in actions if isinstance(action, dict))
    return result


def cinematic_action(timeline: dict, action_type: str, **matches) -> dict:
    """Return one timeline step action by type and optional exact fields."""
    return next(
        action for action in cinematic_actions(timeline)
        if action.get("type") == action_type
        and all(action.get(key) == value for key, value in matches.items())
    )


def cinematic_step(timeline: dict, step_id: str) -> dict:
    """Return one timeline step by stable authored id."""
    return next(
        step for step in timeline.get("steps", [])
        if step.get("id") == step_id
    )


def objective_map(response: dict) -> dict[str, dict]:
    return {
        item["id"]: item
        for item in response.get("objectives", [])
        if item.get("id")
    }


def held_item_map(response: dict) -> dict[str, dict]:
    """Index live NPC held-item telemetry by the displayed NPC name."""
    return {
        item["name"]: item
        for item in response.get("list", [])
        if isinstance(item, dict) and item.get("name")
    }


def strike_sync_snapshot(attacker: dict, victim: dict) -> dict | None:
    """Return evidence when a victim starts falling near an attack hit frame."""
    if attacker.get("clip", "").casefold() != "sword1h_light1":
        return None
    if victim.get("clip", "").casefold() != "death_back":
        return None
    try:
        attack_progress = float(attacker["progress"])
        death_progress = float(victim["progress"])
    except (KeyError, TypeError, ValueError):
        return None
    # The 1/81 m production blade first crosses the victim near 0.05 for this
    # rig and grip. Allow for API polling/crossfade around that measured phase.
    if not 0.02 <= attack_progress <= 0.18:
        return None
    if not 0.0 <= death_progress <= 0.20:
        return None
    return {
        "attack_progress": attack_progress,
        "death_progress": death_progress,
        "attack_anim_time": float(attacker.get("anim_time", 0.0)),
        "attack_duration": float(attacker.get("duration", 0.0)),
    }


def held_item_actor_proximity(item: dict, actor_position: dict,
                              actor_radius: float = 0.35) -> dict | None:
    """Measure a live held-item AABB against a foot-based actor capsule."""
    bounds = item.get("held_bounds", {})
    try:
        low = [float(value) for value in bounds["min"]]
        high = [float(value) for value in bounds["max"]]
        actor = [float(actor_position[axis]) for axis in ("x", "y", "z")]
    except (KeyError, TypeError, ValueError):
        return None
    if len(low) != 3 or len(high) != 3 or actor_radius <= 0.0:
        return None
    if any(low[i] > high[i] for i in range(3)):
        return None

    # Character controller telemetry is foot-based. Treat its torso/limbs as a
    # vertical capsule and compare it with the exact transformed voxel AABB.
    dx = max(low[0] - actor[0], 0.0, actor[0] - high[0])
    dz = max(low[2] - actor[2], 0.0, actor[2] - high[2])
    horizontal_clearance = math.hypot(dx, dz)
    actor_low_y = actor[1] + 0.15
    actor_high_y = actor[1] + 1.85
    vertical_overlap = min(high[1], actor_high_y) - max(low[1], actor_low_y)
    return {
        "horizontal_clearance": horizontal_clearance,
        "vertical_overlap": vertical_overlap,
        "held_bounds": {"min": low, "max": high},
        "actor_radius": actor_radius,
        "contact": horizontal_clearance <= actor_radius and vertical_overlap > 0.0,
    }


def held_item_actor_contact(item: dict, actor_position: dict,
                            actor_radius: float = 0.35) -> dict | None:
    """Return live AABB/capsule contact evidence for a visible held item."""
    proximity = held_item_actor_proximity(item, actor_position, actor_radius)
    return proximity if proximity is not None and proximity["contact"] else None


def held_item_bone_contact(item: dict, animation_state: dict) -> dict | None:
    """Return exact overlap between a held voxel AABB and a visible body bone."""
    try:
        held_low = [float(value) for value in item["held_bounds"]["min"]]
        held_high = [float(value) for value in item["held_bounds"]["max"]]
    except (KeyError, TypeError, ValueError):
        return None
    if len(held_low) != 3 or len(held_high) != 3:
        return None
    for bone in animation_state.get("bone_bounds", []):
        try:
            bone_low = [float(value) for value in bone["min"]]
            bone_high = [float(value) for value in bone["max"]]
        except (KeyError, TypeError, ValueError):
            continue
        if len(bone_low) != 3 or len(bone_high) != 3:
            continue
        overlap = [
            min(held_high[i], bone_high[i]) - max(held_low[i], bone_low[i])
            for i in range(3)
        ]
        if all(value > 0.0 for value in overlap):
            return {
                "bone": str(bone.get("name", "")),
                "overlap": overlap,
                "held_bounds": {"min": held_low, "max": held_high},
                "bone_bounds": {"min": bone_low, "max": bone_high},
            }
    return None


def interaction_key(definition: dict) -> str:
    """Return the raw key bound by GameShell for the authored camera scheme."""
    scheme = definition.get("camera", {}).get("controlScheme", "")
    return "F" if str(scheme).lower() in {"wow", "mmo"} else "E"


def camera_distance_from_player(state: dict) -> float:
    """Measure the live gameplay camera's horizontal boom from the player body.

    A full 3-D distance is a misleading third-person check: a first-person eye
    is already about 1.7 m above the feet. Horizontal separation proves that the
    camera is actually trailing the player.
    """
    player = _entity(state, "player")
    camera = state.get("camera", {}).get("position", {})
    if not player or not camera:
        return 0.0
    position = player.get("position", {})
    return math.sqrt(sum(
        (float(camera.get(axis, 0.0)) - float(position.get(axis, 0.0))) ** 2
        for axis in ("x", "z")
    ))


def camera_shoulder_offset_from_player(state: dict) -> float:
    """Project the live horizontal camera displacement onto camera-right.

    The trailing component can shorten against a wall, but this component stays
    signed: positive is the authored right shoulder and negative is its adaptive
    mirror. A centred boom reports approximately zero.
    """
    player = _entity(state, "player")
    camera = state.get("camera", {})
    camera_position = camera.get("position", {})
    if not player or not camera_position:
        return 0.0
    player_position = player.get("position", {})
    yaw = math.radians(float(camera.get("yaw", 0.0)))
    dx = float(camera_position.get("x", 0.0)) - float(player_position.get("x", 0.0))
    dz = float(camera_position.get("z", 0.0)) - float(player_position.get("z", 0.0))
    # Camera::right = normalize(cross(front, worldUp)); with horizontal
    # front=(cos(yaw), sin(yaw)), right=(-sin(yaw), cos(yaw)).
    return dx * -math.sin(yaw) + dz * math.cos(yaw)


def companion_formation_from_camera(state: dict, companion_name: str) -> dict | None:
    """Measure a companion's live screen-plane separation from the player.

    KOTOR's centred exploration camera needs a party member to occupy a readable
    formation slot rather than merging with the player silhouette. Projecting
    onto camera-right is stable across authored room rotations and directly
    measures the visual separation that matters to the third-person proof.
    """
    player = _entity(state, "player")
    companion = _entity(state, companion_name)
    if not player or not companion:
        return None
    player_position = player.get("position", {})
    companion_position = companion.get("position", {})
    dx = float(companion_position.get("x", 0.0)) - float(
        player_position.get("x", 0.0)
    )
    dz = float(companion_position.get("z", 0.0)) - float(
        player_position.get("z", 0.0)
    )
    yaw = math.radians(float(state.get("camera", {}).get("yaw", 0.0)))
    lateral = dx * -math.sin(yaw) + dz * math.cos(yaw)
    depth = dx * math.cos(yaw) + dz * math.sin(yaw)
    return {
        "horizontal_separation": math.hypot(dx, dz),
        "camera_right_separation": lateral,
        "camera_depth_separation": depth,
    }


def camera_fov(state: dict) -> float:
    """Return the real rig-driven vertical FOV published by the runtime."""
    return float(state.get("camera", {}).get("fov", 0.0))


def player_weapon_pose(item: dict, *, maximum_grip_error: float = 1.0e-3) -> dict:
    """Validate and summarize the live rendered-bone attachment telemetry."""
    pose = item.get("pose", {})
    try:
        valid = bool(pose["valid"])
        samples = int(pose["samples"])
        grip_error = float(pose["grip_error"])
        axis_delta_degrees = float(pose["axis_delta_degrees"])
        bone_grip = [float(value) for value in pose["bone_grip"]]
        item_grip = [float(value) for value in pose["item_grip"]]
        long_axis = [float(value) for value in pose["long_axis"]]
    except (KeyError, TypeError, ValueError) as exc:
        raise RuntimeError(f"player weapon pose telemetry is incomplete: {pose}") from exc

    numeric = [grip_error, axis_delta_degrees, *bone_grip, *item_grip, *long_axis]
    if not valid or samples <= 0 or any(not math.isfinite(value) for value in numeric):
        raise RuntimeError(f"player weapon pose telemetry is invalid: {pose}")
    if len(bone_grip) != 3 or len(item_grip) != 3 or len(long_axis) != 3:
        raise RuntimeError(f"player weapon pose vectors are not 3D: {pose}")
    if grip_error < 0.0 or grip_error > maximum_grip_error:
        raise RuntimeError(
            "player weapon grip drifted from its rendered hand frame: "
            f"error={grip_error:.6g}, maximum={maximum_grip_error:.6g}"
        )
    axis_length = math.sqrt(sum(value * value for value in long_axis))
    if not 0.999 <= axis_length <= 1.001:
        raise RuntimeError(
            f"player weapon long axis is not normalized: length={axis_length:.6g}"
        )
    if not 0.0 <= axis_delta_degrees <= 180.0:
        raise RuntimeError(
            f"player weapon axis delta is out of range: {axis_delta_degrees:.6g}"
        )
    return {
        "valid": valid,
        "samples": samples,
        "grip_error": grip_error,
        "axis_delta_degrees": axis_delta_degrees,
        "bone_grip": bone_grip,
        "item_grip": item_grip,
        "long_axis": long_axis,
        "long_axis_length": axis_length,
    }


def lighting_summary(state: dict) -> dict:
    """Keep the packaged light census small but performance-auditable."""
    cpu = state.get("cpu_ms", {})
    sources = state.get("by_source", {})
    return {
        "registered_point": int(state.get("registered_point", 0)),
        "uploaded_point": int(state.get("uploaded_point", 0)),
        "dropped_point": int(state.get("dropped_point", 0)),
        "max_point": int(state.get("max_point", 0)),
        "point_transitions_active": int(state.get("point_transitions_active", 0)),
        "point_selection_churn": int(state.get("point_selection_churn", 0)),
        "minimum_uploaded_point_gain": float(
            state.get("minimum_uploaded_point_gain", 0.0)
        ),
        "emissive_voxel": int(sources.get("emissive_voxel", 0)),
        "emitter_hash_ms": float(cpu.get("emitter_hash", 0.0)),
        "emitter_rebuild_ms": float(cpu.get("emitter_rebuild_last", 0.0)),
        "select_sort_ms": float(cpu.get("select_sort", 0.0)),
    }


def _wait_for_third_person(base: str, description: str,
                           minimum_distance: float,
                           timeout: float = 10.0) -> dict:
    """Wait for a rendered, visible player behind a trailing gameplay camera."""
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        state = _request(base, "/api/state")
        render = _request(base, "/api/rpg/get_render_stats", {})
        last = {
            "state": state,
            "render": render,
            "distance": camera_distance_from_player(state),
            "shoulder_offset": camera_shoulder_offset_from_player(state),
        }
        if (
            last["distance"] > minimum_distance
            and not render.get("camera_owner_hidden", True)
            and float(render.get("camera_owner_alpha", 0.0)) >= 0.999
            and render.get("characters_drawn_main", 0) >= 1
        ):
            return last
        time.sleep(0.05)
    diagnostic = {
        "distance": last["distance"] if last else None,
        "camera_owner_hidden": (
            last["render"].get("camera_owner_hidden") if last else None
        ),
        "camera_owner_alpha": (
            last["render"].get("camera_owner_alpha") if last else None
        ),
        "characters_drawn_main": (
            last["render"].get("characters_drawn_main") if last else None
        ),
        "camera": last["state"].get("camera") if last else None,
    }
    raise RuntimeError(
        f"timed out waiting for {description}; last={diagnostic!r}"
    )


def _verify_camera_owner_fade(base: str, state: dict) -> dict:
    """Exercise the packaged renderer's clear -> faded -> hidden -> clear policy."""
    player = _entity(state, "player")
    if not player:
        raise RuntimeError("player missing while checking camera-owner fade")
    p = player.get("position", {})
    base_pose = {
        "detach": True,
        "x": float(p.get("x", 0.0)),
        "y": float(p.get("y", 0.0)) + 1.4,
        "yaw": -90.0,
        "pitch": -10.0,
        "projection": "perspective",
        "fov": 55.0,
    }
    try:
        near_pose = dict(base_pose, z=float(p.get("z", 0.0)) + 1.0)
        parked = _request(base, "/api/rpg/set_camera", near_pose)
        if not parked.get("ok") or not parked.get("detached"):
            raise RuntimeError(f"near owner-fade camera did not detach: {parked}")
        faded = _wait_until(
            "partially faded camera owner",
            lambda: (
                render if 0.0 < float((render := _request(
                    base, "/api/rpg/get_render_stats", {}
                )).get("camera_owner_alpha", 1.0)) < 1.0
                and not render.get("camera_owner_hidden", True) else None
            ),
        )

        eye_pose = dict(base_pose, z=float(p.get("z", 0.0)))
        _request(base, "/api/rpg/set_camera", eye_pose)
        hidden = _wait_until(
            "hidden camera owner at eye point",
            lambda: (
                render if float((render := _request(
                    base, "/api/rpg/get_render_stats", {}
                )).get("camera_owner_alpha", 1.0)) == 0.0
                and render.get("camera_owner_hidden") is True else None
            ),
        )
    finally:
        _request(base, "/api/rpg/set_camera", {"detach": False})

    restored = _wait_for_third_person(
        base, "opaque gameplay camera after owner-fade check", 0.75,
    )
    return {
        "faded_alpha": float(faded["camera_owner_alpha"]),
        "hidden_alpha": float(hidden["camera_owner_alpha"]),
        "restored_alpha": float(restored["render"]["camera_owner_alpha"]),
    }


def _objective(base: str, objective_id: str) -> dict:
    objectives = objective_map(_request(base, "/api/game/objectives"))
    if objective_id not in objectives:
        raise RuntimeError(f"objective {objective_id!r} is absent")
    return objectives[objective_id]


def _wait_until(description: str, predicate, timeout: float = 10.0):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = predicate()
        if last:
            return last
        time.sleep(0.05)
    raise RuntimeError(f"timed out waiting for {description}; last={last!r}")


def _wait_objective(base: str, objective_id: str, *, status: str | None = None,
                    hidden: bool | None = None, timeout: float = 5.0) -> dict:
    def ready():
        item = _objective(base, objective_id)
        if status is not None and item.get("status") != status:
            return None
        if hidden is not None and bool(item.get("hidden")) != hidden:
            return None
        return item

    return _wait_until(f"objective {objective_id}", ready, timeout)


def _walk(base: str, destination: tuple[float, float, float],
          timeout: float = 90.0, max_replans: int = 0) -> dict:
    x, y, z = destination
    deadline = time.monotonic() + timeout
    attempts = []
    stall_states = []
    for attempt in range(max_replans + 1):
        started = _request(base, "/api/rpg/walk_to", {"x": x, "y": y, "z": z})
        if not started.get("success"):
            raise RuntimeError(
                f"walk to ({x:.2f}, {y:.2f}, {z:.2f}) was refused: {started}"
            )
        status = {}
        while time.monotonic() < deadline:
            status = _request(base, "/api/rpg/walk_status", {})
            if not status.get("active"):
                break
            time.sleep(0.1)
        attempts.append(status)
        if status.get("result") == "arrived":
            status["replans"] = attempt
            status["stall_states"] = stall_states
            return status
        if status.get("result") != "stalled" or attempt >= max_replans:
            break
        # A click client can honestly retry from the body's measured position;
        # the new graph query may select a safer first column than the original
        # long smoothed segment. Keep retries bounded so parity defects fail.
        live = _request(base, "/api/state")
        stall_states.append({
            "entities": [
                {"id": entity.get("id"), "position": entity.get("position")}
                for entity in live.get("entities", [])
            ],
            "waypoints": status.get("waypoints", []),
            "next": status.get("next"),
        })
        time.sleep(0.05)
    state = _request(base, "/api/state")
    player = _entity(state, "player")
    raise RuntimeError(
        f"walk to ({x:.2f}, {y:.2f}, {z:.2f}) failed after "
        f"{len(attempts)} attempt(s); player={player}; attempts={attempts}"
    )


def _loot_opening_weapon(base: str, definition: dict) -> dict:
    """Acquire the authored opening weapon through the shipped F/Space/R flow."""
    containers = definition.get("containers", [])
    authored = next((container for container in containers
                     if container.get("id") == "opening_footlocker"), None)
    if not authored:
        raise RuntimeError("unarmed playthrough has no opening footlocker")
    item_ids = [str(stack.get("item", stack.get("id", "")))
                for stack in authored.get("contents", []) if isinstance(stack, dict)]
    weapon_id = "short_sword" if "short_sword" in item_ids else next(
        (item_id for item_id in item_ids if item_id), ""
    )
    if not weapon_id:
        raise RuntimeError("opening footlocker has no weapon candidate")
    runtime = _request(base, "/api/rpg/loot_containers", {})
    state = next((entry for entry in runtime.get("containers", [])
                  if entry.get("id") == authored.get("id")), None)
    if not state or not state.get("object_id"):
        raise RuntimeError(f"opening footlocker is not runtime-visible: {runtime}")
    object_id = str(state["object_id"])
    position = authored["position"]
    target = (float(position["x"]), float(position["y"]), float(position["z"]))
    rotation = math.radians(float(authored.get("rotation", 0.0)))
    base_angle = math.atan2(math.sin(rotation), math.cos(rotation))
    approaches = []
    selected = {}
    turn = {}
    for offset_degrees in (0, -45, 45, -90, 90, -135, 135, 180):
        angle = base_angle + math.radians(offset_degrees)
        approach = (target[0] + math.sin(angle) * 1.8,
                    target[2] + math.cos(angle) * 1.8)
        live_player = _entity(_request(base, "/api/state"), "player")
        if not live_player:
            raise RuntimeError("player absent during opening footlocker approach")
        start = (float(live_player["position"]["x"]),
                 float(live_player["position"]["z"]))
        distance = math.hypot(approach[0] - start[0], approach[1] - start[1])
        legs = max(1, math.ceil(distance / 4.0))
        try:
            for leg in range(1, legs + 1):
                fraction = leg / legs
                waypoint = (
                    start[0] + (approach[0] - start[0]) * fraction,
                    target[1] + 0.1,
                    start[1] + (approach[1] - start[1]) * fraction,
                )
                _walk(base, waypoint, timeout=30.0, max_replans=2)
                approaches.append(waypoint)
        except RuntimeError:
            continue
        turn = _turn_camera_toward(base, (target[0], target[1] + 0.8, target[2]))
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            selected = _request(base, "/api/rpg/interaction_target", {})
            if (selected.get("type") == "loot_container"
                    and selected.get("id") == object_id):
                break
            time.sleep(0.05)
        if selected.get("type") == "loot_container" and selected.get("id") == object_id:
            break
    if selected.get("type") != "loot_container" or selected.get("id") != object_id:
        raise RuntimeError(f"opening footlocker was not selectable: {selected}")

    interact_key = "F" if str(definition.get("camera", {}).get(
        "controlScheme", "")).lower() in {"wow", "mmo"} else "E"
    _request(base, "/api/input/inject", {"keys": [interact_key], "hold": 0.15})
    _wait_until("opening loot inventory", lambda: (
        _request(base, "/api/screen/state").get("screen") == "inventory"
    ))
    for key in ("Space", "R"):
        injected = _request(base, "/api/input/inject", {"keys": [key], "hold": 0.15})
        if key not in injected.get("injected", []):
            raise RuntimeError(f"opening loot input {key} was refused: {injected}")
        time.sleep(0.4)
    _request(base, "/api/input/inject", {"keys": ["Escape"], "hold": 0.15})
    _wait_until("gameplay after opening loot", lambda: (
        _request(base, "/api/screen/state").get("screen") == "playing"
    ))
    return {"weapon": weapon_id, "object_id": object_id,
            "selected_target": selected, "turn": turn, "approaches": approaches}


def _walk_until(base: str, destination: tuple[float, float, float],
                description: str, predicate, timeout: float = 90.0):
    """Walk until gameplay deliberately interrupts the walker and predicate holds."""
    x, y, z = destination
    started = _request(base, "/api/rpg/walk_to", {"x": x, "y": y, "z": z})
    if not started.get("success"):
        raise RuntimeError(
            f"walk toward {description} was refused: {started}"
        )
    deadline = time.monotonic() + timeout
    last_status = {}
    while time.monotonic() < deadline:
        observed = predicate()
        if observed:
            return observed
        last_status = _request(base, "/api/rpg/walk_status", {})
        if not last_status.get("active"):
            # Let an event dispatched on the same frame become API-visible.
            time.sleep(0.05)
            observed = predicate()
            if observed:
                return observed
            raise RuntimeError(
                f"walk toward {description} ended as "
                f"{last_status.get('result')} before the expected event"
            )
        time.sleep(0.1)
    raise RuntimeError(
        f"timed out walking toward {description}; last={last_status}"
    )


def _runtime_door_for(authored: dict, runtime_doors: list[dict]) -> dict:
    position = authored["position"]
    return min(
        runtime_doors,
        key=lambda door: math.hypot(
            float(door["hinge"]["x"]) - float(position["x"]),
            float(door["hinge"]["z"]) - float(position["z"]),
        ),
    )


def _inject_key(base: str, key: str, hold: float = 0.12) -> dict:
    result = _request(
        base, "/api/input/inject", {"keys": [key], "hold": hold}, timeout=5.0,
    )
    if (not result.get("success") or key not in result.get("injected", [])
            or result.get("unresolved")):
        raise RuntimeError(f"packaged key injection failed for {key!r}: {result}")
    # Give the packaged game enough frames to observe the held-state edge, then
    # release explicitly so a later press is a new player input.
    time.sleep(max(0.18, hold + 0.06))
    _request(base, "/api/input/inject", {"release_all": True}, timeout=5.0)
    time.sleep(0.08)
    return result


def _prove_tactical_pause(base: str, participant_ids: list[str]) -> dict:
    """Pause live combat, queue a real input action, and prove simulation froze."""
    _inject_key(base, "Space")

    paused = _wait_until(
        "real-time tactical pause",
        lambda: (
            state if (
                state := _request(base, "/api/rpg/combat/state")
            ).get("real_time_player", {}).get("paused") else None
        ),
    )
    # Capture the baseline after the pause edge has been observed. NPCs and
    # projectiles are allowed to advance during the injected key's short hold;
    # what matters is that no simulation state advances once paused.
    paused_state = _request(base, "/api/state")
    paused_positions = {
        entity_id: (_entity(paused_state, entity_id) or {}).get("position")
        for entity_id in participant_ids
    }
    ranged_paused = _request(base, "/api/rpg/ranged_weapons", {})
    time.sleep(0.4)
    frozen_state = _request(base, "/api/state")
    frozen_positions = {
        entity_id: (_entity(frozen_state, entity_id) or {}).get("position")
        for entity_id in participant_ids
    }
    ranged_frozen = _request(base, "/api/rpg/ranged_weapons", {})
    if frozen_positions != paused_positions:
        raise RuntimeError(
            f"NPC positions advanced during tactical pause: "
            f"before={paused_positions}, after={frozen_positions}"
        )
    if ranged_frozen.get("last_sequence") != ranged_paused.get("last_sequence"):
        raise RuntimeError(
            "ranged projectiles advanced during tactical pause: "
            f"before={ranged_paused}, after={ranged_frozen}"
        )

    _inject_key(base, "F")
    queued = _wait_until(
        "attack queued while tactically paused",
        lambda: (
            party if int((state := _request(
                base, "/api/rpg/combat/state"
            )).get("real_time_player", {}).get("paused", False))
            and int((party := state.get("party_commands", {})).get(
                "total_queued", 0
            )) >= 1 else None
        ),
    )
    _inject_key(base, "Space")
    resumed = _wait_until(
        "real-time tactical resume",
        lambda: (
            rt if not (rt := _request(
                base, "/api/rpg/combat/state"
            ).get("real_time_player", {})).get("paused", True) else None
        ),
    )
    return {
        "paused": bool(paused["real_time_player"]["paused"]),
        "queued_while_paused": int(queued["total_queued"]),
        "positions_frozen": True,
        "projectiles_frozen": True,
        "resumed": not bool(resumed["paused"]),
    }


def _fight_encounter(base: str, participant_ids: list[str],
                     timeout: float = 90.0) -> dict:
    """Win through the shipped F-key action queue; never inject test damage."""
    initial = {}
    for entity_id in participant_ids:
        health = _request(base, "/api/rpg/entity_health", {"id": entity_id})
        if not health.get("has_health"):
            raise RuntimeError(f"encounter participant {entity_id!r} has no health: {health}")
        initial[entity_id] = float(health["health"])

    deadline = time.monotonic() + timeout
    actions = []
    ranged_sequence = int(_request(
        base, "/api/rpg/ranged_weapons", {}
    ).get("last_sequence", 0))
    last_sequence = int(_request(
        base, "/api/rpg/combat/state"
    ).get("party_commands", {}).get("latest_sequence", 0))
    while time.monotonic() < deadline:
        combat = _request(base, "/api/rpg/combat/state")
        if not combat.get("in_combat"):
            break
        rt = combat.get("real_time_player", {})
        if not rt.get("active"):
            raise RuntimeError(f"real-time player controller is inactive: {combat}")
        if rt.get("paused"):
            raise RuntimeError(f"combat unexpectedly remained paused: {combat}")

        _inject_key(base, "F")

        def resolved_action():
            nonlocal last_sequence
            state = _request(base, "/api/rpg/combat/state")
            party = state.get("party_commands", {})
            for event in party.get("events", []):
                sequence = int(event.get("sequence", 0))
                if sequence <= last_sequence:
                    continue
                if (event.get("actor_id") == "player"
                        and event.get("type") in {
                            "hit", "miss", "cancelled", "failed", "released"
                        }):
                    last_sequence = max(last_sequence, sequence)
                    return {"combat": state, "event": event}
            if not state.get("in_combat"):
                return {"combat": state, "event": {"type": "encounter_ended"}}
            return None

        try:
            outcome = _wait_until(
                "player queued attack resolution", resolved_action, timeout=15.0,
            )
        except RuntimeError as exc:
            # Interior navigation can leave the real-time controller in its
            # approach state even though the selected target is still alive.
            # Recover through the same attached-camera movement available to a
            # player; keep the recovery in the evidence instead of replacing
            # the stalled action with test-only damage.
            stalled = _request(base, "/api/rpg/combat/state")
            rt_stalled = stalled.get("real_time_player", {})
            target_id = str(
                rt_stalled.get("current_target")
                or rt_stalled.get("selected_target")
                or ""
            )
            target = _entity(_request(base, "/api/state"), target_id)
            recoveries = sum(
                event.get("type") == "approach_recovery" for event in actions
            )
            if target is None or recoveries >= 6:
                raise RuntimeError(f"{exc}; combat={stalled}") from exc
            p = target["position"]
            actions.append({
                "type": "approach_recovery",
                "target_id": target_id,
                "controller_state": str(rt_stalled.get("state", "")),
                "reposition": _combat_move_toward(
                    base,
                    (float(p["x"]), float(p["y"]), float(p["z"])),
                    hold=1.2,
                ),
            })
            continue
        action_event = outcome["event"]
        if action_event.get("type") == "released":
            ranged = _wait_for_ranged_shot(
                base, ["player"], since=ranged_sequence, timeout=10.0,
            )
            ranged_sequence = int(ranged["last_sequence"])
            action_event = {
                **action_event,
                "type": "hit",
                "damage": ranged["actual_damage"],
                "ranged": ranged,
            }
        elif action_event.get("type") == "failed":
            # A ranged target may be alive but hidden around an interior corner.
            # Reposition through the same attached-camera + W controls a player
            # uses; never turn a blocked ray into API damage.
            live = _request(base, "/api/state")
            target = _entity(live, str(action_event.get("target_id", "")))
            if target:
                p = target["position"]
                action_event = {
                    **action_event,
                    "reposition": _combat_move_toward(
                        base,
                        (float(p["x"]), float(p["y"]), float(p["z"])),
                        hold=1.2,
                    ),
                }
        actions.append(action_event)
        if (len(actions) >= 12 and all(
            event.get("type") == "failed" for event in actions[-12:]
        )):
            raise RuntimeError(
                "player ranged combat remained blocked after ordinary movement: "
                f"recent={actions[-12:]}; "
                f"combat={_request(base, '/api/rpg/combat/state')}"
            )
        if len(actions) > 80:
            raise RuntimeError(f"player combat failed to resolve after 80 actions: {actions}")
    else:
        raise RuntimeError(
            "timed out winning encounter through player combat input; "
            f"recent={actions[-12:]}; "
            f"combat={_request(base, '/api/rpg/combat/state')}"
        )

    final = {}
    for entity_id in participant_ids:
        health = _request(base, "/api/rpg/entity_health", {"id": entity_id})
        if health.get("alive", True):
            raise RuntimeError(f"player combat did not defeat {entity_id!r}: {health}")
        final[entity_id] = float(health.get("health", 0.0))
    hits = [event for event in actions if event.get("type") == "hit"]
    def event_damage(event: dict) -> float:
        if "damage" in event:
            return float(event["damage"])
        message = str(event.get("message", ""))
        try:
            return float(message.split("Hit for ", 1)[1].split(" damage", 1)[0])
        except (IndexError, ValueError):
            return 0.0

    if not hits or not all(event_damage(event) > 0.0 for event in hits):
        raise RuntimeError(f"player action queue produced no damaging hits: {actions}")
    return {
        "input": "F",
        "actions": len(actions),
        "hits": len(hits),
        "damage": sum(event_damage(event) for event in hits),
        "initial_health": initial,
        "final_health": final,
        "events": actions,
    }


def _wait_for_ranged_shot(base: str, participant_ids: list[str], *,
                          since: int = 0, timeout: float = 8.0) -> dict:
    """Prove a packaged actor launched a lit weapon shot that dealt real damage."""
    participants = set(participant_ids)
    deadline = time.monotonic() + timeout
    launches: dict[str, dict] = {}
    cues: dict[str, set[str]] = {}
    visual_sample = None
    last = None
    while time.monotonic() < deadline:
        last = _request(
            base, "/api/rpg/ranged_weapons", {"since": since, "limit": 256},
        )
        if not last.get("success"):
            raise RuntimeError(f"ranged weapon telemetry unavailable: {last}")
        for event in last.get("events", []):
            if event.get("type") == "cue" and event.get("source_id") in participants:
                cues.setdefault(str(event.get("source_id")), set()).add(str(event.get("cue")))
            if (
                event.get("type") == "launched"
                and event.get("source_id") in participants
                and event.get("weapon_id") == "energy_pistol"
                and event.get("light") is True
                and float(event.get("light_radius", 0.0)) > 0.0
                and event.get("visual_id")
                and event.get("visual_tracks_target") is True
            ):
                launches[event["shot_id"]] = event

        active = [
            shot for shot in last.get("active", [])
            if shot.get("id") in launches
            and shot.get("source_id") in participants
            and shot.get("weapon_id") == "energy_pistol"
            and shot.get("light") is True
        ]
        if (
            visual_sample is None and active
            and int(last.get("visual_active_projectiles", 0)) > 0
        ):
            visual_sample = active[0]

        for event in last.get("events", []):
            damage = event.get("damage", {})
            if (
                event.get("type") == "impact"
                and event.get("shot_id") in launches
                and float(damage.get("actualDamage", 0.0)) > 0.0
            ):
                launch = launches[event["shot_id"]]
                required_cues = {
                    "ranged_draw", "ranged_aim", "ranged_release",
                    "muzzle_flash", "firearm_audio",
                }
                observed_cues = cues.get(str(launch["source_id"]), set())
                if not required_cues <= observed_cues:
                    raise RuntimeError(
                        "ranged shot lacked semantic/muzzle/audio cues: "
                        f"required={sorted(required_cues)}, observed={sorted(observed_cues)}"
                    )
                return {
                    "shot_id": event["shot_id"],
                    "source_id": launch["source_id"],
                    "target_id": launch["target_id"],
                    "weapon_id": launch["weapon_id"],
                    "launch_position": launch["position"],
                    "impact_position": event["position"],
                    "actual_damage": float(damage["actualDamage"]),
                    "killed": bool(damage.get("killed", False)),
                    "light": True,
                    "light_radius": float(launch["light_radius"]),
                    "light_intensity": float(launch.get("light_intensity", 0.0)),
                    "visual_id": launch["visual_id"],
                    "visual_active_projectiles": int(
                        last.get("visual_active_projectiles", 0)
                    ),
                    "visual_sample": visual_sample,
                    "visual_tracks_target": True,
                    "cues": sorted(observed_cues),
                    "totals": last.get("totals", {}),
                    "last_sequence": int(last.get("last_sequence", event["sequence"])),
                }
        time.sleep(0.03)
    raise RuntimeError(f"timed out waiting for ranged shot evidence; last={last}")


def _complete_command_briefing(base: str, survivor_name: str = "Carth",
                                screenshot_path: Path | None = None,
                                package_root: Path | None = None,
                                timeout: float = 5.0) -> dict:
    """Take the direct command-deck branch and observe its objective action."""

    started = _request(base, "/api/dialogue/start", {"npc": survivor_name})
    if not started.get("success"):
        raise RuntimeError(
            f"command-deck briefing with {survivor_name!r} did not start: {started}"
        )

    deadline = time.monotonic() + timeout
    captured_screenshot = None
    while time.monotonic() < deadline:
        objective = _objective(base, "receive_escape_orders")
        if objective.get("status") == "completed":
            try:
                _request(base, "/api/dialogue/end", {})
            except Exception:
                pass
            return {
                "survivor": survivor_name,
                "branch": "orders",
                "completed": True,
                "screenshot": captured_screenshot,
            }

        state = _request(base, "/api/dialogue/state")
        if state.get("state") == "choice_selection":
            choices = state.get("choices", [])
            choice = next((c for c in choices if c.get("target") == "orders"), None)
            if choice is None:
                raise RuntimeError(
                    f"command-deck briefing has no direct orders branch: {choices}"
                )
            if screenshot_path is not None and captured_screenshot is None:
                if package_root is None:
                    raise RuntimeError(
                        "command briefing screenshot requires the package root"
                    )
                time.sleep(0.25)
                shot = _request(base, "/api/screenshot", timeout=10.0)
                relative = shot.get("path")
                if not relative:
                    raise RuntimeError(
                        f"command briefing screenshot returned no path: {shot}"
                    )
                source = package_root / relative
                screenshot_path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, screenshot_path)
                captured_screenshot = str(screenshot_path.resolve())
            selected = _request(
                base, "/api/dialogue/choice", {"index": choice["index"]}
            )
            if not selected.get("success"):
                raise RuntimeError("command-deck briefing rejected the orders choice")
        elif state.get("active"):
            _request(base, "/api/dialogue/advance", {})
        time.sleep(0.05)

    raise RuntimeError(
        "command-deck briefing did not complete receive_escape_orders"
    )


def probe(executable: Path, definition_path: Path, port: int,
          startup_timeout: float, companion_name: str,
          screenshot_path: Path | None = None,
          launch_screenshot_path: Path | None = None,
          launch_visual_screenshot_path: Path | None = None,
          third_person_screenshot_path: Path | None = None,
          encounter_screenshot_path: Path | None = None,
          confrontation_screenshot_path: Path | None = None,
          confrontation_death_screenshot_path: Path | None = None,
          command_briefing_screenshot_path: Path | None = None,
          command_screenshot_path: Path | None = None,
          command_gameplay_screenshot_path: Path | None = None,
          player_detail_screenshot_path: Path | None = None,
          opening_third_person_screenshot_path: Path | None = None) -> dict:
    definition = json.loads(definition_path.read_text(encoding="utf-8"))
    for destination in (
        screenshot_path, launch_screenshot_path, launch_visual_screenshot_path,
        third_person_screenshot_path,
        encounter_screenshot_path, confrontation_screenshot_path,
        confrontation_death_screenshot_path,
        command_screenshot_path,
        command_briefing_screenshot_path, command_gameplay_screenshot_path,
        player_detail_screenshot_path, opening_third_person_screenshot_path,
    ):
        if destination is not None and destination.exists() and destination.is_dir():
            return {
                "success": False,
                "errors": [f"screenshot destination is a directory: {destination}"],
            }
    required_triggers = (
        "first_boarding_party",
        "reach_command",
        "escape_pod_boarding_party",
        "launch_escape_pod",
        "companion_holds_the_line",
    )
    try:
        authored_triggers = {
            trigger_id: trigger(definition, trigger_id)
            for trigger_id in required_triggers
        }
        confrontation_timeline = trigger_cinematic(
            authored_triggers["companion_holds_the_line"]
        )
        confrontation_camera_action = cinematic_action(
            confrontation_timeline, "set_camera_pose",
        )
        confrontation_stage_action = cinematic_action(
            confrontation_timeline, "set_npc_position", name="Trask",
        )
        confrontation_spawn_action = cinematic_action(
            confrontation_timeline, "spawn_npc", name="Darth Bandon",
        )
        confrontation_death_action = cinematic_action(
            confrontation_timeline, "set_npc_dead", name="Trask",
        )
        confrontation_recovery_step = cinematic_step(
            confrontation_timeline, "recover",
        )
        confrontation_recovery_action = cinematic_action(
            confrontation_timeline, "exit_semantic_pose", actor="npc_Darth Bandon",
        )
        duelist_semantic = definition["animationSemantics"]["duelist_strike"]
    except (KeyError, StopIteration) as exc:
        return {"success": False, "errors": [f"definition is incomplete: {exc}"]}

    first_enemies = encounter_participants(authored_triggers["first_boarding_party"])
    final_enemies = encounter_participants(
        authored_triggers["escape_pod_boarding_party"]
    )
    if not first_enemies or not final_enemies:
        return {"success": False, "errors": ["authored encounter has no enemies"]}
    if (confrontation_death_action.get("name") != companion_name
            or confrontation_death_action.get("backward") is not True):
        return {
            "success": False,
            "errors": [
                "confrontation does not author a backward terminal death pose "
                f"for {companion_name}"
            ],
        }
    if (confrontation_timeline.get("id") != "companion_last_stand"
            or confrontation_timeline.get("owner") != "story_camera"):
        return {
            "success": False,
            "errors": ["confrontation lacks its stable cinematic id/owner"],
        }
    recovery_wait = confrontation_recovery_step.get("wait", {})
    if (recovery_wait.get("type") != "animation_complete"
            or recovery_wait.get("actor") != "npc_Trask"
            or confrontation_recovery_action.get("restore_previous", True) is not True):
        return {
            "success": False,
            "errors": ["confrontation recovery does not wait for victim animation completion"],
        }
    confrontation_recovery_state = str(duelist_semantic.get("exit_state", "idle"))
    player_identity = distinctive_player_identity(definition, companion_name)
    if player_identity is None:
        return {
            "success": False,
            "errors": [
                "player lacks a rear-facing, companion-distinct third-person identity"
            ],
        }

    executable = executable.resolve()
    base = f"http://127.0.0.1:{port}"
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    process = subprocess.Popen(
        [str(executable), "--test", str(port)],
        cwd=str(executable.parent),
        creationflags=creationflags,
        # The executable can emit tens of thousands of diagnostic log lines
        # during a two-module traversal.  Keep the probe's stdout reserved for
        # its machine-readable result; runtime failures are still reported by
        # the API checks and exit status below.
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    result: dict | None = None
    try:
        runtime_doors = None
        deadline = time.monotonic() + startup_timeout
        while time.monotonic() < deadline and process.poll() is None:
            try:
                runtime_doors = _request(base, "/api/doors", timeout=2.0)
                if runtime_doors.get("count", 0) >= len(definition.get("doors", [])):
                    break
            except Exception:
                pass
            time.sleep(0.2)
        if not runtime_doors:
            return {"success": False, "errors": ["standalone API did not become ready"]}

        screen = _request(base, "/api/screen/state")
        if screen.get("screen") != "playing":
            _request(base, "/api/screen/action", {"action": "start"})
        _wait_until(
            "playing screen",
            lambda: _request(base, "/api/screen/state").get("screen") == "playing",
        )
        authored_camera_distance = float(
            definition.get("camera", {}).get("distance", 4.0)
        )
        opening_third_person = _wait_for_third_person(
            base,
            "visible opening third-person player camera",
            max(3.0, authored_camera_distance * 0.65),
        )
        lighting = _wait_until(
            "emissive room lighting",
            lambda: (
                state if int((state := _request(
                    base, "/api/debug/light_stats"
                )).get("registered_point", 0)) > 0 else None
            ),
        )
        lighting = lighting_summary(lighting)
        if lighting["uploaded_point"] > lighting["max_point"]:
            raise RuntimeError(f"point-light upload exceeded its runtime cap: {lighting}")
        if lighting["emissive_voxel"] <= 0:
            raise RuntimeError(f"authored ceiling emitters did not register: {lighting}")
        captured_opening_third_person_screenshot = None
        if opening_third_person_screenshot_path is not None:
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(
                    f"opening third-person screenshot returned no path: {shot}"
                )
            source = executable.parent / relative
            opening_third_person_screenshot_path.parent.mkdir(
                parents=True, exist_ok=True,
            )
            shutil.copy2(source, opening_third_person_screenshot_path)
            captured_opening_third_person_screenshot = str(
                opening_third_person_screenshot_path.resolve()
            )
        owner_fade = _verify_camera_owner_fade(
            base, opening_third_person["state"],
        )
        expected_player_weapon = str(
            definition.get("player", {}).get("weapon", "")
        )
        opening_loot = None
        if not expected_player_weapon:
            opening_loot = _loot_opening_weapon(base, definition)
            expected_player_weapon = opening_loot["weapon"]
        player_weapon = _wait_until(
            "visible player fine-voxel weapon",
            lambda: (
                item if (
                    (item := _request(
                        base, "/api/rpg/torches", {},
                    ).get("player", {})).get("held") == expected_player_weapon
                    and bool(item.get("mesh_id"))
                    and item.get("held_bounds", {}).get("min")
                    and item.get("held_bounds", {}).get("max")
                    and item.get("pose", {}).get("valid")
                    and int(item.get("pose", {}).get("samples", 0)) > 0
                ) else None
            ),
        )
        opening_player_weapon_pose = player_weapon_pose(player_weapon)
        captured_third_person_screenshot = None
        # Region triggers arm from the first stable outside sample.
        time.sleep(0.25)

        doors = definition.get("doors", [])
        if not doors:
            raise RuntimeError("definition has no doors")
        live_doors = runtime_doors.get("doors", [])
        opening = _runtime_door_for(doors[0], live_doors)
        opening_id = opening["placed_object_id"]
        if not _complete_briefing_unlock(base, companion_name, opening_id):
            raise RuntimeError("briefing did not unlock the opening door")
        _wait_objective(base, "meet_shipmate", status="completed")
        _wait_objective(base, "leave_quarters", status="active", hidden=False)

        opened = []
        for authored in doors:
            live = _runtime_door_for(authored, live_doors)
            object_id = live["placed_object_id"]
            if _door_state(base, object_id).get("locked"):
                raise RuntimeError(f"door {object_id} remained locked after briefing")
            _request(base, "/api/door/open", {"placed_object_id": object_id})
            _wait_for_door(base, object_id, True)
            opened.append(object_id)
        hatch_authored = next(
            (door for door in doors if door.get("id") == "escape_pod_hatch"),
            None,
        )
        if hatch_authored is None:
            raise RuntimeError("definition has no authored escape-pod hatch")
        hatch_id = _runtime_door_for(hatch_authored, live_doors)["placed_object_id"]

        first_combat = _walk_until(
            base,
            region_center(authored_triggers["first_boarding_party"]),
            "first combat",
            lambda: (
                state if (state := _request(base, "/api/rpg/combat/state")).get(
                    "in_combat"
                ) else None
            ),
        )
        _wait_objective(base, "leave_quarters", status="completed")
        _wait_objective(base, "repel_boarders", status="active", hidden=False)
        ranged_before = _request(base, "/api/rpg/ranged_weapons", {})
        if not ranged_before.get("success"):
            raise RuntimeError(
                f"packaged ranged telemetry did not initialize: {ranged_before}"
            )
        # The encounter volume deliberately arms before autonomous aggro. Walk
        # into the occupied room so the boarders acquire a real target, then
        # require a naturally launched, visually mirrored, damaging lit bolt
        # before test-only damage resolves the encounter.
        ranged_approach = _combat_move_toward(
            base, region_center(authored_triggers["first_boarding_party"]),
        )
        ranged_shot = _wait_for_ranged_shot(
            base, first_enemies,
            since=int(ranged_before.get("last_sequence", 0)),
        )
        captured_encounter_screenshot = None
        if encounter_screenshot_path is not None:
            # The tactical rig is intentionally high enough to make individual
            # equipment unreadable. Derive a close evidence pose from the live
            # combatants, then return control before applying damage.
            pose = encounter_screenshot_pose(
                definition, authored_triggers["first_boarding_party"],
            )
            parked = _request(base, "/api/rpg/set_camera", pose)
            if not parked.get("ok") or not parked.get("detached"):
                raise RuntimeError(f"encounter camera did not detach: {parked}")
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"encounter screenshot returned no path: {shot}")
            source = executable.parent / relative
            encounter_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, encounter_screenshot_path)
            captured_encounter_screenshot = str(encounter_screenshot_path.resolve())
            _request(base, "/api/rpg/set_camera", {"detach": False})
        tactical_pause = _prove_tactical_pause(base, first_enemies)
        first_combat_result = _fight_encounter(base, first_enemies)
        _wait_objective(base, "repel_boarders", status="completed")
        _wait_objective(base, "reach_command", status="active", hidden=False)
        # Encounter identity must prevent the later fight's consequence from
        # firing on this earlier combat_victory.
        premature_final = _objective(base, "clear_escape_pods")
        if not premature_final.get("hidden") or premature_final.get("status") != "active":
            raise RuntimeError("first victory prematurely advanced the escape-pod fight")

        # The combat trigger stops the approach at the doorway, where camera
        # collision legitimately shortens the boom. Advance into the cleared
        # room, then prove and photograph the restored follow rig in open space.
        camera_clearance_walk = _walk(
            base,
            region_center(authored_triggers["first_boarding_party"]),
        )
        centered_axis_survey = _turn_to_clearest_centered_axis(base)
        # This point is deliberately inside the cleared room. Prove that the
        # authored exploration composition opens back out after the doorway.
        # A centred boom cannot slip laterally around the source-derived wall
        # the way a shoulder camera can, so its representative interior gate is
        # 72% rather than the shoulder rig's 82%. Both remain proportional to
        # the authored maximum and reject a generic three-metre chase fallback.
        authored_shoulder = abs(float(
            definition.get("camera", {}).get("shoulderOffset", 0.0)
        ))
        clear_distance_ratio = 0.72 if authored_shoulder <= 0.01 else 0.82
        minimum_clear_distance = max(
            3.0, authored_camera_distance * clear_distance_ratio,
        )
        third_person = _wait_for_third_person(
            base,
            "clear trailing third-person player camera",
            minimum_clear_distance,
        )
        expected_fov = float(definition.get("camera", {}).get("fov", 45.0))
        live_fov = camera_fov(third_person["state"])
        if abs(live_fov - expected_fov) > 0.1:
            raise RuntimeError(
                "authored camera FOV did not reach the live projection: "
                f"authored={expected_fov:.2f}, live={live_fov:.2f}"
            )
        expected_pitch = float(definition.get("camera", {}).get("pitch", 0.0))
        live_pitch = float(
            third_person["state"].get("camera", {}).get("pitch", 0.0)
        )
        if abs(live_pitch - expected_pitch) > 0.5:
            raise RuntimeError(
                "authored exploration pitch did not reach the live camera: "
                f"authored={expected_pitch:.2f}, live={live_pitch:.2f}"
            )
        expected_shoulder = float(
            definition.get("camera", {}).get("shoulderOffset", 0.0)
        )
        live_shoulder = third_person["shoulder_offset"]
        shoulder_mismatch = (
            abs(live_shoulder) > 0.1
            if abs(expected_shoulder) <= 0.01
            else abs(abs(live_shoulder) - abs(expected_shoulder)) > 0.1
        )
        if shoulder_mismatch:
            raise RuntimeError(
                "authored shoulder offset did not reach the live camera: "
                f"authored={expected_shoulder:.2f}, live={live_shoulder:.2f}"
            )

        # A technically correct chase camera is still an unreadable party view
        # if the companion stacks directly behind the player. Let the shared
        # follow behavior settle after the cardinal-axis camera survey, then
        # require both world-space spacing and visible camera-right separation.
        formation_observation = {"last": None}

        def readable_companion_formation():
            formation = companion_formation_from_camera(
                _request(base, "/api/state"), companion_name,
            )
            formation_observation["last"] = formation
            if (
                formation is not None
                and formation["horizontal_separation"] >= 1.5
                and abs(formation["camera_right_separation"]) >= 0.65
            ):
                return formation
            return None

        try:
            companion_formation = _wait_until(
                "Trask occupying a readable third-person formation slot",
                readable_companion_formation,
                timeout=4.0,
            )
        except RuntimeError:
            # Follow formation is movement-driven. One short, ordinary leader
            # movement asks the companion to choose a fresh slot; the same
            # strict world-space and camera-right separation gates still apply.
            _request(base, "/api/input/inject", {"keys": ["W"], "hold": 0.75})
            try:
                companion_formation = _wait_until(
                    "Trask occupying a readable third-person formation slot",
                    readable_companion_formation,
                    timeout=12.0,
                )
            except RuntimeError as exc:
                raise RuntimeError(
                    f"{exc}; measured={formation_observation['last']}"
                ) from exc

        screenshot_camera = None
        if third_person_screenshot_path is not None:
            # Capture the same cleared-room state whose boom/FOV/visibility we
            # just measured. The old capture happened after the next narrow
            # wall-side story beat, where collision correctly shortened the
            # boom; its image therefore contradicted the reported open-space
            # camera distance and made a good rig look like a close debug view.
            screenshot_camera = third_person
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"third-person screenshot returned no path: {shot}")
            source = executable.parent / relative
            third_person_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, third_person_screenshot_path)
            captured_third_person_screenshot = str(
                third_person_screenshot_path.resolve()
            )

        # The source-aligned Trask beat is an authored stop, not guaranteed to
        # lie on the NavGraph's mathematically shortest route to the bridge.
        def confrontation_started():
            state = _request(base, "/api/rpg/cinematics", {})
            events = state.get("state", {}).get("events", [])
            return state if any(
                event.get("timeline") == "companion_last_stand"
                and event.get("type") == "started"
                for event in events
            ) else None

        separation_walk = _walk_until(
            base,
            region_center(authored_triggers["companion_holds_the_line"]),
            "Trask confrontation",
            confrontation_started,
        )
        cinematic_started_state = separation_walk
        cinematic_started_events = cinematic_started_state.get("state", {}).get(
            "events", []
        )
        if not any(
            event.get("timeline") == "companion_last_stand"
            and event.get("type") == "started"
            for event in cinematic_started_events
        ):
            raise RuntimeError(
                "confrontation did not publish cinematic timeline start telemetry: "
                f"{cinematic_started_state}"
            )
        confrontation_camera_validation = _request(
            base, "/api/rpg/camera_validation", {}
        )
        if not all(confrontation_camera_validation.get(key) is True for key in (
                "valid", "projection_valid", "camera_clear",
                "target_visible", "actors_framed")):
            raise RuntimeError(
                "confrontation camera failed geometry/framing validation: "
                f"{confrontation_camera_validation}"
            )
        if confrontation_camera_validation.get("actor_count") != 2:
            raise RuntimeError(
                "confrontation camera did not validate both staged actors: "
                f"{confrontation_camera_validation}"
            )
        state_after_separation = _request(base, "/api/state")
        staged_companion = _entity(state_after_separation, companion_name)
        if staged_companion is None:
            raise RuntimeError(
                "companion vanished immediately; the staged departure was not visible"
            )
        staged_player = _entity(state_after_separation, "player")
        if staged_player is None:
            raise RuntimeError("player vanished during the staged confrontation")
        expected_confrontation_camera = tuple(
            float(confrontation_camera_action["position"][axis])
            for axis in ("x", "y", "z")
        )
        live_confrontation_camera = tuple(
            float(state_after_separation["camera"]["position"][axis])
            for axis in ("x", "y", "z")
        )
        if math.dist(live_confrontation_camera, expected_confrontation_camera) > 0.2:
            raise RuntimeError(
                "confrontation camera did not reach its authored pose: "
                f"live={live_confrontation_camera}, expected={expected_confrontation_camera}"
            )
        expected_companion_stage = tuple(
            float(confrontation_stage_action["position"][axis])
            for axis in ("x", "y", "z")
        )
        live_companion_stage = tuple(
            float(staged_companion["position"][axis])
            for axis in ("x", "y", "z")
        )
        if math.dist(live_companion_stage, expected_companion_stage) > 0.2:
            raise RuntimeError(
                "companion did not reach the authored confrontation mark: "
                f"live={live_companion_stage}, expected={expected_companion_stage}"
            )
        live_player_observer = tuple(
            float(staged_player["position"][axis])
            for axis in ("x", "y", "z")
        )
        confrontation_region = authored_triggers[
            "companion_holds_the_line"
        ]["when"]["region"]
        if not all(
            float(confrontation_region["from"][axis])
            <= live_player_observer[index]
            <= float(confrontation_region["to"][axis])
            for index, axis in enumerate(("x", "y", "z"))
        ):
            raise RuntimeError(
                "player did not stop inside the authored confrontation observer region: "
                f"live={live_player_observer}, region={confrontation_region}"
            )
        observer_separation = horizontal_separation(
            live_player_observer, live_companion_stage,
        )
        if observer_separation < 1.5:
            raise RuntimeError(
                "player overlaps Trask in the confrontation composition: "
                f"horizontal separation={observer_separation:.3f}"
            )
        antagonist_name = "Darth Bandon"
        staged_antagonist = _entity(state_after_separation, antagonist_name)
        if staged_antagonist is None:
            raise RuntimeError(
                "runtime confrontation did not spawn the authored antagonist"
            )
        expected_antagonist_stage = tuple(
            float(confrontation_spawn_action["position"][axis])
            for axis in ("x", "y", "z")
        )
        live_antagonist_stage = tuple(
            float(staged_antagonist["position"][axis])
            for axis in ("x", "y", "z")
        )
        if math.dist(live_antagonist_stage, expected_antagonist_stage) > 0.2:
            raise RuntimeError(
                "antagonist did not reach the authored confrontation mark: "
                f"live={live_antagonist_stage}, expected={expected_antagonist_stage}"
            )
        actor_stage_separation = horizontal_separation(
            live_companion_stage, live_antagonist_stage,
        )
        if actor_stage_separation < MIN_CONFRONTATION_ACTOR_SEPARATION_METRES:
            raise RuntimeError(
                "Trask and the antagonist interpenetrate in the confrontation: "
                f"horizontal separation={actor_stage_separation:.3f}, "
                f"minimum={MIN_CONFRONTATION_ACTOR_SEPARATION_METRES:.3f}"
            )
        held_items = _wait_until(
            "visible energy blades and their held-item lights",
            lambda: (
                items if (
                    (items := held_item_map(_request(
                        base, "/api/rpg/torches", {},
                    ))).get(companion_name, {}).get("held")
                    == "energy_blade_blue"
                    and items.get(antagonist_name, {}).get("held")
                    == "energy_blade_red"
                    and items[companion_name].get("lights")
                    and items[antagonist_name].get("lights")
                ) else None
            ),
            timeout=3.0,
        )
        companion_animation_query = urllib.parse.urlencode(
            {"id": f"npc_{companion_name}"}
        )
        antagonist_animation_query = urllib.parse.urlencode(
            {"id": f"npc_{antagonist_name}"}
        )
        attack_animation = None
        departure_animation = None
        strike_sync = None
        strike_contact = None
        first_attack_contact = None
        closest_strike_proximity = None
        latest_antagonist_animation = None
        latest_companion_animation = None
        captured_confrontation_screenshot = None
        animation_deadline = time.monotonic() + 4.0
        while time.monotonic() < animation_deadline:
            antagonist_animation = _request(
                base, f"/api/animation/state?{antagonist_animation_query}"
            )
            companion_animation = _request(
                base, f"/api/animation/state?{companion_animation_query}"
            )
            latest_antagonist_animation = antagonist_animation
            latest_companion_animation = companion_animation
            if antagonist_animation.get("clip", "").casefold() == "sword1h_light1":
                attack_animation = antagonist_animation
            if companion_animation.get("clip", "").casefold() == "death_back":
                departure_animation = companion_animation
            live_held_items = None
            attack_contact_candidate = None
            if antagonist_animation.get("clip", "").casefold() == "sword1h_light1":
                live_held_items = held_item_map(_request(
                    base, "/api/rpg/torches", {},
                ))
                attack_contact_candidate = held_item_bone_contact(
                    live_held_items.get(antagonist_name, {}),
                    companion_animation,
                )
                if attack_contact_candidate is not None and first_attack_contact is None:
                    first_attack_contact = {
                        **attack_contact_candidate,
                        "attack_progress": float(antagonist_animation.get("progress", 0.0)),
                        "victim_clip": str(companion_animation.get("clip", "")),
                        "victim_progress": float(companion_animation.get("progress", 0.0)),
                    }
            sync_candidate = strike_sync_snapshot(
                antagonist_animation, companion_animation,
            )
            if sync_candidate is not None:
                strike_sync = sync_candidate
                if live_held_items is None:
                    live_held_items = held_item_map(_request(
                        base, "/api/rpg/torches", {},
                    ))
                strike_proximity = held_item_actor_proximity(
                    live_held_items.get(antagonist_name, {}),
                    staged_companion["position"],
                )
                if (strike_proximity is not None and (
                        closest_strike_proximity is None
                        or strike_proximity["horizontal_clearance"]
                        < closest_strike_proximity["horizontal_clearance"])):
                    closest_strike_proximity = strike_proximity
                # Bone AABBs are intentionally small and queried through two
                # HTTP snapshots, so a 40 ms poll can legitimately sample the
                # blade inside the actor capsule but between individual bone
                # boxes. The gameplay collision capsule is the authoritative
                # hit volume; retain exact bone overlap when available and use
                # synchronized capsule contact as the deterministic fallback.
                if attack_contact_candidate is not None:
                    strike_contact = {
                        "method": "bone_bounds",
                        **attack_contact_candidate,
                    }
                elif (strike_proximity is not None
                      and strike_proximity.get("contact")):
                    strike_contact = {
                        "method": "actor_capsule",
                        **strike_proximity,
                    }
            if sync_candidate is not None and strike_contact is not None:
                if (confrontation_screenshot_path is not None
                        and captured_confrontation_screenshot is None):
                    shot = _request(base, "/api/screenshot", timeout=10.0)
                    relative = shot.get("path")
                    if not relative:
                        raise RuntimeError(
                            f"confrontation screenshot returned no path: {shot}"
                        )
                    source = executable.parent / relative
                    confrontation_screenshot_path.parent.mkdir(
                        parents=True, exist_ok=True,
                    )
                    shutil.copy2(source, confrontation_screenshot_path)
                    captured_confrontation_screenshot = str(
                        confrontation_screenshot_path.resolve()
                    )
                break
            time.sleep(0.04)
        if (attack_animation is None or departure_animation is None
                or strike_sync is None or strike_contact is None):
            raise RuntimeError(
                "runtime confrontation did not synchronize visible weapon contact with "
                "the victim's fall: "
                f"attack={attack_animation}, death={departure_animation}, "
                f"strike_sync={strike_sync}, strike_contact={strike_contact}, "
                f"first_attack_contact={first_attack_contact}, "
                f"closest_strike_proximity={closest_strike_proximity}, "
                f"latest_attack={latest_antagonist_animation}, "
                f"latest_death={latest_companion_animation}"
            )
        def terminal_scene_pose():
            victim = terminal_death_pose(_request(
                base, f"/api/animation/state?{companion_animation_query}"
            ))
            antagonist = _request(
                base, f"/api/animation/state?{antagonist_animation_query}"
            )
            if str(antagonist.get("state", "")).casefold() != (
                    confrontation_recovery_state.casefold()):
                antagonist = None
            if victim is None or antagonist is None:
                return None
            return {"victim": victim, "antagonist": antagonist}

        terminal_scene = _wait_until(
            "held victim death and recovered antagonist guard poses",
            terminal_scene_pose,
            timeout=5.2,
        )
        terminal_departure_pose = terminal_scene["victim"]
        antagonist_recovery_pose = terminal_scene["antagonist"]
        captured_confrontation_death_screenshot = None
        if confrontation_death_screenshot_path is not None:
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(
                    f"confrontation death screenshot returned no path: {shot}"
                )
            source = executable.parent / relative
            confrontation_death_screenshot_path.parent.mkdir(
                parents=True, exist_ok=True,
            )
            shutil.copy2(source, confrontation_death_screenshot_path)
            captured_confrontation_death_screenshot = str(
                confrontation_death_screenshot_path.resolve()
            )
        departure_wait_started = time.monotonic()
        departure_deadline = departure_wait_started + 8.0
        while time.monotonic() < departure_deadline:
            state_after_separation = _request(base, "/api/state")
            released_camera = tuple(
                float(state_after_separation["camera"]["position"][axis])
                for axis in ("x", "y", "z")
            )
            if (
                _entity(state_after_separation, companion_name) is None
                and _entity(state_after_separation, antagonist_name) is None
                and math.dist(released_camera, expected_confrontation_camera) > 0.2
            ):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError(
                "staged confrontation did not remove Trask and the antagonist"
            )
        cinematic_completed_state = _request(base, "/api/rpg/cinematics", {})
        cinematic_completed_events = cinematic_completed_state.get("state", {}).get(
            "events", []
        )
        timeline_events = [
            event for event in cinematic_completed_events
            if event.get("timeline") == "companion_last_stand"
        ]
        completed_steps = {
            event.get("detail") for event in timeline_events
            if event.get("type") == "step_completed"
        }
        if (not any(event.get("type") == "completed" for event in timeline_events)
                or "recover" not in completed_steps
                or any(event.get("type") == "cancelled" for event in timeline_events)):
            raise RuntimeError(
                "confrontation cinematic did not complete its animation wait cleanly: "
                f"{timeline_events}"
            )
        departure_wait_seconds = time.monotonic() - departure_wait_started
        returned_third_person = _wait_for_third_person(
            base,
            "visible-player third-person camera after confrontation",
            0.75,
        )
        command_walk = _walk(
            base,
            command_briefing_target(
                definition, authored_triggers["companion_holds_the_line"],
            ),
        )
        _wait_objective(base, "reach_command", status="completed")
        _wait_objective(base, "receive_escape_orders", status="active", hidden=False)
        escape_before_briefing = _objective(base, "reach_escape_pods")
        if not escape_before_briefing.get("hidden", False):
            raise RuntimeError(
                "escape-deck objective became visible before the command briefing"
            )
        command_briefing = _complete_command_briefing(
            base,
            screenshot_path=command_briefing_screenshot_path,
            package_root=executable.parent,
        )
        _wait_objective(base, "receive_escape_orders", status="completed")
        _wait_objective(base, "reach_escape_pods", status="active", hidden=False)
        if _request(base, "/api/screen/state").get("screen") != "playing":
            raise RuntimeError("command-deck midpoint incorrectly ended the level")

        captured_command_screenshot = None
        captured_command_gameplay_screenshot = None
        captured_player_detail_screenshot = None
        command_gameplay_camera = None
        command_gameplay_walk = None
        command_gameplay_turn = None
        if command_gameplay_screenshot_path is not None:
            # This is intentionally not a parked evidence camera. Walk the real
            # player back toward an authored station so the MMO rig turns with
            # locomotion, settles behind the avatar, and proves the command-deck
            # composition through the same path a player sees.
            command_gameplay_walk = _walk(
                base, command_station_gameplay_target(definition),
            )
            station = right_command_station(definition)
            station_position = station["position"]
            command_gameplay_turn = _turn_attached_camera_toward(
                base,
                (
                    float(station_position["x"]),
                    float(station_position["y"]) + 0.95,
                    float(station_position["z"]),
                ),
            )
            command_gameplay_camera = _wait_for_third_person(
                base,
                "command-deck trailing third-person player camera",
                minimum_clear_distance,
            )
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(
                    f"command-deck gameplay screenshot returned no path: {shot}"
                )
            source = executable.parent / relative
            command_gameplay_screenshot_path.parent.mkdir(
                parents=True, exist_ok=True,
            )
            shutil.copy2(source, command_gameplay_screenshot_path)
            captured_command_gameplay_screenshot = str(
                command_gameplay_screenshot_path.resolve()
            )

        if player_detail_screenshot_path is not None:
            pose = player_detail_screenshot_pose(
                _request(base, "/api/state"), definition,
            )
            parked = _request(base, "/api/rpg/set_camera", pose)
            if not parked.get("ok") or not parked.get("detached"):
                raise RuntimeError(f"player-detail camera did not detach: {parked}")
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"player-detail screenshot returned no path: {shot}")
            source = executable.parent / relative
            player_detail_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, player_detail_screenshot_path)
            captured_player_detail_screenshot = str(
                player_detail_screenshot_path.resolve()
            )
            _request(base, "/api/rpg/set_camera", {"detach": False})

        if command_screenshot_path is not None:
            pose = command_station_screenshot_pose(definition)
            parked = _request(base, "/api/rpg/set_camera", pose)
            if not parked.get("ok") or not parked.get("detached"):
                raise RuntimeError(f"command-deck camera did not detach: {parked}")
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"command-deck screenshot returned no path: {shot}")
            source = executable.parent / relative
            command_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, command_screenshot_path)
            captured_command_screenshot = str(command_screenshot_path.resolve())
            _request(base, "/api/rpg/set_camera", {"detach": False})

        player_ranged_before = _request(base, "/api/rpg/ranged_weapons", {})
        final_combat = _walk_until(
            base,
            region_center(authored_triggers["escape_pod_boarding_party"]),
            "escape-pod combat",
            lambda: (
                state if (state := _request(base, "/api/rpg/combat/state")).get(
                    "in_combat"
                ) else None
            ),
        )
        _wait_objective(base, "reach_escape_pods", status="completed")
        _wait_objective(base, "clear_escape_pods", status="active", hidden=False)
        final_combat_result = _fight_encounter(base, final_enemies)
        player_ranged_shot = _wait_for_ranged_shot(
            base,
            ["player"],
            since=int(player_ranged_before.get("last_sequence", 0)),
            timeout=3.0,
        )
        _wait_objective(base, "clear_escape_pods", status="completed")
        _wait_objective(base, "launch_escape_pod", status="active", hidden=False)

        pod_walk = _walk(base, region_center(authored_triggers["launch_escape_pod"]))
        pod_state = _request(base, "/api/state")
        pod_player = _entity(pod_state, "player")
        pod_region = authored_triggers["launch_escape_pod"]["when"]["region"]
        pod_position = (pod_player or {}).get("position", {})
        body_radius = 2.0 / 9.0
        inside_pod_region = bool(pod_player) and all((
            float(pod_region["from"][axis]) - (body_radius if axis in {"x", "z"} else 0.0)
            <= float(pod_position.get(axis, float("inf")))
            <= float(pod_region["to"][axis]) + (body_radius if axis in {"x", "z"} else 0.0)
        ) for axis in ("x", "y", "z"))
        if not inside_pod_region:
            raise RuntimeError(
                "walk reported arrival outside escape-pod interaction region: "
                f"player={pod_player}, region={pod_region}, walk={pod_walk}"
            )
        initial_pitch = float(
            third_person["state"].get("camera", {}).get("pitch", 0.0)
        )
        pod_pitch = float(pod_state.get("camera", {}).get("pitch", 0.0))
        if abs(pod_pitch - initial_pitch) > 0.5:
            raise RuntimeError(
                "exploration pitch was not restored after combat: "
                f"initial={initial_pitch:.2f}, pod={pod_pitch:.2f}"
            )
        before_interact = _request(base, "/api/screen/state")
        if before_interact.get("screen") != "playing":
            raise RuntimeError("pod region fired without the interact action")
        captured_screenshot = None
        if screenshot_path is not None:
            pose = pod_screenshot_pose(
                definition, authored_triggers["launch_escape_pod"]
            )
            parked = _request(base, "/api/rpg/set_camera", pose)
            if not parked.get("ok") or not parked.get("detached"):
                raise RuntimeError(f"pod camera did not detach: {parked}")
            # One extra command cycle gives the streaming/render queues a frame
            # to settle at the new pose before capture.
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"pod screenshot returned no path: {shot}")
            source = executable.parent / relative
            screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, screenshot_path)
            captured_screenshot = str(screenshot_path.resolve())
            _request(base, "/api/rpg/set_camera", {"detach": False})
        # Combat/confrontation one-shots can still occupy the finite audio pool
        # when the player reaches the pod. Long-form placeholder music is also
        # intentionally played through that pool, so zero is not a valid
        # quiescent state. Require a stable baseline instead; the two immediate
        # launch events must then increase the live voice count.
        audio_stability = {"count": None, "samples": 0}

        def stable_audio_baseline():
            state = _request(base, "/api/rpg/get_audio_state", {})
            count = int(state.get("active_sounds", 0))
            if count == audio_stability["count"]:
                audio_stability["samples"] += 1
            else:
                audio_stability["count"] = count
                audio_stability["samples"] = 1
            return state if audio_stability["samples"] >= 5 else None

        audio_before_launch = _wait_until(
            "pre-launch one-shot audio to settle",
            stable_audio_baseline,
            timeout=5.0,
        )
        player_stage_action = trigger_action(
            authored_triggers["launch_escape_pod"], "seat_player",
        )
        player_stage = player_stage_action["position"]
        _request(
            base, "/api/input/inject",
            {"keys": [interaction_key(definition)], "hold": 0.1},
        )
        launch_camera_validation = _wait_until(
            "escape-pod camera validation",
            lambda: (
                report if (
                    (report := _request(base, "/api/rpg/camera_validation", {}))
                    .get("source") == "launch_escape_pod"
                ) else None
            ),
            timeout=3.0,
        )
        if not all(launch_camera_validation.get(key) is True for key in (
                "valid", "projection_valid", "camera_clear", "target_visible")):
            raise RuntimeError(
                "escape-pod camera failed geometry/visibility validation: "
                f"{launch_camera_validation}"
            )
        launch_audio = _wait_until(
            "escape-pod launch audio",
            lambda: (
                state if (
                    state := _request(base, "/api/rpg/get_audio_state", {})
                ).get("active_sounds", 0)
                > audio_before_launch.get("active_sounds", 0)
                else None
            ),
            timeout=2.0,
        )
        launch_camera_state = _wait_until(
            "authored escape-pod camera",
            lambda: (
                state if math.dist(
                    tuple(float((state := _request(base, "/api/state"))["camera"]["position"][axis])
                          for axis in ("x", "y", "z")),
                    tuple(float(launch_camera_validation["position"][axis])
                          for axis in ("x", "y", "z")),
                ) < 0.15 else None
            ),
            timeout=3.0,
        )
        player_animation_query = urllib.parse.urlencode({"id": "player"})
        seated_animation = _wait_until(
            "seat-solver-owned escape-pod player animation",
            lambda: (
                state if (
                    state := _request(
                        base, f"/api/animation/state?{player_animation_query}"
                    )
                ).get("clip", "").casefold() == "sitting_idle"
                and state.get("state", "").casefold() == "sittingidle"
                and state.get("is_sitting") is True
                and math.dist(
                    tuple(float(state.get("seat_surface", {}).get(axis, float("inf")))
                          for axis in ("x", "y", "z")),
                    tuple(float(player_stage[axis]) for axis in ("x", "y", "z")),
                ) < 0.02 else None
            ),
            timeout=3.0,
        )
        boarded_state = _request(base, "/api/state")
        if _entity(boarded_state, "player") is None:
            raise RuntimeError("seat solver lost the live player entity")
        expected_seated_yaw = math.radians(float(player_stage_action["yaw"]))
        if abs(math.atan2(
            math.sin(float(seated_animation.get("yaw", 0.0)) - expected_seated_yaw),
            math.cos(float(seated_animation.get("yaw", 0.0)) - expected_seated_yaw),
        )) > math.radians(0.5):
            raise RuntimeError(
                "escape-pod player did not adopt authored seated yaw: "
                f"expected={expected_seated_yaw:.4f}, "
                f"actual={float(seated_animation.get('yaw', 0.0)):.4f}"
            )
        captured_launch_visual_screenshot = None
        if launch_visual_screenshot_path is not None:
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"launch visual screenshot returned no path: {shot}")
            source = executable.parent / relative
            launch_visual_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, launch_visual_screenshot_path)
            captured_launch_visual_screenshot = str(
                launch_visual_screenshot_path.resolve()
            )
        # The authored beat deliberately holds the hatch fully open while the
        # seat solver and camera settle, then closes it. Observe motion only
        # after capturing that unobstructed boarding composition.
        hatch_motion = _wait_until(
            "escape-pod hatch motion",
            lambda: (
                state if (
                    (state := _door_state(base, hatch_id))
                    and not state.get("settled", True)
                    and 80.0 < float(state.get("current_angle", 0.0)) < 90.0
                ) else None
            ),
            timeout=2.0,
        )
        hatch_closed = _wait_for_door(base, hatch_id, False, timeout=2.5)
        launch_card = _wait_until(
            "escape-pod launch card",
            lambda: (
                state if (
                    state := _request(base, "/api/screen/state")
                ).get("screen") == "narrative"
                else None
            ),
        )
        captured_launch_screenshot = None
        if launch_screenshot_path is not None:
            # ScreenState changes during the trigger tick; the data-driven UI
            # reconciles and draws on a following render frame.
            time.sleep(0.5)
            shot = _request(base, "/api/screenshot", timeout=10.0)
            relative = shot.get("path")
            if not relative:
                raise RuntimeError(f"launch-card screenshot returned no path: {shot}")
            source = executable.parent / relative
            launch_screenshot_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, launch_screenshot_path)
            captured_launch_screenshot = str(launch_screenshot_path.resolve())
        # The card is deliberately blocking. Acknowledge it through the same
        # keyboard route a player uses before requiring the victory overlay.
        _request(base, "/api/input/inject", {"release_all": True})
        time.sleep(0.1)
        _request(base, "/api/input/inject", {"keys": ["Enter"], "hold": 0.1})
        victory = _wait_until(
            "victory screen",
            lambda: (
                state if (state := _request(base, "/api/screen/state")).get("screen")
                == "victory" else None
            ),
        )
        _wait_objective(base, "launch_escape_pod", status="completed")
        final_player_weapon = _request(base, "/api/rpg/torches", {}).get("player", {})
        final_player_weapon_pose = player_weapon_pose(final_player_weapon)
        if final_player_weapon_pose["samples"] <= opening_player_weapon_pose["samples"]:
            raise RuntimeError(
                "player weapon pose telemetry did not advance through the playthrough: "
                f"opening={opening_player_weapon_pose['samples']}, "
                f"final={final_player_weapon_pose['samples']}"
            )

        result = {
            "success": True,
            "errors": [],
            "doors_opened": opened,
            "player_weapon": {
                "held": player_weapon["held"],
                "mesh_id": player_weapon["mesh_id"],
                "held_bounds": player_weapon["held_bounds"],
                "lights": len(player_weapon.get("lights", [])),
                "opening_pose": opening_player_weapon_pose,
                "post_playthrough_pose": final_player_weapon_pose,
                "opening_loot": opening_loot,
            },
            "first_encounter": {
                "participants": first_enemies,
                "kills": len(first_combat_result["final_health"]),
                "mode": first_combat.get("mode"),
                "player_combat": first_combat_result,
                "tactical_pause": tactical_pause,
                "ranged_approach_distance": ranged_approach["distance"],
                "ranged_approach_turn": ranged_approach["turn"],
                "ranged_shot": ranged_shot,
                "player_ranged_shot": player_ranged_shot,
                "screenshot": captured_encounter_screenshot,
            },
            "command_deck": {
                "reached": True,
                "survivor_briefing": command_briefing,
                "companion_staged": True,
                "companion_clip": departure_animation.get("clip"),
                "companion_departure_wait_seconds": departure_wait_seconds,
                "companion_removed": True,
                "continued_playing": True,
                "screenshot": captured_command_screenshot,
                "gameplay_screenshot": captured_command_gameplay_screenshot,
                "gameplay_camera_distance": (
                    command_gameplay_camera["distance"]
                    if command_gameplay_camera else None
                ),
                "gameplay_camera_owner_alpha": (
                    command_gameplay_camera["render"]["camera_owner_alpha"]
                    if command_gameplay_camera else None
                ),
                "gameplay_view_replans": (
                    command_gameplay_walk.get("replans", 0)
                    if command_gameplay_walk else None
                ),
                "gameplay_camera_turn": command_gameplay_turn,
                "separation_replans": separation_walk.get("replans", 0),
                "bridge_replans": command_walk.get("replans", 0),
            },
            "confrontation": {
                "antagonist": antagonist_name,
                "spawned": True,
                "attack_clip": attack_animation.get("clip"),
                "companion_death_clip": departure_animation.get("clip"),
                "strike_sync": strike_sync,
                "strike_contact": strike_contact,
                "terminal_death_pose": terminal_departure_pose,
                "antagonist_recovery_pose": antagonist_recovery_pose,
                "cinematic_timeline": {
                    "id": confrontation_timeline["id"],
                    "owner": confrontation_timeline["owner"],
                    "completed_steps": sorted(completed_steps),
                    "completed": True,
                    "cancelled": False,
                },
                "both_removed": True,
                "companion_staged_position": live_companion_stage,
                "antagonist_staged_position": live_antagonist_stage,
                "actor_stage_separation": actor_stage_separation,
                "player_observer_position": live_player_observer,
                "player_companion_separation": observer_separation,
                "camera_position": live_confrontation_camera,
                "camera_validation": confrontation_camera_validation,
                "camera_released": True,
                "returned_camera_distance": returned_third_person["distance"],
                "returned_player_alpha": returned_third_person["render"][
                    "camera_owner_alpha"
                ],
                "companion_weapon": held_items[companion_name]["held"],
                "antagonist_weapon": held_items[antagonist_name]["held"],
                "weapon_lights": {
                    companion_name: len(held_items[companion_name]["lights"]),
                    antagonist_name: len(held_items[antagonist_name]["lights"]),
                },
                "screenshot": captured_confrontation_screenshot,
                "death_screenshot": captured_confrontation_death_screenshot,
            },
            "escape_encounter": {
                "participants": final_enemies,
                "kills": len(final_combat_result["final_health"]),
                "mode": final_combat.get("mode"),
                "player_combat": final_combat_result,
            },
            "escape_pod": {
                "required_interact": before_interact.get("screen") == "playing",
                "screen": victory.get("screen"),
                "approach_replans": pod_walk.get("replans", 0),
                "screenshot": captured_screenshot,
                "launch_sound_observed": True,
                "active_sounds": launch_audio.get("active_sounds", 0),
                "hatch_motion_observed": not hatch_motion.get("settled", True),
                "hatch_closed": (
                    hatch_closed.get("settled", False)
                    and not hatch_closed.get("open", True)
                ),
                "hatch_angle_during_motion": hatch_motion.get("current_angle"),
                "player_boarded": _entity(boarded_state, "player") is not None,
                "player_staged_position": player_stage,
                "seat_surface": seated_animation.get("seat_surface"),
                "seat_solver_owned": seated_animation.get("is_sitting"),
                "player_launch_clip": seated_animation.get("clip"),
                "player_seated_yaw": seated_animation.get("yaw"),
                "launch_camera_position": launch_camera_state["camera"]["position"],
                "camera_validation": launch_camera_validation,
                "launch_visual_screenshot": captured_launch_visual_screenshot,
                "launch_card_shown": launch_card.get("screen") == "narrative",
                "launch_card_screenshot": captured_launch_screenshot,
                "third_person_screenshot": captured_third_person_screenshot,
            },
            "third_person": {
                "camera_distance": third_person["distance"],
                "shoulder_offset": live_shoulder,
                "fov": live_fov,
                "camera_owner_hidden": third_person["render"]["camera_owner_hidden"],
                "camera_owner_alpha": third_person["render"]["camera_owner_alpha"],
                "owner_fade": owner_fade,
                "characters_drawn_main": third_person["render"]["characters_drawn_main"],
                "clearance_replans": camera_clearance_walk.get("replans", 0),
                "centered_axis_survey": centered_axis_survey,
                "companion_formation": companion_formation,
                "screenshot_distance": (
                    screenshot_camera["distance"] if screenshot_camera else None
                ),
                "interact_key": interaction_key(definition),
                "initial_pitch": initial_pitch,
                "post_combat_pitch": pod_pitch,
                "player_detail_screenshot": captured_player_detail_screenshot,
                "opening_camera_distance": opening_third_person["distance"],
                "opening_camera_owner_alpha": opening_third_person["render"][
                    "camera_owner_alpha"
                ],
                "opening_screenshot": captured_opening_third_person_screenshot,
                "player_identity": player_identity,
            },
            "lighting": lighting,
            "objectives": _request(base, "/api/game/objectives"),
        }
        return result
    except Exception as exc:
        result = {"success": False, "errors": [str(exc)]}
        return result
    finally:
        shutdown = {}
        forced = False
        shutdown_started = time.monotonic()
        if process.poll() is None:
            try:
                shutdown = _request(base, "/api/engine/shutdown", {}, timeout=3.0)
                # A full two-module traversal can leave the asynchronous path
                # worker with several seconds of queued teardown work. Keep the
                # gate strict (natural code-0 exit is still mandatory) while
                # allowing the same 30-second orderly window used for other
                # heavyweight standalone verification.
                process.wait(timeout=30.0)
            except Exception:
                forced = True
                process.terminate()
                try:
                    process.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=3.0)
        if result is not None:
            result["shutdown"] = {
                "response": shutdown,
                "forced": forced,
                "returncode": process.returncode,
                "seconds": round(time.monotonic() - shutdown_started, 3),
            }
            if forced or process.returncode != 0 or not shutdown.get("success"):
                result.setdefault("errors", []).append(
                    "standalone did not shut down cleanly"
                )
                result["success"] = False


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Probe the private Endar Spire briefing-to-pod playthrough."
    )
    parser.add_argument("executable", type=Path)
    parser.add_argument("definition", type=Path)
    parser.add_argument("--port", type=int, default=18096)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    parser.add_argument("--companion", default="Trask")
    parser.add_argument(
        "--screenshot", type=Path,
        help="Copy a packaged-game screenshot immediately before pod interaction",
    )
    parser.add_argument(
        "--launch-screenshot", type=Path,
        help="Copy the packaged launch narrative immediately after pod interaction",
    )
    parser.add_argument(
        "--launch-visual-screenshot", type=Path,
        help="Copy the authored gameplay view while the pod hatch is held open",
    )
    parser.add_argument(
        "--third-person-screenshot", type=Path,
        help="Copy the undetached trailing-camera view before pod interaction",
    )
    parser.add_argument(
        "--encounter-screenshot", type=Path,
        help="Copy the live first-encounter view before its boarders are defeated",
    )
    parser.add_argument(
        "--confrontation-screenshot", type=Path,
        help="Copy the synchronized Trask/antagonist strike frame",
    )
    parser.add_argument(
        "--confrontation-death-screenshot", type=Path,
        help="Copy Trask's completed terminal death pose before scripted removal",
    )
    parser.add_argument(
        "--command-briefing-screenshot", type=Path,
        help="Copy the live command-survivor dialogue frame before choosing orders",
    )
    parser.add_argument(
        "--command-screenshot", type=Path,
        help="Copy a detached art-detail view of a command-deck station",
    )
    parser.add_argument(
        "--command-gameplay-screenshot", type=Path,
        help="Copy the visible-player follow-camera view at a command-deck station",
    )
    parser.add_argument(
        "--player-detail-screenshot", type=Path,
        help="Copy a close front three-quarter view of the live animated player",
    )
    parser.add_argument(
        "--opening-third-person-screenshot", type=Path,
        help=(
            "Copy the attached, visible-player camera immediately after New Game"
        ),
    )
    parser.add_argument(
        "--isolated-package-copy", action="store_true",
        help="Probe a temporary copy so runtime settings/logs cannot alter the deliverable",
    )
    args = parser.parse_args()
    probe_args = (
        args.port, args.startup_timeout, args.companion, args.screenshot,
        args.launch_screenshot, args.launch_visual_screenshot,
        args.third_person_screenshot,
        args.encounter_screenshot, args.confrontation_screenshot,
        args.confrontation_death_screenshot,
        args.command_briefing_screenshot,
        args.command_screenshot,
        args.command_gameplay_screenshot, args.player_detail_screenshot,
        args.opening_third_person_screenshot,
    )
    if args.isolated_package_copy:
        executable = args.executable.resolve()
        definition = args.definition.resolve()
        try:
            definition_relative = definition.relative_to(executable.parent)
        except ValueError:
            result = {
                "success": False,
                "errors": ["isolated definition must be inside the executable package"],
                "isolated_package_copy": False,
            }
        else:
            with tempfile.TemporaryDirectory(prefix="phyxel-kotor-playthrough-") as temp:
                package_copy = Path(temp) / executable.parent.name
                shutil.copytree(executable.parent, package_copy)
                result = probe(
                    package_copy / executable.name,
                    package_copy / definition_relative,
                    *probe_args,
                )
                result["isolated_package_copy"] = True
    else:
        result = probe(args.executable, args.definition, *probe_args)
        result["isolated_package_copy"] = False
    print(json.dumps(result, indent=2))
    return 0 if result.get("success") else 1


if __name__ == "__main__":
    raise SystemExit(main())
