# Ocean Waves

Sea swell, surf and tides for Aetherius. One wave function, written once in
`features/Ocean Waves/Shaders/OceanWaves/OceanWaveMath.hlsli`, is compiled by the water
shader and by the plugin (`src/Features/OceanWaves/OceanWaveMath.h` includes the same file
through a small C++ shim), so the surface the player sees and the surface gameplay code asks
about are the same numbers for the same inputs.

## What drives the waves

1. **Swell.** A long-period swell arrives from the open sea. Its travel direction is a steady
   prevailing direction per coast: the Sea of Ghosts and Solstheim get swell from the
   north-northwest, travelling south-southeast. It drifts by up to about 20 degrees over an
   11-day cycle and never follows the local weather.
2. **Refraction and shoaling.** Near shore the swell slows with depth, turns toward the local
   up-slope direction of the seabed and grows in height, so breakers line up with the depth
   contours, come in square to the beach and wrap around points. Depth comes from the
   bathymetry grid below.
3. **Weather.** The weather sets the swell height and period only: calm fair weather gives a
   small, short swell, rain a larger one, storms the largest and longest. It does not turn
   the swell.
4. **Wind chop.** Local wind adds short, steep wind waves and whitecaps out at sea. This part
   follows the wind direction (the Wind feature's ambient wind when loaded, otherwise the
   weather's wind direction) and fades out in shallow water.
5. **Tide.** Masser and Secunda each raise a twice-daily tide. Masser's lunar day is 24.8 hours
   and Secunda's 25.6 hours, so the two drift in and out of step about every 33 days: spring
   tides when they line up, neap tides when they oppose. Full and new moons strengthen both.
   The engine's water plane never moves. The tide shifts the surf instead: at high tide the
   water counts as deeper for the surf math, so waves break closer to the beach, the swash
   runs further up and the swell is a little stronger.

## Wave model

- Three swell trains around the swell direction (periods 1.0, 0.8 and 0.62 of the peak period)
  and three wind-chop trains around the wind direction, each a Gerstner wave with a fixed
  phase offset.
- Wavelength in shallow water from the Eckart approximation of the dispersion relation,
  `k = k0 / sqrt(tanh(k0 h))`.
- Shoaling coefficient from the group velocity ratio, capped at 1.8.
- Depth-limited breaking at `H = 0.78 h`: heights are capped there and the excess drives the
  surf foam.
- Crest foam from the Gerstner Jacobian, whitecaps from the chop steepness.
- Swash: where the seabed is just above still water, a run-up sheet moves up and back with
  the swell period; its reach grows with breaker height and the tide.

Units inside the math are metres and seconds; 70 game units are one metre.

## Bathymetry grid

The plugin samples `TES::GetLandHeight` on a 256 x 256 grid with 64-unit spacing (16,384
units across) centred on the player, a few rows per frame, and rebuilds it after the player
moves more than 2,048 units from its centre. Each cell stores the depth of the seabed below
sea level (the worldspace's default water height). Unloaded or missing land counts as open
sea. The finished grid is uploaded as an R32_FLOAT texture (`t82`) for the water shader and
published to gameplay code, which reads it with the same bilinear filter.

## Which water gets waves

Only the sea: a water draw counts as sea when its plane sits at the worldspace's default
water height in an exterior worldspace. Lakes, rivers, marshes and interiors keep their
normal look. The water `SetupGeometry` hook marks sea draws with the `OceanSurface` bit of
`ExtraFeatureDescriptor` and binds the sea state (`b7`) and the bathymetry grid.

## What the first version does

- Water shader, sea only: swell and chop normals, whitecaps on steep chop, foam on breaking
  crests in the surf zone, and a swash foam line at the waterline that runs up and back with
  each set and shifts with the tide.
- Plugin: sea state per frame (swell direction, height and period from the weather, chop from
  the wind, tide from the moons), the bathymetry grid, and `OceanWaves::SampleSurface()` for
  gameplay code.

## Not done yet

- **Moving geometry.** The sea near the player is drawn by the engine as one flat quad per
  cell, so the first version shades waves but doesn't raise the surface. The next step swaps
  sea quads for a dense grid when `TESWaterSystem::AddWater` registers them (or tessellates
  them) and displaces the vertices in the water vertex shader with the same function.
- **Physics.** Actors riding the waves, surf pushing swimmers to shore, and floating objects
  wait for the moving geometry, so that what things float on matches what is drawn.
  `SampleSurface()` is the hook they will use.
- **Wet sand band** on the beach above the swash, in the terrain shader.
- **Sea ice damping.** The seasonal sea ice feature will scale wave height down under ice
  cover through `SeaState::iceCover` (currently always 0).
- **Spray on rocks** from breaking waves through Physical Water Splashes.
