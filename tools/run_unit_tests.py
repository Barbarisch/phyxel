#!/usr/bin/env python3
"""Parallel, tiered runner for phyxel_tests.exe (the C++ unit suite).

Why this exists (measured 2026-12-15, Release, 32 cores): the suite is 4,509 tests and
8,255 CPU-seconds. 4,234 of them take 108 s in total; 275 world-scale tests (water
containment, body rest, the mesher, MatSim, ...) take the other 99%. Run serially in
Debug that is several hours. This runner:

  * splits the suite into a FAST tier and a SLOW tier using tests/test_timings.json
    (measured per-test seconds; anything >= the threshold there is slow);
  * runs every tier in parallel across the machine's cores, longest work first; slow tests
    get one process each, so the wall time is bounded by the single longest test;
  * always runs from the repo root (tests load resources/ by relative path) and puts the
    Python 3.12 runtime (python312.dll) on PATH;
  * gives every test process its own TEMP/TMP folder: 13 test files use fixed names under
    temp_directory_path() (e.g. phyxel_ambience_test), which were safe serially but let
    parallel processes delete each other's files (AmbienceDirectorPcmTest flaked and hung);
  * detects crashes and hangs per test (from gtest's own [ RUN ] lines), records them, and
    requeues the rest of the batch, so one crash never hides other results;
  * re-runs each failure alone; a test that fails in its batch but passes alone is reported
    as LOAD/ORDER-DEPENDENT (it asserts wall-clock cost, or another test in its batch leaks
    state into it), never as a silent pass.

Usage:
  python tools/run_unit_tests.py                       # fast tier (~1 min)
  python tools/run_unit_tests.py --tier slow           # slow tier (~10 min on 32 cores)
  python tools/run_unit_tests.py --tier all --record-timings
  python tools/run_unit_tests.py --config Debug        # Debug build (see below)
  python tools/run_unit_tests.py --filter "WaterSkin*"  # any gtest positive pattern(s)

Release is the default. Debug is NOT a cheaper way to get the same answer: anything that
bakes hydrology or meshes generated terrain runs hundreds of times slower unoptimised
(VoxFoundRoadGrade.G3 is <1 s in Release and >13 min in Debug), so a Debug fast tier only
makes sense with --filter.

Exit code 0 only when nothing failed, crashed or hung (timing-sensitive tests pass, but
are listed; --strict makes them fail).
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import fnmatch
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TIMINGS = ROOT / "tests" / "test_timings.json"
MAX_FILTER_CHARS = 24000  # Windows command lines stop at 32,767 characters

RE_RUN = re.compile(r"\[ RUN      \] (\S+)")
RE_OK = re.compile(r"\[       OK \] (\S+) \((\d+) ms\)")
RE_FAIL = re.compile(r"\[  FAILED  \] (\S+) \((\d+) ms\)")
RE_SKIP = re.compile(r"\[  SKIPPED \] (\S+) \((\d+) ms\)")


# ---------------------------------------------------------------- environment

def find_python_dll_dir() -> str | None:
    """The folder holding python312.dll: already on PATH, or the uv-managed install."""
    for d in os.environ.get("PATH", "").split(os.pathsep):
        if d and os.path.isfile(os.path.join(d, "python312.dll")):
            return None  # already reachable
    appdata = os.environ.get("APPDATA", "")
    for d in sorted(glob.glob(os.path.join(appdata, "uv", "python", "cpython-3.12*")), reverse=True):
        if os.path.isfile(os.path.join(d, "python312.dll")):
            return d
    return None


def test_env() -> dict:
    env = dict(os.environ)
    d = find_python_dll_dir()
    if d:
        env["PATH"] = d + os.pathsep + env.get("PATH", "")
    env.pop("GTEST_TOTAL_SHARDS", None)
    env.pop("GTEST_SHARD_INDEX", None)
    env.pop("GTEST_FILTER", None)
    return env


def exe_for(config: str) -> Path:
    return ROOT / "build" / "tests" / config / "phyxel_tests.exe"


def newest_source_mtime() -> float:
    newest = 0.0
    for top in ("engine", "tests"):
        for dp, _, files in os.walk(ROOT / top):
            for f in files:
                if f.endswith((".cpp", ".h", ".hpp", ".inl")):
                    newest = max(newest, os.path.getmtime(os.path.join(dp, f)))
    return newest


# ---------------------------------------------------------------- test listing

def list_tests(exe: Path, env: dict) -> list[str]:
    out = subprocess.run([str(exe), "--gtest_list_tests"], cwd=ROOT, env=env,
                         capture_output=True, text=True, errors="replace", timeout=300)
    if out.returncode != 0:
        sys.exit(f"--gtest_list_tests failed (exit {out.returncode:#x}). "
                 f"Missing DLL? stderr:\n{out.stderr[-2000:]}")
    names, suite = [], None
    for line in out.stdout.splitlines():
        if not line.strip():
            continue
        if not line.startswith(" "):
            suite = line.split("#")[0].strip()
            if not suite.endswith("."):
                suite = None  # log noise before the listing
            continue
        if suite is None:
            continue
        test = line.split("#")[0].strip()
        full = suite + test
        if "DISABLED_" in full:
            continue
        names.append(full)
    return names


def load_timings() -> tuple[dict[str, float], float]:
    if not TIMINGS.exists():
        return {}, 1.0
    j = json.loads(TIMINGS.read_text(encoding="utf-8"))
    return {k: float(v) for k, v in j.get("tests", {}).items()}, float(j.get("threshold_s", 1.0))


# ---------------------------------------------------------------- running

@dataclass
class Result:
    name: str
    status: str            # passed | failed | skipped | crashed | timeout | timing_sensitive
    seconds: float = 0.0
    log: str = ""


@dataclass
class Item:
    names: list[str]
    config: str
    estimate: float
    label: str = ""
    timeout: float = 1800.0
    results: dict[str, Result] = field(default_factory=dict)


def gtest_filter(names: list[str]) -> str:
    # '-' would start gtest's negative section; '?' matches any one character.
    return ":".join(n.replace("-", "?") for n in names)


def chunk_names(names: list[str], n_chunks: int) -> list[list[str]]:
    chunks: list[list[str]] = [[] for _ in range(max(1, n_chunks))]
    for i, n in enumerate(names):
        chunks[i % len(chunks)].append(n)
    out = []
    for c in chunks:  # honour the command-line limit
        cur, size = [], 0
        for n in c:
            if cur and size + len(n) + 1 > MAX_FILTER_CHARS:
                out.append(cur)
                cur, size = [], 0
            cur.append(n)
            size += len(n) + 1
        if cur:
            out.append(cur)
    return out


class Runner:
    def __init__(self, env: dict, jobs: int, timeout: float, out_dir: Path):
        self.env, self.jobs, self.timeout, self.out_dir = env, jobs, timeout, out_dir
        self.results: dict[str, Result] = {}
        self.lock = threading.Lock()
        self.counter = 0
        self.done_items = 0
        self.total_items = 0

    def _log_path(self, label: str) -> Path:
        with self.lock:
            self.counter += 1
            return self.out_dir / f"{self.counter:04d}_{label}.log"

    def run_item(self, item: Item) -> list[Item]:
        """Run one batch; returns follow-up batches (the rest of a batch after a crash/hang)."""
        log = self._log_path(item.label or "batch")
        tmp = log.with_suffix(".tmp")  # private TEMP: fixed temp-file names cannot collide
        tmp.mkdir(exist_ok=True)
        env = dict(self.env, TEMP=str(tmp), TMP=str(tmp))
        cmd = [str(exe_for(item.config)), f"--gtest_filter={gtest_filter(item.names)}",
               "--gtest_color=no"]
        t0 = time.time()
        timed_out = False
        with open(log, "w", encoding="utf-8", errors="replace") as fh:
            p = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=fh, stderr=subprocess.STDOUT)
            try:
                rc = p.wait(timeout=item.timeout)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
                rc, timed_out = -1, True
        wall = time.time() - t0
        seen: dict[str, Result] = {}
        running = None
        text = log.read_text(encoding="utf-8", errors="replace")
        for line in text.splitlines():
            m = RE_RUN.search(line)
            if m:
                running = m.group(1)
                continue
            for rx, status in ((RE_OK, "passed"), (RE_FAIL, "failed"), (RE_SKIP, "skipped")):
                m = rx.search(line)
                if m:
                    seen[m.group(1)] = Result(m.group(1), status, int(m.group(2)) / 1000.0, str(log))
                    if m.group(1) == running:
                        running = None
                    break
        follow: list[Item] = []
        if running is not None and running not in seen:
            status = "timeout" if timed_out else "crashed"
            seen[running] = Result(running, status, wall, str(log))
        elif rc not in (0, 1) and not timed_out and not all(n in seen for n in item.names):
            # died outside any test (startup / static init / teardown)
            for n in item.names:
                if n not in seen:
                    seen[n] = Result(n, "crashed", 0.0, str(log))
        rest = [n for n in item.names if n not in seen]
        if rest:
            follow.append(Item(rest, item.config, item.estimate, item.label + "_rest", item.timeout))
        shutil.rmtree(tmp, ignore_errors=True)
        keep_log = any(r.status not in ("passed", "skipped") for r in seen.values())
        with self.lock:
            self.results.update(seen)
            self.done_items += 1
            bad = [r for r in seen.values() if r.status in ("failed", "crashed", "timeout")]
            for r in bad:
                print(f"  {r.status.upper():8} {r.name} ({r.seconds:.1f}s)  log: {log}", flush=True)
        if not keep_log:
            try:
                log.unlink()
            except OSError:
                pass
        return follow

    def run(self, items: list[Item]) -> None:
        pending = sorted(items, key=lambda i: -i.estimate)
        with cf.ThreadPoolExecutor(max_workers=self.jobs) as pool:
            futs = {pool.submit(self.run_item, it) for it in pending}
            while futs:
                done, futs = cf.wait(futs, return_when=cf.FIRST_COMPLETED)
                for f in done:
                    for nxt in f.result():
                        futs.add(pool.submit(self.run_item, nxt))


# ---------------------------------------------------------------- main

def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tier", choices=("fast", "slow", "all"), default="fast")
    ap.add_argument("--config", default="Release", help="build config for the fast tier (default Release)")
    ap.add_argument("--slow-config", default="Release",
                    help="build config for the slow tier (default Release; Debug is many times slower)")
    ap.add_argument("--filter", action="append", default=[],
                    help="only tests matching this glob (gtest-style; repeatable)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--timeout", type=float, default=1800.0, help="seconds per slow-tier test before it counts as hung")
    ap.add_argument("--fast-timeout", type=float, default=300.0,
                    help="seconds per fast-tier batch before its running test counts as hung")
    ap.add_argument("--retry-max-seconds", type=float, default=300.0,
                    help="re-run a failure alone only if it took at most this long")
    ap.add_argument("--no-retry", action="store_true")
    ap.add_argument("--strict", action="store_true", help="load/order-dependent tests fail the run")
    ap.add_argument("--record-timings", action="store_true",
                    help="write this run's per-test times into tests/test_timings.json (Release runs only)")
    ap.add_argument("--threshold", type=float, default=None, help="slow-tier threshold in seconds (with --record-timings)")
    ap.add_argument("--out", default=str(ROOT / "build" / "test-results" / "unit"))
    args = ap.parse_args()

    env = test_env()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    for old in out_dir.glob("*.log"):
        old.unlink()
    for old in out_dir.glob("*.tmp"):
        shutil.rmtree(old, ignore_errors=True)

    configs = set()
    if args.tier in ("fast", "all"):
        configs.add(args.config)
    if args.tier in ("slow", "all"):
        configs.add(args.slow_config)
    src_mtime = newest_source_mtime()
    for c in sorted(configs):
        exe = exe_for(c)
        if not exe.exists():
            sys.exit(f"{exe} does not exist - build the {c} config first (build_project, config {c}).")
        if exe.stat().st_mtime < src_mtime:
            print(f"WARNING: {exe} is older than the newest engine/tests source file - "
                  f"results may not reflect your edits. Rebuild {c} first.", flush=True)

    list_cfg = args.config if args.tier in ("fast", "all") else args.slow_config
    names = list_tests(exe_for(list_cfg), env)
    if args.filter:
        # gtest's own syntax works too: "A*:B*" is two patterns (it matched nothing before)
        pats = [p for f in args.filter for p in f.split(":") if p]
        names = [n for n in names if any(fnmatch.fnmatchcase(n, f) for f in pats)]
    timings, threshold = load_timings()
    if args.threshold is not None:
        threshold = args.threshold
    slow = [n for n in names if timings.get(n, 0.0) >= threshold]
    slow_set = set(slow)
    fast = [n for n in names if n not in slow_set]

    items: list[Item] = []
    if args.tier in ("fast", "all") and fast:
        for k, c in enumerate(chunk_names(fast, args.jobs)):
            items.append(Item(c, args.config, sum(timings.get(n, 0.01) for n in c), f"fast{k:02d}",
                              args.fast_timeout))
    if args.tier in ("slow", "all") and slow:
        for n in slow:
            safe = re.sub(r"[^A-Za-z0-9_.]", "_", n)[:80]
            items.append(Item([n], args.slow_config, timings[n], f"slow_{safe}", args.timeout))
    n_tests = sum(len(i.names) for i in items)
    print(f"phyxel unit tests: tier={args.tier}  {n_tests} tests "
          f"({len(fast) if args.tier != 'slow' else 0} fast in {args.config}, "
          f"{len(slow) if args.tier != 'fast' else 0} slow in {args.slow_config}), "
          f"{args.jobs} parallel jobs, slow threshold {threshold:g}s", flush=True)
    if not items:
        print("nothing to run")
        return 0

    runner = Runner(env, args.jobs, args.timeout, out_dir)
    t0 = time.time()
    runner.run(items)
    wall = time.time() - t0

    # Failures re-run alone: separates real failures from timing-under-load ones.
    retry = [r for r in runner.results.values()
             if r.status == "failed" and r.seconds <= args.retry_max_seconds]
    if retry and not args.no_retry:
        print(f"re-running {len(retry)} failure(s) alone ...", flush=True)
        cfg_of = {n: (args.slow_config if n in slow_set else args.config) for n in names}
        solo = Runner(env, 1, args.timeout, out_dir)
        solo.run([Item([r.name], cfg_of[r.name], r.seconds, "retry", args.timeout) for r in retry])
        for r in retry:
            again = solo.results.get(r.name)
            if again and again.status == "passed":
                runner.results[r.name] = Result(r.name, "timing_sensitive", r.seconds, r.log)
        wall = time.time() - t0

    res = runner.results
    by = {s: sorted(n for n, r in res.items() if r.status == s)
          for s in ("passed", "failed", "skipped", "crashed", "timeout", "timing_sensitive")}
    missing = [n for i in items for n in i.names if n not in res]

    # A fast-tier test that ran far past the threshold means test_timings.json is stale.
    stale = sorted(((r.seconds, n) for n, r in res.items()
                    if n not in slow_set and r.seconds >= max(threshold * 5, 5.0)), reverse=True)

    print()
    print("=" * 72)
    print(f"{len(res)} tests in {wall/60:.1f} min wall:  {len(by['passed'])} passed, "
          f"{len(by['failed'])} failed, {len(by['crashed'])} crashed, {len(by['timeout'])} hung, "
          f"{len(by['skipped'])} skipped, {len(by['timing_sensitive'])} load/order-dependent")
    for s, label in (("failed", "FAILED"), ("crashed", "CRASHED"), ("timeout", "HUNG (killed)"),
                     ("timing_sensitive", "LOAD/ORDER-DEPENDENT (failed in its batch, passed alone: a wall-clock "
                      "assert under load, or state leaked from another test - investigate)")):
        if by[s]:
            print(f"\n{label}:")
            for n in by[s]:
                print(f"  {n}  ({res[n].seconds:.1f}s)  {res[n].log}")
    if missing:
        print(f"\nNO RESULT for {len(missing)} test(s): {missing[:10]}")
    if stale:
        print("\nNote: fast-tier tests that ran long this time (often one-off warm-up such as a rig "
              "parse under 32-way load; if one is slow every run, refresh with `--tier all --record-timings`):")
        for sec, n in stale[:8]:
            print(f"  {sec:7.1f}s {n}")
    slowest = sorted(res.values(), key=lambda r: -r.seconds)[:5]
    print("\nslowest: " + ", ".join(f"{r.name} {r.seconds:.0f}s" for r in slowest))
    print("=" * 72)

    (out_dir / "results.json").write_text(json.dumps({
        "tier": args.tier, "config": args.config, "slow_config": args.slow_config,
        "wall_seconds": round(wall, 1),
        "tests": {n: {"status": r.status, "seconds": r.seconds} for n, r in sorted(res.items())},
    }, indent=1), encoding="utf-8")

    if args.record_timings:
        if args.config != "Release" and args.tier != "slow" or args.slow_config != "Release":
            print("--record-timings ignored: timings are recorded from Release runs only")
        else:
            keep = dict(timings)
            listed = set(names)
            for n in list(keep):
                if n in listed and n not in res:
                    continue
                if n not in listed and not args.filter:
                    del keep[n]  # the test no longer exists
            for n, r in res.items():
                if r.status in ("passed", "failed", "timing_sensitive"):
                    if r.seconds >= threshold:
                        keep[n] = round(r.seconds, 1)
                    elif n in keep and r.seconds < threshold * 0.5:
                        del keep[n]  # hysteresis: only drop clearly fast tests
            TIMINGS.write_text(json.dumps({
                "_comment": "Per-test seconds for tests at or above threshold_s, measured in Release under "
                            "parallel load by tools/run_unit_tests.py --record-timings. Tests listed here "
                            "form the SLOW tier; everything else is the FAST tier.",
                "measured": time.strftime("%Y-%m-%d"),
                "threshold_s": threshold,
                "tests": dict(sorted(keep.items(), key=lambda kv: -kv[1])),
            }, indent=1) + "\n", encoding="utf-8")
            print(f"wrote {TIMINGS} ({len(keep)} slow tests)")

    bad = by["failed"] or by["crashed"] or by["timeout"] or missing or (args.strict and by["timing_sensitive"])
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
