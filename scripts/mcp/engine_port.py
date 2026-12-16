"""Who holds an engine API port, so the lifecycle tools act on the REAL engine.

The MCP server only tracks engines it launched itself. A game session's engine is usually started by
`phyxel up` (the session hook), so `stop_engine` used to report "not running" while that engine kept the port,
and `restart_engine` launched a second engine that could not bind (feedback 2026-12-16: two editors, the old one
still on 8120, "Port 8120 is already in use"). These helpers find the process listening on a port and say whether
it is a Phyxel engine, so stop/restart can act on it and launch can refuse a taken port.

Windows: `netstat -ano` + `tasklist`. Elsewhere: not implemented (returns None - the callers keep the old behaviour).
"""
from __future__ import annotations

import subprocess
import sys
from typing import Optional

ENGINE_IMAGES = ("phyxel.exe",)


def parse_netstat_listener(netstat_output: str, port: int) -> Optional[int]:
    """PID of the TCP socket LISTENING on `port` (any local address), from `netstat -ano` text."""
    for line in netstat_output.splitlines():
        parts = line.split()
        if len(parts) < 5 or parts[0].upper() != "TCP" or parts[3].upper() != "LISTENING":
            continue
        local = parts[1]
        if local.rsplit(":", 1)[-1] == str(port) and parts[4].isdigit():
            return int(parts[4])
    return None


def parse_tasklist_image(tasklist_csv: str) -> Optional[str]:
    """Image name from `tasklist /FI "PID eq N" /FO CSV /NH` output ("INFO: No tasks..." -> None)."""
    line = tasklist_csv.strip().splitlines()[0] if tasklist_csv.strip() else ""
    if not line.startswith('"'):
        return None
    return line.split('","')[0].strip('"')


def _run(cmd: list[str]) -> str:
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=10,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def port_owner(port: int) -> Optional[dict]:
    """{"pid", "image", "is_engine"} for the process listening on `port`, or None (free / unknown platform)."""
    if not sys.platform.startswith("win"):
        return None
    pid = parse_netstat_listener(_run(["netstat", "-ano", "-p", "TCP"]), port)
    if pid is None:
        return None
    image = parse_tasklist_image(_run(["tasklist", "/FI", f"PID eq {pid}", "/FO", "CSV", "/NH"])) or ""
    return {"pid": pid, "image": image, "is_engine": image.lower() in ENGINE_IMAGES}


def stop_pid(pid: int) -> bool:
    """Force-stop a process tree by pid (Windows taskkill). True when taskkill reports success."""
    if not sys.platform.startswith("win"):
        return False
    try:
        r = subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True, text=True,
                           timeout=15, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return r.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False
