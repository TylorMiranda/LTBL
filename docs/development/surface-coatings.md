# Surface Coatings

One system for every substance that lands on things: blood, water, mud, dust, snow, ash and soot.
Two rules apply everywhere:

- Nothing starts dirty. A coating exists only because an event put it there: a hit, a footstep, a fall, or falling weather.
- Coatings leave the way they would in life. Rain and water wash them off, they dry over time, and motion shakes loose powder off.

## Shipped: Blood on Surfaces

The setting is Physical Blood > `BloodOnSurfaces`, on by default and in Skyrim MAX.

### World splats

Physical Blood splats are deferred decal boxes drawn after the G-buffer.

- With the setting on, the splat pass copies the G-buffer albedo (`kINDIRECT`) to `PhysicalBlood::SplatAlbedoCopy` and binds it at `t6`.
- `SurfaceReaction::Classify` reads albedo, glossiness and F0 to estimate the surface family:
  - **Snow**: taken from Snow Cover's own snow line (`SnowCover/SnowLine.hlsli`: altitude map, season, current snowfall) on up-facing ground, confirmed by the pixel being bright. The splat pass binds the altitude map at `t44` and sets `BloodOnSurfaces = 2`. Without Snow Cover nothing counts as snow, so white rock, plaster and linen never do.
  - **Absorb**: rough, such as cloth, dirt, wood and porous stone.
  - **Bead**: smooth or metallic, such as metal, glass and wet stone.
- `SurfaceReaction::Apply` shapes the stain for each family:
  - **Snow**: a red core, with a paler pink bleed taken from a blurred atlas mip. The bleed falls off smoothly and fades before the atlas cell border, so it has no hard edge.
  - **Absorb**: tints the surface colour and darkens as it dries.
  - **Bead**: a tight glossy red bead.
- Blood in water is still handled by WaterBlood's dispersion field.

### Characters

SSPP actor coatings use the same reaction, reading the live material in the forward pass.

- Auto PBR adjustments already sit in `material.Roughness` and `F0` by the time the coating applies, so the classification benefits from Auto PBR without any coupling.
- The flag travels as `grainScale.z` in the per-draw coating data.
- Characters never take the snow family: a white shirt soaks blood like any cloth.

### Wash

The `ActorCoatings` age pass now handles two kinds of wash.

- **Rain wash**: an outdoor rain wash on both lanes, scaled by `Util::GetCurrentRainWeight`. Each coated texel checks SSPP's overhead capture (`OrthographicHeightField::OcclusionSRV`, bound at `t7`) and only washes with open sky above it, so a character under a roof, awning or bridge stays coated.
  - Blood: 0.02/s.
  - Snow: 0.05/s (melt).
  - Ash: 0.03/s.
- **Submersion wash**: unchanged. It still releases blood into the water field.

## Planned

### Coating texture layout

The actor coating array widens from `R16G16` to `R16G16B16A16`.

| Lane | Substance | Provider |
| --- | --- | --- |
| R | blood | PhysicalBlood |
| G | snow / ash / soot | PhysicalSnow, PhysicalAsh |
| B | mud | new ground-contact provider |
| A | dust | new ground-contact provider |

`CoatingChannel` gains `kMud` and `kDust`. Each provider supplies the following through `CoatingChannelState`:

- colour
- roughness
- `rainWash`
- `submersionWash`
- `dryRate`

### Mud and dust from contact

Deposits are decided by what touched the ground and what the ground is.

- **Contact points** come from Snow Deformation's existing feet, hooves and wheels, plus ragdoll body contacts for falls.
  - Each contact writes a deposit at the touching bone's UV region, not over the whole body.
  - Footsteps reach the feet and lower legs. Running raises the amount and the splash height.
  - A fall coats the side or back that hit the ground.
- **Ground type** comes from the landscape texture set and the footstep material under the contact.
  - The first slice uses a small table of texture-set keywords: dirt, road, mud, sand, grass and rock.
  - Wetness Effects' ground wetness and the current rain weight pick between the two substances: wet ground means mud, dry dirt or dust means dust.
  - Grass and rock deposit little.
- **Amounts** are deliberately small per step, so a long walk on a wet road reads as muddy boots, not a muddy body.
- **Mud** darkens while wet and lightens and roughens as it dries (`dryRate`). Water washes it off faster than blood.
- **Dust** is powder. Water, rain and the motion shedding below all remove it.

### Snow and ash shedding by motion

Falling snow and ash build up on up-facing surfaces up to a cap. This part already exists through the G lane and the fall deposit.

- **Shedding** scales with motion energy measured per bone:
  - Velocity and acceleration of the skinned bones from the previous and current frame transforms, which the coating pass already has for skinning.
  - The removal factor in a region is `1 - exp(-k * max(0, energy - threshold))`, so calm walking keeps the coating and a sprint, a jump, a sudden turn or a ragdoll impact sheds it.
  - SMP/HDT hair and cloth bones take part through the same bone transforms, so a head whip clears hair.
- A large shed event can emit a small puff through the existing SSPP particle emitter at the bone position.

### Water as a substance

Contact wetness extends Wetness Effects rather than duplicating it.

- **Contact wetness** is a per-actor lane in Wetness Effects' existing wetness path, fed by wading depth, swimming, rain exposure and splash hits.
- **Look**:
  - Porous and absorbing surfaces darken more, with a slight gloss.
  - Metal and glass keep their colour and gain beaded highlights.
  - Both reuse `SurfaceReaction::Classify`.
- **Drying** takes believable times: a minute or two for skin and metal, several minutes for heavy cloth.
- **Wash**: contact wetness drives the wash rate of the blood, mud, dust and ash lanes, so a wet character rinses faster in rain.

### Soot

Soot shares the G lane with ash, using a darker provider colour, and comes from fire-adjacent contact and smoke particles. It washes like ash.

## Limits of the current slice

- Absorb and bead are still a guess from G-buffer albedo and glossiness.
- The bleed stays inside the splat box.
- The roof check uses the overhead capture around the player; characters outside it wash as if in the open.
