#!/usr/bin/env python3
"""Install purchased KOTOR audio as local-only Phyxel comparison placeholders.

The output is deliberately project-local and marked non-redistributable. Source
audio is decoded to ordinary PCM WAV with ffmpeg; no copyrighted bytes enter the
Phyxel repository. Dialogue text and voice resource names are read from the
user's own module DLGs rather than embedded in this tool.
"""

from __future__ import annotations

import argparse
from array import array
import hashlib
import json
import math
import shutil
import subprocess
import sys
import tempfile
import wave
from pathlib import Path
from typing import Sequence


DIALOGUE_LINES = {
    "opening_briefing": {
        "wake": ("end_m01aa_s.rim", "end_trask01", 55),
        "explain": ("end_m01aa_s.rim", "end_trask01", 57),
        "move": ("end_m01aa_s.rim", "end_trask01", 44),
    },
    "command_deck_report": {
        "report": ("end_m01ab_s.rim", "end_carth001", 7),
        "situation": ("end_m01ab_s.rim", "end_carth001", 0),
        "orders": ("end_m01ab_s.rim", "end_carth001", 1),
    },
}

MUSIC = {
    "kotor.music.area": "mus_theme_sith",
    "kotor.music.battle": "mus_bat_sithbs",
    "kotor.ambience.ship_attack": "al_en_shipattack",
}

SFX = {
    "kotor.sfx.ship_attack": ("as_ot_shipatk_03", "as_ot_shipatk_05", "as_ot_shipatk_06"),
    "kotor.sfx.electrical": ("as_el_elcsprk_01", "as_el_elcsprk_02", "as_el_elcsprk_03"),
    "kotor.sfx.computer": ("as_el_compsnd_01", "as_el_compsnd_02", "as_el_compsnd_03"),
    "kotor.sfx.ship_strain": ("as_me_metstrn_01", "as_me_metstrn_03", "as_me_metstrn_07"),
    "kotor.sfx.door_stuck": ("pl_doorstuck",),
}


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def ensure_private(path: Path, repo_root: Path) -> None:
    try:
        path.resolve().relative_to(repo_root.resolve())
    except ValueError:
        return
    raise ValueError(f"refusing to write purchased KOTOR audio inside the repository: {path}")


def validate_pcm_wav(path: Path) -> dict[str, float]:
    """Reject unexpectedly hot or noise-like output without playing it."""
    with wave.open(str(path), "rb") as stream:
        channels = stream.getnchannels()
        sample_width = stream.getsampwidth()
        sample_rate = stream.getframerate()
        frame_count = stream.getnframes()
        if channels not in (1, 2) or sample_width != 2 or sample_rate <= 0 or frame_count <= 0:
            raise RuntimeError(f"unsafe decoded WAV format: {channels=} {sample_width=} {sample_rate=} {frame_count=}")
        samples = array("h", stream.readframes(frame_count))
    if sys.byteorder != "little":
        samples.byteswap()
    mono = samples[::channels]
    scale = 32768.0
    peak = max(abs(value) for value in mono) / scale
    rms = math.sqrt(sum(value * value for value in mono) / len(mono)) / scale
    sign_changes = sum(
        1 for left, right in zip(mono, mono[1:])
        if (left < 0 <= right) or (right < 0 <= left)
    )
    zero_crossing_rate = sign_changes / max(1, len(mono) - 1)
    duration = frame_count / sample_rate
    metrics = {
        "duration": duration,
        "peak": peak,
        "rms": rms,
        "zero_crossing_rate": zero_crossing_rate,
    }
    if peak > 0.45 or rms > 0.16:
        raise RuntimeError(f"unsafe decoded level: {metrics}")
    if duration >= 0.2 and rms > 0.04 and zero_crossing_rate > 0.35:
        raise RuntimeError(f"noise-like decoded output: {metrics}")
    return metrics


def decode_wav(source: bytes, target: Path, ffmpeg: str) -> dict[str, float]:
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="phyxel-kotor-audio-") as temp:
        # FFmpeg accepts some KOTOR-obfuscated files as if they were ordinary
        # PCM and turns their payload into full-scale static. Deobfuscation is
        # therefore mandatory, never a fallback based on FFmpeg's exit code.
        from pykotor.resource.formats.wav import bytes_wav, read_wav
        from pykotor.resource.type import ResourceType

        encoded = Path(temp) / "source_deobfuscated.wav"
        try:
            encoded.write_bytes(bytes_wav(read_wav(source), ResourceType.WAV_DEOB))
        except (OSError, ValueError) as exc:
            raise RuntimeError(f"PyKotor could not deobfuscate KOTOR audio: {exc}") from exc
        candidate = Path(temp) / "candidate.wav"
        command = [
            ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", str(encoded),
            "-af", "loudnorm=I=-24:TP=-8:LRA=7", "-ar", "44100",
            "-acodec", "pcm_s16le", str(candidate),
        ]
        completed = subprocess.run(command, capture_output=True, text=True, check=False)
        if completed.returncode:
            raise RuntimeError(f"ffmpeg could not decode KOTOR audio: {completed.stderr.strip()}")
        metrics = validate_pcm_wav(candidate)
        shutil.copyfile(candidate, target)
        return metrics


def stream_index(root: Path) -> dict[str, Path]:
    result: dict[str, Path] = {}
    for folder in ("streamwaves", "streammusic", "streamsounds"):
        source = root / folder
        if source.is_dir():
            for path in source.rglob("*.wav"):
                result.setdefault(path.stem.lower(), path)
    return result


def dialogue_entries(installation: object, read_dlg: object, ResourceType: object) -> dict[tuple[str, str], tuple[str, str]]:
    wanted = {
        (archive, dlg_name, index): (tree, node)
        for tree, nodes in DIALOGUE_LINES.items()
        for node, (archive, dlg_name, index) in nodes.items()
    }
    resolved: dict[tuple[str, str], tuple[str, str]] = {}
    by_archive: dict[str, list[tuple[str, int, str, str]]] = {}
    for archive, dlg_name, index in wanted:
        by_archive.setdefault(archive, []).append((dlg_name, index, *wanted[(archive, dlg_name, index)]))
    for archive, requests in by_archive.items():
        resources = {
            str(resource.resname()).lower(): resource
            for resource in installation.module_resources(archive)
            if resource.restype() == ResourceType.DLG
        }
        for dlg_name, index, tree, node_id in requests:
            resource = resources.get(dlg_name.lower())
            if resource is None:
                raise FileNotFoundError(f"dialogue resource not found: {archive}/{dlg_name}.dlg")
            dlg = read_dlg(resource.data())
            seen: set[int] = set()
            stack = [link.node for link in dlg.starters]
            match = None
            while stack:
                node = stack.pop()
                if id(node) in seen:
                    continue
                seen.add(id(node))
                if type(node).__name__ == "DLGEntry" and node.list_index == index:
                    match = node
                    break
                stack.extend(link.node for link in node.links if link.node is not None)
            if match is None:
                raise FileNotFoundError(f"dialogue entry not found: {dlg_name} entry {index}")
            text = installation.string(match.text, "")
            resref = str(match.sound) or str(match.vo_resref)
            if not resref:
                raise FileNotFoundError(f"dialogue entry has no voice resource: {dlg_name} entry {index}")
            resolved[(tree, node_id)] = (text, resref)
    return resolved


def event(files: list[str], channel: str, *, volume: float = 0.2) -> dict[str, object]:
    return {
        "files": files,
        "volume": [volume, volume],
        "pitch": [1.0, 1.0],
        "channel": channel,
        "spatial": False,
    }


def add_sound_action(actions: object, event_name: str) -> list[dict[str, object]]:
    result = [dict(action) for action in actions] if isinstance(actions, list) else []
    if not any(action.get("type") == "play_sound" and action.get("event") == event_name for action in result):
        result.insert(0, {"type": "play_sound", "event": event_name})
    return result


def remove_private_sound_actions(actions: object) -> list[dict[str, object]]:
    if not isinstance(actions, list):
        return []
    return [
        dict(action) for action in actions
        if not (
            isinstance(action, dict)
            and action.get("type") == "play_sound"
            and str(action.get("event", "")).startswith("kotor.")
        )
    ]


def disable_definition_audio(path: Path) -> None:
    definition = json.loads(path.read_text(encoding="utf-8"))
    for npc in definition.get("npcs", []):
        for node in npc.get("dialogue", {}).get("nodes", []):
            node["actions"] = remove_private_sound_actions(node.get("actions"))
    for trigger in definition.get("triggers", []):
        trigger["then"] = remove_private_sound_actions(trigger.get("then"))
    path.write_text(json.dumps(definition, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")


def wire_definition(path: Path, lines: dict[tuple[str, str], tuple[str, str]]) -> None:
    definition = json.loads(path.read_text(encoding="utf-8"))
    for npc in definition.get("npcs", []):
        dialogue = npc.get("dialogue", {})
        tree = dialogue.get("id", "")
        for node in dialogue.get("nodes", []):
            key = (tree, node.get("id", ""))
            if key not in lines:
                continue
            node["text"] = lines[key][0]
            node["actions"] = add_sound_action(node.get("actions"), f"kotor.dialogue.{tree}.{key[1]}")
            if key == ("opening_briefing", "wake"):
                node["actions"] = add_sound_action(node["actions"], "kotor.ambience.ship_attack")
                node["actions"] = add_sound_action(node["actions"], "kotor.music.area")
    trigger_events = {
        "first_boarding_party": "kotor.sfx.ship_attack",
        "reach_command": "kotor.sfx.electrical",
        "escape_pod_boarding_party": "kotor.music.battle",
        "launch_escape_pod": "kotor.sfx.ship_strain",
    }
    for trigger in definition.get("triggers", []):
        event_name = trigger_events.get(trigger.get("id"))
        if event_name:
            trigger["then"] = add_sound_action(trigger.get("then"), event_name)
    path.write_text(json.dumps(definition, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")


def install(
    game_root: Path,
    project: Path,
    definitions: list[Path],
    ffmpeg: str,
    *,
    enable_playback: bool = False,
) -> dict[str, object]:
    try:
        from pykotor.extract.installation import Installation
        from pykotor.resource.generics.dlg import read_dlg
        from pykotor.resource.type import ResourceType
    except ImportError as exc:
        raise RuntimeError("PyKotor is required; run with tools/kotor/kotor_requirements.txt") from exc

    sounds_root = project / "resources" / "sounds"
    private_root = sounds_root / "kotor_private"
    private_root.mkdir(parents=True, exist_ok=True)
    installation = Installation(game_root)
    index = stream_index(game_root)
    lines = dialogue_entries(installation, read_dlg, ResourceType)
    catalog: dict[str, object] = {"events": {}}
    sources: dict[str, object] = {"files": {}}

    def emit(event_name: str, resrefs: Sequence[str], channel: str, volume: float = 0.2) -> None:
        files = []
        for resref in resrefs:
            source_path = index.get(resref.lower())
            encoded = source_path.read_bytes() if source_path else installation.sound(resref)
            if encoded is None:
                raise FileNotFoundError(f"audio resource not found: {resref}.wav")
            relative = f"kotor_private/{resref.lower()}.wav"
            try:
                decode_wav(encoded, sounds_root / relative, ffmpeg)
            except RuntimeError as exc:
                raise RuntimeError(f"{resref}: {exc}") from exc
            files.append(relative)
            sources["files"][relative] = {
                "source": "user-owned local KOTOR installation",
                "source_resref": resref,
                "source_sha256": sha256(encoded),
                "license": "private comparison placeholder only",
                "redistributable": False,
            }
        catalog["events"][event_name] = event(files, channel, volume=volume)

    for (tree, node), (_, resref) in lines.items():
        emit(f"kotor.dialogue.{tree}.{node}", [resref], "Voice")
    for event_name, resref in MUSIC.items():
        channel = "Ambience" if "ambience" in event_name else "Music"
        emit(event_name, [resref], channel, volume=0.08 if channel == "Music" else 0.10)
    for event_name, resrefs in SFX.items():
        emit(event_name, resrefs, "SFX", volume=0.15)

    catalog["_comment"] = "PRIVATE KOTOR comparison overlay; do not redistribute."
    sources["_comment"] = "Source hashes only; every audio file is private and non-redistributable."
    (sounds_root / "sounds.json").write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8", newline="\n")
    (sounds_root / "SOURCES.json").write_text(json.dumps(sources, indent=2) + "\n", encoding="utf-8", newline="\n")
    for definition in definitions:
        if enable_playback:
            wire_definition(definition, lines)
        else:
            disable_definition_audio(definition)
    marker = {
        "schema": "phyxel.kotor.private-audio.v1",
        "redistributable": False,
        "playback_enabled": enable_playback,
        "events": sorted(catalog["events"]),
        "definitions": [str(path.resolve()) for path in definitions],
    }
    (private_root / "PRIVATE_AUDIO_MANIFEST.json").write_text(
        json.dumps(marker, indent=2) + "\n", encoding="utf-8", newline="\n"
    )
    return marker


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_root", type=Path)
    parser.add_argument("--project", required=True, type=Path)
    parser.add_argument("--definition", action="append", type=Path, default=[])
    parser.add_argument("--ffmpeg", default=shutil.which("ffmpeg"))
    parser.add_argument(
        "--enable-playback",
        action="store_true",
        help="explicitly wire imported sounds into gameplay; disabled by default for safe review",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)
    repo_root = Path(__file__).resolve().parents[2]
    try:
        ensure_private(args.project, repo_root)
        if not args.ffmpeg:
            raise RuntimeError("ffmpeg is required to decode KOTOR WAV containers")
        definitions = args.definition or [args.project / "game.json"]
        for path in definitions:
            if not path.is_file():
                raise FileNotFoundError(f"definition not found: {path}")
        marker = install(
            args.game_root.resolve(), args.project.resolve(), definitions, args.ffmpeg,
            enable_playback=args.enable_playback,
        )
    except (FileNotFoundError, RuntimeError, ValueError, OSError, json.JSONDecodeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    print(f"Installed {len(marker['events'])} private audio events into {args.project.resolve()}")
    print(f"Playback wiring enabled: {marker['playback_enabled']}")
    print("PRIVATE/NON-REDISTRIBUTABLE: do not share the resulting package.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
