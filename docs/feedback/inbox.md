# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---

## 2026-12-05 - Release editor - bug: editor target omits linked Python runtime DLL

`build_project {config: Release}` succeeds, but the resulting
`build/editor/Release/phyxel.exe` exits before `main()` with Windows status
`0xC0000135`. `dumpbin /DEPENDENTS` confirms the editor links `python312.dll`,
while the editor output directory and repository-root runtime copy contain no
DLL. The same build correctly copies `python312.dll` beside every Release test
executable. Adding `build/tests/Release` to the editor process's inherited PATH
allows the freshly built Release editor to boot the project and reach API ready,
proving that this is runtime packaging rather than an engine/project crash.
The editor target should receive the same linked-Python runtime copy contract as
tests and packaged games. Regression gate: after a clean Release build, launch
`build/editor/Release/phyxel.exe --project <project>` from an environment whose
PATH contains no Python installation; it must reach engine readiness without
borrowing a test directory.
