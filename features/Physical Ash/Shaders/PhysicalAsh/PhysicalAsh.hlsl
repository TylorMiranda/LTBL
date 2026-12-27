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
	float Tone;
	float RenderPad;
};

struct VertexOutput
{
	float4 Position: SV_POSITION;
	float2 Corner: TEXCOORD0;
	float Opacity: TEXCOORD1;
	nointerpolation float Seed: TEXCOORD2;
	nointerpolation float Shade: TEXCOORD3;
	float Facing: TEXCOORD5;
#if defined(VR)
	float ClipDistance: SV_ClipDistance0;
	float CullDistance: SV_CullDistance0;
	nointerpolation uint EyeIndex: TEXCOORD4;
#endif
};

float AshHash(uint value)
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
StructuredBuffer<uint> VisibleParticleIDs : register(t5);

static const float RESTING_SPEED = 6.0f;
static const float FADE_IN_SECONDS = 0.4f;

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
	float seed = AshHash(particleID * 747796405u + 2891336453u);
	float radius = max(appearance.x, 0.05f);
	float2 corner = GetProceduralQuadCorner(vertexID);

	// Airborne flakes tumble: the quad spins in screen space and narrows as the flake turns edge-on.
	bool resting = length(velocityLifetime.xyz) < RESTING_SPEED;
	float spinRate = lerp(0.6f, 2.4f, AshHash(particleID ^ 0x9e3779b9u)) * (seed < 0.5f ? -1.0f : 1.0f);
	float angle = seed * 6.2831853f + (resting ? 0.0f : Time * spinRate);
	float tumble = resting ? 0.35f : abs(cos(Time * spinRate * 0.7f + seed * 13.0f));
	float facing = lerp(0.25f, 1.0f, tumble);
	float2 rotated = float2(corner.x * cos(angle) - corner.y * sin(angle), corner.x * sin(angle) + corner.y * cos(angle));

	float3 cameraRelative = positionAge.xyz - FrameBuffer::CameraPosAdjust[eye].xyz;
	float3 right = mul(FrameBuffer::CameraViewInverse[eye], float4(1, 0, 0, 0)).xyz;
	float3 up = mul(FrameBuffer::CameraViewInverse[eye], float4(0, 1, 0, 0)).xyz;
	float3 vertexPosition = cameraRelative + (right * rotated.x * facing + up * rotated.y) * radius;
	output.Position = mul(FrameBuffer::CameraViewProj[eye], float4(vertexPosition, 1.0f));
	output.Corner = corner;
	output.Seed = seed;
	output.Shade = lerp(0.55f, 1.5f, AshHash(particleID * 1664525u + 1013904223u));
	output.Facing = facing;

	float lifeFraction = velocityLifetime.w > 0.0f ? saturate(positionAge.w / velocityLifetime.w) : 1.0f;
	float fadeIn = resting ? 1.0f : saturate(positionAge.w / FADE_IN_SECONDS);
	output.Opacity = saturate(appearance.y) * Opacity * fadeIn * (1.0f - lifeFraction * lifeFraction);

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
float AshNoise(float2 position, float seed)
{
	float2 cell = floor(position);
	float2 blend = smoothstep(0.0f, 1.0f, frac(position));
	uint base = (uint)(seed * 65535.0f);
	float a = AshHash(base + (uint)(cell.x + 17.0f) * 73u + (uint)(cell.y + 17.0f) * 151u);
	float b = AshHash(base + (uint)(cell.x + 18.0f) * 73u + (uint)(cell.y + 17.0f) * 151u);
	float c = AshHash(base + (uint)(cell.x + 17.0f) * 73u + (uint)(cell.y + 18.0f) * 151u);
	float d = AshHash(base + (uint)(cell.x + 18.0f) * 73u + (uint)(cell.y + 18.0f) * 151u);
	return lerp(lerp(a, b, blend.x), lerp(c, d, blend.x), blend.y);
}

float4 PSMain(VertexOutput input) : SV_TARGET
{
	// Ragged flake outline: a disc whose edge is eaten by two octaves of noise.
	float distanceFromCentre = length(input.Corner);
	float edge = 0.55f + 0.45f * (0.65f * AshNoise(input.Corner * 2.5f + 3.0f, input.Seed) + 0.35f * AshNoise(input.Corner * 6.0f + 7.0f, input.Seed));
	float coverage = saturate((edge - distanceFromCentre) * 6.0f);
	if (coverage <= 0.0f)
		discard;
	float speckle = lerp(0.75f, 1.15f, AshNoise(input.Corner * 9.0f, input.Seed + 0.37f));

	float3 albedo = Tone * input.Shade * speckle * float3(1.0f, 0.97f, 0.94f);
	float3 ambient = max(SharedData::GetAmbient(float3(0, 0, 1)), 0.0f);
	float3 sunColor = max(SharedData::DirLightColor.xyz, 0.0f);
	float sunWrap = 0.35f + 0.65f * saturate(SharedData::DirLightDirection.z * 0.5f + 0.5f);
	float3 color = albedo * (ambient + sunColor * sunWrap * (0.5f + 0.5f * input.Facing)) * Brightness;
	return float4(SSPPColor::ToSceneTarget(color, SceneGammaTarget), coverage * input.Opacity);
}
#endif
