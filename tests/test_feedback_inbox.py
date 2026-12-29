"""engine_feedback_status must carry the engine session's replies to the game sessions (feedback 2026-12-28:
both sessions reported "nothing asks us for more" - the tool returned only each entry's first 240 chars)."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts" / "mcp"))
import feedback_inbox  # noqa: E402

INBOX = """# Feedback inbox

---
<!-- engine-status:start -->

## Engine status for game-dev sessions

**Newest promoted build: git abc123 (2026-12-28).** New: things.

**GameA:**
1. *Grips (12-22):* equip a weapon and
   report the contact readback.
2. *Decals:* QUESTION: is soft enough?

**GameB:**
1. *Hover:* do the click check.
<!-- engine-status:end -->

## 2026-12-22 \u2014 GameA \u2014 feature-request
Two-handed grips please.

**Engine note 2026-12-22:** built - equip one and report contact.

## 2026-12-23 \u2014 GameB \u2014 bug
Hover turns the camera.
"""


def test_status_returns_the_engine_notes_and_this_sessions_requests(tmp_path):
    inbox = feedback_inbox.inbox_path(tmp_path)
    inbox.parent.mkdir(parents=True, exist_ok=True)
    inbox.write_text(INBOX, encoding="utf-8")
    r = feedback_inbox.status(tmp_path, "GameA")
    req = r["engine_status"]["requests"]
    assert list(req) == ["GameA"]                                     # only this session's list
    assert req["GameA"][0].endswith("report the contact readback.")   # wrapped lines joined
    assert "QUESTION" in req["GameA"][1]
    assert r["engine_status"]["newest_build"].startswith("**Newest promoted build: git abc123")
    (entry,) = r["entries"]
    assert entry["status"] == "open" and entry["summary"] == "Two-handed grips please."
    assert entry["engine_notes"] == ["**Engine note 2026-12-22:** built - equip one and report contact."]
    assert "engine_notes" not in feedback_inbox.status(tmp_path, "GameB")["entries"][0]
    everyone = feedback_inbox.status(tmp_path, None, include_all=True)["engine_status"]["requests"]
    assert set(everyone) == {"GameA", "GameB"}
