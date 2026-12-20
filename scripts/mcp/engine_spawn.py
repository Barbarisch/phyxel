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


def spawn_detached(cmd: list[str], cwd: str, popen=subprocess.Popen) -> tuple[subprocess.Popen, list[str]]:
    """Start `cmd` so it survives this process's job closing. Returns (process, warnings).

    stdin/stdout/stderr are DEVNULL: the engine's embedded Python stalls ~7 min on an inherited
    pipe stdin (see _launch_engine)."""
    kw: dict[str, Any] = dict(cwd=cwd, stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if sys.platform != "win32":
        return popen(cmd, start_new_session=True, **kw), []
    try:
        return popen(cmd, creationflags=CREATE_BREAKAWAY_FROM_JOB | CREATE_NEW_PROCESS_GROUP, **kw), []
    except OSError as e:
        if getattr(e, "winerror", None) != 5:
            raise
        proc = popen(cmd, creationflags=CREATE_NEW_PROCESS_GROUP, **kw)
        return proc, [
            "This MCP server runs inside a Windows job that forbids breakaway, so the engine is "
            "tied to it: it will exit when the MCP client stops or restarts this server. For an "
            "engine window that persists across turns, start it with `phyxel up` in a terminal "
            "and keep using these tools (they find it by its port)."]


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
