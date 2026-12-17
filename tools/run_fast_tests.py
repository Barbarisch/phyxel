#!/usr/bin/env python3
"""Fast test pass: every unit test except the measured-slow ones, sharded across cores.

The slow suites (tools/slow_tests.txt, one 'Suite.*' per line, measured >= 5 s summed) are
skipped and COUNTED, never dropped silently; run them with --slow, or by area with
--slow-filter 'SettlementMapLiveSiteTest.*'.

Runs from the repo root (resources/ paths are relative). Each shard is one phyxel_tests
process (GTEST_TOTAL_SHARDS / GTEST_SHARD_INDEX). Exit code 0 only if every shard passed.

  python tools/run_fast_tests.py                 # fast pass, default shard count
  python tools/run_fast_tests.py --shards 6
  python tools/run_fast_tests.py --slow          # the slow list only (serial, one process)
  python tools/run_fast_tests.py --update-slow times.txt   # rewrite the list from "<ms> <name>" lines
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE_CANDIDATES = [ROOT / "build/tests/Release/phyxel_tests.exe", ROOT / "build/tests/Debug/phyxel_tests.exe",
                  ROOT / "build/tests/phyxel_tests"]
SLOW_LIST = ROOT / "tools/slow_tests.txt"
SLOW_SUITE_MS = 5000


def find_exe(explicit):
    if explicit:
        return Path(explicit)
    for c in EXE_CANDIDATES:
        if c.exists():
            return c
    sys.exit("phyxel_tests not found; build it first")


# Wall-clock bounds: they measure the machine, so they run alone (in --slow), never beside other shards.
# WorldReads.Cost read 74 ns against its 50 ns bound with 6 shards running (2026-12-17).
TIMING_TESTS = ["WorldReads.Cost"]


def read_slow():
    listed = []
    if SLOW_LIST.exists():
        listed = [l.strip() for l in SLOW_LIST.read_text().splitlines() if l.strip() and not l.startswith("#")]
    return listed + [t for t in TIMING_TESTS if t not in listed]


def update_slow(times_file):
    # Whole SUITES, by their summed time: many suites build a shared cache (a terrain bake, a rig) in whichever of
    # their tests runs first, so skipping only the test that paid for it serially moves the cost onto a "fast" one,
    # once per shard. Measured 2026-12-17: per-test skipping left a 4.3 min fast pass; BridgeSpanTest's cheap tests
    # took ~100 s each in shards.
    suites = {}
    for line in Path(times_file).read_text().splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0].isdigit():
            s = parts[1].split(".")[0]
            suites[s] = suites.get(s, 0) + int(parts[0])
    slow = sorted(s for s, ms in suites.items() if ms >= SLOW_SUITE_MS)
    SLOW_LIST.write_text("# Suites whose tests sum to >= %d ms (measured); skipped by run_fast_tests.py, run with --slow.\n"
                         "# Regenerate: python tools/run_fast_tests.py --update-slow <file of '<ms> <Suite.test>' lines>\n"
                         % SLOW_SUITE_MS + "\n".join(s + ".*" for s in slow) + "\n")
    print("%d slow suites written to %s" % (len(slow), SLOW_LIST))


def summarize(out):
    ran = re.findall(r"^\[==========\] (\d+) tests? from", out, re.M)
    passed = re.findall(r"^\[  PASSED  \] (\d+)", out, re.M)
    skipped = re.findall(r"^\[  SKIPPED \] (\d+) test", out, re.M)
    failed = sorted(set(re.findall(r"^\[  FAILED  \] (\S+) \(\d+ ms\)", out, re.M)))
    return (int(ran[-1]) if ran else 0, int(passed[-1]) if passed else 0,
            int(skipped[-1]) if skipped else 0, failed, bool(ran))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe")
    ap.add_argument("--shards", type=int, default=max(1, min(8, (os.cpu_count() or 4) // 3)))
    ap.add_argument("--slow", action="store_true", help="run only the slow list")
    ap.add_argument("--slow-filter", help="run slow tests matching this gtest filter")
    ap.add_argument("--update-slow")
    ap.add_argument("--logdir", default=str(ROOT / "build/test_logs"))
    a = ap.parse_args()
    if a.update_slow:
        update_slow(a.update_slow)
        return 0
    exe = find_exe(a.exe)
    slow = read_slow()
    logdir = Path(a.logdir)
    logdir.mkdir(parents=True, exist_ok=True)

    if a.slow or a.slow_filter:
        filt = a.slow_filter if a.slow_filter else ":".join(slow)
        shards = 1
        print("slow pass: %s" % (a.slow_filter or "%d listed entries" % len(slow)))
    else:
        filt = "-" + ":".join(slow) if slow else "*"
        shards = a.shards
        print("fast pass: %d slow entries skipped (suites in tools/slow_tests.txt + timing tests), %d shards" % (len(slow), shards))

    t0 = time.time()
    procs = []
    for i in range(shards):
        env = dict(os.environ)
        if shards > 1:
            env["GTEST_TOTAL_SHARDS"] = str(shards)
            env["GTEST_SHARD_INDEX"] = str(i)
            # Own temp folder per shard: ~15 test files write fixed names under temp_directory_path()
            # (AmbienceDirectorPcmTest's sound files collided across shards, 2026-12-17).
            tmp = logdir / ("tmp%d" % i)
            tmp.mkdir(exist_ok=True)
            env["TMP"] = env["TEMP"] = env["TMPDIR"] = str(tmp)
        log = open(logdir / ("shard%d.txt" % i), "w", encoding="utf-8", errors="replace")
        p = subprocess.Popen([str(exe), "--gtest_filter=" + filt], cwd=str(ROOT), env=env,
                             stdout=log, stderr=subprocess.STDOUT)
        procs.append((i, p, log))

    total_ran = total_pass = total_skip = 0
    failed, broken = [], []
    for i, p, log in procs:
        rc = p.wait()
        log.close()
        out = (logdir / ("shard%d.txt" % i)).read_text(encoding="utf-8", errors="replace")
        ran, passed, skipped, f, finished = summarize(out)
        total_ran += ran; total_pass += passed; total_skip += skipped; failed += f
        if not finished:
            broken.append("shard %d exited %d without a gtest summary (crash?) - see %s" % (i, rc, logdir / ("shard%d.txt" % i)))

    secs = time.time() - t0
    print("ran %d, passed %d, skipped %d, failed %d in %.0f s (logs: %s)" % (total_ran, total_pass, total_skip, len(failed), secs, logdir))
    for f in failed:
        print("  FAILED " + f)
    for b in broken:
        print("  " + b)
    if not (a.slow or a.slow_filter) and slow:
        print("not run here: %d slow entries (python tools/run_fast_tests.py --slow)" % len(slow))
    return 0 if not failed and not broken else 1


if __name__ == "__main__":
    sys.exit(main())
