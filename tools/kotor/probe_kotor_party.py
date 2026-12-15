#!/usr/bin/env python3
"""Prove KES-F01 party commands through a packaged Endar Spire executable."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from pathlib import Path

from probe_kotor_loot import (
    _enter_gameplay,
    _launch,
    _shutdown,
    item_counts,
)
from probe_kotor_playthrough import (
    _combat_move_toward,
    _inject_key,
    _loot_opening_weapon,
    _runtime_door_for,
    _wait_until,
    _walk_until,
    encounter_participants,
    region_center,
    trigger,
)
from probe_kotor_slice import _complete_briefing_unlock, _request, _wait_for_door


def _party(base: str) -> dict:
    state = _request(base, "/api/rpg/combat/state")
    party = state.get("party_commands")
    if not isinstance(party, dict):
        raise RuntimeError(f"packaged party telemetry is unavailable: {state}")
    return party


def _member(party: dict, actor_id: str) -> dict | None:
    return next((member for member in party.get("members", [])
                 if member.get("entity_id") == actor_id), None)


def _queue_types(member: dict | None) -> list[str]:
    return [str(command.get("type")) for command in (member or {}).get("queue", [])]


def _event(party: dict, event_type: str, action_type: str | None = None,
           actor_id: str | None = None) -> dict | None:
    return next((event for event in reversed(party.get("events", []))
                 if event.get("type") == event_type
                 and (action_type is None or event.get("action_type") == action_type)
                 and (actor_id is None or event.get("actor_id") == actor_id)), None)


def probe(executable: Path, definition_path: Path, port: int,
          startup_timeout: float, companion_name: str) -> dict:
    definition = json.loads(definition_path.read_text(encoding="utf-8"))
    encounter = trigger(definition, "first_boarding_party")
    enemies = encounter_participants(encounter)
    if not enemies:
        return {"success": False, "errors": ["first encounter has no enemies"]}

    process: subprocess.Popen | None = None
    base = ""
    result: dict = {}
    try:
        process, base = _launch(executable.resolve(), port, startup_timeout)
        _enter_gameplay(base)
        opening_loot = _loot_opening_weapon(base, definition)

        runtime_doors = _request(base, "/api/doors").get("doors", [])
        authored_doors = definition.get("doors", [])
        if not authored_doors or not runtime_doors:
            raise RuntimeError("opening door definitions/runtime state are absent")
        opening = _runtime_door_for(authored_doors[0], runtime_doors)
        opening_id = str(opening["placed_object_id"])
        if not _complete_briefing_unlock(base, companion_name, opening_id):
            raise RuntimeError("briefing did not recruit the companion/unlock the door")
        for authored in authored_doors:
            live = _runtime_door_for(authored, runtime_doors)
            object_id = str(live["placed_object_id"])
            opened = _request(base, "/api/door/open", {"placed_object_id": object_id})
            if not opened.get("success"):
                raise RuntimeError(f"door open failed before party proof: {opened}")
            _wait_for_door(base, object_id, True)

        _walk_until(
            base, region_center(encounter), "first combat",
            lambda: (state if (state := _request(
                base, "/api/rpg/combat/state"
            )).get("in_combat") else None),
        )
        combat_approach = _combat_move_toward(base, region_center(encounter))

        initial_party = _wait_until(
            "player and recruited companion in party telemetry",
            lambda: (party if len((party := _party(base)).get("members", [])) >= 2
                     and any(member.get("entity_id") != "player"
                             for member in party.get("members", [])) else None),
        )
        companion = next(member for member in initial_party["members"]
                         if member.get("entity_id") != "player")
        companion_id = str(companion["entity_id"])
        if initial_party.get("selected_member") != "player":
            raise RuntimeError(f"player was not the initial controlled member: {initial_party}")

        before_inventory = item_counts(_request(
            base, "/api/rpg/inventory", {}
        ).get("inventory", {}))
        before_enemies = {
            enemy_id: _request(base, "/api/rpg/entity_health", {"id": enemy_id})
            for enemy_id in enemies
        }

        _inject_key(base, "Space")
        _wait_until("tactical pause", lambda: (
            state if (state := _request(base, "/api/rpg/combat/state"))
            .get("real_time_player", {}).get("paused") else None
        ))

        # Queue three typed player actions while frozen, then use the normal
        # V/X bindings to promote the item and cancel the old ability.
        for key in ("F", "Z", "H"):
            _inject_key(base, key)
        queued_player = _party(base)
        if _queue_types(_member(queued_player, "player")) != [
                "attack", "ability", "item"]:
            raise RuntimeError(f"typed player queue mismatch: {queued_player}")
        _inject_key(base, "V")
        promoted = _party(base)
        if _queue_types(_member(promoted, "player"))[0] != "item":
            raise RuntimeError(f"V did not promote the last action: {promoted}")
        _inject_key(base, "X")
        cancelled = _party(base)
        if not _event(cancelled, "cancelled", "ability", "player"):
            raise RuntimeError(f"X did not cancel the queued ability: {cancelled}")
        _inject_key(base, "Z")

        # K selects the companion. Queue both a direct attack and ability, then
        # O opts that member into Assist AI for subsequent empty-queue choices.
        _inject_key(base, "K")
        selected_companion = _party(base)
        if selected_companion.get("selected_member") != companion_id:
            raise RuntimeError(f"K did not select companion {companion_id}: {selected_companion}")
        for key in ("F", "Z", "O"):
            _inject_key(base, key)
        frozen = _party(base)
        companion_frozen = _member(frozen, companion_id)
        if _queue_types(companion_frozen) != ["attack", "ability"]:
            raise RuntimeError(f"companion typed queue mismatch: {frozen}")
        if (companion_frozen or {}).get("ai_policy") != "assist":
            raise RuntimeError(f"O did not select Assist policy: {frozen}")

        _inject_key(base, "Space")
        try:
            _wait_until("party execution after resume", lambda: (
                party if _event((party := _party(base)), "status", "item", "player")
                and (_event(party, "hit", actor_id="player")
                     or _event(party, "miss", actor_id="player"))
                and (_event(party, "hit", actor_id=companion_id)
                     or _event(party, "miss", actor_id=companion_id)) else None
            ), timeout=25.0)
        except RuntimeError as exc:
            raise RuntimeError(
                f"{exc}; party={_party(base)}; combat="
                f"{_request(base, '/api/rpg/combat/state')}"
            ) from exc
        executed = _party(base)
        after_inventory = item_counts(_request(
            base, "/api/rpg/inventory", {}
        ).get("inventory", {}))
        if after_inventory.get("health_potion", 0) != max(
                0, before_inventory.get("health_potion", 0) - 1):
            raise RuntimeError(
                f"health item was not consumed authoritatively: "
                f"before={before_inventory}, after={after_inventory}"
            )
        after_enemies = {
            enemy_id: _request(base, "/api/rpg/entity_health", {"id": enemy_id})
            for enemy_id in enemies
        }
        damaged_enemy = next((enemy_id for enemy_id in enemies
                              if float(after_enemies[enemy_id].get("health", 0.0))
                              < float(before_enemies[enemy_id].get("health", 0.0))), None)
        if damaged_enemy is None:
            raise RuntimeError(
                f"party actions did not damage the encounter: "
                f"before={before_enemies}, after={after_enemies}"
            )

        result = {
            "success": True,
            "companion": companion_id,
            "selected_by_key": selected_companion.get("selected_member"),
            "player_queue_before_controls": ["attack", "ability", "item"],
            "promoted_first": _queue_types(_member(promoted, "player"))[0],
            "cancelled_ability": bool(_event(cancelled, "cancelled", "ability", "player")),
            "companion_queue": ["attack", "ability"],
            "companion_policy": (companion_frozen or {}).get("ai_policy"),
            "item_count_before": before_inventory.get("health_potion", 0),
            "item_count_after": after_inventory.get("health_potion", 0),
            "damaged_enemy": damaged_enemy,
            "enemy_health_before": before_enemies[damaged_enemy].get("health"),
            "enemy_health_after": after_enemies[damaged_enemy].get("health"),
            "feedback": [event for event in executed.get("events", [])
                         if event.get("type") in {"hit", "miss", "status", "cancelled"}],
            "opening_loot": opening_loot,
            "combat_approach": combat_approach,
        }
    except Exception as exc:
        result = {"success": False, "errors": [str(exc)]}
    finally:
        if process is not None:
            result["shutdown"] = _shutdown(process, base)
            if (result["shutdown"].get("forced")
                    or result["shutdown"].get("returncode") != 0
                    or not result["shutdown"].get("response", {}).get("success")):
                result.setdefault("errors", []).append(
                    "standalone did not shut down cleanly"
                )
                result["success"] = False
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("definition", type=Path)
    parser.add_argument("--port", type=int, default=18101)
    parser.add_argument("--startup-timeout", type=float, default=180.0)
    parser.add_argument("--companion", default="Trask")
    args = parser.parse_args()
    result = probe(args.executable, args.definition, args.port,
                   args.startup_timeout, args.companion)
    print(json.dumps(result, indent=2))
    return 0 if result.get("success") else 1


if __name__ == "__main__":
    raise SystemExit(main())
