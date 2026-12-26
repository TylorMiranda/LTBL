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
	uint RenderPad;
};

struct VertexOutput
{
	float4 Position: SV_POSITION;
	float2 Corner: TEXCOORD0;
	float Opacity: TEXCOORD1;
	float3 ViewDirection: TEXCOORD2;
	float Stretch: TEXCOORD3;
	nointerpolation float3 Side: TEXCOORD5;
	nointerpolation float3 Axis: TEXCOORD6;
#if defined(VR)
	float ClipDistance: SV_ClipDistance0;
	float CullDistance: SV_CullDistance0;
	nointerpolation uint EyeIndex: TEXCOORD4;
#endif
};

#if defined(VSHADER)
StructuredBuffer<float4> PositionAge : register(t0);
StructuredBuffer<float4> VelocityLifetime : register(t1);
StructuredBuffer<float4> Appearance : register(t2);
StructuredBuffer<uint> VisibleParticleIDs : register(t5);

// Motion blur of a falling drop over one frame: the sprite stretches along its screen velocity.
static const float FRAME_SECONDS = 1.0f / 60.0f;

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
	float radius = max(appearance.x, 0.05f);
	float2 corner = GetProceduralQuadCorner(vertexID);

	float3 cameraRelative = positionAge.xyz - FrameBuffer::CameraPosAdjust[eye].xyz;
	float3 toCamera = normalize(-cameraRelative);
	float3 velocity = velocityLifetime.xyz;
	float3 along = velocity - toCamera * dot(velocity, toCamera);
	float travel = length(along) * FRAME_SECONDS;
	float3 axis = travel > 1e-3f ? along / length(along) : mul(FrameBuffer::CameraViewInverse[eye], float4(0, 1, 0, 0)).xyz;
	float3 side = normalize(cross(axis, toCamera));
	float halfLength = radius + 0.5f * travel;

	float3 vertexPosition = cameraRelative + side * corner.x * radius + axis * corner.y * halfLength;
	output.Position = mul(FrameBuffer::CameraViewProj[eye], float4(vertexPosition, 1.0f));
	output.Corner = corner;
	output.Stretch = radius / halfLength;
	float lifeFraction = velocityLifetime.w > 0.0f ? saturate(positionAge.w / velocityLifetime.w) : 0.0f;
	output.Opacity = saturate(appearance.y) * (1.0f - lifeFraction * lifeFraction) * output.Stretch;
	output.ViewDirection = -toCamera;
	output.Side = side;
	output.Axis = axis;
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
float4 PSMain(VertexOutput input) : SV_TARGET
{
	float distanceFromCentre = length(input.Corner);
	if (distanceFromCentre > 1.0f)
		discard;
	// A water drop is mostly clear: it shows the sky and sun it reflects, with a bright rim and a sun glint.
	float3 view = normalize(input.ViewDirection);
	float3 sphereNormal = normalize(input.Side * input.Corner.x + input.Axis * input.Corner.y - view * sqrt(saturate(1.0f - distanceFromCentre * distanceFromCentre)));
	float3 ambient = max(SharedData::GetAmbient(float3(0, 0, 1)), 0.0f);
	float3 sunDirection = normalize(SharedData::DirLightDirection.xyz);
	float3 sunColor = max(SharedData::DirLightColor.xyz, 0.0f);
	float rim = pow(saturate(distanceFromCentre), 3.0f);
	float glint = pow(saturate(dot(reflect(view, sphereNormal), sunDirection)), 48.0f);
	float3 color = ambient * (0.35f + 0.65f * rim) + sunColor * (0.15f + 2.5f * glint);
	float alpha = input.Opacity * saturate(0.25f + 0.75f * rim) * saturate((1.0f - distanceFromCentre) * 4.0f);
	return float4(SSPPColor::ToSceneTarget(color, SceneGammaTarget), alpha);
}
#endif
