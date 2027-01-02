#include "Common/Math.hlsli"
#include "ScreenSpacePhysicalParticles/Actors/ActorSurfaceRecord.hlsli"

#include "ScreenSpacePhysicalParticles/Actors/ActorCoatingLimits.hlsli"

#include "ScreenSpacePhysicalParticles/Actors/ActorBloodDecay.hlsli"
#include "ScreenSpacePhysicalParticles/Core/ParticleCommon.hlsli"
cbuffer CoatingParameters : register(b4)
{
	float Delta, BloodLifetime, SnowLifetime, CoatingPadding;
	uint BloodEnabled, SnowEnabled, CoatingRoute;
	float Time;
	float4 WaterField;
	float4 Rain;
	float4 RainCapture;  // overhead capture: xy center, z half extent (0 when missing), w texel size
};
StructuredBuffer<ActorSurfaceRecord> Surfaces : register(t1);
#if defined(AGE)
#	include "ScreenSpacePhysicalParticles/Core/Collision/ActorCollision.hlsli"

#	include "ScreenSpacePhysicalParticles/Actors/ActorCapsuleCoordinates.hlsli"
Texture2DArray<uint> Attachments : register(t2);
RWTexture2D<uint> WashedBlood : register(u3);
RWTexture1D<uint> WaterActivity : register(u4);
RWTexture2D<uint> WaterTiles : register(u5);
RWStructuredBuffer<uint> Activity : register(u1);
RWStructuredBuffer<uint2> Deposits : register(u2);
groupshared uint Nonzero, Active;
RWTexture2DArray<float2> Coatings : register(u0);
Texture2D<float> RainOcclusion : register(t7);

float3 CoatingTexelWorld(uint3 id)
{
	uint packed = Attachments.Load(int4(id, 0)), cap = packed >> 27;
	SSPPActorCapsule capsule = SSPPLoadCapsule(Surfaces[id.z].Identity.w, min(cap, (uint)SSPP_ACTOR_CAPSULES - 1));
	float3 local = float3(packed & 511, (packed >> 9) & 511, (packed >> 18) & 511) / 511.0 * 2 - 1;
	return (capsule.PointA + capsule.PointB) * .5 + mul(local * Extent(capsule), Basis(capsule));
}

// Rain only reaches the parts of a character with open sky above them: not under a roof, awning or bridge.
bool CoatingTexelInRain(float3 world)
{
	if (RainCapture.z <= 0)
		return true;
	float2 uv = (world.xy - RainCapture.xy) / (2 * RainCapture.z) * float2(1, -1) + .5;
	if (any(uv < 0) || any(uv >= 1))
		return true;
	uint width, height;
	RainOcclusion.GetDimensions(width, height);
	if (width == 0 || height == 0)
		return true;
	float overhead = RainOcclusion.Load(int3(uint2(uv * float2(width, height)), 0));
	return !isfinite(overhead) || overhead <= -90000 || overhead <= world.z + max(2 * RainCapture.w, 2);
}
[numthreads(8, 8, 1)] void Age(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID) {
	uint tile = group.z * 16 + group.x + group.y * 4;
	if (all(thread == 0)) {
		Active = group.z < SSPP_COATING_SURFACES && Surfaces[group.z].Identity.z != 0 ? Activity[tile] : 0;
		Nonzero = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	if (!Active)
		return;
	float4 surface = Surfaces[group.z].Water;
	bool rebase = surface.w != 0;
	bool raining = any(Rain.xy > 0);
	if ((Active & 2) == 0 && surface.x <= -1e20 && !rebase && CoatingPadding == 0 && !raining)
		return;
	float2 scale = surface.yz;
	float2 inverseScale = rebase ? 1 : rcp(max(scale, EPSILON_SCALE_RECIPROCAL));
	bool nonzero = false;
	bool depositionOnly = surface.x <= -1e20 && !rebase && CoatingPadding == 0 && !raining;
	[loop] for (uint y = 0; y < 4; ++y)[loop] for (uint x = 0; x < 4; ++x)
	{
		uint3 id = uint3(group.xy * 32 + thread.xy + uint2(x, y) * 8, group.z);
		uint index = id.z * 16384 + id.x + id.y * 128;
		uint2 pending = 0;
		if (Active & 2) {
			pending = Deposits[index];
			if (any(pending))
				Deposits[index] = 0;
		}
		if (depositionOnly && !any(pending)) {
			nonzero = nonzero || (Active & 1) != 0;
			continue;
		}
		float2 old = Coatings[id];
		if (!any(old > 0) && (Active & 2) == 0)
			continue;
		float blood = BloodEnabled != 0 ? ActorBloodDecay(old.r, scale.x) : 0;
		float snow = SnowEnabled != 0 ? old.g * scale.y : 0;
		float2 value = float2(blood, snow);
		if (Active & 2) {
			float2 paint = float2(pending) / 65535.0;
			paint *= float2(BloodEnabled != 0, SnowEnabled != 0);
			value = 1 - (1 - value) * (1 - paint);
		}
		if (!any(old > 0) && !any(value > 0))
			continue;
		float waterHeight = Surfaces[id.z].Water.x;
		float3 world = 0;
		[branch] if (Delta > 0 && any(value > 0) && (waterHeight > -1e20 || raining))
			world = CoatingTexelWorld(id);
		if (waterHeight > -1e20 && Delta > 0 && any(value > 0)) {
			if (world.z < waterHeight) {
				float2 removed = value * (1 - exp(-Delta * 3));
				value -= removed;
				if (all(value < .001))
					value = 0;
				float2 waterUV = (world.xy - WaterField.xy) / max(WaterField.z, 1) + .5;
				if (WaterField.w > 0 && removed.x > 0 && all(waterUV >= 0) && all(waterUV < 1)) {
					uint2 pixel = (uint2)(waterUV * 1024);
					// Scale 16384 matches water impacts so one square world unit holds 1/16 droplet regardless of unwrap density.
					float texelArea = Surfaces[id.z].WorldUVSize.x * Surfaces[id.z].WorldUVSize.y / 16384.0;
					uint mass = (uint)round(removed.x * texelArea * 1024);
					if (mass) {
						InterlockedAdd(WashedBlood[pixel], mass);
						InterlockedOr(WaterActivity[0], 1);
						InterlockedOr(WaterTiles[pixel / 8], 1);
					}
				}
			}
		}
		[branch] if (raining && Delta > 0 && any(value > 0) && CoatingTexelInRain(world))
		{
			value *= exp(-Delta * Rain.xy);
			value = value < .001 ? 0 : value;
		}
		if (rebase && value.y < .001)
			value.y = 0;
		float2 stored = value * inverseScale;
		stored.x = ActorBloodDecay(value.x, inverseScale.x);
		if (any(old != stored))
			Coatings[id] = stored;
		nonzero = nonzero || any(value > 0);
	}
	if (nonzero)
		InterlockedOr(Nonzero, 1);
	GroupMemoryBarrierWithGroupSync();
	if (all(thread == 0))
		Activity[tile] = Nonzero;
}
#endif
