"""A plain anonymous-pipe stdio client (subprocess.Popen, the shape a project's batch driver uses) gets an answer from a
tool that loads native modules on first use (feedback 2026-12-22 EndarSpire2).

On Windows the transport kept a synchronous read pending on the stdin pipe, and every C runtime a freshly loaded
native module brought up queried that handle and blocked: meshy_import never returned. Claude Code's overlapped pipes
hid it. The server now reads the client through a private duplicate with fd 0 pointed at NUL.

Run: python -m pytest tests/test_mcp_stdio_client.py -q
"""
from __future__ import annotations

import json
import subprocess
import sys
import threading
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[1]
SERVER = REPO / "scripts" / "mcp" / "phyxel_mcp_server.py"

CUBE_OBJ = """o cube
v 0 0 0
v 1 0 0
v 1 1 0
v 0 1 0
v 0 0 1
v 1 0 1
v 1 1 1
v 0 1 1
f 1 3 2
f 1 4 3
f 5 6 7
f 5 7 8
f 1 2 6
f 1 6 5
f 2 3 7
f 2 7 6
f 3 4 8
f 3 8 7
f 4 1 5
f 4 5 8
"""


class Client:
    def __init__(self):
        self.p = subprocess.Popen([sys.executable, str(SERVER)], cwd=str(REPO), stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, encoding="utf-8",
                                  bufsize=1)
        self.next = 1

    def send(self, msg):
        self.p.stdin.write(json.dumps(msg) + "\n")
        self.p.stdin.flush()

    def request(self, method, params, timeout):
        rid = self.next
        self.next += 1
        self.send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        box = {}

        def read():
            while True:
                line = self.p.stdout.readline()
                if not line:
                    return
                try:
                    r = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if r.get("id") == rid:
                    box["r"] = r
                    return

        t = threading.Thread(target=read, daemon=True)
        t.start()
        t.join(timeout)
        return box.get("r")

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=5)
        except Exception:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(self.p.pid)], capture_output=True) \
                if sys.platform.startswith("win") else self.p.kill()


@pytest.mark.skipif(not sys.platform.startswith("win"), reason="the deadlock is a Windows pipe behaviour")
def test_plain_pipe_client_gets_meshy_import_answer(tmp_path):
    pytest.importorskip("trimesh")
    mesh = tmp_path / "cube.obj"
    mesh.write_text(CUBE_OBJ, encoding="utf-8")
    c = Client()
    try:
        init = c.request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                        "clientInfo": {"name": "pipe-test", "version": "1"}}, 60)
        assert init is not None, "no initialize response"
        c.send({"jsonrpc": "2.0", "method": "notifications/initialized", "params": {}})
        r = c.request("tools/call", {"name": "meshy_import", "arguments": {
            "path": str(mesh), "name": "pipe_cube", "size": 0.5, "kind": "prop", "preview": False, "default_material": "Stone",
            "project": str(tmp_path)}}, 90)
        assert r is not None, "meshy_import gave no response within 90 s through a plain pipe client"
        body = json.loads(r["result"]["content"][0]["text"])
        assert body.get("ok") is True, body
        assert Path(body["template_path"]).is_file()
        # the session keeps working after the native modules loaded
        again = c.request("tools/call", {"name": "meshy_import", "arguments": {
            "path": str(mesh), "name": "pipe_cube2", "size": 0.5, "kind": "prop", "preview": False, "default_material": "Stone",
            "project": str(tmp_path)}}, 60)
        assert again is not None
    finally:
        c.close()
