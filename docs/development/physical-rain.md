# Physical Rain

Physical Rain replaces the game's rain streaks with simulated drops on the Physical Particles
runtime, in the same way Physical Snow and Physical Ash replace their precipitation. It lives in
`src/Features/ScreenSpacePhysicalParticles/PhysicalRain/` with its shader in
`features/Physical Rain/Shaders/PhysicalRain/PhysicalRain.hlsl`.

## What the player sees

1. **Falling drops.** Rain falls around the camera in a view-sector cylinder, the same emitter
   shape Physical Ash uses. It follows the weather: the live rain intensity and its fade-in and
   fade-out, read with `Util::Rain::ReadWeatherRain`, the same reading Wetness Effects uses.
2. **Splash.** Where a drop hits the ground, a roof, a rock or a leaf, it throws up a short crown.
3. **Bead and drip.** The drop then becomes a bead that runs down the slope under gravity and
   drips off edges, and soaks in after the bead lifetime.
4. **Runoff.** Water gathers on the ground and runs downhill. Where it reaches a river, lake or
   the sea, it ripples the water and is gone.

## Falling drops: pre-baked, not simulated

Drops are cheap. Each falls at a fixed speed worked out once for its size and carried by the wind,
with no per-drop aerodynamics. Three size bands (drizzle 0.5-1.2 mm, medium 1.2-2.5 mm, large
2.5-5 mm) each get their own simulation profile, template and emitter:

- **Fall speed:** still-air terminal velocity (Atlas et al. 1973), from about 3 m/s for
  drizzle to 9 m/s for large drops.
- **Shape:** axis ratio (Andsager 1999); large drops are flattened, and are drawn slightly wider.
- **Mix:** Marshall-Palmer size distribution. The rain rate is taken from the weather's
  intensity, from 1 mm/h up to 50 mm/h. A heavier rain rate shifts the mix towards large drops.
- **Look:** each drop is drawn as the streak it traces during one exposure (speed times
  *Streak length*), with a slight shimmer.

The drop math is in `RainPhysics.h` and tested in `tests/cpp/test_physical_rain.cpp`.

## Contact

Each fall profile has collision rules:

| Hits | Result |
| --- | --- |
| World solid, vegetation | Switches to the Bead profile (age reset). The first 0.12 s draws the splash. |
| Water | Removed. The game's own rain ripples stay. |
| Characters | Removed. Wetness Effects already draws rain on characters. |

The Bead profile has gravity, drag and a sliding collision. On a slope the bead runs, and at an
edge it falls off as a drip and keeps sliding where it lands. Drops stop at roofs because the
fall profiles query the overhead height field.

With **Drops bead and drip** turned off, a landed drop lives only long enough to splash.

## Runoff

Runoff runs on the CPU, independent of the camera and of the particle budget, on a 48 x 48 grid of
128-unit cells (about 88 m across) centred on the player:

1. **Sampling.** Terrain height and the water surface height of each cell are sampled over
   several frames, 160 samples per frame, with `TES::GetLandHeight` and `TES::GetWaterHeight`.
2. **Recentring.** The grid moves by whole cells when the player has moved six cells. Water
   already on the ground stays where it was.
3. **Rain in.** Every 0.1 s, rain adds water to every open cell.
4. **Soaking in.** *Soaking in* takes water away from every cell.
5. **Flow.** Each cell passes some of its water to its steepest lower neighbour. How much depends
   on the slope.
6. **Hollows.** Water pools in hollows, capped at 30 mm. Any excess soaks away, so the ground
   never floods.
7. **Time scale.** Rain and soaking run 20 times faster than real time. Real rates would take
   hours to show.
8. **Into rivers and lakes.** Cells under a water body never hold sheet water. Whatever flows in
   is counted. Every 0.5 s, the strongest 24 inflows become ripples through
   `TESWaterSystem::AddRipple`, and the count is cleared.
9. **Storm swell.** In a thunderstorm, ripples are up to 35% larger. This is *Storm swell*.
   Nothing changes the height of any water body, so there are no flash floods.
10. **Visible streams.** The 12 cells carrying the most water each get a small emitter. It seeps
    rivulet particles onto the ground, which slide downhill and vanish when they touch water.

After the rain stops, sheet water keeps running until it soaks in, then the streams stop.

## The game's rain

While Physical Rain is falling and **Hide the game's rain** is on, the rain particle technique
(`0x5C00006A`) is skipped through a `BSParticleShader::SetupTechnique` hook. This is the same
hook Physical Ash uses to hide the game's ash.

Rain Refraction refracts the game's rain streaks, so it has nothing to refract while they are
hidden.

Wetness Effects runs independently of Physical Rain:

- surface wetness
- puddles
- splash and ripple normals
- wall rain
- character droplets

## Cost and toggles

- **Density** is the main cost. At 8 drops/m3/s with the default 14 m radius and 10 m height,
  heavy rain keeps roughly 30-40k drops alive.
- **Maximum drops** caps the live budget, and the runtime drops the oldest beyond it.
- **Drops bead and drip** off cuts surface particles to a short splash.
- **Runoff** off stops the CPU grid, the streams and the ripples.
- The feature can be turned off entirely, or disabled at boot.
