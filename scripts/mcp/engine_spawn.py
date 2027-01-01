"""Start engine processes that outlive the MCP server, and report their window.

Why this exists: an MCP client may run its MCP server inside a Windows job object with
JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE. A plain subprocess.Popen child is put in the same job, so the
engine dies the moment the client closes or restarts the server -- right after launch_engine has
already reported success (skytest, 2026-12-20). Launching with CREATE_BREAKAWAY_FROM_JOB takes the
engine out of that job. A job may forbid breakaway; then the launch falls back to a plain child and
says so, because the engine will then only live as long as the MCP server.

Measured with tools in this repo's history (scratchpad jobtest.py): plain child under a
kill-on-close job -> dead after the job closed; breakaway child -> alive; breakaway when the job
forbids it -> CreateProcess error 5, fallback child dead.
"""
from __future__ import annotations

import subprocess
import sys
from typing import Any

CREATE_NEW_PROCESS_GROUP = 0x00000200
CREATE_BREAKAWAY_FROM_JOB = 0x01000000


def in_job() -> bool | None:
    """Is THIS process inside a job object? None when it cannot be told (non-Windows, API error)."""
    if sys.platform != "win32":
        return None
    try:
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        result = wintypes.BOOL()
        if not k.IsProcessInJob(k.GetCurrentProcess(), None, ctypes.byref(result)):
            return None
        return bool(result.value)
    except Exception:
        return None


class PidProcess:
    """The parts of subprocess.Popen the MCP server uses (pid, poll, wait, terminate, kill), for a process this
    process did not start itself. A handle is opened at once, so a reused pid can never be mistaken for it."""

    _SYNCHRONIZE, _TERMINATE, _QUERY = 0x00100000, 0x0001, 0x1000

    def __init__(self, pid: int):
        import ctypes
        self.pid = pid
        self.returncode: int | None = None
        self._k = ctypes.WinDLL("kernel32", use_last_error=True)
        self._k.OpenProcess.restype = ctypes.c_void_p
        self._h = self._k.OpenProcess(self._SYNCHRONIZE | self._TERMINATE | self._QUERY, False, pid)
        if not self._h:
            raise OSError(f"cannot open process {pid}")

    def _code(self) -> int | None:
        import ctypes
        from ctypes import wintypes
        code = wintypes.DWORD()
        self._k.GetExitCodeProcess(ctypes.c_void_p(self._h), ctypes.byref(code))
        return None if code.value == 259 else int(code.value)   # 259 = STILL_ACTIVE

    def poll(self) -> int | None:
        if self.returncode is None and self._k.WaitForSingleObject(ctypes_void(self._h), 0) == 0:
            self.returncode = self._code()
        return self.returncode

    def wait(self, timeout: float | None = None) -> int:
        ms = 0xFFFFFFFF if timeout is None else int(timeout * 1000)
        if self._k.WaitForSingleObject(ctypes_void(self._h), ms) != 0:
            raise subprocess.TimeoutExpired("engine", timeout)
        self.returncode = self._code()
        return self.returncode

    def terminate(self) -> None:
        if self.poll() is None:
            self._k.TerminateProcess(ctypes_void(self._h), 1)

    kill = terminate


def ctypes_void(h):
    import ctypes
    return ctypes.c_void_p(h)


# Started by the helper below: it starts the engine, prints its pid, and exits at once.
_HELPER = (
    "import subprocess, sys, json\n"
    "cmd, cwd, flags = json.loads(sys.argv[1])\n"
    "kw = dict(cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)\n"
    "try:\n"
    "    p = subprocess.Popen(cmd, creationflags=flags, **kw)\n"
    "except OSError as e:\n"
    "    if getattr(e, 'winerror', None) != 5: raise\n"
    "    p = subprocess.Popen(cmd, creationflags=0x00000200, **kw)\n"
    "print(p.pid, flush=True)\n")


def spawn_detached(cmd: list[str], cwd: str, popen=subprocess.Popen) -> tuple[Any, list[str]]:
    """Start `cmd` so it survives this process closing. Returns (process, warnings).

    Two ways a client ends its MCP server take children with it: closing a kill-on-close JOB (skytest
    2026-12-20; CREATE_BREAKAWAY_FROM_JOB leaves the job) and killing the server's process TREE, which walks
    parent ids, job or not (EndarSpire2 2027-01-01: restart_engine reported a pid, the next MCP reconnect
    killed it). On Windows the engine is therefore started by a short-lived helper that exits at once: the
    engine's parent is gone, so no tree kill of this server reaches it. stdin/stdout/stderr are DEVNULL: the
    engine's embedded Python stalls ~7 min on an inherited pipe stdin (see _launch_engine)."""
    kw: dict[str, Any] = dict(cwd=cwd, stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if sys.platform != "win32":
        return popen(cmd, start_new_session=True, **kw), []
    import json
    flags = CREATE_BREAKAWAY_FROM_JOB | CREATE_NEW_PROCESS_GROUP
    warnings: list[str] = []
    hkw = dict(cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    helper_cmd = [sys.executable, "-c", _HELPER, json.dumps([cmd, cwd, flags])]
    try:
        helper = popen(helper_cmd, creationflags=flags, **hkw)
    except OSError as e:
        if getattr(e, "winerror", None) != 5:
            raise
        helper = popen(helper_cmd, creationflags=CREATE_NEW_PROCESS_GROUP, **hkw)
        warnings.append(
            "This MCP server runs inside a Windows job that forbids breakaway, so the engine is "
            "tied to it: it will exit when the MCP client stops or restarts this server. For an "
            "engine window that persists across turns, start it with `phyxel up` in a terminal "
            "and keep using these tools (they find it by its port).")
    out, err = helper.communicate(timeout=30)
    try:
        pid = int(out.strip().split()[-1])
    except (ValueError, IndexError):
        raise OSError(f"the engine launcher did not report a pid: {err.strip()[-400:]}")
    return PidProcess(pid), warnings


def window_state(pid: int | None) -> dict[str, Any] | None:
    """The engine's top-level window: title, handle, visible, minimized, foreground.
    None when there is no pid, the platform is not Windows, or the process has no window yet."""
    if not pid or sys.platform != "win32":
        return None
    try:
        import ctypes
        from ctypes import wintypes
        u = ctypes.WinDLL("user32", use_last_error=True)
        found: list[int] = []
        proc_cb = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def cb(hwnd, _):
            owner = wintypes.DWORD()
            u.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == pid and u.GetWindow(hwnd, 4) == 0:  # GW_OWNER: top-level, unowned
                found.append(hwnd)
            return True

        u.EnumWindows(proc_cb(cb), 0)
        if not found:
            return None
        visible = [h for h in found if u.IsWindowVisible(h)]
        hwnd = (visible or found)[0]
        n = u.GetWindowTextLengthW(hwnd)
        buf = ctypes.create_unicode_buffer(n + 1)
        u.GetWindowTextW(hwnd, buf, n + 1)
        return {"handle": int(hwnd), "title": buf.value, "visible": bool(u.IsWindowVisible(hwnd)),
                "minimized": bool(u.IsIconic(hwnd)), "foreground": u.GetForegroundWindow() == hwnd}
    except Exception:
        return None


def show_window(pid: int | None) -> dict[str, Any]:
    """Restore the engine window if minimized and ask Windows to bring it to the front.
    Windows may refuse the foreground switch to a background process (focus-stealing rules);
    the result says which happened. Sends no input."""
    state = window_state(pid)
    if state is None:
        return {"success": False, "error": "engine has no window (not running, or still starting)"}
    import ctypes
    u = ctypes.WinDLL("user32", use_last_error=True)
    hwnd = state["handle"]
    if state["minimized"]:
        u.ShowWindow(hwnd, 9)  # SW_RESTORE
    else:
        u.ShowWindow(hwnd, 5)  # SW_SHOW
    u.BringWindowToTop(hwnd)
    raised = bool(u.SetForegroundWindow(hwnd))
    after = window_state(pid)
    return {"success": True, "raised_to_foreground": raised, "window": after,
            **({} if raised else {"note": "Windows kept another window in front (a background "
                                          "process may not steal focus); the engine window is "
                                          "restored and visible -- click it or alt-tab to it."})}
