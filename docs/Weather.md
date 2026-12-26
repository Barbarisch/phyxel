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

## What each value drives

| Value | Drives |
|---|---|
| fog | Density of the height fog (`fog_composite.frag`). Sun shafts in it remain a tier switch (`shafts.enabled`). |
| rain, snowfall | Falling streaks and flakes (`weather_rain.frag`), stopped under roofs by the cover map. |
| wetness, puddles, snowCover | Surface darkening, gloss, puddle mirrors and snow tops (`phxWeatherSurface`). |
| wind | Grass and foliage sway (`WindSystem` speed and gustiness), water wind speed, and the lean of rain and snow. |
| overcast | Takes up to 85% of the direct sun or moon light. The sky fill is untouched, so an overcast day is flat, not dark. |

## Relation to the quality knobs

Once weather is set (`owned` in the status), it is the only source of fog density and of the
wet/snow/rain amounts; the `fog.density` and `weather.*` knobs are ignored. With no weather set those
knobs still work, as a lab stand-in. A measuring view (tone-map curve 0, shadow debug) draws no
weather.

## Not built

- Clouds in the sky: `overcast` dims the sun but the sky dome still looks clear.
- Weather that changes by itself (a forecast), or that depends on biome or temperature. A game sets it.
- Saving the current weather with a world save: a load starts from the `game.json` block.
- Rain sound, splashes, lightning.
- Characters, grass and foliage do not get wet or snowy; only world surfaces do.
- Scripting (`phyxel.*` Python) access.
