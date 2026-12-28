# Localization

One project-local contract shared by the editor and packaged games (feedback 2026-12-25, EndarSpire2).
Code: `engine/include/core/Localization.h`, `engine/src/core/Localization.cpp`; text drawing in
`engine/src/ui/BitmapFont.cpp`. Tests: `tests/core/LocalizationTest.cpp`.

## Authoring

- **Keys, not literals.** Any player-visible string may be `"@key"` (key = letters, digits, `.`, `_`, `-`):
  game name, NPC names, objective titles and descriptions, subtitles and speakers, dialogue text, item names
  and descriptions, menu/HUD labels and buttons. `"@@text"` is a literal `@text`.
- **Catalogs:** `<project>/resources/locale/<id>.json`, either
  `{"name": "Deutsch", "fallback": "en", "strings": {"menu.new": "Neues Spiel"}}` or a flat
  `{"menu.new": "Neues Spiel"}`. The engine may ship `resources/locale/<id>.json` too; project keys override
  engine keys per locale. UTF-8.
- **game.json:** `"localization": {"default": "en", "fallback": "en", "locale": "de"}` (all optional;
  default `en`, fallback = default, locale = default). A scene definition without the block keeps the game's.

## Runtime

- **Lookup:** current locale -> that catalog's own `fallback` chain -> the game's `fallback` -> `default`.
  A whole-string key found nowhere is drawn as the raw `@key` (visible on purpose) and listed under
  `missing_at_runtime`.
- **Inline references:** `"@a.b"` inside other text (a name a provider concatenated, "Talk to @npc.bob") is
  replaced only when a catalog has it, and only for keys containing a `.`, so ordinary `@` in prose survives.
- **Where it resolves:** at draw and measure time in `BitmapFont` (and before word-wrapping, and before the
  inventory caption abbreviates a name). Every UISystem widget, the layout lint and wrapping therefore see
  the translated text, and switching locale takes effect next frame with no rebuild.
- **Switching:** `GET/POST /api/localization` (`{"locale": id}`), MCP `localization`, trigger action
  `{"type":"set_locale","locale":"de"}` (editor and packaged games). An unknown id is refused with the ids
  there are. A locale chosen at runtime survives a scene load.
- **Pseudo locale** `pseudo` (built in): every catalog string as `[text~~~]`, padded to 135 % of its length
  per line. Literal (unlocalized) strings are left alone, so they stand out. Use it to run the real UI
  against long translations.

## Fonts

The UISystem TTF (JetBrains Mono) is baked at startup with ASCII, Latin-1 + Latin Extended-A, Greek,
Cyrillic, general punctuation, euro and trademark (545 glyphs, 1024x1024 R8 atlas). Text is decoded as
UTF-8. A codepoint the font lacks is drawn as `?` and reported as `missing_glyphs` (`U+XXXX`).
**Not covered:** CJK, Arabic/Hebrew (and right-to-left layout), Indic scripts: they need a second font and
a larger or paged atlas. ImGui editor panels are not localized (editor tooling, not game UI).

## Validation

`validate_game_definition` warns about every `"@key"` in the definition that no catalog resolves (it would
show as the raw key) and, per non-default locale, how many of the used keys it lacks (they fall back).

## Packaging

`tools/package_game.py` ships the engine's `resources/locale` with the project's catalogs merged over it
key by key into the package's `resources/locale` (a packaged game has no project dir at runtime).

## Design keys (FeatureDesignKeys.md)

- **Pipeline:** data only (catalog files + one lookup), no generation stage touched.
- **API:** `/api/localization` GET/POST in both hosts, MCP `localization`, trigger action `set_locale`,
  validation warnings.
- **Visual test:** a small Flat test project with `en`/`de`/`ru` catalogs: German subtitle with umlauts,
  ß and en dash; Russian with English fallback for a missing key and two CJK characters drawn `?` and
  reported; pseudo locale bracketed and padded.
- **Performance tier:** a string without `@` costs one `find`; a keyed string one mutex-guarded map lookup
  per draw and measure. Negligible at every tier.

## Not built yet

- A player-facing language setting in the shipped settings screen (games can call `set_locale` from their
  own menu button today) and persisting the choice in the player profile.
- Plural / argument formatting (`{count}` substitution) and per-locale number formats.
- Extra fonts for CJK / RTL scripts.
