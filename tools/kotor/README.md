# tools/kotor — KOTOR Endar Spire test harness

These tools turn a **locally installed, purchased copy** of *Star Wars: Knights of the Old
Republic* (2003) into a private Phyxel test project. That project is a known, complete reference
level, used to exercise engine features end to end: doors, combat, party, loot, cinematics,
interior lighting and packaging. The engine features themselves are generic. Nothing here is
KOTOR-only engine behaviour.

**No game data lives in this repository.** The importers read your own install and write to a
private output directory that you choose. Generated audio is marked `redistributable: false`.
Never commit importer output, extracted audio, or a packaged build made from it.

| File | Purpose |
|---|---|
| `kotor_import.py` | Reads the Endar Spire module from an install and writes a deterministic greybox import and a generated game project |
| `kotor_private_audio.py` | Resolves dialogue, music, ambience and SFX from the install; deobfuscates (PyKotor), normalizes and safety-gates them into a project-local catalog overlay |
| `kotor_structure_audit.py`, `center_kotor_fixtures.py` | Structural audits and fixture centring for the imported room templates (single-ceiling, sealed-hull invariants) |
| `probe_kotor_slice.py`, `probe_kotor_loot.py`, `probe_kotor_party.py`, `probe_kotor_playthrough.py` | Drive a running engine or `--test` standalone through the slice: doors, loot, party commands, the full playthrough |
| `kotor_requirements.txt` | Optional Python dependencies (PyKotor and related) |

Usage:

```
uv run --with-requirements tools/kotor/kotor_requirements.txt \
  python tools/kotor/kotor_import.py <path-to-swkotor> --output <private-output-dir>
```

Tests: `python -m pytest tests/kotor` from the repository root. They use synthetic fixtures and
need no game install.

Docs: [`docs/kotor/KotorEndarSpireStudy.md`](../../docs/kotor/KotorEndarSpireStudy.md) is the
feature register (KES-F01…). [`docs/kotor/EndarSpireManualAcceptance.md`](../../docs/kotor/EndarSpireManualAcceptance.md)
is the human checklist, and [`docs/kotor/EndarSpireHandoff.md`](../../docs/kotor/EndarSpireHandoff.md) is the
session handoff log.
