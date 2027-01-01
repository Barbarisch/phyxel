"""engine_spawn: an engine launched by the MCP server must outlive the server's job object.

skytest 2026-12-20: launch_engine returned success + a pid, and the process was gone on the next
check. A client that runs its MCP server inside a kill-on-close job kills every plain child when
it closes the server. This test builds such a job, starts a stand-in "MCP server" inside it that
launches a stand-in "engine", closes the job, and checks the engine is still running.
"""
import ctypes
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

import pytest

MCP_DIR = Path(__file__).resolve().parents[1] / "scripts" / "mcp"
sys.path.insert(0, str(MCP_DIR))
import engine_spawn  # noqa: E402

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="Windows job objects")

KILL_ON_JOB_CLOSE = 0x2000
BREAKAWAY_OK = 0x800


class _Basic(ctypes.Structure):
    _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD),
                ("SchedulingClass", wintypes.DWORD)]


class _Extended(ctypes.Structure):
    _fields_ = [("Basic", _Basic), ("Io", ctypes.c_uint64 * 6), ("ProcessMemoryLimit", ctypes.c_size_t),
                ("JobMemoryLimit", ctypes.c_size_t), ("PeakProcessMemoryUsed", ctypes.c_size_t),
                ("PeakJobMemoryUsed", ctypes.c_size_t)]


def _alive(pid: int) -> bool:
    out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True).stdout
    return str(pid) in out


def _launch_in_job(allow_breakaway: bool) -> tuple[int, str, bool]:
    """Returns (engine pid, server output, engine alive after the job closed)."""
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = wintypes.HANDLE
    k.OpenProcess.restype = wintypes.HANDLE
    job = k.CreateJobObjectW(None, None)
    info = _Extended()
    info.Basic.LimitFlags = KILL_ON_JOB_CLOSE | (BREAKAWAY_OK if allow_breakaway else 0)
    assert k.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))
    server_code = (
        "import sys; sys.path.insert(0, %r)\n"
        "import engine_spawn, time\n"
        "p, w = engine_spawn.spawn_detached([sys.executable, '-c', 'import time; time.sleep(60)'], cwd='.')\n"
        "print(p.pid, len(w), flush=True)\n"
        "time.sleep(60)\n" % str(MCP_DIR))
    server = subprocess.Popen([sys.executable, "-c", server_code], stdout=subprocess.PIPE, text=True,
                              creationflags=0x4)  # CREATE_SUSPENDED: in the job before it runs
    h = k.OpenProcess(0x1F0FFF, False, server.pid)
    assert k.AssignProcessToJobObject(job, h)
    ctypes.WinDLL("ntdll").NtResumeProcess(h)
    line = server.stdout.readline().strip()
    engine_pid = int(line.split()[0])
    k.CloseHandle(job)          # the MCP client closes the server
    time.sleep(1.5)
    alive = _alive(engine_pid)
    subprocess.run(["taskkill", "/PID", str(engine_pid), "/F"], capture_output=True)
    k.CloseHandle(h)
    return engine_pid, line, alive


def test_engine_outlives_a_kill_on_close_job():
    _, line, alive = _launch_in_job(allow_breakaway=True)
    assert alive, "the engine died with the MCP server's job"
    assert line.split()[1] == "0", "no warning expected when breakaway is allowed"


def test_a_job_that_forbids_breakaway_is_reported_not_hidden():
    _, line, _alive_after = _launch_in_job(allow_breakaway=False)
    assert line.split()[1] == "1", "the launch must warn that the engine is tied to the server"


def test_window_state_is_none_without_a_window():
    assert engine_spawn.window_state(None) is None
    assert engine_spawn.window_state(999_999_999) is None
    assert engine_spawn.show_window(None)["success"] is False


def test_engine_outlives_a_tree_kill_of_the_server():
    """EndarSpire2 2027-01-01: restart_engine reported a new pid and the next MCP reconnect killed the engine.
    A client that stops its server with a process-TREE kill walks parent ids, job or not; breakaway alone did
    not help. The engine is now started by a helper that exits at once, so the server's tree does not hold it."""
    server_code = (
        "import sys; sys.path.insert(0, %r)\n"
        "import engine_spawn, time\n"
        "p, w = engine_spawn.spawn_detached([sys.executable, '-c', 'import time; time.sleep(60)'], cwd='.')\n"
        "print(p.pid, len(w), p.poll(), flush=True)\n"
        "time.sleep(60)\n" % str(MCP_DIR))
    server = subprocess.Popen([sys.executable, "-c", server_code], stdout=subprocess.PIPE, text=True)
    pid_s, warn, polled = server.stdout.readline().split()
    engine_pid = int(pid_s)
    assert polled == "None", "the handle must report a running engine"
    subprocess.run(["taskkill", "/F", "/T", "/PID", str(server.pid)], capture_output=True)
    time.sleep(1.5)
    alive = _alive(engine_pid)
    subprocess.run(["taskkill", "/PID", str(engine_pid), "/F"], capture_output=True)
    assert alive, "a tree kill of the MCP server took the engine with it"


def test_the_handle_sees_the_engine_exit():
    p, _ = engine_spawn.spawn_detached([sys.executable, "-c", "import sys; sys.exit(3)"], cwd=".")
    assert p.wait(timeout=20) == 3
    assert p.poll() == 3
