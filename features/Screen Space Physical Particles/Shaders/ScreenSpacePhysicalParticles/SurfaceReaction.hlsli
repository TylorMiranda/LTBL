#ifndef SSPP_SURFACE_REACTION_INCLUDED
#define SSPP_SURFACE_REACTION_INCLUDED

// How a liquid or loose substance behaves on the surface it lands on, read from the surface's own material.
// Shared by world splats and actor coatings so blood, and later mud, water, ash and soot, react the same way.
namespace SurfaceReaction
{
	// Snow is judged from the snow cover data, not from colour, so white rock, plaster and linen never count.
	// Brightness only confirms the pixel really shows snow and not a dark rock the snow line passes over.
	static const float SnowLuminanceStart = 0.3;
	static const float SnowLuminanceFull = 0.55;
	static const float BleedSpreadStart = 0.02;
	static const float BleedSpreadFull = 0.6;
	static const float BeadRoughnessFull = 0.2;
	static const float BeadRoughnessNone = 0.45;
	static const float MetalF0Start = 0.1;
	static const float MetalF0Full = 0.35;

	struct Surface
	{
		float snow;     // lying snow, from the snow cover data
		float absorb;   // porous: cloth, dry stone, wood, dirt
		float bead;     // sealed: metal, glass, glazed or wet stone
	};

	// snowData: how much snow the snow cover says lies here (0 for characters and when snow cover is off).
	Surface Classify(float3 albedo, float roughness, float f0, float snowData)
	{
		float luminance = dot(albedo, float3(0.2126, 0.7152, 0.0722));
		Surface surface;
		surface.bead = max(smoothstep(BeadRoughnessNone, BeadRoughnessFull, roughness), smoothstep(MetalF0Start, MetalF0Full, f0));
		surface.snow = saturate(snowData) * smoothstep(SnowLuminanceStart, SnowLuminanceFull, luminance) * (1 - surface.bead);
		surface.absorb = (1 - surface.bead) * (1 - surface.snow) * smoothstep(0.3, 0.7, roughness);
		return surface;
	}

	struct Result
	{
		float3 color;
		float coverage;
		float roughness;
	};

	// mask: the substance's own sharp footprint; spread: the same footprint blurred, reaching past its edge.
	// tint: the substance colour over white (a dye's transmittance), pigment: the substance colour on its own.
	Result Apply(Surface surface, float mask, float spread, float3 surfaceAlbedo, float3 pigment, float3 tint, float substanceRoughness, float surfaceRoughness, float dry)
	{
		Result r;
		float core = smoothstep(0.35, 0.8, mask);
		// Soft falloff so the pink spread thins out instead of ending on a hard line.
		float bleed = smoothstep(BleedSpreadStart, BleedSpreadFull, spread);
		bleed *= bleed * (1 - core);
		float3 soaked = surfaceAlbedo * tint;
		float3 dyed = lerp(soaked, pigment, core);
		float3 snowColor = lerp(lerp(surfaceAlbedo, pigment, 0.35), pigment, core) * lerp(1, 0.7, dry * core);
		float3 absorbColor = lerp(soaked, pigment, core * 0.5) * lerp(1, 0.75, dry);
		float weight = surface.snow + surface.absorb + surface.bead;
		float plain = saturate(1 - weight);
		r.color = (snowColor * surface.snow + absorbColor * surface.absorb + pigment * surface.bead + dyed * plain) / max(weight + plain, 1e-4);
		float beadMask = smoothstep(0.4, 0.6, mask);
		r.coverage = max(mask, bleed * 0.85) * surface.snow + max(mask, bleed * 0.35) * surface.absorb + beadMask * surface.bead + mask * plain;
		r.coverage /= max(weight + plain, 1e-4);
		float soakedRoughness = lerp(max(substanceRoughness, surfaceRoughness), 1, 0.2);
		r.roughness = (soakedRoughness * (surface.snow + surface.absorb) + min(substanceRoughness, 0.2) * surface.bead + substanceRoughness * plain) / max(weight + plain, 1e-4);
		return r;
	}
}

#endif
