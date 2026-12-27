# Weather

Weather is **world state**: it decides what a place looks like right now (clear, misty, raining,
snowed in). It is not a quality setting. The quality tier (`/api/quality`) decides only how
expensively the weather is drawn, never whether it exists.

Code: `Core::WeatherSystem` (`engine/include/core/WeatherSystem.h`), owned by `RenderCoordinator`
(`getWeather()`), read each frame by `RenderCoordinatorScreenFx.cpp`. Tests:
`tests/core/WeatherSystemTest.cpp`.

## Default

A fresh engine has **no weather** and draws nothing for it. Weather starts when a world's
`game.json` carries a `weather` block or a caller posts to `/api/weather`.

## Setting it

| From | How |
|---|---|
| `game.json` | top-level `"weather": { ... }` (editor and shipped game) |
| HTTP | `GET /api/weather`, `POST /api/weather { ... }`, `POST /api/weather {"reset": true}` |
| MCP | `get_weather`, `set_weather` |

The block (every field optional):

```json
"weather": { "preset": "rain", "transitionSeconds": 20,
             "fog": 0.02, "rain": 0.7, "snowfall": 0, "wind": 6, "overcast": 0.5,
             "wetness": 0.4, "puddles": 0.1, "snowCover": 0,
             "accumulationScale": 1, "paused": false }
```

A bad block is refused with the field named (unknown preset, value out of range); nothing is clamped.

## The sky: presets

`preset` sets five sky values; a value given beside it overrides that one value.
`transitionSeconds` blends from the current sky to the new one.

| Preset | fog (per m) | rain | snowfall | wind (m/s) | overcast |
|---|---|---|---|---|---|
| clear | 0 | 0 | 0 | 2 | 0 |
| overcast | 0.003 | 0 | 0 | 3 | 0.6 |
| mist | 0.03 | 0 | 0 | 1 | 0.4 |
| fog | 0.08 | 0 | 0 | 0.5 | 0.6 |
| drizzle | 0.006 | 0.25 | 0 | 3 | 0.55 |
| rain | 0.012 | 0.7 | 0 | 6 | 0.7 |
| storm | 0.02 | 1 | 0 | 14 | 0.85 |
| snow | 0.012 | 0 | 0.6 | 3 | 0.6 |
| blizzard | 0.06 | 0 | 1 | 16 | 0.8 |

`mist` is the reference engine's default fog density. Every other number is an authored starting
point, not a measurement, and is expected to be tuned by eye.

## The ground: follows the sky

`wetness`, `puddles` and `snowCover` are integrated from the sky, at these rates per real second
(times `accumulationScale`):

- Rain wets the ground toward `0.3 + rain` (full rain: dry to wet in about 30 s). With no rain it dries in 4 minutes.
- Puddles fill only on ground more than half wet, so a drizzle never pools. They drain in 5 minutes.
- Snow lays while it falls (full snowfall: 2 minutes to cover) and melts in 5 minutes, three times faster under rain.

Giving `wetness`, `puddles` or `snowCover` in a block sets it directly (a scene that opens on wet
streets). `paused` freezes both the transition and the ground.

## Automatic weather

`"auto": true` lets the weather change by itself. Every `autoMinutes` (default 8, each period 0.5 to
1.5 times that) it draws the next preset from the climate of the biome under the camera and blends to
it over at most 60 s. The sequence is a pure function of `autoSeed`, the step number and the climate,
so the same world gives the same weather. A preset given beside `auto` holds for one period first.

| Climate | Biomes (by name) | Never |
|---|---|---|
| cold | snow, tundra, taiga, alpine | rain, drizzle, storm |
| dry | desert, savanna | snow, blizzard, mist, fog, drizzle; rain is rare |
| wet | jungle, swamp, rain(forest) | snow, blizzard |
| temperate | everything else | snow, blizzard |

The weights are authored starting points (`WeatherSystem::climates()`).

## Saved with the world

The weather (sky, ground state, a blend in progress, the automatic step) is written to the world
database (`world_meta["weather_state"]`) whenever the editor saves the world, and restored when that
world is opened; a saved state wins over the `game.json` block. A packaged game has no world-save path
yet (a standalone parity gap), so it starts from its `game.json` block each run.

## What each value drives

| Value | Drives |
|---|---|
| fog | Density of the height fog (`fog_composite.frag`). Sun shafts in it remain a tier switch (`shafts.enabled`). |
| rain, snowfall | Falling streaks and flakes (`weather_rain.frag`), stopped under roofs by the cover map. |
| wetness, puddles, snowCover | Surface darkening, gloss, puddle mirrors and snow tops (`phxWeatherSurface`). |
| wind | Grass and foliage sway (`WindSystem` speed and gustiness), water wind speed, and the lean of rain and snow. |
| overcast | Takes up to 85% of the direct sun or moon light; greys the sky fill and the distance haze; sets the cloud cover (`mix(0.2, 1.0, overcast)`) when clouds are drawn, or a flat grey sky when they are not. |
| rain, snowfall (again) | Haze in the air at every height, so distant terrain fades into the sky. |

## Relation to the quality knobs

Once weather is set (`owned` in the status), it is the only source of fog density and of the
wet/snow/rain amounts; the `fog.density` and `weather.*` knobs are ignored. With no weather set those
knobs still work, as a lab stand-in. A measuring view (tone-map curve 0, shadow debug) draws no
weather.

## Not built

- Clouds do not cast shadows on the ground; overcast dims the sun everywhere at once.
- Weather that differs from place to place within one view (a storm front), or follows temperature.
- Weather saved by a packaged game (no world-save path there yet).
- Rain sound, splashes, lightning.
- Characters, grass and foliage do not get wet or snowy; only world surfaces do.
- Scripting (`phyxel.*` Python) access.
