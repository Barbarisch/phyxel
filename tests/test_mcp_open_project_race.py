"""A tool sent in parallel with open_project must not race the project switch.

EndarSpire2 (2026-12-22): open_project returned success, but a get_item sent in the same
parallel batch got "No game project is loaded." because it reached the engine's project
check before the switch had finished. Tools that need a project now wait for an in-flight
open_project. This drives the real MCP module against a fake engine whose open takes 1.5 s.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


class SlowOpenEngine:
    def __init__(self):
        self.loaded = None
        outer = self

        class H(BaseHTTPRequestHandler):
            def _reply(self, body):
                data = json.dumps(body).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                p = self.path.split("?")[0]
                if p == "/api/engine/status":
                    self._reply({"running": True, "mode": "project", "loaded_project": outer.loaded})
                elif p == "/api/project/info":
                    self._reply({"project_dir": outer.loaded} if outer.loaded
                                else {"error": "No project loaded."})
                else:
                    self._reply({"id": "x", "ok": True})

            def do_POST(self):
                if self.path.split("?")[0] == "/api/projects/open":
                    n = int(self.headers.get("Content-Length", 0))
                    body = json.loads(self.rfile.read(n) or b"{}")
                    time.sleep(1.5)
                    outer.loaded = body.get("path")
                    self._reply({"success": True, "project_dir": outer.loaded})
                else:
                    self.do_GET()

            def log_message(self, *a):
                pass

        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()


def test_parallel_call_waits_for_open_project(tmp_path):
    eng = SlowOpenEngine()
    code = (
        "import asyncio, json\n"
        "import phyxel_mcp_server as s\n"
        "async def main():\n"
        f"    o = asyncio.create_task(s._dispatch_tool('open_project', {{'path': {str(tmp_path)!r}}}))\n"
        "    await asyncio.sleep(0.2)\n"
        "    g = await s._dispatch_tool('get_item', {'id': 'x'})\n"
        "    return {'open': await o, 'get': g}\n"
        "print(json.dumps(asyncio.run(main())))\n")
    env = dict(os.environ, PHYXEL_API_PORT=str(eng.port), PHYXEL_API_TIMEOUT="30")
    env.pop("PHYXEL_API_URL", None)
    env.pop("PHYXEL_PROJECT", None)
    try:
        out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                             env=env, capture_output=True, text=True, timeout=60)
    finally:
        eng.close()
    assert out.returncode == 0, out.stderr
    r = json.loads(out.stdout.strip().splitlines()[-1])
    assert r["open"].get("success") is True, r
    assert "No game project" not in json.dumps(r["get"]), r["get"]
