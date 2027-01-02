#include "Common/Color.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/ReverseZ.hlsli"
#include "Common/SharedData.hlsli"
#include "Common/StereoEye.hlsli"

SamplerState SampColorSampler : register(s0);

namespace SnowCover
{
#include "SnowCover/SnowLine.hlsli"
}

Texture2D<float4> BeforeGrass : register(t0);
Texture2D<float4> AfterGrass : register(t1);
Texture2D<float> SceneDepth : register(t2);
Texture2D<float> GroundHeight : register(t3);

RWTexture2D<float4> Output : register(u0);

cbuffer GrassModSnowCB : register(b0)
{
	float2 GroundOrigin;
	float GroundTexelSize;
	float GroundTexels;
	float BladeHeight;
	float ChangeThreshold;
	float SnowBrightness;
	float TipSoftness;
};

static const float3 SnowTint = float3(0.92, 0.95, 1.0);
static const float NoiseCell = 6.0;
static const float NoiseStrength = 0.2;

float Hash(float2 p)
{
	return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float GroundAt(float2 worldXY, out bool known)
{
	float2 uv = (worldXY - GroundOrigin) / (GroundTexelSize * GroundTexels);
	known = all(uv > 0.0) && all(uv < 1.0);
	return known ? GroundHeight.SampleLevel(SampColorSampler, uv, 0) : 0.0;
}

[numthreads(8, 8, 1)] void main(uint3 dispatchID : SV_DispatchThreadID)
{
	uint2 size;
	AfterGrass.GetDimensions(size.x, size.y);
	if (any(dispatchID.xy >= size))
		return;

	float4 after = AfterGrass[dispatchID.xy];
	Output[dispatchID.xy] = after;
	if (all(abs(after.rgb - BeforeGrass[dispatchID.xy].rgb) <= ChangeThreshold))
		return;

	float depth = SceneDepth[dispatchID.xy];
	if (depth == FrameBuffer::FarPlaneDepth())
		return;

	uint eye;
	float2 eyeUV = EyeLocalUV(dispatchID.xy, float2(size), eye) / FrameBuffer::DynamicResolutionParams1.xy;
	float2 ndc = float2(eyeUV.x * 2.0 - 1.0, 1.0 - eyeUV.y * 2.0);
	float4 relative = mul(FrameBuffer::CameraViewProjInverse[eye], float4(ndc, depth, 1.0));
	relative.xyz /= relative.w;
	float3 p = relative.xyz + FrameBuffer::CameraPosAdjust[eye].xyz;
	float viewDist = length(relative.xyz);

	float weather = SnowCover::GetWeatherRange(p, viewDist) * SharedData::snowCoverSettings.TimeSnowing *
	                max(SnowCover::WeatherDensityScale, SharedData::snowCoverSettings.SnowingDensity) / SnowCover::WeatherDensityScale;
	float snow = saturate(SharedData::snowCoverSettings.MainTint.a * saturate(SnowCover::GetEnvironmentalMultiplier(p)) + weather);
	if (snow <= 0.0)
		return;

	bool known;
	float ground = GroundAt(p.xy, known);
	float tip = known ? saturate((p.z - ground) / BladeHeight) : 1.0;
	tip += (Hash(floor(p.xy / NoiseCell)) - 0.5) * NoiseStrength;
	float snowLine = 1.0 - snow;
	float coverage = smoothstep(snowLine - TipSoftness, snowLine + TipSoftness, tip) * snow;

	float3 snowColor = SnowTint * Color::RGBToLuminance(after.rgb) * SnowBrightness;
	Output[dispatchID.xy] = float4(lerp(after.rgb, snowColor, coverage), after.a);
}
