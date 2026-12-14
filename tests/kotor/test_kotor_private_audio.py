import importlib.util
import json
import math
from pathlib import Path
import struct
import wave

import pytest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "kotor_private_audio", ROOT / "tools" / "kotor" / "kotor_private_audio.py"
)
audio = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(audio)


def test_refuses_purchased_audio_inside_worktree(tmp_path):
    with pytest.raises(ValueError, match="inside the repository"):
        audio.ensure_private(ROOT / "private_audio", ROOT)
    audio.ensure_private(tmp_path / "private_audio", ROOT)


def test_wires_voice_music_ambience_and_trigger_sfx(tmp_path):
    path = tmp_path / "game.json"
    definition = {
        "npcs": [{
            "name": "Trask",
            "dialogue": {
                "id": "opening_briefing",
                "nodes": [{"id": "wake", "text": "placeholder"}],
            },
        }],
        "triggers": [{"id": "first_boarding_party", "then": [{"type": "start_combat"}]}],
    }
    path.write_text(json.dumps(definition), encoding="utf-8")

    audio.wire_definition(path, {("opening_briefing", "wake"): ("source line", "voice")})

    wired = json.loads(path.read_text(encoding="utf-8"))
    node = wired["npcs"][0]["dialogue"]["nodes"][0]
    assert node["text"] == "source line"
    node_events = {action["event"] for action in node["actions"]}
    assert node_events == {
        "kotor.dialogue.opening_briefing.wake",
        "kotor.ambience.ship_attack",
        "kotor.music.area",
    }
    assert wired["triggers"][0]["then"][0] == {
        "type": "play_sound",
        "event": "kotor.sfx.ship_attack",
    }


def test_wiring_is_idempotent(tmp_path):
    path = tmp_path / "game.json"
    path.write_text(json.dumps({
        "npcs": [{"dialogue": {"id": "opening_briefing", "nodes": [{"id": "wake"}]}}],
    }), encoding="utf-8")
    lines = {("opening_briefing", "wake"): ("source line", "voice")}
    audio.wire_definition(path, lines)
    audio.wire_definition(path, lines)
    actions = json.loads(path.read_text())["npcs"][0]["dialogue"]["nodes"][0]["actions"]
    assert len(actions) == 3


def write_pcm(path, samples, sample_rate=22050):
    with wave.open(str(path), "wb") as stream:
        stream.setnchannels(1)
        stream.setsampwidth(2)
        stream.setframerate(sample_rate)
        stream.writeframes(b"".join(struct.pack("<h", sample) for sample in samples))


def test_pcm_safety_gate_accepts_quiet_program_audio(tmp_path):
    path = tmp_path / "safe.wav"
    samples = [int(2500 * math.sin(2 * math.pi * 220 * index / 22050)) for index in range(22050)]
    write_pcm(path, samples)
    metrics = audio.validate_pcm_wav(path)
    assert metrics["peak"] < 0.1
    assert metrics["zero_crossing_rate"] < 0.1


def test_pcm_safety_gate_rejects_hot_static(tmp_path):
    path = tmp_path / "unsafe.wav"
    samples = [26000 if index % 2 else -26000 for index in range(22050)]
    write_pcm(path, samples)
    with pytest.raises(RuntimeError, match="unsafe decoded level|noise-like"):
        audio.validate_pcm_wav(path)


def test_private_event_defaults_are_conservative():
    assert audio.event(["voice.wav"], "Voice")["volume"] == [0.2, 0.2]


def test_disable_definition_audio_removes_only_private_sound_actions(tmp_path):
    path = tmp_path / "game.json"
    definition = {
        "npcs": [{"dialogue": {"nodes": [{"actions": [
            {"type": "play_sound", "event": "kotor.music.area"},
            {"type": "play_sound", "event": "ui.click"},
            {"type": "set_flag", "flag": "awake"},
        ]}]}}],
        "triggers": [{"then": [
            {"type": "play_sound", "event": "kotor.sfx.ship_attack"},
            {"type": "start_combat"},
        ]}],
    }
    path.write_text(json.dumps(definition), encoding="utf-8")
    audio.disable_definition_audio(path)
    disabled = json.loads(path.read_text(encoding="utf-8"))
    assert disabled["npcs"][0]["dialogue"]["nodes"][0]["actions"] == [
        {"event": "ui.click", "type": "play_sound"},
        {"flag": "awake", "type": "set_flag"},
    ]
    assert disabled["triggers"][0]["then"] == [{"type": "start_combat"}]
