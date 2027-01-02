#ifndef OCEAN_WAVES_HLSLI
#define OCEAN_WAVES_HLSLI

#include "OceanWaves/OceanWaveMath.hlsli"

namespace OceanWaves
{
	static const uint DescriptorBit = (1u << 14);
	static const float DeepUnits = OW_DEEP_METRES * OW_UNITS_PER_METRE;
	static const float FoamAlbedo = 0.82;

	cbuffer OceanWaveData : register(b7)
	{
		float2 OceanSwellDirection;
		float OceanSwellHeight;
		float OceanSwellPeriod;
		float2 OceanWindDirection;
		float OceanChopHeight;
		float OceanChopPeriod;
		float OceanTide;
		float OceanTideRange;
		float OceanTime;
		float OceanIceCover;
		float2 OceanGridOrigin;
		float OceanGridSpacing;
		float OceanGridSize;
		float OceanGridValid;
		float OceanFoamStrength;
		float OceanPreviousTime;
		float OceanWetSandTop;
		float OceanGeometrySpacing;
		float OceanGeometryFadeStart;
		float OceanGeometryFadeEnd;
		float OceanMaxTessellation;
	};

	Texture2D<float> Bathymetry : register(t82);

	bool IsOceanDraw()
	{
		return (Permutation::ExtraFeatureDescriptor & DescriptorBit) != 0;
	}

	float LoadDepth(int2 texel)
	{
		int last = (int)OceanGridSize - 1;
		return Bathymetry.Load(int3(clamp(texel, int2(0, 0), int2(last, last)), 0));
	}

	/** @brief Seabed depth (game units) and up-slope direction at an absolute world position, matching the plugin's bilinear read. */
	OceanSite GetSite(float2 positionWS)
	{
		OceanSite site;
		site.position = positionWS;
		site.depth = DeepUnits;
		site.shoreward = float2(0, 0);
		if (OceanGridValid < 0.5)
			return site;

		float2 grid = (positionWS - OceanGridOrigin) / OceanGridSpacing;
		if (any(grid < 0.0) || any(grid > OceanGridSize - 1.0))
			return site;

		int2 base = (int2)floor(grid);
		float2 f = grid - base;
		float d00 = LoadDepth(base);
		float d10 = LoadDepth(base + int2(1, 0));
		float d01 = LoadDepth(base + int2(0, 1));
		float d11 = LoadDepth(base + int2(1, 1));
		site.depth = lerp(lerp(d00, d10, f.x), lerp(d01, d11, f.x), f.y);

		float2 gradient = float2(lerp(d10 - d00, d11 - d01, f.y), lerp(d01 - d00, d11 - d10, f.x)) / OceanGridSpacing;
		float slope = length(gradient);
		site.shoreward = slope > 1e-5 ? -gradient / slope * saturate(slope * 8.0) : float2(0, 0);
		return site;
	}

	OceanGeometry GetGeometry()
	{
		OceanGeometry geometry;
		geometry.baseSpacing = OceanGeometrySpacing;
		geometry.fadeStart = OceanGeometryFadeStart;
		geometry.fadeEnd = OceanGeometryFadeEnd;
		return geometry;
	}

	OceanSeaState GetSeaState()
	{
		OceanSeaState state;
		state.swellDirection = OceanSwellDirection;
		state.swellHeight = OceanSwellHeight;
		state.swellPeriod = OceanSwellPeriod;
		state.windDirection = OceanWindDirection;
		state.chopHeight = OceanChopHeight;
		state.chopPeriod = OceanChopPeriod;
		state.tide = OceanTide;
		state.tideRange = OceanTideRange;
		state.time = OceanTime;
		state.iceCover = OceanIceCover;
		return state;
	}

	/** @brief Sea surface at a camera-relative position. */
	OceanWaveSample SampleSurface(float3 positionCS, uint eyeIndex)
	{
		float3 positionWS = positionCS + FrameBuffer::CameraPosAdjust[eyeIndex].xyz;
		return OW_Evaluate(GetSeaState(), GetSite(positionWS.xy));
	}

	/**
	 * @brief Where the moving sea surface sits relative to the flat water mesh at a camera-relative position.
	 * @param time Wave clock: OceanTime for this frame, OceanPreviousTime for motion vectors.
	 */
	float3 GetGeometryDisplacement(float3 positionCS, float time)
	{
		float3 positionWS = positionCS + FrameBuffer::CameraPosAdjust[0].xyz;
		OceanSeaState state = GetSeaState();
		state.time = time;
		return OW_GeometryDisplacement(state, GetSite(positionWS.xy), GetGeometry(), length(positionCS));
	}

#if defined(PSHADER)
	/** @brief Foam cover from breaking surf, folding crests, whitecaps and the swash line. */
	float GetFoam(OceanWaveSample wave, float2 positionWS)
	{
		float crest = saturate((0.35 - wave.jacobian) * 2.5);
		float streaks = 0.6 + 0.4 * sin(dot(positionWS, float2(0.031, 0.047)) + OceanTime * 0.7) * sin(dot(positionWS, float2(-0.043, 0.027)) - OceanTime * 0.5);
		float surf = wave.breaking * (0.55 + 0.45 * saturate(wave.displacement.z / max(OceanSwellHeight * OW_UNITS_PER_METRE * 0.5, 1.0)));
		float cover = max(max(surf, crest), max(wave.whitecap * 0.8, wave.swash * 0.9));
		return saturate(cover * streaks * OceanFoamStrength);
	}

	/** @brief Lays lit foam over the water colour. */
	float3 ApplyFoam(float3 color, float foam, float3 normal, float shadow, float3 positionMS)
	{
		if (foam <= 0.0)
			return color;
		float3 light = ShadowSampling::GetDirectionalLighting() * saturate(dot(normal, SharedData::DirLightDirection.xyz)) * shadow + ShadowSampling::GetAmbientLighting(positionMS);
		return lerp(color, light * FoamAlbedo, foam);
	}
#endif
}

#endif
