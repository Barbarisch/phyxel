#!/usr/bin/env python3
"""Verify the private Endar Spire slice through its packaged executable.

The checked-in probe contains no extracted game data. Door positions, companion
placement, and level topology are read from the caller's private game.json and
observed from the running localhost-only test API.
"""

from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import time
import urllib.parse
from pathlib import Path

# tools/kotor/ lives one level below the shared tools/ helpers (smoke_test_standalone).
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parents[1]))
from smoke_test_standalone import _request


def door_crossing(door: dict, player_xz: tuple[float, float], width: float = 3.0) -> dict:
    """Return points immediately across the first authored swing-door leaf."""
    hinge = door["position"]
    radians = math.radians(float(door.get("rotation", 0)))
    tangent = (math.cos(radians), -math.sin(radians))
    normal = (math.sin(radians), math.cos(radians))
    midpoint = (
        float(hinge["x"]) + tangent[0] * width * 0.5,
        float(hinge["z"]) + tangent[1] * width * 0.5,
    )
    side = ((player_xz[0] - midpoint[0]) * normal[0]
            + (player_xz[1] - midpoint[1]) * normal[1])
    if side > 0.0:
        normal = (-normal[0], -normal[1])
    clearance = 1.5
    return {
        "midpoint": midpoint,
        "tangent": tangent,
        "outward": normal,
        "near": (midpoint[0] - normal[0] * clearance,
                 midpoint[1] - normal[1] * clearance),
        "far": (midpoint[0] + normal[0] * clearance,
                midpoint[1] + normal[1] * clearance),
    }


def _entity(state: dict, name: str) -> dict | None:
    wanted = name.casefold()
    for entity in state.get("entities", []):
        entity_id = str(entity.get("id", ""))
        if entity_id.casefold() in (wanted, f"npc_{wanted}"):
            return entity
    return None


def _xz(entity: dict) -> tuple[float, float]:
    position = entity["position"]
    return float(position["x"]), float(position["z"])


def _distance(a: tuple[float, float], b: tuple[float, float]) -> float:
    return math.hypot(a[0] - b[0], a[1] - b[1])


def _wrapped_yaw_delta(target: float, current: float) -> float:
    return (target - current + 180.0) % 360.0 - 180.0


def _turn_camera_toward(base: str, target: tuple[float, float, float]) -> dict:
    """Face a world point through the attached MMO camera's real right drag."""
    state = _request(base, "/api/state")
    player = _entity(state, "player")
    if not player:
        raise RuntimeError("player absent while turning toward interaction target")
    position = player["position"]
    desired = math.degrees(math.atan2(
        target[2] - float(position["z"]),
        target[0] - float(position["x"]),
    ))
    initial = float(state.get("camera", {}).get("yaw", 0.0))
    delta = _wrapped_yaw_delta(desired, initial)
    _request(base, "/api/input/inject", {"mouse": ["RIGHT"], "hold": 2.0})
    time.sleep(0.15)
    _request(base, "/api/input/inject", {"mouse_move": [0.0, 0.0]})
    _request(base, "/api/input/inject", {"mouse_move": [delta / 0.3, 0.0]})
    time.sleep(0.2)
    _request(base, "/api/input/inject", {"release_all": True})
    return {"initial_yaw": initial, "target_yaw": desired, "drag_degrees": delta}


def _walk_and_wait(base: str, target: tuple[float, float, float],
                   timeout: float = 30.0) -> dict:
    started = _request(base, "/api/rpg/walk_to", {
        "x": target[0], "y": target[1], "z": target[2],
    })
    if not started.get("success"):
        raise RuntimeError(f"walk to interaction approach was refused: {started}")
    deadline = time.monotonic() + timeout
    status = {}
    while time.monotonic() < deadline:
        status = _request(base, "/api/rpg/walk_status", {})
        if not status.get("active"):
            break
        time.sleep(0.1)
    if status.get("result") != "arrived":
        raise RuntimeError(f"interaction approach ended as {status.get('result')}")
    return status


def _wait_entity_gap(base: str, first_name: str, second_name: str,
                     maximum: float, timeout: float) -> float:
    deadline = time.monotonic() + timeout
    gap = math.inf
    while time.monotonic() < deadline:
        state = _request(base, "/api/state")
        first = _entity(state, first_name)
        second = _entity(state, second_name)
        if first and second:
            gap = _distance(_xz(first), _xz(second))
            if gap <= maximum:
                return gap
        time.sleep(0.1)
    return gap


def _path(base: str, a: tuple[float, float], b: tuple[float, float], y: float) -> dict:
    query = urllib.parse.urlencode({
        "x1": a[0], "z1": a[1], "y1": y,
        "x2": b[0], "z2": b[1], "y2": y,
    })
    return _request(base, f"/api/navgraph/path?{query}", timeout=10.0)


def _wait_for_door(base: str, object_id: str, open_state: bool,
                   timeout: float = 5.0) -> dict:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        doors = _request(base, "/api/doors")
        for door in doors.get("doors", []):
            if door.get("placed_object_id") == object_id:
                if door.get("settled") and bool(door.get("open")) == open_state:
                    return door
        time.sleep(0.05)
    raise RuntimeError(f"door {object_id} did not settle {'open' if open_state else 'closed'}")


def _door_state(base: str, object_id: str) -> dict:
    doors = _request(base, "/api/doors")
    return next(
        (door for door in doors.get("doors", [])
         if door.get("placed_object_id") == object_id),
        {},
    )


def _complete_briefing_unlock(base: str, companion_name: str,
                              object_id: str, timeout: float = 5.0) -> bool:
    """Take the direct briefing branch and wait for its unlock_door action."""
    started = _request(base, "/api/dialogue/start", {"npc": companion_name})
    if not started.get("success"):
        return False

    deadline = time.monotonic() + timeout
    selected = False
    while time.monotonic() < deadline:
        state = _request(base, "/api/dialogue/state")
        if state.get("state") == "choice_selection":
            choices = state.get("choices", [])
            choice = next((c for c in choices if c.get("target") == "move"), None)
            if choice is None:
                return False
            selected = bool(_request(
                base, "/api/dialogue/choice", {"index": choice["index"]}
            ).get("success"))
        if selected and not _door_state(base, object_id).get("locked", True):
            try:
                _request(base, "/api/dialogue/end", {})
            except Exception:
                pass
            return True
        if state.get("active"):
            _request(base, "/api/dialogue/advance", {})
        time.sleep(0.05)
    return False


def _far_follow_target(base: str, crossing: dict, y: float) -> tuple[float, float]:
    """Discover a reachable point beyond the door without hard-coded source coordinates."""
    mid = crossing["midpoint"]
    out = crossing["outward"]
    tangent = crossing["tangent"]
    candidates = []
    for normal_distance in (5.0, 7.0, 9.0):
        for along in (12.0, 9.0, 6.0, 3.0, 0.0, -3.0, -6.0, -9.0, -12.0):
            candidate = (
                mid[0] + out[0] * normal_distance + tangent[0] * along,
                mid[1] + out[1] * normal_distance + tangent[1] * along,
            )
            result = _path(base, crossing["far"], candidate, y)
            if result.get("found"):
                candidates.append(candidate)
    if not candidates:
        raise RuntimeError("no reachable follow target found beyond the opened door")
    return max(candidates, key=lambda p: _distance(p, mid))


def probe(executable: Path, definition_path: Path, port: int,
          startup_timeout: float, companion_name: str) -> dict:
    definition = json.loads(definition_path.read_text(encoding="utf-8"))
    doors = definition.get("doors", [])
    if not doors:
        return {"success": False, "errors": ["definition has no authored doors"]}

    executable = executable.resolve()
    base = f"http://127.0.0.1:{port}"
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    process = subprocess.Popen(
        [str(executable), "--test", str(port)],
        cwd=str(executable.parent),
        creationflags=creationflags,
    )
    result: dict | None = None
    try:
        deadline = time.monotonic() + startup_timeout
        runtime_doors = None
        while time.monotonic() < deadline and process.poll() is None:
            try:
                runtime_doors = _request(base, "/api/doors", timeout=2.0)
                if runtime_doors.get("count", 0) > 0:
                    break
            except Exception:
                pass
            time.sleep(0.2)
        if not runtime_doors or runtime_doors.get("count", 0) == 0:
            return {"success": False, "errors": ["authored doors did not become API-visible"]}

        screen = _request(base, "/api/screen/state")
        if screen.get("screen") != "playing":
            _request(base, "/api/screen/action", {"action": "start"})

        # Give follow mode one plan interval to converge from its source placement.
        time.sleep(1.0)
        initial = _request(base, "/api/state")
        player = _entity(initial, "player")
        companion = _entity(initial, companion_name)
        if not player or not companion:
            return {"success": False, "errors": ["player or companion absent from /api/state"]}
        player_start, companion_start = _xz(player), _xz(companion)

        authored = doors[0]
        hinge = authored["position"]
        runtime = min(
            runtime_doors["doors"],
            key=lambda d: math.hypot(float(d["hinge"]["x"]) - float(hinge["x"]),
                                     float(d["hinge"]["z"]) - float(hinge["z"])),
        )
        object_id = runtime["placed_object_id"]
        crossing = door_crossing(authored, player_start)
        y = float(hinge["y"]) + 0.1

        closed_path = _path(base, crossing["near"], crossing["far"], y)
        if closed_path.get("found"):
            return {"success": False, "errors": ["closed door did not block the NavGraph"]}
        closed_walk = _request(base, "/api/rpg/walk_to", {
            "x": crossing["far"][0], "y": y, "z": crossing["far"][1]
        })
        if closed_walk.get("success"):
            return {"success": False, "errors": ["player walker accepted a closed-door route"]}

        # The first source door is story-locked. Direct API open must respect
        # that lock; taking Trask's direct briefing branch fires the authored
        # unlock_door action using the stable game.json door id.
        initially_locked = bool(runtime.get("locked"))
        if not initially_locked:
            return {"success": False, "errors": ["opening door was not story-locked"]}
        _request(base, "/api/door/open", {"placed_object_id": object_id})
        time.sleep(0.15)
        denied = _door_state(base, object_id)
        if not denied.get("locked") or float(denied.get("target_angle", 0.0)) != 0.0:
            return {"success": False, "errors": ["direct open bypassed the story lock"]}
        briefing_unlocked = _complete_briefing_unlock(base, companion_name, object_id)
        if not briefing_unlocked:
            return {"success": False, "errors": ["briefing did not unlock the opening door"]}

        # KES-F15: approach through normal navigation, face the visible latch,
        # prove Trask is simultaneously inside NPC interaction range, and open
        # with the player's bound Interact key. Direct door commands cannot
        # prove prompt identity or target theft.
        interaction_approach = (
            crossing["near"][0], y, crossing["near"][1],
        )
        approach_state = _request(base, "/api/state")
        approach_player = _entity(approach_state, "player")
        if not approach_player:
            return {"success": False, "errors": ["player absent before door approach"]}
        approach_start = _xz(approach_player)
        approach_distance = math.hypot(
            interaction_approach[0] - approach_start[0],
            interaction_approach[2] - approach_start[1],
        )
        approach_legs = max(1, math.ceil(approach_distance / 4.0))
        interaction_waypoints = []
        staged_companion_gap = math.inf
        for leg in range(1, approach_legs + 1):
            fraction = leg / approach_legs
            waypoint = (
                approach_start[0] + (interaction_approach[0] - approach_start[0]) * fraction,
                y,
                approach_start[1] + (interaction_approach[2] - approach_start[1]) * fraction,
            )
            interaction_waypoints.append(waypoint)
            _walk_and_wait(base, waypoint)
            staged_companion_gap = _wait_entity_gap(
                base, "player", companion_name, maximum=3.0, timeout=15.0,
            )
            if staged_companion_gap > 3.0:
                return {"success": False, "errors": [
                    "companion did not reconverge during staged approach "
                    f"leg {leg}/{approach_legs} ({staged_companion_gap:.2f}m)"
                ]}
        latch = (
            float(hinge["x"]) + crossing["tangent"][0] * 2.45,
            float(hinge["y"]) + 1.35,
            float(hinge["z"]) + crossing["tangent"][1] * 2.45,
        )
        interaction_turn = _turn_camera_toward(base, latch)
        forward_approach = _request(base, "/api/input/inject", {
            "keys": ["W"], "hold": 0.35,
        })
        if not forward_approach.get("success"):
            return {"success": False, "errors": [
                f"final player-controlled door approach failed: {forward_approach}"
            ]}
        time.sleep(0.5)
        target_deadline = time.monotonic() + 30.0
        selected_target = {}
        companion_target_gap = math.inf
        while time.monotonic() < target_deadline:
            state = _request(base, "/api/state")
            live_player = _entity(state, "player")
            live_companion = _entity(state, companion_name)
            if live_player and live_companion:
                companion_target_gap = _distance(_xz(live_player), _xz(live_companion))
            selected_target = _request(base, "/api/rpg/interaction_target", {})
            if (selected_target.get("type") == "door_handle"
                    and selected_target.get("id") == object_id
                    and companion_target_gap <= 3.0):
                break
            time.sleep(0.1)
        if selected_target.get("type") != "door_handle" or selected_target.get("id") != object_id:
            return {"success": False, "errors": [
                f"visible door was not the selected interaction target: {selected_target}"
            ]}
        if companion_target_gap > 3.0:
            return {"success": False, "errors": [
                f"companion did not enter competing interaction range ({companion_target_gap:.2f}m)"
            ]}
        interact_key = "F" if str(definition.get("camera", {}).get(
            "controlScheme", "")).lower() in {"wow", "mmo"} else "E"
        injected = _request(base, "/api/input/inject", {
            "keys": [interact_key], "hold": 0.15,
        })
        if not injected.get("success"):
            return {"success": False, "errors": [f"Interact injection failed: {injected}"]}
        settled_open = _wait_for_door(base, object_id, True)
        open_path = _path(base, crossing["near"], crossing["far"], y)
        if not open_path.get("found"):
            return {"success": False, "errors": ["opened door did not unblock the NavGraph"]}

        target = _far_follow_target(base, crossing, y)
        walk = _request(base, "/api/rpg/walk_to", {"x": target[0], "y": y, "z": target[1]})
        if not walk.get("success"):
            return {"success": False, "errors": ["player could not start the beyond-door walk"]}
        walk_deadline = time.monotonic() + 30.0
        walk_status = {}
        while time.monotonic() < walk_deadline:
            walk_status = _request(base, "/api/rpg/walk_status", {})
            if not walk_status.get("active"):
                break
            time.sleep(0.1)
        if walk_status.get("result") != "arrived":
            return {"success": False, "errors": [f"player walk ended as {walk_status.get('result')}"]}

        out = crossing["outward"]
        mid = crossing["midpoint"]
        recovery_deadline = time.monotonic() + 8.0
        companion_side = -math.inf
        follow_gap = math.inf
        player_end = player_start
        companion_end = companion_start
        while time.monotonic() < recovery_deadline:
            final = _request(base, "/api/state")
            live_player = _entity(final, "player")
            live_companion = _entity(final, companion_name)
            if live_player and live_companion:
                player_end = _xz(live_player)
                companion_end = _xz(live_companion)
                companion_side = ((companion_end[0] - mid[0]) * out[0]
                                  + (companion_end[1] - mid[1]) * out[1])
                follow_gap = _distance(player_end, companion_end)
                if companion_side > 0.5 and follow_gap <= 4.5:
                    break
            time.sleep(0.1)
        errors = []
        if companion_side <= 0.5:
            errors.append("companion did not traverse the opened doorway")
        if follow_gap > 4.5:
            errors.append(f"companion did not reconverge after traversal (gap {follow_gap:.2f}m)")

        _request(base, "/api/door/close", {"placed_object_id": object_id})
        settled_closed = _wait_for_door(base, object_id, False)
        reclosed_path = _path(base, crossing["near"], crossing["far"], y)
        if reclosed_path.get("found"):
            errors.append("reclosed door did not restore the NavGraph blocker")

        # KES-F12 manual-door policy: ordinary story gates must not be opened
        # by a follower's no-path recovery. Automatic fixtures opt in with
        # npcAutoOpen:true; this authored bulkhead does not.
        policy_state = _door_state(base, object_id)
        npc_auto_open = bool(policy_state.get("npc_auto_open", True))
        if npc_auto_open:
            errors.append("ordinary story door unexpectedly allows NPC auto-open")
        time.sleep(0.5)
        policy_state = _door_state(base, object_id)
        auto_opened = float(policy_state.get("target_angle", 0.0)) != 0.0
        if auto_opened:
            errors.append("reclosed manual door reopened without player interaction")

        result = {
            "success": not errors,
            "errors": errors,
            "door": {
                "placed_object_id": object_id,
                "closed_nodes_expanded": closed_path.get("nodesExpanded"),
                "open_waypoints": len(open_path.get("waypoints", [])),
                "reclosed_nodes_expanded": reclosed_path.get("nodesExpanded"),
                "open_angle": settled_open.get("current_angle"),
                "closed_angle": settled_closed.get("current_angle"),
                "npc_auto_open": npc_auto_open,
                "companion_auto_opened": auto_opened,
                "story_locked": initially_locked,
                "briefing_unlocked": briefing_unlocked,
                "player_input_open": True,
                "selected_target": selected_target,
                "competing_companion_gap": companion_target_gap,
                "interaction_key": interact_key,
                "interaction_turn": interaction_turn,
                "interaction_approach": interaction_approach,
                "interaction_waypoints": interaction_waypoints,
                "staged_companion_gap": staged_companion_gap,
                "forward_approach": forward_approach,
            },
            "companion": {
                "name": companion_name,
                "start": companion_start,
                "end": companion_end,
                "player_start": player_start,
                "player_end": player_end,
                "follow_gap": round(follow_gap, 3),
                "crossed_door": companion_side > 0.5,
                "recovery_gap": None,
            },
        }
        return result
    finally:
        shutdown = {}
        forced = False
        if process.poll() is None:
            try:
                shutdown = _request(base, "/api/engine/shutdown", {}, timeout=3.0)
                process.wait(timeout=8.0)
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
            }
            if forced or process.returncode != 0 or not shutdown.get("success"):
                result.setdefault("errors", []).append("standalone did not shut down cleanly")
                result["success"] = False


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Probe the private Endar Spire door and companion slice."
    )
    parser.add_argument("executable", type=Path)
    parser.add_argument("definition", type=Path)
    parser.add_argument("--port", type=int, default=18095)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    parser.add_argument("--companion", default="Trask")
    args = parser.parse_args()
    result = probe(args.executable, args.definition, args.port,
                   args.startup_timeout, args.companion)
    print(json.dumps(result, indent=2))
    return 0 if result.get("success") else 1


if __name__ == "__main__":
    raise SystemExit(main())
