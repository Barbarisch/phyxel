"""Keep generated diagnostic artifacts out of the Git repository."""

from __future__ import annotations

import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs" / "evidence"
ALLOWED_SUFFIXES = {".md", ".ps1", ".py", ".sh", ".txt"}
MAX_FILE_BYTES = 2 * 1024 * 1024
MAX_TOTAL_BYTES = 20 * 1024 * 1024


def _tracked_evidence() -> list[Path]:
    result = subprocess.run(
        ["git", "ls-files", "docs/evidence"],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    return [ROOT / line for line in result.stdout.splitlines() if line]


def test_tracked_evidence_stays_small_and_reproducible():
    files = _tracked_evidence()
    disallowed = [
        path.relative_to(ROOT).as_posix()
        for path in files
        if path.suffix.lower() not in ALLOWED_SUFFIXES
    ]
    oversized = [
        (path.relative_to(ROOT).as_posix(), path.stat().st_size)
        for path in files
        if path.stat().st_size > MAX_FILE_BYTES
    ]
    total_bytes = sum(path.stat().st_size for path in files)

    assert not disallowed, (
        "generated evidence must stay local/untracked; first offenders: "
        + ", ".join(disallowed[:20])
    )
    assert not oversized, f"tracked evidence files over 2 MiB: {oversized}"
    assert total_bytes <= MAX_TOTAL_BYTES, (
        f"tracked evidence is {total_bytes} bytes; limit is {MAX_TOTAL_BYTES}"
    )
