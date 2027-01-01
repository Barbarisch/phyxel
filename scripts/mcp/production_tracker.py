"""Production-tracker ops backing the `production` MCP tool.

Reads/updates a project's `.phyxel/production.json` (the game-production milestone tracker;
design: docs/game-production/README.md, schema: docs/game-production/milestone-schema.md). Pure
file operations — production.json is just a project file, so no engine is required. The digest
format mirrors the `phyxel status` CLI (tools/phyxel-cli/phyxel_cli/status.py); keep the two
consistent. ASCII-only output (flows through MCP / arbitrary consoles).
"""
from __future__ import annotations

import json
import threading
from pathlib import Path

_LEVELS = {"L0": 0, "L1": 1, "L2": 2, "L3": 3, "L4": 4}
STATUSES = ("todo", "in_progress", "done", "n/a", "blocked", "stale")
FEELS = ("n/a", "pending", "passed")
STAGES = ("concept", "vertical_slice", "feature_complete", "content_complete", "shippable")
OPS = ("status", "report", "set", "validate", "sweep",
       "add_milestone", "remove_milestone", "advance_stage")


# Every load-modify-save of production.json holds this lock. Concurrent production calls in one MCP session (a
# runtime validation running in a worker thread while another call sets a milestone) each saved the whole file they
# had read, so the last writer dropped the others' changes (EndarSpire2 2027-01-01: main_menu and credits vanished).
LOCK = threading.RLock()


def _path(project_dir) -> Path:
    return Path(project_dir) / ".phyxel" / "production.json"


def load(project_dir) -> dict:
    p = _path(project_dir)
    if not p.is_file():
        raise FileNotFoundError(
            f"no production tracker at {p} — scaffold one with `phyxel new/link --genre <g>`")
    return json.loads(p.read_text(encoding="utf-8"))


def save(project_dir, data: dict) -> None:
    p = _path(project_dir)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def _now_iso() -> str:
    from datetime import datetime, timezone
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat()


def _stamp(project_dir, m: dict, milestone: str) -> None:
    """Durability (§8): record when + against-what a milestone was validated, so a later input
    change can flip it stale on the next sweep."""
    import production_validators as pv
    m["validatedAt"] = _now_iso()
    m["hash"] = pv.input_digest(project_dir, milestone)


def apply_validation(project_dir, m: dict, milestone: str, v: dict) -> bool:
    """Write one validator result (static or runtime) into milestone `m`. A failed result changes nothing.
    A passing one raises `validated` (never lowers it), records evidence, re-stamps the input hash, and moves
    the status: done when the required depth is reached (+feel ok), else in_progress. A STALE milestone that
    re-validates is treated like todo/in_progress (feedback 2026-12-19: it stayed stale after a passing
    runtime re-validation). blocked and n/a are never moved. Returns True when it applied."""
    if not v.get("ok"):
        return False
    if _lvl(v.get("reached")) > _lvl(m.get("validated", "L0")):
        m["validated"] = v["reached"]
    m["evidence"] = v.get("evidence", m.get("evidence"))
    status = m.get("status")
    if status in ("todo", "in_progress", "stale"):
        if _lvl(m.get("validated")) >= _lvl(m.get("required", "L1")) and _feel_ok(m):
            m["status"] = "done"
        else:
            m["status"] = "in_progress"
        if str(m.get("note", "")).startswith("stale"):
            m.pop("note", None)
    _stamp(project_dir, m, milestone)
    return True


def _lvl(x) -> int:
    return _LEVELS.get(str(x), 0)


def _feel_ok(m: dict) -> bool:
    return m.get("feel", "n/a") in ("n/a", "passed")


def is_complete(m: dict) -> bool:
    return (m.get("status") == "done"
            and _lvl(m.get("validated")) >= _lvl(m.get("required"))
            and _feel_ok(m))


def _counts(m: dict) -> bool:
    return not m.get("optional") and m.get("status") != "n/a"


def summarize(prod: dict) -> dict:
    ms: dict = prod.get("milestones", {})
    required = [(n, m) for n, m in ms.items() if _counts(m)]
    total = len(required)
    done = [n for n, m in required if is_complete(m)]
    stale = [n for n, m in ms.items() if m.get("status") == "stale"]
    blocked = [n for n, m in ms.items() if m.get("status") == "blocked"]
    nxt = [(n, m) for n, m in required
           if not is_complete(m) and m.get("status") not in ("stale", "blocked")]
    nxt.sort(key=lambda it: 0 if it[1].get("status") == "in_progress" else 1)
    oc_todo = [n for n, m in ms.items()
               if m.get("ordering_critical") and m.get("status") == "todo"]
    pct = int(round(100 * len(done) / total)) if total else 0
    return {"stage": prod.get("stage", "concept"), "genres": prod.get("genres", []),
            "focus": (prod.get("focus") or "").strip(), "total": total, "done": done,
            "stale": stale, "blocked": blocked, "next": nxt,
            "ordering_critical_todo": oc_todo, "pct": pct}


def format_digest(project_name: str, prod: dict) -> str:
    s = summarize(prod)
    genres = ", ".join(s["genres"]) if s["genres"] else "core"
    lines = [f"[phyxel] {project_name} ({genres}) - stage: {s['stage']} - "
             f"{len(s['done'])}/{s['total']} milestones ({s['pct']}%)"]
    if s["done"]:
        lines.append("  DONE:  " + ", ".join(s["done"][:8]) + ("..." if len(s["done"]) > 8 else ""))
    if s["next"]:
        lines.append("  NEXT:  " + "; ".join(
            f"{n} ({m.get('status', 'todo')}, {m.get('validated', 'L0')}->{m.get('required', 'L1')})"
            for n, m in s["next"][:4]))
    if s["stale"]:
        lines.append(f"  (!) STALE (re-validate): {', '.join(s['stale'])}")
    if s["blocked"]:
        lines.append(f"  (!) BLOCKED: {', '.join(s['blocked'])}")
    if s["ordering_critical_todo"]:
        lines.append("  (!) ORDERING-CRITICAL not started (un-retrofittable): "
                     + ", ".join(s["ordering_critical_todo"]))
    if s["focus"]:
        lines.append(f"  FOCUS: {s['focus']}")
    return "\n".join(lines)


# --- ops -------------------------------------------------------------------------------------

def _digest(project_dir, prod) -> str:
    return format_digest(Path(project_dir).name, prod)


def op_status(project_dir, prod) -> dict:
    return {"ok": True, "digest": _digest(project_dir, prod), "summary": summarize(prod)}


def op_report(project_dir, prod) -> dict:
    s = summarize(prod)
    ms: dict = prod.get("milestones", {})
    ledger = []
    for n, m in ms.items():
        ledger.append({
            "milestone": n, "status": m.get("status", "todo"),
            "required": m.get("required", "L1"), "validated": m.get("validated", "L0"),
            "feel": m.get("feel"), "complete": is_complete(m),
            "optional": bool(m.get("optional")),
            "content": m.get("content"), "note": m.get("note"), "reason": m.get("reason"),
        })
    incomplete_required = [row["milestone"] for row in ledger
                           if not row["complete"] and not row["optional"]
                           and row["status"] != "n/a"]
    return {"ok": True, "name": Path(project_dir).name, "stage": s["stage"],
            "genres": s["genres"], "focus": s["focus"], "pct_complete": s["pct"],
            "complete": len(s["done"]), "total_required": s["total"],
            "stale": s["stale"], "blocked": s["blocked"],
            "incomplete_required": incomplete_required, "ledger": ledger,
            "digest": _digest(project_dir, prod)}


def op_set(project_dir, prod, a: dict) -> dict:
    ms: dict = prod.setdefault("milestones", {})
    changed = []
    if a.get("focus") is not None:
        prod["focus"] = a["focus"]; changed.append("focus")
    if a.get("stage") is not None:
        if a["stage"] not in STAGES:
            raise ValueError(f"unknown stage '{a['stage']}'. valid: {', '.join(STAGES)}")
        prod["stage"] = a["stage"]; changed.append(f"stage={a['stage']}")
    mname = a.get("milestone")
    if mname is not None:
        if mname not in ms:
            raise ValueError(f"unknown milestone '{mname}' — use op=add_milestone to create it")
        m = ms[mname]
        if a.get("status") is not None:
            if a["status"] not in STATUSES:
                raise ValueError(f"invalid status '{a['status']}'. valid: {', '.join(STATUSES)}")
            m["status"] = a["status"]
        if a.get("validated") is not None:
            if a["validated"] not in _LEVELS:
                raise ValueError(f"invalid validated '{a['validated']}'. valid: L0..L4")
            m["validated"] = a["validated"]
        if a.get("feel") is not None:
            if a["feel"] not in FEELS:
                raise ValueError(f"invalid feel '{a['feel']}'. valid: {', '.join(FEELS)}")
            m["feel"] = a["feel"]
        if a.get("note") is not None:
            m["note"] = a["note"]
        if a.get("reason") is not None:
            m["reason"] = a["reason"]
        if a.get("evidence") is not None:
            m["evidence"] = a["evidence"]
        if m.get("status") == "n/a" and not m.get("reason"):
            return {"ok": False,
                    "error": f"milestone '{mname}' set to n/a but has no 'reason' — pass reason=..."}
        # Durability: stamp when a milestone is (re)validated or marked done, so later input
        # changes can flip it stale on the next sweep.
        if a.get("validated") is not None or m.get("status") == "done":
            _stamp(project_dir, m, mname)
        changed.append(mname)
    if not changed:
        return {"ok": False, "error": "nothing to set — pass milestone (+status/validated/feel/...), "
                                      "focus, and/or stage"}
    save(project_dir, prod)
    return {"ok": True, "changed": changed, "digest": _digest(project_dir, prod)}


def op_add_milestone(project_dir, prod, a: dict) -> dict:
    name = a.get("milestone") or a.get("name")
    if not name:
        raise ValueError("op=add_milestone needs 'milestone' (the name)")
    ms: dict = prod.setdefault("milestones", {})
    if name in ms:
        raise ValueError(f"milestone '{name}' already exists — use op=set")
    req = a.get("required", "L1")
    if req not in _LEVELS:
        raise ValueError(f"invalid required '{req}'. valid: L0..L4")
    entry = {"status": "todo", "required": req, "validated": "L0"}
    if a.get("feel") is not None:
        entry["feel"] = a["feel"]
    if a.get("note") is not None:
        entry["note"] = a["note"]
    if a.get("optional"):
        entry["optional"] = True
    ms[name] = entry
    save(project_dir, prod)
    return {"ok": True, "added": name, "digest": _digest(project_dir, prod)}


def op_remove_milestone(project_dir, prod, a: dict) -> dict:
    name = a.get("milestone") or a.get("name")
    ms: dict = prod.get("milestones", {})
    if not name or name not in ms:
        raise ValueError(f"unknown milestone '{name}'")
    del ms[name]
    save(project_dir, prod)
    return {"ok": True, "removed": name, "digest": _digest(project_dir, prod)}


def op_advance_stage(project_dir, prod, a: dict) -> dict:
    cur = prod.get("stage", "concept")
    idx = STAGES.index(cur) if cur in STAGES else 0
    target = a.get("stage") or (STAGES[idx + 1] if idx + 1 < len(STAGES) else cur)
    if target not in STAGES:
        raise ValueError(f"unknown stage '{target}'. valid: {', '.join(STAGES)}")
    s = summarize(prod)
    # Readiness note (advisory — not a hard gate; the human/agent decides).
    incomplete = [n for n, m in s["next"]]
    prod["stage"] = target
    save(project_dir, prod)
    return {"ok": True, "stage": target,
            "readiness_note": (f"advanced to '{target}'. {len(s['done'])}/{s['total']} required "
                               f"milestones complete; still open: "
                               f"{', '.join(incomplete[:6]) or '(none)'}"),
            "digest": _digest(project_dir, prod)}


def op_validate(project_dir, prod, a: dict) -> dict:
    """Run static (L1/L2) validators and write results back. With a milestone, validate just that
    one; without, validate every tracked milestone that has a static validator. Writes `validated`
    (never downgrading a manually-higher level) + `evidence`, and advances status: done when a
    milestone reaches its required depth (+feel ok), else in_progress. L3/L4 stay for runtime phases."""
    import production_validators as pv
    ms: dict = prod.get("milestones", {})
    if a.get("milestone"):
        if a["milestone"] not in ms:
            raise ValueError(f"unknown milestone '{a['milestone']}'")
        targets = [a["milestone"]]
    else:
        targets = [n for n in ms if pv.has_validator(n)]
    results, changed = [], []
    for name in targets:
        v = pv.validate(project_dir, name)
        results.append(v)
        m = ms.get(name)
        if m is None or not v.get("static"):
            continue
        if apply_validation(project_dir, m, name, v):
            changed.append(name)
    save(project_dir, prod)
    return {"ok": True, "validated": changed, "results": results,
            "digest": _digest(project_dir, prod)}


def op_sweep(project_dir, prod, a: dict) -> dict:
    """Durability/regression (§8): for every DONE milestone with a recorded input `hash`, recompute
    it. If the inputs changed since validation: re-run the static validator — if it still confirms
    the recorded `validated` level, self-heal (refresh hash + validatedAt, stays done); otherwise
    flip the milestone to `stale` (its validation is perishable and can't be re-confirmed statically —
    needs a re-validate / runtime re-check). Surfaces regressions the moment work touches a milestone's
    inputs. Milestones without a stored hash (never validated through the tool) are skipped."""
    import production_validators as pv
    ms: dict = prod.get("milestones", {})
    checked, stale, refreshed = 0, [], []
    for name, m in ms.items():
        if m.get("status") != "done" or not m.get("hash"):
            continue
        checked += 1
        current = pv.input_digest(project_dir, name)
        if current == m["hash"]:
            continue  # inputs unchanged — still valid
        if pv.has_validator(name):
            v = pv.validate(project_dir, name)
            if v.get("ok") and _lvl(v["reached"]) >= _lvl(m.get("validated", "L0")):
                m["hash"] = current
                m["validatedAt"] = _now_iso()
                refreshed.append(name)
                continue
        m["status"] = "stale"
        m["note"] = "stale: validation inputs changed since validatedAt — re-validate"
        stale.append(name)
    save(project_dir, prod)
    return {"ok": True, "checked": checked, "stale": stale, "refreshed": refreshed,
            "digest": _digest(project_dir, prod)}


_HANDLERS = {
    "status": op_status, "report": op_report,
    "set": op_set, "validate": op_validate, "sweep": op_sweep,
    "add_milestone": op_add_milestone, "remove_milestone": op_remove_milestone,
    "advance_stage": op_advance_stage,
}


def handle(op: str, project_dir, args: dict) -> dict:
    """Dispatch one production op. Raises FileNotFoundError/ValueError on bad input."""
    if op not in _HANDLERS:
        raise ValueError(f"unknown op '{op}'. valid: {', '.join(OPS)}")
    with LOCK:
        prod = load(project_dir)
        fn = _HANDLERS[op]
        # status/report take (project_dir, prod); mutating ops take (project_dir, prod, args).
        if op in ("status", "report"):
            return fn(project_dir, prod)
        return fn(project_dir, prod, args)
