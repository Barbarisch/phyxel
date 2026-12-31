"""Cold-start acceptance runner: prove a player-facing route through REAL UI / input only.

Feedback EndarSpire2 2026-12-31: checking a route by firing triggers, starting dialogue or giving items through the
API proved the state could be set, not that a player could reach it. A scenario here may only (1) click / hover UI
widgets, (2) inject input, (3) wait or assert on READ-ONLY state (GET routes) and on the game's event stream, and (4)
take named screenshots. Anything else is a forbidden step: it is recorded and fails the run. The run can begin with a
cold restart at the project's configured start scene, and writes one pass/fail artifact (result.json: steps, raw
responses, the event transcript, screenshot paths) for CI and for human visual review.

Scenario JSON:
  {"name": "opening_route", "restart": true, "ready_timeout": 300,
   "steps": [
     {"click":  {"screen": "main_menu", "id": "new_game"}},           # or {"x": .., "y": ..}
     {"hover":  {"screen": "hud_dialogue", "x": 788, "y": 857}},
     {"input":  {"keys": ["1"]}},                                       # body of POST /api/input/inject, as is
     {"wait":   {"get": "/api/dialogue/state", "path": "state", "equals": "choice_selection", "timeout": 10}},
     {"assert": {"get": "/api/inventory", "path": "selected_slot", "equals": 0}},
     {"events": {"types": ["dialogue_started", "dialogue_ended"], "ordered": true, "timeout": 10}},
     {"screenshot": "after_dialogue"},
     {"sleep": 1.0}
   ]}
Predicates on `path` (dots, list indices: "choices.0.text"): equals, not_equals, contains, gte, lte, len, exists.

CLI (CI): python scripts/mcp/acceptance_runner.py scenario.json --url http://127.0.0.1:8120 [--out DIR]
          [--launch EXE ARG ...]   # cold start: launch the game (e.g. a packaged game with --test), run, stop it
Exit code 0 = pass, 1 = fail.
"""
from __future__ import annotations

import asyncio
import json
import shutil
import time
from datetime import datetime
from pathlib import Path
from typing import Any, Awaitable, Callable

ALLOWED = ("click", "hover", "input", "wait", "assert", "events", "screenshot", "sleep")
_MISSING = object()


def get_path(data: Any, path: str | None) -> Any:
    """Dotted path into JSON ("a.b.0.c"); _MISSING when absent."""
    if not path:
        return data
    cur = data
    for part in path.split("."):
        if isinstance(cur, dict) and part in cur:
            cur = cur[part]
        elif isinstance(cur, list) and part.lstrip("-").isdigit() and -len(cur) <= int(part) < len(cur):
            cur = cur[int(part)]
        else:
            return _MISSING
    return cur


def check(value: Any, spec: dict) -> tuple[bool, str]:
    """Apply the step's predicate to `value`. With no predicate, the value must exist."""
    if "exists" in spec:
        ok = (value is not _MISSING) == bool(spec["exists"])
        return ok, f"exists={value is not _MISSING}"
    if value is _MISSING:
        return False, f"path '{spec.get('path')}' not in the response"
    if "equals" in spec:
        return value == spec["equals"], f"{value!r} == {spec['equals']!r}"
    if "not_equals" in spec:
        return value != spec["not_equals"], f"{value!r} != {spec['not_equals']!r}"
    if "contains" in spec:
        try:
            return spec["contains"] in value, f"{spec['contains']!r} in {str(value)[:120]!r}"
        except TypeError:
            return False, f"{value!r} cannot contain anything"
    if "gte" in spec or "lte" in spec:
        try:
            v = float(value)
        except (TypeError, ValueError):
            return False, f"{value!r} is not a number"
        ok = ("gte" not in spec or v >= float(spec["gte"])) and ("lte" not in spec or v <= float(spec["lte"]))
        return ok, f"{v} within [{spec.get('gte', '-inf')}, {spec.get('lte', 'inf')}]"
    if "len" in spec:
        try:
            return len(value) == int(spec["len"]), f"len {len(value)} == {spec['len']}"
        except TypeError:
            return False, f"{value!r} has no length"
    return True, "exists"


def _short(obj: Any, n: int = 2000) -> Any:
    text = json.dumps(obj, default=str)
    return obj if len(text) <= n else text[:n] + "...(truncated)"


class Runner:
    """get(path, params) / post(path, body) talk to the engine; restart() cold-restarts it (None = not available)."""

    def __init__(self, get: Callable[[str, dict | None], Awaitable[dict]],
                 post: Callable[[str, dict], Awaitable[dict]],
                 restart: Callable[[], Awaitable[dict]] | None, out_dir: Path):
        self.get, self.post, self.restart, self.out_dir = get, post, restart, Path(out_dir)
        self.cursor = 0
        self.events: list[dict] = []   # every event seen since the run began, in order

    async def _pull_events(self) -> None:
        r = await self.get("/api/events", {"since": str(self.cursor)})
        for e in r.get("events", []) or []:
            self.events.append(e)
        if isinstance(r.get("cursor"), int):
            self.cursor = r["cursor"]

    async def wait_ready(self, timeout: float) -> tuple[bool, dict]:
        """Engine answers, no game-definition load is running, the game loop is taking commands."""
        end, last = time.monotonic() + timeout, {}
        while time.monotonic() < end:
            try:
                last = await self.get("/api/status", None)
                load = last.get("load") or {}
                loop = last.get("game_loop") or {}
                if last.get("status") == "ok" and not load.get("active") and loop.get("responsive", True):
                    return True, last
            except Exception as e:  # not up yet
                last = {"error": str(e)}
            await asyncio.sleep(1.0)
        return False, last

    async def _poll(self, step: dict, timeout: float) -> tuple[bool, str, Any]:
        end, detail, raw = time.monotonic() + timeout, "", None
        while True:
            raw = await self.get(step["get"], step.get("params"))
            ok, detail = check(get_path(raw, step.get("path")), step)
            if ok or time.monotonic() >= end:
                return ok, detail, raw
            await asyncio.sleep(0.25)

    async def run_step(self, i: int, step: dict) -> dict:
        kinds = [k for k in step if k not in ("name", "note")]
        rec: dict = {"index": i, "name": step.get("name") or f"step_{i}", "t": round(time.monotonic() - self.t0, 3)}
        if len(kinds) != 1:
            rec.update(ok=False, kind="invalid", reason=f"a step needs exactly one action, got {kinds}")
            return rec
        kind = kinds[0]
        arg = step[kind]
        rec["kind"] = kind
        if kind not in ALLOWED:
            rec.update(ok=False, forbidden=True, request=_short(arg),
                       reason=(f"'{kind}' is not a player route: a scenario may only use {', '.join(ALLOWED)} "
                               "(direct state changes - triggers, dialogue starts, item gives - prove nothing "
                               "about playability)"))
            return rec
        try:
            if kind == "click" or kind == "hover":
                r = await self.post(f"/api/ui/{kind}", arg)
                ok = bool(r.get("success")) and (kind == "hover" or r.get("consumed", True) is not False)
                rec.update(ok=ok, request=arg, response=_short(r),
                           reason=None if ok else f"the {kind} did not land on a widget")
            elif kind == "input":
                r = await self.post("/api/input/inject", arg)
                ok = "error" not in r and r.get("success", True) is not False
                rec.update(ok=ok, request=arg, response=_short(r), reason=None if ok else "input refused")
            elif kind in ("wait", "assert"):
                if not str(arg.get("get", "")).startswith("/api/"):
                    rec.update(ok=False, reason="wait/assert needs a GET route in 'get' (e.g. /api/dialogue/state)")
                else:
                    ok, detail, raw = await self._poll(arg, float(arg.get("timeout", 10)) if kind == "wait" else 0.0)
                    rec.update(ok=ok, request=arg, detail=detail, response=_short(raw),
                               reason=None if ok else f"{'timed out: ' if kind == 'wait' else ''}{detail}")
            elif kind == "events":
                want = list(arg.get("types", []))
                ordered = bool(arg.get("ordered", True))
                end = time.monotonic() + float(arg.get("timeout", 10))
                start = int(arg.get("from_index", self._events_mark))
                while True:
                    await self._pull_events()
                    seen = [e.get("type") for e in self.events[start:]]
                    if ordered:
                        k = 0
                        for t in seen:
                            if k < len(want) and t == want[k]:
                                k += 1
                        ok = k == len(want)
                        missing = want[k:]
                    else:
                        missing = [t for t in want if t not in seen]
                        ok = not missing
                    if ok or time.monotonic() >= end:
                        break
                    await asyncio.sleep(0.25)
                self._events_mark = len(self.events)
                rec.update(ok=ok, request=arg, seen=seen[-40:],
                           reason=None if ok else f"missing {'in order ' if ordered else ''}{missing}")
            elif kind == "screenshot":
                r = await self.get("/api/screenshot", None)
                src = r.get("path")
                ok = bool(r.get("success")) and src
                dst = None
                if ok:
                    dst = self.out_dir / f"{i:02d}_{arg}.png"
                    try:
                        shutil.copyfile(src, dst)
                    except OSError:
                        dst = Path(src)
                rec.update(ok=bool(ok), screenshot=str(dst) if dst else None,
                           reason=None if ok else f"screenshot failed: {_short(r, 300)}")
            elif kind == "sleep":
                await asyncio.sleep(float(arg))
                rec["ok"] = True
        except Exception as e:
            rec.update(ok=False, reason=f"{type(e).__name__}: {e}")
        return rec

    async def run(self, scenario: dict) -> dict:
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self.t0 = time.monotonic()
        self._events_mark = 0
        result: dict = {"name": scenario.get("name", "scenario"), "started": datetime.now().isoformat(timespec="seconds"),
                        "steps": [], "forbidden": []}
        if scenario.get("restart", True):
            if self.restart is None:
                result.update(passed=False, failure="restart requested but this runner cannot restart the engine "
                                                    "(CLI: pass --launch, or set \"restart\": false)")
                return self._finish(result)
            r = await self.restart()
            result["restart"] = _short(r, 600)
            if isinstance(r, dict) and r.get("success") is False:
                result.update(passed=False, failure=f"restart failed: {_short(r, 300)}")
                return self._finish(result)
        ok, status = await self.wait_ready(float(scenario.get("ready_timeout", 300)))
        result["ready_after_s"] = round(time.monotonic() - self.t0, 1)
        if not ok:
            result.update(passed=False, failure=f"engine not ready: {_short(status, 400)}")
            return self._finish(result)
        await self._pull_events()   # everything from the boot is part of the transcript
        steps = scenario.get("steps") or []
        failure = None
        for i, step in enumerate(steps):
            rec = await self.run_step(i, step)
            result["steps"].append(rec)
            if rec.get("forbidden"):
                result["forbidden"].append(rec["name"])
            if not rec.get("ok"):
                failure = failure or f"step {i} ({rec['name']}, {rec.get('kind')}): {rec.get('reason')}"
                if not scenario.get("continue_on_failure"):
                    break
        try:
            await self._pull_events()
        except Exception:
            pass
        result.update(passed=failure is None and not result["forbidden"], failure=failure)
        return self._finish(result)

    def _finish(self, result: dict) -> dict:
        result["duration_s"] = round(time.monotonic() - self.t0, 1)
        result["events"] = self.events
        result["screenshots"] = [s["screenshot"] for s in result.get("steps", []) if s.get("screenshot")]
        path = self.out_dir / "result.json"
        path.write_text(json.dumps(result, indent=1, default=str), encoding="utf-8")
        result["artifact"] = str(path)
        return result


def default_out_dir(base: Path, name: str) -> Path:
    safe = "".join(c if c.isalnum() or c in "-_" else "_" for c in name) or "scenario"
    return Path(base) / "acceptance" / f"{safe}-{datetime.now().strftime('%Y%m%d-%H%M%S')}"


def summary(result: dict) -> dict:
    """The tool / CLI answer: the verdict and where to look, not the whole transcript."""
    return {"passed": result.get("passed"), "failure": result.get("failure"), "forbidden": result.get("forbidden"),
            "steps_run": len(result.get("steps", [])), "events_seen": len(result.get("events", [])),
            "ready_after_s": result.get("ready_after_s"), "duration_s": result.get("duration_s"),
            "screenshots": result.get("screenshots"), "artifact": result.get("artifact")}


def _cli() -> int:
    import argparse
    import subprocess
    import sys
    import urllib.request

    ap = argparse.ArgumentParser(description="Run a player-route acceptance scenario against a Phyxel engine.")
    ap.add_argument("scenario")
    ap.add_argument("--url", default="http://127.0.0.1:8090")
    ap.add_argument("--out", default=None)
    ap.add_argument("--launch", nargs=argparse.REMAINDER, help="launch this command for a cold start, stop it after")
    a = ap.parse_args()
    scenario = json.loads(Path(a.scenario).read_text(encoding="utf-8-sig"))
    base = a.url.rstrip("/")

    def _req(method: str, path: str, body: dict | None, params: dict | None) -> dict:
        url = base + path
        if params:
            url += "?" + "&".join(f"{k}={v}" for k, v in params.items())
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                return json.loads(r.read().decode("utf-8") or "{}")
        except urllib.error.HTTPError as e:
            try:
                return json.loads(e.read().decode("utf-8"))
            except Exception:
                return {"error": f"HTTP {e.code}"}

    async def get(path, params):
        return await asyncio.to_thread(_req, "GET", path, None, params)

    async def post(path, body):
        return await asyncio.to_thread(_req, "POST", path, body, None)

    proc = None

    async def restart():
        nonlocal proc
        proc = subprocess.Popen(a.launch)
        return {"success": True, "pid": proc.pid}

    out = Path(a.out) if a.out else default_out_dir(Path.cwd(), scenario.get("name", "scenario"))
    try:
        res = asyncio.run(Runner(get, post, restart if a.launch else None, out).run(scenario))
    finally:
        if proc and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=15)
            except Exception:
                proc.kill()
    print(json.dumps(summary(res), indent=1))
    return 0 if res.get("passed") else 1


if __name__ == "__main__":
    raise SystemExit(_cli())
