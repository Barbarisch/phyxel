"""A busy game loop must not make the MCP server claim no project is loaded.

EndarSpire2 (2026-12-25): engine_running reported project_loaded:true, but end_dialogue right
after returned "No game project is loaded.". The gate asks /api/project/info, which runs on the
game loop; when a frame is busy the engine answers "Request expired waiting for game loop" (or
the HTTP call times out), and the gate turned every error into "no project". Only the engine's
real "No project loaded" answer may block a tool now.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


class BusyLoopEngine:
    def __init__(self, info_reply, engine_status=None):
        self.info_reply = info_reply
        self.engine_status = engine_status or {"ok": True}
        self.posts = []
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
                if p == "/api/project/info":
                    self._reply(outer.info_reply)
                elif p == "/api/engine/status":
                    self._reply(outer.engine_status)
                else:
                    self._reply({"ok": True})

            def do_POST(self):
                outer.posts.append(self.path.split("?")[0])
                self._reply({"success": True, "ended": True})

            def log_message(self, *a):
                pass

        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()


def _run_end_dialogue(eng):
    code = (
        "import asyncio, json\n"
        "import phyxel_mcp_server as s\n"
        "print(json.dumps(asyncio.run(s._dispatch_tool('end_dialogue', {}))))\n")
    env = dict(os.environ, PHYXEL_API_PORT=str(eng.port), PHYXEL_API_TIMEOUT="10")
    env.pop("PHYXEL_API_URL", None)
    env.pop("PHYXEL_PROJECT", None)
    try:
        out = subprocess.run([sys.executable, "-c", code], cwd=str(REPO / "scripts" / "mcp"),
                             env=env, capture_output=True, text=True, timeout=60)
    finally:
        eng.close()
    assert out.returncode == 0, out.stderr
    return json.loads(out.stdout.strip().splitlines()[-1])


def test_busy_game_loop_is_not_reported_as_no_project():
    eng = BusyLoopEngine({"error": "Request expired waiting for game loop"})
    r = _run_end_dialogue(eng)
    assert "No game project" not in json.dumps(r), r
    assert "/api/dialogue/end" in eng.posts, eng.posts


def test_real_no_project_answer_still_blocks():
    eng = BusyLoopEngine({"error": "No project loaded. Launch engine with --project <dir>"})
    r = _run_end_dialogue(eng)
    assert "No game project is loaded" in json.dumps(r), r
    assert eng.posts == [], eng.posts


def test_no_project_answer_is_confirmed_against_engine_status():
    # EndarSpire2 2026-12-27: in a multi-scene world get_player_state / get_camera were refused as "No game
    # project is loaded" while engine_identity matched the project. The engine's off-loop status says which
    # project it holds; a project there means the tool runs.
    eng = BusyLoopEngine({"error": "No project loaded. Launch engine with --project <dir>"},
                         {"mode": "project", "loaded_project": "C:/Games/EndarSpire2"})
    r = _run_end_dialogue(eng)
    assert "No game project" not in json.dumps(r), r
    assert "/api/dialogue/end" in eng.posts, eng.posts
