#!/usr/bin/env python3
"""Prove the packaged Endar Spire footlocker flow and persistence.

The probe intentionally has no mutation endpoint for loot.  It approaches the
authored container through navigation, aims with the real camera control, and
uses the shipped Interact/Transfer All/Equip bindings.  A second launch of the
same package proves that both sides of the transfer and the equipped weapon
were persisted.
"""

from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import time
from pathlib import Path

from probe_kotor_slice import _entity, _turn_camera_toward, _walk_and_wait, _xz
# tools/kotor/ lives one level below the shared tools/ helpers (smoke_test_standalone).
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parents[1]))
from smoke_test_standalone import _request


def item_counts(inventory: dict) -> dict[str, int]:
    """Collapse an Inventory::toJson payload into stable item totals."""
    counts: dict[str, int] = {}
    for slot in inventory.get("slots", []):
        item_id = str(slot.get(
            "material", slot.get("item_id", slot.get("item", ""))
        ))
        if item_id:
            counts[item_id] = counts.get(item_id, 0) + int(slot.get("count", 0))
    return counts


def find_container(response: dict, container_id: str) -> dict | None:
    return next((container for container in response.get("containers", [])
                 if container.get("id") == container_id), None)


def approach_point(player: tuple[float, float], target: tuple[float, float],
                   distance: float = 1.75) -> tuple[float, float]:
    """Stop in front of a target without depending on private map constants."""
    dx, dz = player[0] - target[0], player[1] - target[1]
    length = math.hypot(dx, dz)
    if length <= distance or length < 1.0e-6:
        return player
    return target[0] + dx / length * distance, target[1] + dz / length * distance


def _occlusion_samples(base: str, player_position: dict,
                       target: tuple[float, float, float]) -> list[dict]:
    start = (float(player_position["x"]), float(player_position["y"]) + 1.4,
             float(player_position["z"]))
    end = (target[0], target[1] + 0.2, target[2])
    delta = tuple(end[i] - start[i] for i in range(3))
    length = math.sqrt(sum(value * value for value in delta))
    if length < 0.5:
        return []
    direction = tuple(value / length for value in delta)
    samples = []
    seen = set()
    distance = 0.25
    while distance < length - 0.35:
        cube = tuple(math.floor(start[i] + direction[i] * distance) for i in range(3))
        if cube not in seen:
            seen.add(cube)
            try:
                voxel = _request(
                    base, f"/api/world/voxel?x={cube[0]}&y={cube[1]}&z={cube[2]}"
                )
            except Exception as exc:
                voxel = {"error": str(exc)}
            samples.append({"cube": cube, "exists": bool(voxel.get("exists")),
                            "material": voxel.get("material", ""),
                            "error": voxel.get("error", "")})
        distance += 0.2
    return samples


def _wait_until(description: str, callback, timeout: float = 15.0) -> dict:
    deadline = time.monotonic() + timeout
    last = {}
    while time.monotonic() < deadline:
        last = callback()
        if last:
            return last
        time.sleep(0.1)
    raise RuntimeError(f"timed out waiting for {description}; last={last}")


def _retry_request(base: str, path: str, body: dict | None = None,
                   timeout: float = 180.0) -> dict:
    """Retry across the switched world's long deferred boot frame."""
    deadline = time.monotonic() + timeout
    last_error: Exception | None = None
    while time.monotonic() < deadline:
        try:
            return _request(base, path, body, timeout=10.0)
        except Exception as exc:
            last_error = exc
            time.sleep(0.2)
    raise RuntimeError(f"{path} stayed unresponsive for {timeout:.1f}s: {last_error}")


def _launch(executable: Path, port: int, startup_timeout: float):
    base = f"http://127.0.0.1:{port}"
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    process = subprocess.Popen(
        [str(executable), "--test", str(port)],
        cwd=str(executable.parent),
        creationflags=creationflags,
    )
    deadline = time.monotonic() + startup_timeout
    last_error: Exception | None = None
    while time.monotonic() < deadline and process.poll() is None:
        try:
            response = _request(base, "/api/rpg/loot_containers", {}, timeout=10.0)
            render = _request(base, "/api/render/stats", timeout=10.0)
            if (response.get("success") and
                    render.get("voxfound_clusters", 0)
                    + render.get("visible_chunk_count", 0) > 0):
                return process, base
        except Exception as exc:  # the listener and game thread start separately
            last_error = exc
        time.sleep(0.2)
    if process.poll() is None:
        process.terminate()
        process.wait(timeout=5.0)
    raise RuntimeError(
        f"loot API did not become ready within {startup_timeout:.1f}s: {last_error}"
    )


def _shutdown(process: subprocess.Popen, base: str) -> dict:
    response = {}
    forced = False
    if process.poll() is None:
        try:
            response = _request(base, "/api/engine/shutdown", {}, timeout=3.0)
            process.wait(timeout=8.0)
        except Exception:
            forced = True
            process.terminate()
            try:
                process.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3.0)
    return {"response": response, "forced": forced, "returncode": process.returncode}


def _enter_gameplay(base: str) -> None:
    screen = _retry_request(base, "/api/screen/state")
    if screen.get("screen") != "playing":
        _retry_request(base, "/api/screen/action", {"action": "start"})
    _wait_until(
        "gameplay screen",
        lambda: (state if (state := _request(base, "/api/screen/state")).get(
            "screen") == "playing" else {}),
        timeout=15.0,
    )


def _validate_persisted(base: str, container_id: str) -> dict:
    inventory = _request(base, "/api/rpg/inventory", {})
    containers = _request(base, "/api/rpg/loot_containers", {})
    held = _wait_until(
        "rendered short_sword",
        lambda: (player if (player := _request(
            base, "/api/rpg/torches", {}
        ).get("player", {})).get("held") == "short_sword" else {}),
        timeout=10.0,
    )
    counts = item_counts(inventory.get("inventory", {}))
    container = find_container(containers, container_id)
    if counts.get("short_sword") != 1 or counts.get("health_potion") != 2:
        raise RuntimeError(f"player inventory did not persist exact loot: {counts}")
    if not container:
        raise RuntimeError(f"persisted container {container_id!r} is missing")
    if (not container.get("empty") or container.get("inventory", {}).get("slots")
            or not container.get("opened_once") or not container.get("emptied_once")):
        raise RuntimeError(f"container state did not persist: {container}")
    if held.get("held") != "short_sword":
        raise RuntimeError(f"equipped weapon did not persist: {held}")
    return {"inventory": counts, "container": container, "held": held.get("held")}


def probe(executable: Path, definition_path: Path, port: int,
          startup_timeout: float) -> dict:
    definition = json.loads(definition_path.read_text(encoding="utf-8"))
    authored = definition.get("containers", [])
    if not authored:
        return {"success": False, "errors": ["definition has no authored containers"]}
    footlocker = next(
        (container for container in authored
         if container.get("id") == "opening_footlocker"), authored[0]
    )
    container_id = str(footlocker["id"])
    position = footlocker["position"]
    target = (float(position["x"]), float(position["y"]), float(position["z"]))
    executable = executable.resolve()
    result: dict = {"success": False, "errors": []}
    launches = []

    process = None
    base = ""
    try:
        process, base = _launch(executable, port, startup_timeout)
        _enter_gameplay(base)
        initial_inventory = _request(base, "/api/rpg/inventory", {})
        initial_counts = item_counts(initial_inventory.get("inventory", {}))
        initial_held = _request(base, "/api/rpg/torches", {}).get("player", {})
        initial_containers = _request(base, "/api/rpg/loot_containers", {})
        runtime_container = find_container(initial_containers, container_id)
        if not runtime_container:
            raise RuntimeError(f"runtime container {container_id!r} is missing")
        object_id = str(runtime_container.get("object_id", ""))
        if not object_id:
            raise RuntimeError(f"runtime container has no interaction object: {runtime_container}")
        if initial_counts.get("short_sword", 0) or initial_held.get("held"):
            raise RuntimeError(
                f"fresh package already owns/equips the footlocker weapon: "
                f"inventory={initial_counts}, held={initial_held.get('held')}"
            )

        state = _request(base, "/api/state")
        player = _entity(state, "player")
        if not player:
            raise RuntimeError("player absent before footlocker approach")
        player_xz = _xz(player)
        # The authored point is the latch immediately outside local +Z.  The
        # source room's fine collision can make the mathematically ideal spot
        # non-walkable, so probe nearby positions in front-to-back order and
        # accept only a reachable one that exposes the real selected prompt.
        rotation = math.radians(float(footlocker.get("rotation", 0.0)))
        base_angle = math.atan2(math.sin(rotation), math.cos(rotation))
        approach_candidates = []
        for offset_degrees in (0, -45, 45, -90, 90, -135, 135, 180):
            angle = base_angle + math.radians(offset_degrees)
            approach_candidates.append((
                target[0] + math.sin(angle) * 1.8,
                target[2] + math.cos(angle) * 1.8,
            ))
        waypoints = []
        selected = {}
        turn = {}
        approach_errors = []
        for approach in approach_candidates:
            live = _request(base, "/api/state")
            live_player = _entity(live, "player")
            if not live_player:
                raise RuntimeError("player disappeared during footlocker approach")
            leg_start = _xz(live_player)
            distance = math.hypot(approach[0] - leg_start[0], approach[1] - leg_start[1])
            legs = max(1, math.ceil(distance / 4.0))
            try:
                for leg in range(1, legs + 1):
                    fraction = leg / legs
                    waypoint = (
                        leg_start[0] + (approach[0] - leg_start[0]) * fraction,
                        target[1] + 0.1,
                        leg_start[1] + (approach[1] - leg_start[1]) * fraction,
                    )
                    _walk_and_wait(base, waypoint)
                    waypoints.append(waypoint)
            except RuntimeError as exc:
                approach_errors.append({"approach": approach, "error": str(exc)})
                continue
            turn = _turn_camera_toward(base, (target[0], target[1] + 0.8, target[2]))
            target_deadline = time.monotonic() + 2.0
            while time.monotonic() < target_deadline:
                selected = _request(base, "/api/rpg/interaction_target", {})
                if (selected.get("type") == "loot_container"
                        and selected.get("id") == object_id):
                    break
                time.sleep(0.1)
            if selected.get("type") == "loot_container" and selected.get("id") == object_id:
                break
        if (selected.get("type") != "loot_container" or selected.get("id") != object_id):
            live = _request(base, "/api/state")
            live_player = _entity(live, "player")
            samples = _occlusion_samples(base, live_player["position"], target) \
                if live_player else []
            raise RuntimeError(
                "footlocker was not the selected interaction target: "
                f"expected_object={object_id}, selected={selected}, "
                f"player={live_player}, camera={live.get('camera', {})}, "
                f"approaches={approach_errors}, occlusion_samples={samples}"
            )
        interact_key = "F" if str(definition.get("camera", {}).get(
            "controlScheme", "")).lower() in {"wow", "mmo"} else "E"
        injected = _request(base, "/api/input/inject", {
            "keys": [interact_key], "hold": 0.15,
        })
        if not injected.get("success"):
            raise RuntimeError(f"interact input was refused: {injected}")
        _wait_until(
            "loot inventory screen",
            lambda: (screen if (screen := _request(base, "/api/screen/state")).get(
                "screen") == "inventory" else {}),
        )

        # Named keys use GameSettings' display spelling; letters are uppercase.
        for key in ("Space", "R"):
            injected = _request(base, "/api/input/inject", {"keys": [key], "hold": 0.15})
            if not injected.get("success") or key not in injected.get("injected", []):
                raise RuntimeError(f"{key} input was refused: {injected}")
            time.sleep(0.4)
        closed = _request(base, "/api/input/inject", {
            "keys": ["Escape"], "hold": 0.15,
        })
        if "Escape" not in closed.get("injected", []):
            raise RuntimeError(f"Escape input was refused: {closed}")
        _wait_until(
            "gameplay after closing loot inventory",
            lambda: (screen if (screen := _request(base, "/api/screen/state")).get(
                "screen") == "playing" else {}),
        )
        first_state = _validate_persisted(base, container_id)
        saved = _request(base, "/api/rpg/save_profile", {})
        if not saved.get("success"):
            raise RuntimeError(f"explicit profile save failed: {saved}")
        result["first_launch"] = {
            "initial_inventory": initial_counts,
            "initial_held": initial_held.get("held", ""),
            "approach_waypoints": waypoints,
            "turn": turn,
            "selected_target": selected,
            "runtime_object_id": object_id,
            "interaction_key": interact_key,
            "after_inputs": first_state,
            "saved": saved,
        }
    except Exception as exc:
        result["errors"].append(str(exc))
    finally:
        if process is not None:
            launches.append(_shutdown(process, base))

    if not result["errors"]:
        process = None
        base = ""
        try:
            process, base = _launch(executable, port + 1, startup_timeout)
            _enter_gameplay(base)
            result["second_launch"] = _validate_persisted(base, container_id)
        except Exception as exc:
            result["errors"].append(str(exc))
        finally:
            if process is not None:
                launches.append(_shutdown(process, base))

    result["launches"] = launches
    for launch in launches:
        if (launch["forced"] or launch["returncode"] != 0
                or not launch["response"].get("success")):
            result["errors"].append(f"standalone did not shut down cleanly: {launch}")
    result["success"] = not result["errors"] and len(launches) == 2
    return result


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Probe packaged footlocker input flow and persistence."
    )
    parser.add_argument("executable", type=Path)
    parser.add_argument("definition", type=Path)
    parser.add_argument("--port", type=int, default=18097)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    args = parser.parse_args()
    result = probe(args.executable, args.definition, args.port, args.startup_timeout)
    print(json.dumps(result, indent=2))
    return 0 if result.get("success") else 1


if __name__ == "__main__":
    raise SystemExit(main())
