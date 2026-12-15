# Evidence working area

This directory is for reproducibility scripts and compact, human-readable
summaries. Generated screenshots, videos, logs, traces, and raw measurement
datasets are local run artifacts and are intentionally not stored in Git.

Keep measured conclusions and the commands needed to reproduce them in the
relevant design document. Keep reusable probes as source (`.py`, `.ps1`, or
`.sh`). A compact `.txt` or `.md` summary may be committed when it adds detail
that does not belong in the design document.

Tracked files here are limited to:

- `.py`, `.ps1`, and `.sh` reproducibility source;
- `.md` and `.txt` summaries;
- 2 MiB per file and 20 MiB for the directory in total.

The capture tools may continue writing generated artifacts here. Git ignores
those outputs. Evidence needed for a durable automated regression belongs in a
small fixture under `tests/fixtures`, not in this directory.
