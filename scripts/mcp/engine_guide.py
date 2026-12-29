"""Game-dev guidance over MCP, so every agent (Claude, Codex, ...) gets the same procedures.

The source of truth stays the phyxel-gamedev plugin's skills (tools/phyxel-gamedev/skills/
<name>/SKILL.md): Claude Code loads them as skills; any other MCP client reads them through the
`engine_guide` tool. Versioned with the engine, so a guide always matches the engine it drives.
"""
from __future__ import annotations

from pathlib import Path
from typing import Optional


def skills_dir(engine_home: Path) -> Path:
    return engine_home / "tools" / "phyxel-gamedev" / "skills"


def _split(text: str) -> tuple:
    """(frontmatter dict, body) for a SKILL.md with optional '---' YAML-ish frontmatter."""
    meta = {}
    if text.startswith("---"):
        end = text.find("\n---", 3)
        if end != -1:
            for line in text[3:end].splitlines():
                if ":" in line:
                    k, v = line.split(":", 1)
                    meta[k.strip()] = v.strip()
            text = text[end + 4:].lstrip("\n")
    return meta, text


def topics(engine_home: Path) -> list:
    out = []
    d = skills_dir(engine_home)
    if d.is_dir():
        for f in sorted(d.glob("*/SKILL.md")):
            meta, _ = _split(f.read_text(encoding="utf-8"))
            out.append({"topic": meta.get("name", f.parent.name),
                        "use_when": meta.get("description", "")})
    return out


# Engine reference documents a game session needs without reading the engine repo (feedback 2026-12-27
# EndarSpire2: the HUD schema was only in docs/HudSystem.md). topic -> (use_when, [files, engine-relative]).
REFERENCE = {
    "hud": ("The complete game-facing HUD / UI schema (top-level \"hud\", widgets, bind, visibleWhen, "
            "providers) and the engine's default HUD as a valid example to copy.",
            ["docs/HudSystem.md", "resources/ui/default_hud.json"]),
    "localization": ("Localization: @key strings, catalogs, locales, pseudo locale.", ["docs/Localization.md"]),
    "ambient-vfx": ("Ambient VFX emitters in game.json (flame, embers, smoke, mist, steam, dust).",
                    ["docs/AmbientVfx.md"]),
    "weapons": ("The weapon block: damage parts, crits, requirements, on-hit, sockets.",
                ["docs/WeaponProperties.md"]),
    "hands": ("Two-handed items, second grip, off-hand items and dual wield.", ["docs/HandAttachments.md"]),
    "terrain": ("Authored 1/8 m terrain: the game.json \"heightfield\" structure (schema, files, layers, roads, limits, ledger/rebuild rules) and 1/8 m fills.",
                ["docs/GameCreationGuide.md#**1/8 m fills.**..At runtime the same grid"]),
    "audio": ("Project audio files (voice lines, music, effects): where they go, naming, lookup order, list_sounds, packaging.",
              ["docs/GameCreationGuide.md### Project audio files..## Ambient sound emitters"]),
}


def reference(engine_home: Path, topic: str) -> Optional[dict]:
    entry = REFERENCE.get(topic)
    if not entry:
        return None
    files = {}
    for rel in entry[1]:
        # "path#start..end": only the part of the file from the line starting with `start` up to (not including)
        # the line starting with `end` (a section of a long guide)
        path, _, span = rel.partition("#")
        f = engine_home / path
        if not f.is_file():
            files[rel] = "(missing in this engine checkout)"
            continue
        text = f.read_text(encoding="utf-8-sig")
        if span:
            start, _, end = span.partition("..")
            lines = text.splitlines()
            i = next((k for k, l in enumerate(lines) if l.startswith(start)), None)
            j = next((k for k, l in enumerate(lines) if i is not None and k > i and end and l.startswith(end)), len(lines))
            text = "\n".join(lines[i:j]) if i is not None else "(section '" + start + "' not found in " + path + ")"
            rel = path + " (section)"
        files[rel] = text
    return {"topic": topic, "reference": files}


def guide(engine_home: Path, topic: Optional[str] = None) -> dict:
    if not topic:
        return {"topics": topics(engine_home),
                "reference_topics": [{"topic": k, "use_when": v[0]} for k, v in REFERENCE.items()],
                "hint": "Call engine_guide with a topic to read it. Read phyxel-playtest first."}
    want = topic.strip().lower()
    ref = reference(engine_home, want)
    if ref:
        return ref
    for f in sorted(skills_dir(engine_home).glob("*/SKILL.md")):
        meta, body = _split(f.read_text(encoding="utf-8"))
        names = {f.parent.name.lower(), meta.get("name", "").lower()}
        if want in names or f"phyxel-{want}" in names:
            return {"topic": meta.get("name", f.parent.name), "guide": body}
    return {"error": f"no guide named '{topic}'",
            "topics": [t["topic"] for t in topics(engine_home)] + sorted(REFERENCE)}
