"""reload_mcp_tools reloads the MCP server's code in place (feedback skytest 2026-12-31): the connection stays up,
the tool list is served again, and the client is told the list changed.

Run: python -m pytest tests/test_mcp_reload_tools.py -q
"""
from __future__ import annotations

import json
import queue
import subprocess
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
SERVER = REPO / "scripts" / "mcp" / "phyxel_mcp_server.py"


class Client:
    def __init__(self):
        self.p = subprocess.Popen([sys.executable, str(SERVER)], cwd=str(REPO), stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, encoding="utf-8",
                                  bufsize=1)
        self.next = 1
        self.lines: "queue.Queue[dict]" = queue.Queue()
        self.notes: list[dict] = []
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for line in self.p.stdout:
            try:
                self.lines.put(json.loads(line))
            except json.JSONDecodeError:
                continue

    def send(self, msg):
        self.p.stdin.write(json.dumps(msg) + "\n")
        self.p.stdin.flush()

    def request(self, method, params, timeout=60):
        rid = self.next
        self.next += 1
        self.send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                r = self.lines.get(timeout=0.5)
            except queue.Empty:
                continue
            if r.get("id") == rid:
                return r
            if "method" in r:
                self.notes.append(r)
        return None

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=5)
        except Exception:
            if sys.platform.startswith("win"):
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(self.p.pid)], capture_output=True)
            else:
                self.p.kill()


def test_reload_keeps_the_connection_and_announces_the_new_tool_list():
    c = Client()
    try:
        init = c.request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                        "clientInfo": {"name": "reload-test", "version": "1"}})
        assert init is not None, "no initialize response"
        assert init["result"]["capabilities"]["tools"].get("listChanged") is True
        c.send({"jsonrpc": "2.0", "method": "notifications/initialized", "params": {}})
        before = c.request("tools/list", {})
        names = {t["name"] for t in before["result"]["tools"]}
        assert "reload_mcp_tools" in names

        r = c.request("tools/call", {"name": "reload_mcp_tools", "arguments": {}})
        assert r is not None, "reload_mcp_tools gave no answer"
        body = json.loads(r["result"]["content"][0]["text"])
        assert body["success"] is True, body
        assert body["tools_after"] == body["tools_before"] == len(names)
        assert body["client_notified"] is True

        after = c.request("tools/list", {})   # the same connection still answers
        assert {t["name"] for t in after["result"]["tools"]} == names
        assert any(n.get("method") == "notifications/tools/list_changed" for n in c.notes)

        # a second reload works too (state kept across reloads)
        again = c.request("tools/call", {"name": "reload_mcp_tools", "arguments": {}})
        assert json.loads(again["result"]["content"][0]["text"])["reloads"] == 2
    finally:
        c.close()


def test_reload_picks_up_a_tool_added_to_the_file(tmp_path, monkeypatch):
    """The real use: the repo gained a tool while the session ran. Copy the server, edit the copy, reload."""
    import shutil
    dst = tmp_path / "scripts" / "mcp"
    shutil.copytree(SERVER.parent, dst, ignore=shutil.ignore_patterns("__pycache__"))
    server = dst / SERVER.name
    monkeypatch.setattr(sys.modules[__name__], "SERVER", server)
    c = Client()
    try:
        assert c.request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                        "clientInfo": {"name": "reload-test", "version": "1"}}) is not None
        c.send({"jsonrpc": "2.0", "method": "notifications/initialized", "params": {}})
        names = {t["name"] for t in c.request("tools/list", {})["result"]["tools"]}
        assert "zz_added_later" not in names
        src = server.read_text(encoding="utf-8")
        marker = '        Tool(\n            name="reload_mcp_tools",'
        assert marker in src
        server.write_text(src.replace(marker, '        Tool(name="zz_added_later", description="test", '
                                              'inputSchema={"type": "object", "properties": {}}),\n' + marker, 1),
                          encoding="utf-8")
        body = json.loads(c.request("tools/call", {"name": "reload_mcp_tools", "arguments": {}})
                          ["result"]["content"][0]["text"])
        assert body["success"] and body["added"] == ["zz_added_later"], body
        assert "zz_added_later" in {t["name"] for t in c.request("tools/list", {})["result"]["tools"]}
    finally:
        c.close()


def test_reload_also_reloads_helpers_imported_on_first_use():
    """EndarSpire2 2027-01-02: import_character kept its old code after a reload - character_mcp is imported the
    first time the tool runs and was not in the reload list."""
    c = Client()
    try:
        assert c.request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                        "clientInfo": {"name": "reload-test", "version": "1"}}) is not None
        c.send({"jsonrpc": "2.0", "method": "notifications/initialized", "params": {}})
        # a call that fails fast but imports the helper
        c.request("tools/call", {"name": "import_character", "arguments": {"path": "no_such_file.glb"}})
        body = json.loads(c.request("tools/call", {"name": "reload_mcp_tools", "arguments": {}})
                          ["result"]["content"][0]["text"])
        assert body["success"] is True, body
        assert "character_mcp" in body["modules_reloaded"], body
    finally:
        c.close()
