#ifndef OCEAN_WAVES_HLSLI
#define OCEAN_WAVES_HLSLI

#include "OceanWaves/OceanWaveMath.hlsli"

namespace OceanWaves
{
	static const uint DescriptorBit = (1u << 14);
	static const uint LakeDescriptorBit = (1u << 15);
	static const float DeepUnits = OW_DEEP_METRES * OW_UNITS_PER_METRE;
	static const float FoamAlbedo = 0.82;
	/** Outer band of the near grid, in grid cells, over which it hands over to the worldspace heightmap. */
	static const float GridBlendCells = 8.0;
	/** Narrowest span of open water, in game units, that starts to count as a lake; at the full span it is one. */
	static const float LakeMinChord = 1500.0;
	static const float LakeFullChord = 3000.0;
	static const float LakeMarchStart = 96.0;
	static const int LakeMarchSteps = 7;
	static const float LakeMarchMax = 12288.0;
	static const float MaxReflectionMip = 7.0;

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
		float OceanWindSpeed;
		float OceanSeaLevel;
		float OceanHeightMapValid;
		float OceanLakeFetchScale;
		float2 OceanHeightMapScale;
		float2 OceanHeightMapOffset;
		float2 OceanHeightMapRange;
		float2 OceanHeightMapSize;
		float2 OceanLakeMapOrigin;
		float OceanLakeMapTexelSize;
		float OceanLakeMapSize;
	};

	Texture2D<float> Bathymetry : register(t82);
	/** The worldspace terrain heightmap (Terrain Shadows), for seabed and shores beyond the near grid. */
	Texture2D<float> TerrainHeight : register(t83);

	bool IsOceanDraw()
	{
		return (Permutation::ExtraFeatureDescriptor & DescriptorBit) != 0;
	}

	bool IsLakeDraw()
	{
		return (Permutation::ExtraFeatureDescriptor & LakeDescriptorBit) != 0;
	}

	float LoadDepth(int2 texel)
	{
		int last = (int)OceanGridSize - 1;
		return Bathymetry.Load(int3(clamp(texel, int2(0, 0), int2(last, last)), 0));
	}

	float LoadTerrain(int2 texel)
	{
		int2 last = (int2)OceanHeightMapSize - 1;
		return lerp(OceanHeightMapRange.x, OceanHeightMapRange.y, TerrainHeight.Load(int3(clamp(texel, int2(0, 0), last), 0)));
	}

	/** @brief Heightmap texel coordinate of an absolute position, or false outside it. */
	bool TerrainTexel(float2 positionWS, out float2 texel)
	{
		float2 uv = positionWS * OceanHeightMapScale + OceanHeightMapOffset;
		texel = uv * OceanHeightMapSize - 0.5;
		return OceanHeightMapValid > 0.5 && all(uv > 0.0) && all(uv < 1.0);
	}

	/**
	 * @brief Seabed depth below the sea and its gradient from the worldspace heightmap.
	 * @return false where the heightmap does not reach.
	 */
	bool TerrainDepth(float2 positionWS, out float depth, out float2 gradient)
	{
		depth = DeepUnits;
		gradient = float2(0, 0);
		float2 texel;
		if (!TerrainTexel(positionWS, texel))
			return false;
		int2 base = (int2)floor(texel);
		float2 f = texel - base;
		float h00 = LoadTerrain(base);
		float h10 = LoadTerrain(base + int2(1, 0));
		float h01 = LoadTerrain(base + int2(0, 1));
		float h11 = LoadTerrain(base + int2(1, 1));
		float height = lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);
		float2 texelGradient = float2(lerp(h10 - h00, h11 - h01, f.y), lerp(h01 - h00, h11 - h10, f.x));
		// Texels per unit along x and y, with the heightmap's own orientation.
		gradient = -texelGradient * (OceanHeightMapScale * OceanHeightMapSize);
		depth = OceanSeaLevel - height;
		return true;
	}

	/** @brief Terrain height at an absolute position from one texel: the near grid, else the heightmap, else `unknown`. */
	float LandHeightPoint(float2 positionWS, float unknown)
	{
		if (OceanGridValid > 0.5) {
			float2 grid = (positionWS - OceanGridOrigin) / OceanGridSpacing;
			if (all(grid >= 0.0) && all(grid <= OceanGridSize - 1.0)) {
				float depth = LoadDepth((int2)round(grid));
				if (depth < DeepUnits * 0.5)
					return OceanSeaLevel - depth;
			}
		}
		float2 texel;
		if (TerrainTexel(positionWS, texel))
			return LoadTerrain((int2)round(texel));
		return unknown;
	}

	/**
	 * @brief Seabed depth (game units) and up-slope direction at an absolute world position.
	 * Inside the near grid this matches the plugin's bilinear read; beyond it the worldspace heightmap takes over,
	 * so distant coasts still get their surf.
	 */
	OceanSite GetSite(float2 positionWS)
	{
		OceanSite site;
		site.position = positionWS;
		site.depth = DeepUnits;
		site.shoreward = float2(0, 0);

		float farDepth;
		float2 farGradient;
		bool hasFar = TerrainDepth(positionWS, farDepth, farGradient);
		float2 gradient = hasFar ? farGradient : float2(0, 0);
		if (hasFar)
			site.depth = farDepth;

		if (OceanGridValid > 0.5) {
			float2 grid = (positionWS - OceanGridOrigin) / OceanGridSpacing;
			if (all(grid >= 0.0) && all(grid <= OceanGridSize - 1.0)) {
				int2 base = (int2)floor(grid);
				float2 f = grid - base;
				float d00 = LoadDepth(base);
				float d10 = LoadDepth(base + int2(1, 0));
				float d01 = LoadDepth(base + int2(0, 1));
				float d11 = LoadDepth(base + int2(1, 1));
				float nearDepth = lerp(lerp(d00, d10, f.x), lerp(d01, d11, f.x), f.y);
				float2 nearGradient = float2(lerp(d10 - d00, d11 - d01, f.y), lerp(d01 - d00, d11 - d10, f.x)) / OceanGridSpacing;
				float2 edge = min(grid, OceanGridSize - 1.0 - grid);
				float nearWeight = hasFar ? saturate(min(edge.x, edge.y) / GridBlendCells) : 1.0;
				site.depth = lerp(site.depth, nearDepth, nearWeight);
				gradient = lerp(gradient, nearGradient, nearWeight);
			}
		}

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
		state.windSpeed = OceanWindSpeed;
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

	/** @brief Distance along a direction to the first shore above a water level; unknown ground counts as shore. */
	float MarchToShore(float2 origin, float2 direction, float level)
	{
		float distance = LakeMarchStart;
		[unroll] for (int i = 0; i < LakeMarchSteps; ++i)
		{
			if (LandHeightPoint(origin + direction * distance, level + DeepUnits) > level - 4.0)
				return distance;
			distance *= 2.0;
		}
		return LakeMarchMax;
	}

	/**
	 * @brief How much of a lake this water is: 0 for rivers and ponds, 1 once its narrowest span is wide open.
	 * The lake map bake (LakeMapCS.hlsl) runs this; the water shader reads the result.
	 */
	float LakeWeight(float2 positionWS, float level)
	{
		static const float2 Directions[4] = { float2(1, 0), float2(0, 1), float2(0.70710678, 0.70710678), float2(0.70710678, -0.70710678) };
		float narrowest = LakeMarchMax * 2.0;
		[unroll] for (int i = 0; i < 4; ++i)
			narrowest = min(narrowest, MarchToShore(positionWS, Directions[i], level) + MarchToShore(positionWS, -Directions[i], level));
		return smoothstep(LakeMinChord, LakeFullChord, narrowest);
	}

#	if defined(PSHADER)
	/** The baked lake map: x lake weight, y upwind distance to shore in game units. */
	Texture2D<float2> LakeMap : register(t84);
	SamplerState LakeMapSampler : register(s15);

	/** @brief Lake weight and fetch at an absolute position with one filtered read; zero outside the map. */
	float2 SampleLakeMap(float2 positionWS)
	{
		if (OceanLakeMapSize <= 0.0)
			return float2(0, 0);
		float2 uv = (positionWS - OceanLakeMapOrigin) / (OceanLakeMapTexelSize * OceanLakeMapSize);
		if (any(uv <= 0.0) || any(uv >= 1.0))
			return float2(0, 0);
		return LakeMap.SampleLevel(LakeMapSampler, uv, 0);
	}

	// Per-pixel surface, worked out once before the water normal and read by the shading below.
	static float Weight = 0.0;
	static float3 Normal = float3(0, 0, 1);
	static float SlopeVariance = 0.0;
	static float Foam = 0.0;

	/** @brief Foam cover from breaking surf, folding crests, whitecaps and the swash line. */
	float GetFoam(OceanWaveSample wave, float2 positionWS, float footprint)
	{
		// The streak pattern averages to its mean once a pixel covers several streaks.
		float pattern = sin(dot(positionWS, float2(0.031, 0.047)) + OceanTime * 0.7) * sin(dot(positionWS, float2(-0.043, 0.027)) - OceanTime * 0.5);
		float streaks = 0.6 + 0.4 * pattern * saturate(1.0 - footprint / 64.0);
		float surf = wave.breaking * (0.55 + 0.45 * saturate(wave.displacement.z / max(OceanSwellHeight * OW_UNITS_PER_METRE * 0.5, 1.0)));
		float cover = max(max(surf, wave.crest), max(wave.whitecap * 0.8, wave.swash * 0.9));
		return saturate(cover * streaks * OceanFoamStrength);
	}

	/**
	 * @brief Works out this pixel's wave surface: the normal, the slope variance the normal cannot carry at this
	 * distance, and the foam. Sea draws take the full sea; lake draws take fetch-limited wind waves, faded out on
	 * rivers and ponds. Call before the water normal; a draw that is neither keeps Weight at 0.
	 */
	void PrepareSurface(float3 positionCS, uint eyeIndex)
	{
		float3 positionWS = positionCS + FrameBuffer::CameraPosAdjust[eyeIndex].xyz;
		float footprint = max(length(ddx(positionWS)), length(ddy(positionWS)));
		bool sea = IsOceanDraw();
		bool lake = !sea && IsLakeDraw();
		[branch] if (!sea && !lake) return;

		OceanSeaState state = GetSeaState();
		OceanSite site;
		float weight = 1.0;
		if (sea) {
			site = GetSite(positionWS.xy);
		} else {
			float level = positionWS.z;
			float2 lake = SampleLakeMap(positionWS.xy);
			weight = saturate(lake.x);
			[branch] if (weight <= 0.0) return;
			float fetch = lake.y / OW_UNITS_PER_METRE * OceanLakeFetchScale;
			float2 chop = OW_LakeChop(state.windSpeed, fetch);
			state.swellHeight = 0.0;
			state.tide = 0.0;
			state.tideRange = 0.0;
			state.chopHeight = chop.x;
			state.chopPeriod = chop.y;
			site.position = positionWS.xy;
			site.depth = level - LandHeightPoint(positionWS.xy, level - DeepUnits);
			site.shoreward = float2(0, 0);
		}

		OceanWaveSample wave = OW_EvaluateFiltered(state, site, footprint);
		Weight = weight;
		Normal = wave.normal;
		SlopeVariance = wave.slopeVariance;
		Foam = GetFoam(wave, positionWS.xy, footprint) * weight;
	}

	/**
	 * @brief Reflected sun from a Beckmann distribution over the slope variance the normal does not carry, widened
	 * by the sun disk: tight glints close up, the broad glitter path far away, the same energy at every distance.
	 */
	float SunDistribution(float3 normal, float3 viewDirection, float3 lightDirection, float cosDiskRadius)
	{
		float3 v = -viewDirection;
		float3 h = normalize(v + lightDirection);
		float NdotH = saturate(dot(normal, h));
		float NdotV = max(dot(normal, v), 0.05);
		float VdotH = saturate(dot(v, h));
		float diskSlope = 0.5 * sqrt(saturate(1.0 - cosDiskRadius * cosDiskRadius)) / max(cosDiskRadius, 1e-4);
		float m2 = max(2.0 * (SlopeVariance + diskSlope * diskSlope), 1e-6);
		float cos2 = max(NdotH * NdotH, 1e-4);
		float tan2 = (1.0 - cos2) / cos2;
		float distribution = exp(-tan2 / m2) / (Math::PI * m2 * cos2 * cos2);
		float grazing = 1.0 - VdotH;
		float grazing2 = grazing * grazing;
		float fresnel = 0.02 + 0.98 * grazing2 * grazing2 * grazing;
		return fresnel * distribution / (4.0 * NdotV);
	}

	/** @brief The engine's sun highlight (a power lobe) widened by the same slope variance, keeping its energy. */
	float SunLobe(float3 normal, float3 viewDirection, float3 lightDirection, float exponent)
	{
		float3 h = normalize(-viewDirection + lightDirection);
		float NdotH = saturate(dot(normal, h));
		float m0 = 0.5 / max(exponent, 1.0);
		float m2 = m0 + 2.0 * SlopeVariance;
		float cos2 = max(NdotH * NdotH, 1e-4);
		return exp(-(1.0 - cos2) / cos2 / m2) * (m0 / m2);
	}

	/** @brief Cube map level for the sky reflection: rougher water reflects a blurrier sky. */
	float ReflectionMip()
	{
		return clamp(sqrt(2.0 * SlopeVariance) * 16.0, 0.0, MaxReflectionMip) * Weight;
	}

	/** @brief Lays lit foam over the water colour. */
	float3 ApplyFoam(float3 color, float foam, float3 normal, float shadow, float3 positionMS)
	{
		if (foam <= 0.0)
			return color;
		float3 light = ShadowSampling::GetDirectionalLighting() * saturate(dot(normal, SharedData::DirLightDirection.xyz)) * shadow + ShadowSampling::GetAmbientLighting(positionMS);
		return lerp(color, light * FoamAlbedo, foam);
	}
#	endif
}

#endif
