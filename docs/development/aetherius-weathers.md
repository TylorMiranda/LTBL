# Aetherius weathers

Aetherius ships its own weather set, built around Physical Sky, so no separate weather mod (Azurite and the like) is needed.

## Approach

- No plugin. The Aetherius Weathers feature (`src/Features/LTBL/Weathers.cpp`, setting "Use the Aetherius weathers") reads `Data/SKSE/Plugins/LTBL/AetheriusWeathers.json` at data load and writes its values straight into the game's weather (WTHR) and region (REGN) forms.
- Our values always win. Whatever any plugin set on those forms, in any load order, is replaced for every field the table carries. Regions the table doesn't list are left alone, so weather mods' own new regions and weathers elsewhere keep working. Turn the feature off to use another weather mod.
- Vanilla weather forms are reused, not replaced, so Physical Sky's per-weather presets keyed by vanilla form IDs (`features/Physical Sky/SKSE/Plugins/CommunityShaders/Presets/Default Physical Sky/Weather/<formID>~<plugin>/`) keep applying.
- The table holds field values and form references (plugin + local ID) only, never record data. It is generated from the game's masters with `tools/aetherius-weathers/build.py --data <Data folder>` and committed as a package asset. Regenerate it when the tuning or the region tables change.
- The feature logs one line per weather and region it sets, and names any entry it skips (bad value, missing form) in the SKSE log. A referenced form the game doesn't have keeps the game's value for that field.

## What each weather sets

For the 60 weathers the generator tunes: all 17 weather colours for sunrise, day, sunset and night; fog distances and powers; the DATA block (wind, transitions, sun glare and damage, precipitation and thunder fades, lightning colour and frequency, flags, visual effect timing); directional ambient (DALC) for the four times; every cloud layer's texture, speed, colours and alpha, layer count and disabled bits; and the image space, volumetric lighting, precipitation, visual effect and lens flare references.

Regions get their whole weather list replaced. Existing list entries are reused in place and only missing ones are allocated, so nothing the game owns is freed.

## Built for Physical Sky

Physical Sky draws the sky, the sun and moon discs and aerial perspective itself, and with "Override Directional Light" (on by default) it also supplies the sunlight colour through Sky Sync. So the tuning leaves the weather's sky, sun, sunlight and fog colours and fog distances as vanilla has them; changing them would only show where Physical Sky is off (interiors and worldspaces outside its whitelist).

What the weather still owns under Physical Sky, and what the tuning changes:

- Ambient light: the NAM0 ambient colour and the DALC directional ambient and specular colours are moved 15% toward their own luminance, so shade is neutral rather than warm or cold.
- Sun glare: Sky Sync scales the sun glare by the weather's sun glare value. Fair weathers get at least 160.
- Precipitation, lightning, image spaces and cloud layers stay vanilla; Physical Sky's volumetric clouds draw over the vanilla cloud textures where they are on.

Snow and ash accumulation stay with Snow Cover, which reads the weather's snow flag.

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

## Summer afternoon storms

The Whiterun plains are continental plains, so in summer they get afternoon showers and thunderstorms (setting "Summer afternoon storms", on in the Skyrim MAX pack, with "Storm days at the height of summer", default 0.6).

- Regions: every Tundra-climate region with precipitation (Whiterun Tundra, Whiterun, the Dragonsreach region). The generator writes each one's `afternoonStorms` roles from its own weather list: building (cloudy), shower (overcast rain), thunderstorm (rain storm with lightning) and clearing (clear).
- Season (`src/Features/LTBL/AfternoonStorms.h`): Sun's Height through day 10 of Hearthfire. The daily chance rises over the first 10 days of Sun's Height, holds at the set peak through Last Seed, and falls to nothing over Hearthfire's first 10 days.
- Each game day is a storm day or not from a fixed roll on its day count, so it never changes mid-day or on reload. 60% of storm days are thunderstorms, the rest showers.
- On a storm day: clouds build from 11:00, the storm passes 13:00 to 18:00, it clears from 18:00, and from 20:00 the region's normal chances take over. Outside the season, on other days and at other hours, the region's normal tuned chances apply.
- The feature checks once per game hour, and when the region or day changes, from the sky update, and sets the weather through SKSE's task queue with the normal (not accelerated) transition, so Sky Sync's minimum change time applies.
- Weather forced by a quest or the console is left alone: nothing changes while the sky has an override weather, or while the current weather is not one of the region's own weathers or the one the feature last set.

## Still to do

- Dawnguard is not included yet; Dragonborn is included when its masters match.
- Per-weather Physical Sky presets for the Aetherius look (cloud cover per kind, storm presets).
- In-game tuning pass per climate.

## Physical Sky sky checkers (fixed)

Seen in game with Physical Sky on: black and white checker tiles in the sky.

Volumetric clouds trace one of 16 checkerboard phases per frame at quarter resolution and rebuild the rest from history (`CloudTemporal.hlsli`). The traced phase blends its new sample into history by how far the pixel moved since the last frame, and that motion was measured with the jittered view-projection matrices. Under TAA or an upscaler the sub-pixel jitter alone pushed the blend to full replacement on a still view, so every frame the traced phase took the new, noisy sample while the other 15 phases kept older history, and the difference showed as a checker pattern.

The fix, ported from upstream Open Shaders (841f7a45, from Bottled Shaders), measures that motion with the unjittered matrices, and drops temporal history in the frame the upscaler's render scale changes, since history at the old resolution no longer lines up.
