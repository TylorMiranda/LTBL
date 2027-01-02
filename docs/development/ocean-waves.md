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

## Moving geometry

The sea near the camera is drawn by the engine as large flat quads, so the surface is raised by
hardware tessellation between the water vertex and pixel shaders:

- On a sea draw, `OceanWaves::OnDraw` binds a hull and a domain shader
  (`OceanWaves/OceanWaveTessHS.hlsl`, `OceanWaveTessDS.hlsl`) and switches the draw to
  3-control-point patches. `RestoreGeometry` takes them off again. Only our own compiled water
  vertex shader is tessellated, because the control points are its `VS_OUTPUT`, now kept in
  `Common/WaterVertexOutput.hlsli` and shared by `Water.hlsl` and the tessellation shaders.
- The tessellation shaders are compiled, off the render thread, once per water vertex
  permutation with the same defines. The sea stays flat for that permutation until they are
  ready, and for good if they fail.
- The hull shader picks edge factors so vertices land about one spacing apart, where the spacing
  grows with camera distance (`OW_GeometrySpacing`). It measures each edge's distance in a fixed
  vertex order so neighbouring triangles agree and no cracks open. Patches outside the view are
  dropped.
- The domain shader interpolates every vertex output and moves the vertex by
  `OW_GeometryDisplacement`: the same wave function, with trains too short for the local vertex
  spacing filtered out (`OW_TrainFilter`), faded to flat between 5,000 and 7,000 units. The far
  sea and the LOD water are flat, so the edge blends into them. Clip position, world position,
  model position and (for the water mask) previous-frame position follow the moved vertex, so
  depth, refraction, reflections, fog and motion vectors all see the moving surface.
- The Moving surface setting picks the near spacing: Low 128, Medium 96 (default) and High 64
  units. Flat turns it off. A 4,096-unit cell quad reaches 64-unit spacing at the hardware
  limit of 64. VR keeps the flat mesh.

## Physics

All on the main thread, after the game update, reading the surface the mesh draws
(`OceanWaves::SampleGeometry`, which calls the same `OW_GeometryDisplacement` with the same
camera distance):

- **Swimmers bob.** Each swimming actor in the sea (the player and high-process actors within
  8,192 units) has its skeleton holder node (`NPC`) raised or lowered to the surface under it,
  eased over 0.2 s and capped at 1.5 m. Collision stays on the water plane. The offset is taken
  back off when the actor leaves the water or the feature is turned off.
- **Surf push.** Where the waves break, swimmers are carried up the seabed slope
  (`shoreward`) through `Actor::ApplyCurrent`, the engine's own water-current path, at a share of
  the breaking bore's speed `sqrt(g H)`, as each crest passes. Scaled by the Surf push setting.
- **Floating objects.** Up to 32 small dynamic havok bodies (60 kg or less, radius 128 units or
  less) within 3,072 units, floating in water deeper than themselves, have their vertical speed
  eased onto the surface's rise and fall and pulled to its height; in the surf they drift
  shoreward at half the swimmers' push. Objects on the seabed or on the beach are left alone.

Nothing is written to the save. Turning the moving surface off turns the physics off too, since
there is then no moving surface to follow.

## Wet sand

The swash wets the beach up to its highest reach (`OW_SwashTop`: tide plus run-up), and the
sand stays wet while the tide falls, so the band's top is the highest reach over the last two
hours (`OceanSeaStateModel::WetSandTop`). The plugin passes sea level and that height to the
lighting shader through the shared `FeatureData` buffer (`OceanWavesSettings`). Where a surface's
water is the sea, `SharedData::GetOceanWetSand` adds wetness below that height, fading over
0.3 m, through Wetness Effects' rain-wetness input. It needs Wetness Effects.

## Sea ice

`OceanSeaState::iceCover` scales every wave down (at full cover the sea is flat). When the
Seasonal Sea Ice feature is built in and enabled, the plugin counts the ice pieces it is
showing within 6,144 units of the player, each by its bounding radius, every two seconds and
eases the cover towards that share of the sea. The hook is compiled only when
`Features/LTBL/SeaIce.h` exists, and reads nothing when that feature is not loaded, so the cover
stays 0.

## Shading: one model from the shore to the horizon

Sea and large-lake pixels take every slope from the wave function. The vanilla and water-mod
scrolling normal maps, flow-map normals and parallax no longer add their own pattern there
(`GetWaterNormal` replaces them with the wave normal). The only detail finer than the chop is
three short capillary-gravity trains in the same function (`OW_DETAIL_*`), set by slope and the
wind. Rain ripples and the player's wading ripples, which respond to what happens, still apply.

The same shading runs on the tessellated near sea, the flat far cells and the engine's distant
LOD water (the water shader's LOD technique, now compiled with the ocean code too), so nothing
changes where one hands over to the next:

- **Slope filtering (LEAN-style).** Each pixel evaluates the wave function with its own footprint,
  `max(|ddx(p)|, |ddy(p)|)`. Trains too short for the footprint drop out of the normal
  (`OW_TrainFilter`), and their slope variance moves into `slopeVariance`. Cox and Munk's
  open-sea slope variance for the wind speed is the floor for the total, and the tail the trains
  don't cover is added as roughness even close up. The sea therefore has the same slope budget at
  every distance: sharp glints near, the broad sun glitter path far away.
- **Sun.** A Beckmann distribution over that variance, widened by the sun disk, replaces the
  engine's delta or power-lobe highlight (`SunDistribution`, or `SunLobe` without Physical Sky).
- **Sky reflection.** The cube maps are read at a mip that grows with the variance
  (`ReflectionMip`), so the far sea reflects a softly blurred sky, not a mirror.
- **Fresnel.** The engine's near/far reflection blend (`distanceBlendFactor`) is pinned to the
  physical value on wave water, which removes the band where vanilla water changes look.
- **Foam statistics.** Whitecap and crest foam are ramps on the Jacobian. Where trains are
  filtered out, the foam is the ramp's expected value over their spread (`OW_MeanRamp`, assuming a
  normal distribution), so foam density far away matches its average close up. The tests check
  this (about 0.15 near against 0.14 far). The streak pattern averages out the same way.
- Colour, refraction, fog and aerial perspective were already one code path for every distance.

### Far coasts

Beyond the near bathymetry grid, `GetSite` reads the worldspace terrain heightmap that Terrain
Shadows loads (`t83`, the same mapping Terrain Shadows and Radiance Cascades use). The near grid
hands over to it across its outer eight cells. Distant coasts therefore still refract, shoal and
break, and still show surf when seen from a mountain. Without a heightmap, the far sea counts as
open water.

## Large lakes

Any other exterior water draw is a lake candidate (`LakeDescriptorBit`). The water shader doesn't
measure lakes itself. It reads a baked lake map with one filtered sample (`t84`, sampler `s15`;
the caller's `s15` is put back after each water draw).

**Lake map bake.** `OceanWaves/LakeMapCS.hlsl` covers a 512 x 512 map with 256-unit texels
(131,072 units) centred on the player, in a compute pass (`CS_GPU_PASS("OceanWaves::LakeMap")`).
For each texel:

- The water level is that of the nearest lake water plane whose bounds cover it. The planes are
  collected from the lake water draws as cells and LOD water are drawn (`OceanLakeMap::PlaneSet`,
  up to 512).
- From that level it marches the terrain (near grid, then heightmap; unknown ground counts as
  shore) in eight directions. If the narrowest of the four chords through it is at least 3,000
  units, it is a lake; below 1,500 units it is not, with a smooth blend in between.
- It also stores the upwind distance to shore.

A second pass fills land texels from their best water neighbour, so water right at the shore
filters against lake values. The functions are the same ones the per-pixel version ran, so at
texel centres the result is identical; between them it is filtered.

The map is rebaked, at most twice a second, when:

- the player leaves the middle quarter of the window,
- the seabed grid or the heightmap changes,
- a new lake plane is seen (cells loading), or
- the wind turns by more than 15 degrees.

Outside the window lakes keep their own water. The bake replaces up to 63 texture loads per
lake pixel with one sample per pixel and one bake per change. The bake itself costs 512² texels
times the plane count for the level lookup, plus 63 loads each.

That leaves rivers, streams and ponds exactly as before. Lakes get:

- No swell and no tide.
- Wind chop from JONSWAP fetch-limited growth, capped at a fully developed sea (`OW_LakeChop`).
  The fetch is the upwind distance to shore, scaled by 3 because Skyrim's lakes stand for much
  larger ones.
- The same detail trains, slope filtering, sun, reflection and foam statistics as the sea, near
  and far.

Lakes are not tessellated; their waves are too small for the mesh. The Waves on large lakes
setting turns this off.

## Plugin

Sea state per frame: swell direction, height and period from the weather; chop and wind speed
(2 to 20 m/s) from the wind; tide from the moons. Also the bathymetry grid, the heightmap mapping,
`OceanWaves::SampleSurface()` for the full surface and `OceanWaves::SampleGeometry()` for the
drawn one.

## Not done yet

- **Spray on rocks** from breaking waves through Physical Water Splashes.
- **Camera under a crest.** The engine decides the camera is under water from the flat plane,
  so the underwater fog does not follow the moving surface.
- **Actor collision** stays on the flat plane; swimmers bob visually.
- **Not checked in game yet**: the tessellated draw, `ApplyCurrent` as the surf push, the
  buoyancy tuning, the heightmap orientation and which LOD water draws reach the water
  `SetupGeometry` hook all need an in-game pass.
- **Lake levels from LOD water.** A LOD water mesh that holds lakes at several heights gives the
  bake a single level (its bounds centre), so those far lakes can be misjudged.
