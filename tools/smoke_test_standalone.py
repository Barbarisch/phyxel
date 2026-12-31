#!/usr/bin/env python3
"""Launch and verify a real Phyxel standalone through its opt-in test API."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
import urllib.request
from pathlib import Path


def _request(base: str, path: str, body: dict | None = None, timeout: float = 2.0):
    data = json.dumps(body).encode("utf-8") if body is not None else None
    request = urllib.request.Request(
        f"{base}{path}",
        data=data,
        headers={"Content-Type": "application/json"} if data else {},
        method="POST" if data else "GET",
    )
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def is_menu_scene(screen: dict) -> bool:
    """A multi-scene game whose current scene is a menu scene (sceneType "menu"): no world is drawn there by design."""
    return screen.get("scene_type") == "menu"


def evaluate_probe(project: dict, screen: dict, render: dict) -> list[str]:
    """Return contract violations from one running standalone probe."""
    errors = []
    if not project.get("standalone"):
        errors.append("/api/project/info did not identify a standalone game")
    if not project.get("game"):
        errors.append("standalone game name is missing")
    if screen.get("screen") in (None, "unknown"):
        errors.append("screen state is unavailable")
    if render.get("error"):
        errors.append(f"render stats failed: {render['error']}")
    # docs/VoxelFoundationPlan.md D3-core: a switched game (the 1/8 m world, the default) draws through its own path
    # -- its clusters / faces count as the world; today's chunk counters are 0 there by design.
    chunks = render.get("visible_chunk_count", 0) + render.get("voxfound_clusters", 0)
    faces = render.get("total_visible_faces", 0) + render.get("voxfound_faces", 0)
    if is_menu_scene(screen):
        # Feedback 2026-12-30 EndarSpire2: a menu start scene owns the screen and draws no world - correct. It must
        # show a menu instead.
        if not screen.get("visible_menus"):
            errors.append("the start scene is a menu scene but no menu is visible")
        return errors
    if chunks <= 0:
        errors.append("no visible chunks were rendered")
    if faces <= 0:
        errors.append("no visible world faces were rendered")
    return errors


def _camera_position(state: dict):
    try:
        position = state["camera"]["position"]
        return (float(position["x"]), float(position["y"]), float(position["z"]))
    except (KeyError, TypeError, ValueError):
        return None


def _entity_position(state: dict, entity_id: str):
    try:
        entity = next(
            entity for entity in state["entities"] if entity.get("id") == entity_id
        )
        position = entity["position"]
        return (float(position["x"]), float(position["y"]), float(position["z"]))
    except (KeyError, StopIteration, TypeError, ValueError):
        return None


def _horizontal_distance(a, b) -> float:
    dx = b[0] - a[0]
    dz = b[2] - a[2]
    return (dx * dx + dz * dz) ** 0.5


def evaluate_movement(before, after) -> list[str]:
    """Require forward locomotion, not camera motion caused only by falling."""
    if before is None or after is None:
        return ["camera position unavailable for movement proof"]
    dx, dy, dz = (b - a for a, b in zip(before, after))
    horizontal = (dx * dx + dz * dz) ** 0.5
    errors = []
    if horizontal <= 0.05:
        errors.append("injected forward input did not move the gameplay camera horizontally")
    # The 1.3 s injection/sample window can include a small step or settling
    # correction, but a multi-metre descent is an unambiguous missing-floor
    # failure and must not satisfy the movement contract.
    if dy < -2.0:
        errors.append(f"gameplay camera fell {abs(dy):.2f}m during movement proof")
    return errors


def evaluate_third_person(before: dict, after: dict, render: dict) -> list[str]:
    """Require a third-person rig to move a visible avatar and trailing camera."""
    if after.get("camera", {}).get("mode") != "third_person":
        return []

    errors = []
    player_before = _entity_position(before, "player")
    player_after = _entity_position(after, "player")
    camera_before = _camera_position(before)
    camera_after = _camera_position(after)
    if player_before is None or player_after is None:
        errors.append("third-person gameplay state does not expose the player entity")
    else:
        player_motion = _horizontal_distance(player_before, player_after)
        if player_motion <= 0.05:
            errors.append("injected forward input did not move the third-person player")
        elif camera_before is not None and camera_after is not None:
            camera_motion = _horizontal_distance(camera_before, camera_after)
            if camera_motion <= 0.05:
                errors.append("third-person camera did not follow the moving player")
            else:
                player_delta = (
                    player_after[0] - player_before[0],
                    player_after[2] - player_before[2],
                )
                camera_delta = (
                    camera_after[0] - camera_before[0],
                    camera_after[2] - camera_before[2],
                )
                alignment = (
                    player_delta[0] * camera_delta[0]
                    + player_delta[1] * camera_delta[1]
                ) / (player_motion * camera_motion)
                if alignment <= 0.0:
                    errors.append(
                        "third-person camera moved away from the player's movement direction"
                    )

    if player_after is not None and camera_after is not None:
        boom = _horizontal_distance(player_after, camera_after)
        if boom <= 0.75:
            errors.append(
                f"third-person camera is only {boom:.2f}m from the player horizontally"
            )
    elif camera_after is None:
        errors.append("third-person camera position is unavailable")

    if render.get("camera_owner_hidden") is not False:
        errors.append("third-person player is hidden from the main render pass")
    try:
        owner_alpha = float(render.get("camera_owner_alpha", 0.0))
    except (TypeError, ValueError):
        owner_alpha = 0.0
    if owner_alpha < 0.999:
        errors.append(
            f"third-person player is not fully visible (alpha {owner_alpha:.3f})"
        )
    if int(render.get("characters_drawn_main", 0)) < 1:
        errors.append("third-person player was not drawn in the main render pass")
    return errors


def evaluate_shutdown(requested: bool, response: dict, returncode: int | None, forced: bool) -> list[str]:
    """Require a live game to accept the API request and exit cleanly."""
    if not requested:
        return []
    errors = []
    if not response.get("success"):
        errors.append("standalone rejected the orderly shutdown request")
    if forced:
        errors.append("standalone required forced termination after shutdown request")
    if returncode not in (0, None):
        errors.append(f"standalone exited with code {returncode} during shutdown")
    return errors


def smoke_test(executable: Path, port: int, startup_timeout: float) -> dict:
    executable = executable.resolve()
    if not executable.is_file():
        return {"success": False, "errors": [f"executable not found: {executable}"]}

    base = f"http://127.0.0.1:{port}"
    process = subprocess.Popen(
        [str(executable), "--test", str(port), "--mute"],
        cwd=str(executable.parent),
    )
    started_at = time.monotonic()
    deadline = started_at + startup_timeout
    project = None
    result = None
    try:
        while time.monotonic() < deadline:
            if process.poll() is not None:
                result = {
                    "success": False,
                    "errors": [f"game exited during startup with code {process.returncode}"],
                }
                return result
            try:
                project = _request(base, "/api/project/info")
                break
            except Exception:
                time.sleep(0.2)

        if project is None:
            result = {
                "success": False,
                "errors": [f"test API did not start within {startup_timeout:.1f}s"],
            }
            return result

        startup_seconds = time.monotonic() - started_at
        # The HTTP listener can accept /project/info before the game thread has
        # finished deferred switched-world edits. Large authored regions keep
        # that thread busy for several seconds, so screen/render readiness must
        # retry within the startup deadline instead of letting one 2 s request
        # abort the entire production command.
        screen = None
        render = None
        while time.monotonic() < deadline and process.poll() is None:
            try:
                screen = _request(base, "/api/screen/state", timeout=10.0)
                render = _request(base, "/api/render/stats", timeout=10.0)
                break
            except Exception:
                time.sleep(0.2)
        if screen is None or render is None:
            result = {
                "success": False,
                "errors": ["test API started but gameplay state did not become responsive"],
            }
            return result
        # the sample the old smoke test judged (the moment the test API answers): kept for the record
        first_sample = {k: render.get(k, 0) for k in ("voxfound_clusters", "visible_chunk_count", "voxfound_faces")}
        # The switched world boots its region a few frames AFTER the test API answers (VoxFoundWorld's
        # deferred boot): wait for it to draw, within the same startup deadline. Same requirement --
        # a world must be drawn -- sampled once the boot has had its chance (D4 fresh-package race).
        # A menu start scene draws no world: nothing to wait for.
        while (not is_menu_scene(screen)
               and render.get("voxfound_clusters", 0) + render.get("visible_chunk_count", 0) == 0
               and time.monotonic() < deadline and process.poll() is None):
            time.sleep(0.5)
            try:   # S10: the boot frame itself runs for seconds -- a poll may time out while it builds
                render = _request(base, "/api/render/stats", timeout=10.0)
            except Exception:
                continue
        world_wait_seconds = time.monotonic() - started_at - startup_seconds
        screen = _request(base, "/api/screen/state")
        errors = evaluate_probe(project, screen, render)

        interaction = {}
        # Standalones may open on an intro/splash or directly on a menu. The
        # semantic Start action must make either path reach controllable play.
        menu_start = is_menu_scene(screen)
        if not errors and screen.get("screen") != "playing":
            interaction["start"] = _request(
                base, "/api/screen/action", {"action": "start"}
            )
            time.sleep(0.2)
            playing = _request(base, "/api/screen/state")
            if menu_start:
                # A menu scene's Start may transition to a world scene: give the scene load the startup deadline.
                while (is_menu_scene(playing) or playing.get("screen") != "playing") and time.monotonic() < deadline \
                        and process.poll() is None:
                    time.sleep(0.5)
                    try:
                        playing = _request(base, "/api/screen/state", timeout=10.0)
                    except Exception:
                        continue
            interaction["playing"] = playing
            if menu_start and (is_menu_scene(playing) or playing.get("screen") != "playing"):
                # The menu is healthy and the semantic Start did not leave it (its buttons may run project actions
                # the smoke cannot press): pass the menu, say plainly what was not checked.
                interaction["note"] = ("start scene is a menu scene: the visible menu passed; the world, movement and "
                                       "camera checks did not run (the semantic Start action did not reach a world)")
                menu_start = "menu_only"
            elif playing.get("screen") != "playing":
                errors.append("semantic Start action did not enter gameplay")
            elif menu_start:
                screen = playing
                render = _request(base, "/api/render/stats", timeout=10.0)
                while (render.get("voxfound_clusters", 0) + render.get("visible_chunk_count", 0) == 0
                       and time.monotonic() < deadline and process.poll() is None):
                    time.sleep(0.5)
                    try:
                        render = _request(base, "/api/render/stats", timeout=10.0)
                    except Exception:
                        continue
                errors.extend(evaluate_probe(project, playing, render))   # the world scene must draw its world

        if not errors and menu_start != "menu_only":

            before = _request(base, "/api/state")
            interaction["move"] = _request(
                base, "/api/input/inject", {"keys": ["W"], "hold": 0.5}
            )
            time.sleep(0.8)
            after = _request(base, "/api/state")
            movement_render = _request(base, "/api/render/stats")
            p0, p1 = _camera_position(before), _camera_position(after)
            interaction["camera_before"] = p0
            interaction["camera_after"] = p1
            interaction["movement_render"] = movement_render
            if after.get("camera", {}).get("mode") == "third_person":
                player_before = _entity_position(before, "player")
                player_after = _entity_position(after, "player")
                interaction["third_person"] = {
                    "mode": "third_person",
                    "player_before": player_before,
                    "player_after": player_after,
                    "horizontal_boom_after": (
                        round(_horizontal_distance(player_after, p1), 3)
                        if player_after is not None and p1 is not None else None
                    ),
                    "camera_owner_hidden": movement_render.get("camera_owner_hidden"),
                    "camera_owner_alpha": movement_render.get("camera_owner_alpha"),
                    "characters_drawn_main": movement_render.get("characters_drawn_main"),
                }
            errors.extend(evaluate_movement(p0, p1))
            errors.extend(evaluate_third_person(before, after, movement_render))

        result = {
            "success": not errors,
            "errors": errors,
            # True: the start scene is a menu and only the menu was checked (no world reached).
            "menu_only": menu_start == "menu_only",
            "startup_seconds": round(startup_seconds, 3),
            "world_wait_seconds": round(world_wait_seconds, 3),
            "first_sample": first_sample,   # S10: at API-ready; 0 clusters here = the original D4 failure
            "project": project,
            "screen": screen,
            "render": render,
            "interaction": interaction,
        }
        return result
    finally:
        requested = False
        response = {}
        forced = False
        if process.poll() is None:
            requested = True
            try:
                response = _request(base, "/api/engine/shutdown", {}, timeout=3.0)
                if not response.get("success"):
                    raise RuntimeError(response.get("error", "shutdown rejected"))
                # A dense switched-world view can spend well over fifteen
                # seconds waiting for in-flight GPU work while RenderCoordinator
                # tears down. The production/prebake and full-playthrough gates
                # already allow thirty seconds for the same orderly path; keep
                # the standalone smoke contract consistent instead of killing a
                # live teardown halfway through Vulkan/window destruction.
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
            shutdown_errors = evaluate_shutdown(requested, response, process.returncode, forced)
            result["shutdown"] = {
                "requested": requested,
                "response": response,
                "returncode": process.returncode,
                "forced": forced,
            }
            result.setdefault("errors", []).extend(shutdown_errors)
            if shutdown_errors:
                result["success"] = False


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Launch a Phyxel standalone and verify its real test API/render state."
    )
    parser.add_argument("executable", type=Path)
    parser.add_argument("--port", type=int, default=18090)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    args = parser.parse_args()

    result = smoke_test(args.executable, args.port, args.startup_timeout)
    print(json.dumps(result, indent=2))
    return 0 if result["success"] else 1


if __name__ == "__main__":
    sys.exit(main())
