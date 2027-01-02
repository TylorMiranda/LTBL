#include "Common/FrameBuffer.hlsli"
#include "ScreenSpacePhysicalParticles/ColorCompat.hlsli"
#include "ScreenSpacePhysicalParticles/Core/ParticleStereo.hlsli"
#include "ScreenSpacePhysicalParticles/ProceduralQuad.hlsli"
#if defined(PSHADER)
#	include "Common/SharedData.hlsli"
#endif

cbuffer RenderSettings : register(b0)
{
	uint VisibleSegmentBase;
	uint ParticleCapacity;
	uint SceneGammaTarget;
	float Time;
	float Opacity;
	float Brightness;
	float StreakSeconds;
	float SplashSeconds;
	uint4 FlightProfiles;  // xyz: drizzle, medium, large
	float4 AxisRatios;     // xyz: height over width per size
	uint BeadProfile;
	uint RivuletProfile;
	float SplashScale;
	float RenderPad;
};

static const uint KIND_DROP = 0u;
static const uint KIND_SPLASH = 1u;
static const uint KIND_BEAD = 2u;
static const uint KIND_RIVULET = 3u;

struct VertexOutput
{
	float4 Position : SV_POSITION;
	float2 Corner : TEXCOORD0;
	float Opacity : TEXCOORD1;
	nointerpolation uint Kind : TEXCOORD2;
	nointerpolation float Progress : TEXCOORD3;
#if defined(VR)
	float ClipDistance : SV_ClipDistance0;
	float CullDistance : SV_CullDistance0;
	nointerpolation uint EyeIndex : TEXCOORD4;
#endif
};

float RainHash(uint value)
{
	value ^= value >> 16;
	value *= 0x7feb352du;
	value ^= value >> 15;
	value *= 0x846ca68bu;
	value ^= value >> 16;
	return (value & 0x00ffffffu) / 16777216.0f;
}

#if defined(VSHADER)
StructuredBuffer<float4> PositionAge : register(t0);
StructuredBuffer<float4> VelocityLifetime : register(t1);
StructuredBuffer<float4> Appearance : register(t2);
StructuredBuffer<uint4> Metadata : register(t3);
StructuredBuffer<uint> VisibleParticleIDs : register(t5);

static const float FADE_IN_SECONDS = 0.08f;
static const float DRIP_SPEED = 60.0f;
static const float RIVULET_STREAK_SECONDS = 0.12f;

// A quad stretched along the motion: the drop's path during one exposure, as the eye sees rain.
float3 StreakOffset(float2 corner, float3 cameraRelative, float3 velocity, float halfWidth, float halfLength)
{
	float speed = length(velocity);
	float3 axis = speed > 1e-3f ? velocity / speed : float3(0, 0, -1);
	float3 toCamera = -normalize(cameraRelative);
	float3 side = cross(axis, toCamera);
	float sideLength = length(side);
	side = sideLength > 1e-4f ? side / sideLength : float3(1, 0, 0);
	return axis * corner.y * halfLength + side * corner.x * halfWidth;
}

VertexOutput VSMain(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
	VertexOutput output = (VertexOutput)0;
	uint localIndex, eye;
	SSPPUnpackInstance(instanceID, localIndex, eye);
	uint particleID = VisibleParticleIDs[VisibleSegmentBase + localIndex];
	if (particleID >= ParticleCapacity)
		return output;

	float4 positionAge = PositionAge[particleID];
	float4 velocityLifetime = VelocityLifetime[particleID];
	float4 appearance = Appearance[particleID];
	uint profile = Metadata[particleID].x;
	float radius = max(appearance.x, 0.02f);
	float age = positionAge.w;
	float speed = length(velocityLifetime.xyz);
	float2 corner = GetProceduralQuadCorner(vertexID);
	float3 cameraRelative = positionAge.xyz - FrameBuffer::CameraPosAdjust[eye].xyz;
	float3 right = mul(FrameBuffer::CameraViewInverse[eye], float4(1, 0, 0, 0)).xyz;
	float3 up = mul(FrameBuffer::CameraViewInverse[eye], float4(0, 1, 0, 0)).xyz;

	uint kind = KIND_DROP;
	float progress = 0.0f;
	float3 offset;
	if (profile == RivuletProfile) {
		kind = KIND_RIVULET;
		offset = StreakOffset(corner, cameraRelative, velocityLifetime.xyz, radius * 0.8f, max(radius, speed * RIVULET_STREAK_SECONDS));
	} else if (profile == BeadProfile && age < SplashSeconds) {
		kind = KIND_SPLASH;
		progress = saturate(age / max(SplashSeconds, 1e-3f));
		// The crown lies on the struck surface and spreads outward as it collapses.
		float spread = radius * SplashScale * lerp(2.0f, 7.0f, sqrt(progress));
		offset = float3(corner.x, corner.y, 0.0f) * spread + float3(0, 0, 0.2f);
	} else if (profile == BeadProfile) {
		kind = KIND_BEAD;
		offset = speed > DRIP_SPEED ?
		             StreakOffset(corner, cameraRelative, velocityLifetime.xyz, radius * 1.1f, max(radius * 1.2f, speed * StreakSeconds)) :
		             (right * corner.x + up * corner.y) * radius * 1.2f;
	} else {
		float axisRatio = profile == FlightProfiles.z ? AxisRatios.z : (profile == FlightProfiles.y ? AxisRatios.y : AxisRatios.x);
		// Flattened drops read slightly wider; the streak length comes from the pre-baked fall speed of their size.
		offset = StreakOffset(corner, cameraRelative, velocityLifetime.xyz, radius / sqrt(axisRatio), max(radius, speed * StreakSeconds));
	}

	output.Position = mul(FrameBuffer::CameraViewProj[eye], float4(cameraRelative + offset, 1.0f));
	output.Corner = corner;
	output.Kind = kind;
	output.Progress = progress;

	float lifeFraction = velocityLifetime.w > 0.0f ? saturate(age / velocityLifetime.w) : 1.0f;
	float fadeIn = kind == KIND_DROP ? saturate(age / FADE_IN_SECONDS) : 1.0f;
	float fadeOut = kind == KIND_DROP ? 1.0f : 1.0f - lifeFraction * lifeFraction;
	float shimmer = kind == KIND_DROP ? lerp(0.75f, 1.0f, RainHash(particleID ^ (uint)(Time * 24.0f))) : 1.0f;
	output.Opacity = saturate(appearance.y) * Opacity * fadeIn * fadeOut * shimmer;

	Stereo::VR_OUTPUT stereo = SSPPStereoVSOutput(output.Position, eye);
	output.Position = stereo.VRPosition;
#	if defined(VR)
	output.EyeIndex = eye;
	output.ClipDistance = stereo.ClipDistance;
	output.CullDistance = stereo.CullDistance;
#	endif
	return output;
}
#endif

#if defined(PSHADER)
float4 PSMain(VertexOutput input) :
	SV_TARGET
{
	float coverage;
	float glint;
	if (input.Kind == KIND_SPLASH) {
		float distanceFromCentre = length(input.Corner);
		float ringRadius = lerp(0.35f, 0.95f, input.Progress);
		float ring = 1.0f - saturate(abs(distanceFromCentre - ringRadius) / 0.12f);
		coverage = ring * (1.0f - input.Progress) * (1.0f - input.Progress);
		glint = 0.8f;
	} else if (input.Kind == KIND_BEAD) {
		float distanceFromCentre = length(input.Corner);
		coverage = saturate((1.0f - distanceFromCentre) * 3.0f);
		glint = 1.0f + 1.5f * saturate(1.0f - length(input.Corner - float2(-0.3f, 0.3f)) * 2.5f);
	} else {
		float across = 1.0f - input.Corner.x * input.Corner.x;
		float along = 1.0f - smoothstep(0.6f, 1.0f, abs(input.Corner.y));
		coverage = across * along;
		glint = input.Kind == KIND_RIVULET ? 1.3f : 1.0f;
	}
	coverage *= input.Opacity;
	if (coverage <= 0.002f)
		discard;

	float3 ambient = max(SharedData::GetAmbient(float3(0, 0, 1)), 0.0f);
	float3 sunColor = max(SharedData::DirLightColor.xyz, 0.0f);
	float3 color = (ambient * 0.9f + sunColor * 0.35f) * glint * Brightness * float3(0.92f, 0.95f, 1.0f);
	return float4(SSPPColor::ToSceneTarget(color, SceneGammaTarget), coverage);
}
#endif
