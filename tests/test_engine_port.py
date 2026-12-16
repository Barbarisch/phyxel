"""engine_port: find the process holding an engine API port (feedback 2026-12-16 restart_engine bug)."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "mcp"))
import engine_port  # noqa: E402

NETSTAT = """
Active Connections

  Proto  Local Address          Foreign Address        State           PID
  TCP    0.0.0.0:135            0.0.0.0:0              LISTENING       1224
  TCP    127.0.0.1:8120         0.0.0.0:0              LISTENING       45944
  TCP    127.0.0.1:8120         127.0.0.1:53000        ESTABLISHED     45944
  TCP    127.0.0.1:53000        127.0.0.1:8120         ESTABLISHED     8396
  TCP    [::]:8090              [::]:0                 LISTENING       777
"""


def test_listener_pid_is_the_listening_socket_not_a_client():
    assert engine_port.parse_netstat_listener(NETSTAT, 8120) == 45944
    assert engine_port.parse_netstat_listener(NETSTAT, 8090) == 777   # IPv6 address form
    assert engine_port.parse_netstat_listener(NETSTAT, 53000) is None  # only a client connection
    assert engine_port.parse_netstat_listener(NETSTAT, 812) is None    # no prefix matches


def test_tasklist_image():
    assert engine_port.parse_tasklist_image('"phyxel.exe","45944","Console","1","5,005,164 K"\n') == "phyxel.exe"
    assert engine_port.parse_tasklist_image("INFO: No tasks are running which match the specified criteria.") is None
    assert engine_port.parse_tasklist_image("") is None


def test_live_port_owner_reports_a_free_port_as_none():
    if not sys.platform.startswith("win"):
        return
    assert engine_port.port_owner(1) is None
