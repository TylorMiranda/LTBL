// Bakes the lake map around the player: for each texel, how much of a lake its water is and the upwind
// distance to shore, so the water shader reads both with one filtered sample instead of marching the
// terrain per pixel. Rebaked when the window moves, the seabed grid or heightmap changes, a new lake
// plane is seen, or the wind turns.

#include "Common/FrameBuffer.hlsli"
#include "Common/Permutation.hlsli"
#include "OceanWaves/OceanWaves.hlsli"

cbuffer LakeMapData : register(b0)
{
	float2 LakeMapOrigin;  // world xy of the map's lower-left corner
	float LakeMapTexelSize;
	uint LakeMapSize;
	uint LakePlaneCount;
	float3 LakeMapPad;
};

StructuredBuffer<float4> LakePlanes : register(t0);  // xy bounds centre, z bounds radius, w water level
Texture2D<float2> RawLakeMap : register(t1);
RWTexture2D<float2> OutLakeMap : register(u0);

// Land texels store this weight so the second pass can fill them from the water beside them.
static const float LandMarker = -1.0;

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= LakeMapSize))
		return;
	float2 position = LakeMapOrigin + (id.xy + 0.5) * LakeMapTexelSize;

	// The water level here is that of the nearest lake plane whose bounds cover the texel.
	float best = 3.0e38;
	float level = 0.0;
	bool found = false;
	[loop] for (uint i = 0; i < LakePlaneCount; ++i)
	{
		float4 plane = LakePlanes[i];
		float2 offset = position - plane.xy;
		float distance = dot(offset, offset);
		if (distance <= plane.z * plane.z && distance < best) {
			best = distance;
			level = plane.w;
			found = true;
		}
	}
	if (!found) {
		OutLakeMap[id.xy] = float2(0.0, 0.0);
		return;
	}
	if (OceanWaves::LandHeightPoint(position, level + OceanWaves::DeepUnits) > level - 4.0) {
		OutLakeMap[id.xy] = float2(LandMarker, 0.0);
		return;
	}

	float2 upwind = -OW_Normalize2(OceanWaves::OceanWindDirection, float2(1.0, 0.0));
	OutLakeMap[id.xy] = float2(OceanWaves::LakeWeight(position, level), OceanWaves::MarchToShore(position, upwind, level));
}

// Fills land texels from their best water neighbour, so water right at the shore filters against lake
// values rather than against the land beside it.
[numthreads(8, 8, 1)] void DilateMain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= LakeMapSize))
		return;
	float2 centre = RawLakeMap.Load(int3(id.xy, 0));
	if (centre.x >= 0.0) {
		OutLakeMap[id.xy] = centre;
		return;
	}
	float2 result = float2(0.0, 0.0);
	int last = (int)LakeMapSize - 1;
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			float2 neighbour = RawLakeMap.Load(int3(clamp((int2)id.xy + int2(x, y), int2(0, 0), int2(last, last)), 0));
			if (neighbour.x > result.x)
				result = neighbour;
		}
	}
	OutLakeMap[id.xy] = result;
}
