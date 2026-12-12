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


def guide(engine_home: Path, topic: Optional[str] = None) -> dict:
    if not topic:
        return {"topics": topics(engine_home),
                "hint": "Call engine_guide with a topic to read it. Read phyxel-playtest first."}
    want = topic.strip().lower()
    for f in sorted(skills_dir(engine_home).glob("*/SKILL.md")):
        meta, body = _split(f.read_text(encoding="utf-8"))
        names = {f.parent.name.lower(), meta.get("name", "").lower()}
        if want in names or f"phyxel-{want}" in names:
            return {"topic": meta.get("name", f.parent.name), "guide": body}
    return {"error": f"no guide named '{topic}'",
            "topics": [t["topic"] for t in topics(engine_home)]}
