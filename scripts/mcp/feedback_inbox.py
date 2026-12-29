"""Engine feedback loop over MCP: game sessions (Claude OR Codex) file requests to the engine's
`docs/feedback/inbox.md` and read back whether they were handled.

Same entry format as `phyxel feedback` / the `/feedback` plugin command, so `/triage-feedback`
needs no change:

    ## <date> — <project> — <bug|gotcha|feature-request>[ — ✅ RESOLVED ...]
    <description>
    > RESOLVED: <what the engine session did>      (optional, added at triage)

Status is derived, never stored separately: an entry is `resolved` when its heading says
RESOLVED/RETRACTED or a `> RESOLVED`/`> **RESOLVED` note follows it; `triaged` when it was
moved to archive.md without one (folded into the roadmap); otherwise `open`.
"""
from __future__ import annotations

import hashlib
import re
from datetime import date
from pathlib import Path
from typing import Optional

TYPES = ("bug", "gotcha", "feature-request")
SEP = " — "
_HEAD = re.compile(r"^## (\d{4}-\d{2}-\d{2}) — (.+?) — (.+)$")
_RESOLVED_NOTE = re.compile(r"^>\s*(\*\*)?(RESOLVED|RETRACTED)", re.IGNORECASE)
# The engine-dev session's replies inside an entry ("**Engine note 2026-12-28:** ...").
_ENGINE_NOTE = re.compile(r"^\s*\*\*Engine note\b", re.IGNORECASE)
_STATUS_START, _STATUS_END = "<!-- engine-status:start -->", "<!-- engine-status:end -->"


def inbox_path(engine_home: Path) -> Path:
    return engine_home / "docs" / "feedback" / "inbox.md"


def archive_path(engine_home: Path) -> Path:
    return engine_home / "docs" / "feedback" / "archive.md"


def _entry_id(heading: str, first_line: str) -> str:
    return hashlib.sha1(f"{heading}\n{first_line}".encode("utf-8")).hexdigest()[:8]


def parse(text: str, where: str) -> list:
    """Split a feedback markdown file into entries."""
    entries, cur = [], None
    for line in text.splitlines():
        m = _HEAD.match(line)
        if m:
            if cur:
                entries.append(cur)
            d, project, rest = m.groups()
            kind = rest.split(SEP, 1)[0].strip()
            cur = {"date": d, "project": project.strip(), "type": kind, "heading": line,
                   "where": where, "body": [], "resolution": [], "engine_notes": [],
                   "resolved_in_heading": bool(re.search(r"RESOLVED|RETRACTED", rest))}
        elif cur is not None:
            if _RESOLVED_NOTE.match(line) or (cur["resolution"] and line.startswith(">")):
                cur["resolution"].append(line.lstrip("> ").rstrip())
            elif _ENGINE_NOTE.match(line):
                cur["engine_notes"].append(line.strip())
            elif line.strip() and line.strip() != "---":
                cur["body"].append(line)
    if cur:
        entries.append(cur)
    out = []
    for e in entries:
        first = e["body"][0] if e["body"] else ""
        status = ("resolved" if e["resolved_in_heading"] or e["resolution"]
                  else "triaged" if where == "archive" else "open")
        out.append({
            "id": _entry_id(e["heading"], first),
            "date": e["date"], "project": e["project"], "type": e["type"],
            "status": status, "where": where,
            "summary": first[:240],
            **({"resolution": " ".join(e["resolution"])[:600]} if e["resolution"] else {}),
            # Full text: these are what the engine session asks or tells this session about the entry.
            **({"engine_notes": e["engine_notes"]} if e["engine_notes"] else {}),
        })
    return out


def engine_requests(text: str, project: Optional[str]) -> dict:
    """The inbox status block (between the engine-status markers): the newest-build line, and the numbered
    "What the engine owner needs" list for `project` (its **<project>:** section), or every section."""
    a, b = text.find(_STATUS_START), text.find(_STATUS_END)
    if a < 0 or b < a:
        return {}
    block = text[a + len(_STATUS_START):b]
    out = {}
    m = re.search(r"^\*\*Newest promoted build:.*$", block, re.M)
    if m:
        out["newest_build"] = m.group(0).strip()
    sections, name = {}, None
    for line in block.splitlines():
        h = re.match(r"^\*\*(.+?):\*\*\s*$", line.strip())
        if h:
            name = h.group(1).strip()
            sections[name] = []
        elif name and line.strip() and not line.startswith("#"):
            if re.match(r"^\d+\.\s", line.strip()) or not sections[name]:
                sections[name].append(line.strip())
            else:                                   # a wrapped continuation of the previous item
                sections[name][-1] += " " + line.strip()
    if project:
        sections = {k: v for k, v in sections.items() if k.lower() == project.lower()}
    if sections:
        out["requests"] = sections
    return out


def status(engine_home: Path, project: Optional[str] = None, include_all: bool = False) -> dict:
    """Entries for `project` (case-insensitive) from inbox + archive, newest first."""
    items = []
    for where, p in (("inbox", inbox_path(engine_home)), ("archive", archive_path(engine_home))):
        if p.is_file():
            items += parse(p.read_text(encoding="utf-8"), where)
    if project and not include_all:
        items = [i for i in items if i["project"].lower() == project.lower()]
    items.sort(key=lambda i: i["date"], reverse=True)
    counts = {s: sum(1 for i in items if i["status"] == s) for s in ("open", "triaged", "resolved")}
    out = {"project": project, "counts": counts}
    ip = inbox_path(engine_home)
    if ip.is_file():   # what the engine session needs from this session: answer these first
        req = engine_requests(ip.read_text(encoding="utf-8"), None if include_all else project)
        if req:
            out["engine_status"] = req
    out["entries"] = items
    return out


def append(engine_home: Path, project: str, kind: str, text: str,
           today: Optional[date] = None) -> dict:
    """Append one entry to the inbox. Returns it (with the id status() will report)."""
    kind = kind.strip().lower()
    if kind not in TYPES:
        raise ValueError(f"type must be one of {', '.join(TYPES)}")
    # One paragraph: the format is heading + body lines; a stray '## ' line would split it.
    body = " ".join(line.strip() for line in text.strip().splitlines() if line.strip())
    if not body:
        raise ValueError("feedback text is empty")
    project = (project or "unknown").replace(SEP, " - ").strip() or "unknown"
    heading = f"## {(today or date.today()).isoformat()}{SEP}{project}{SEP}{kind}"
    p = inbox_path(engine_home)
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a", encoding="utf-8") as f:
        f.write(f"{heading}\n{body}\n\n")
    return {"id": _entry_id(heading, body), "heading": heading, "inbox": str(p)}
