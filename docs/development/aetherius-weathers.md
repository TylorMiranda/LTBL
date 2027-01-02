# Aetherius weathers

Aetherius ships its own weather plugin, built around Physical Sky, so no separate weather mod (Azurite and the like) is needed.

## Approach

- Override the vanilla weather (WTHR) and region (REGN) records instead of adding new forms. Physical Sky's per-weather presets are keyed by vanilla weather form IDs (`features/Physical Sky/SKSE/Plugins/CommunityShaders/Presets/Default Physical Sky/Weather/<formID>~<plugin>/`), so every preset keeps applying.
- Generate the plugin from the player's own masters with `tools/aetherius-weathers/build.py`, so nothing from Skyrim.esm is redistributed.
- Sky colour, clouds and atmosphere come from Physical Sky. The plugin sets what the weather record still owns: sun and ambient colour, fog distance, sun glare, precipitation and how often each weather happens where.

## Weather kinds

Clear, Cloudy, Fog, Rain, Storm (thunder), Snow, Blizzard, Ash, Ash storm. Kinds are read from vanilla editor IDs, and each region keeps the weather family it already uses (`...TU`, `...FF`, `...RE` and so on), with the generic vanilla weather as fallback.

## Regions (chance in percent)

| Climate | Clear | Cloudy | Fog | Rain | Storm | Snow | Blizzard | Ash | Ash storm |
|---|---|---|---|---|---|---|---|---|---|
| Tundra (Whiterun) | 45 | 25 | 5 | 15 | 10 | | | | |
| Pine Forest (Falkreath) | 30 | 25 | 15 | 20 | 10 | | | | |
| Fall Forest (the Rift) | 45 | 25 | 10 | 15 | 5 | | | | |
| Reach | 35 | 25 | 15 | 15 | 10 | | | | |
| Marsh (Hjaalmarch) | 15 | 25 | 30 | 15 | 5 | 10 | | | |
| Coast (Dawnstar, Winterhold) | 20 | 25 | 15 | | | 25 | 15 | | |
| Snow (the Pale) | 20 | 20 | 10 | | | 30 | 20 | | |
| Volcanic Tundra | 45 | 25 | 10 | 15 | 5 | | | | |
| Mountains | 20 | 20 | 15 | | | 25 | 20 | | |
| Solstheim ash | 25 | 25 | | | | | | 35 | 15 |

Regions are matched by the weather family in their current list when at least half of it is suffixed family weathers, otherwise by editor ID keywords. Regions that match neither are left as they are, and so are:

- light effect, quest and dungeon-mood regions (`FXLight*`, Blackreach, Apocrypha, the Blue Palace wing, Labyrinthian, Deepwood Redoubt, Fallowstone, Darklight Tower, Japhet's Folly);
- regions where less than half the list is ordinary weather.

`...NoPrecip` regions keep only Clear, Cloudy and Fog from their climate. Each kind keeps 20% of its share for the region's `_A` (aurora) weather where it has one. Chances are rescaled to sum to 100.

## Look

- Ambient: 15% toward neutral grey.
- Sun and sunlight: warmer at sunrise and sunset, slightly warmer by day.
- Fair weather: 30% farther day fog, sun glare at least 160.

Snow and ash accumulation stay with Snow Cover, which reads the weather's snow flag.

## Still to do

- Dragonborn regions need Dragonborn.esm to share our master order (checked at build time; skipped otherwise). Dawnguard is not included yet.
- Per-weather Physical Sky presets for the Aetherius look (cloud cover per kind, storm presets).
- Build step and packaging: run the generator in CI against a provided Data folder, or ship it as a first-run tool.
- In-game tuning pass per climate.

## Physical Sky sky checkers

Observed in game with Physical Sky on: black and white checker tiles in the sky, and a grey staircase of squares in the top-left corner.

Volumetric clouds trace a quarter-resolution checkerboard (one of 16 phases per frame) and rebuild the rest from history (`CloudTemporal.hlsli`). A checker pattern in the sky means the untraced phases are not being filled, so history is being rejected or reset every frame. Candidates, in order:

1. `volMainHistoryValid` cleared each frame. It is reset on unified-medium changes (`VolumetricClouds.cpp`, `viewAtmosphere.IsReady()`), generated cloud noise updates (`PhysicalSky.cpp`, `cloudNoiseGenerator.Update`), storm and local NDF edits, and when the sun direction is unavailable.
2. History reprojection rejected by depth (`abs(sceneDepth - result.metadata.y) <= 0.064`), which can fail every frame if scene depth differs from what the clouds stored (reverse-Z or upscaler depth).
3. Render size versus texture size under upscaling (`GetDynamicResolutionParams1`). The corner squares fit low-resolution trace tiles being drawn at the wrong scale.

Not fixed yet. Next step: capture one frame with Physical Sky on and log `volMainHistoryValid` per frame, with Upscaling on and off.
