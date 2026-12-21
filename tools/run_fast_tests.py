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
import ctypes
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



MEM_LIMIT_MB = 1024


class _PMC(ctypes.Structure):
    _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong),
                ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t)]


def _pmc(p):
    if os.name != "nt":
        return None
    c = _PMC(); c.cb = ctypes.sizeof(_PMC)
    h = ctypes.c_void_p(int(p._handle))
    if not ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(c), c.cb):
        return None
    return c


def working_set_mb(p):
    c = _pmc(p)
    return int(c.WorkingSetSize / 1048576) if c else 0


def peak_working_set_mb(p):
    c = _pmc(p)
    return int(c.PeakWorkingSetSize / 1048576) if c else 0


def current_test(log_path):
    try:
        with open(log_path, "rb") as f:
            f.seek(0, 2); n = f.tell(); f.seek(max(0, n - 65536))
            tail = f.read().decode("utf-8", "replace")
    except OSError:
        return ""
    runs = [l for l in tail.splitlines() if l.startswith("[ RUN      ]")]
    return runs[-1][13:].strip() if runs else ""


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
    # Shards are split by SUITE, not by test (2026-12-21): gtest's own sharding deals a suite's tests out
    # one by one, so a suite whose SetUpTestSuite is costly ran it in every shard at once - AtlasManagerTest
    # builds the whole shipped texture array (~2 GB) and four shards built it together (4 x 2.4 GB peaks,
    # the pass killed for low system memory). Each suite now runs whole in one shard.
    shard_filters = [filt] * shards
    if shards > 1:
        listing = subprocess.run([str(exe), "--gtest_filter=" + filt, "--gtest_list_tests"], cwd=str(ROOT),
                                 capture_output=True, text=True).stdout
        counts, suite = {}, None
        for line in listing.splitlines():
            if line and not line.startswith(" "):
                suite = line.strip().rstrip(".").split("  ")[0].rstrip(".")
                counts[suite] = 0
            elif line.strip() and suite:
                counts[suite] += 1
        load = [0] * shards
        groups = [[] for _ in range(shards)]
        for name, n in sorted(counts.items(), key=lambda kv: -kv[1]):   # largest first onto the lightest shard
            k = load.index(min(load))
            groups[k].append(name); load[k] += n
        neg = filt.split("-", 1)[1] if filt.startswith("-") else ""
        shard_filters = [":".join(n + ".*" for n in groups[k]) + ("-" + neg if neg else "") for k in range(shards)]
    procs = []
    for i in range(shards):
        env = dict(os.environ)
        if shards > 1:
            # Own temp folder per shard: ~15 test files write fixed names under temp_directory_path()
            # (AmbienceDirectorPcmTest's sound files collided across shards, 2026-12-17).
            tmp = logdir / ("tmp%d" % i)
            tmp.mkdir(exist_ok=True)
            env["TMP"] = env["TEMP"] = env["TMPDIR"] = str(tmp)
        log = open(logdir / ("shard%d.txt" % i), "w", encoding="utf-8", errors="replace")
        p = subprocess.Popen([str(exe), "--gtest_filter=" + shard_filters[i]], cwd=str(ROOT), env=env,
                             stdout=log, stderr=subprocess.STDOUT)
        procs.append((i, p, log))

    # Memory, measured (2026-12-21: a fast pass was killed for low system memory and nothing said which shard
    # held it). Every 0.5 s each live shard's working set is read; its peak and the test running at that peak
    # are printed. A shard over MEM_LIMIT_MB is reported as a defect - the test is to be fixed, not given room.
    peak = {i: (0, "") for i, _, _ in procs}
    while any(p.poll() is None for _, p, _ in procs):
        for i, p, _ in procs:
            if p.poll() is None:
                mb = working_set_mb(p)
                if mb > peak[i][0]:
                    peak[i] = (mb, current_test(logdir / ("shard%d.txt" % i)))
        time.sleep(0.5)
    for i, p, _ in procs:   # the OS's own peak, in case the sampler missed a spike
        mb = peak_working_set_mb(p)
        if mb > peak[i][0]:
            peak[i] = (mb, peak[i][1] + " (peak between samples)")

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
    total_peak = 0
    for i in sorted(peak):
        mb, test = peak[i]
        total_peak += mb
        flag = "  <-- OVER %d MB: a defect" % MEM_LIMIT_MB if mb > MEM_LIMIT_MB else ""
        print("  shard %d peak %d MB during %s%s" % (i, mb, test or "?", flag))
        if mb > MEM_LIMIT_MB:
            broken.append("shard %d peaked at %d MB" % (i, mb))
    print("memory: shard peaks sum to %d MB (an upper bound on the pass's use at once)" % total_peak)
    if not (a.slow or a.slow_filter) and slow:
        print("not run here: %d slow entries (python tools/run_fast_tests.py --slow)" % len(slow))
    return 0 if not failed and not broken else 1


if __name__ == "__main__":
    sys.exit(main())
