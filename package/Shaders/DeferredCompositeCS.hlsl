
#include "Common/BRDF.hlsli"
#include "Common/Color.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/GBuffer.hlsli"
#include "Common/Math.hlsli"
#include "Common/MotionBlur.hlsli"
#include "Common/PreExposure.hlsli"
#include "Common/Shading.hlsli"
#include "Common/SharedData.hlsli"
#include "Common/Spherical Harmonics/SphericalHarmonics.hlsli"
#include "Common/VR.hlsli"
#include "Common/WindField.hlsli"

Texture2D<float3> SpecularTexture : register(t0);
Texture2D<unorm float3> AlbedoTexture : register(t1);
Texture2D<unorm float3> NormalRoughnessTexture : register(t2);
Texture2D<float3> MasksTexture : register(t3);
Texture2D<unorm float2> Masks2Texture : register(t9);
Texture2D<float4> GrassWindSpringDebug : register(t27);

RWTexture2D<float4> MainRW : register(u0);
RWTexture2D<float4> NormalTAAMaskSpecularMaskRW : register(u1);
RWTexture2D<float2> MotionVectorsRW : register(u2);

// 24/32-bit depth: TerrainBlending ON -> R32_FLOAT (no unorm),
// OFF -> R24_UNORM_X8_TYPELESS game depth (unorm).
#if defined(TERRAIN_BLENDING)
Texture2D<float> DepthTexture : register(t4);
#else
Texture2D<SCENE_DEPTH_FORMAT> DepthTexture : register(t4);
#endif

#if defined(DYNAMIC_CUBEMAPS)
Texture2D<float3> ReflectanceTexture : register(t5);
TextureCube<float3> EnvTexture : register(t6);
TextureCube<float3> EnvReflectionsTexture : register(t7);

SamplerState LinearSampler : register(s0);
#endif

#if defined(CAPSULE_SHADOWS)
#	if !defined(DYNAMIC_CUBEMAPS)
SamplerState LinearSampler : register(s0);
#	endif
// Capsule Shadows (ported from Bottled Shaders): half-resolution occlusion, x = ambient, y = direct.
Texture2D<unorm float2> CapsuleOcclusionTexture : register(t45);

float2 UpsampleCapsuleOcclusion(uint2 pixel)
{
	uint2 size;
	CapsuleOcclusionTexture.GetDimensions(size.x, size.y);
	uint2 base = pixel >> 1;
	uint2 span = pixel & 1;
	float centerDepth = SharedData::GetScreenDepth(DepthTexture[pixel]);

	float2 occlusion = 0.0;
	float totalWeight = 0.0;
	[unroll] for (uint i = 0; i < 4; i++)
	{
		uint2 offset = uint2(i & 1, i >> 1);
		if (any(offset > span))
			continue;
		uint2 texel = min(base + offset, size - 1);
		float tapDepth = SharedData::GetScreenDepth(DepthTexture[texel * 2]);
		float difference = abs(tapDepth - centerDepth) / max(centerDepth * 0.02, 1.0);
		float weight = exp2(-difference * difference) + 1e-4;
		occlusion += CapsuleOcclusionTexture[texel] * weight;
		totalWeight += weight;
	}
	return occlusion / totalWeight;
}
#endif

#if defined(SKYLIGHTING)
#	define SKYLIGHTING_PROBE_REGISTER t8
#	define SKYLIGHTING_COVERAGE_REGISTER t21
#	define SKYLIGHTING_ZENITH_REGISTER t22
#	include "Skylighting/Skylighting.hlsli"
#endif

#if defined(SSGI)
Texture2D<float4> SsgiAoTexture : register(t10);
#	if !defined(SSGI_AO_ONLY)
Texture2D<float4> SsgiYTexture : register(t11);
Texture2D<float4> SsgiCoCgTexture : register(t12);
Texture2D<float4> SsgiSpecularTexture : register(t13);
#	endif

void SampleSSGI(uint2 pixCoord, float3 normalWS, out float ao, out float3 il)
{
	ao = 1 - SsgiAoTexture[pixCoord].x;
#	if defined(SSGI_AO_ONLY)
	il = 0;
#	else
	float4 ssgiIlYSh = SsgiYTexture[pixCoord];
	// without ZH hallucination
	// float ssgiIlY = SphericalHarmonics::FuncProductIntegral(ssgiIlYSh, SphericalHarmonics::EvaluateCosineLobe(normalWS));
	float ssgiIlY = SphericalHarmonics::SHHallucinateZH3Irradiance(ssgiIlYSh, normalWS);
	float2 ssgiIlCoCg = SsgiCoCgTexture[pixCoord].xy;
	il = max(0, Color::YCoCgToRGB(float3(ssgiIlY, ssgiIlCoCg)));
#	endif
}

void SampleSSGISpecular(uint2 pixCoord, sh2 lobe, inout float ao, out float3 il, in float3 normal, in float3 view, in float roughness)
{
	float NdotV = dot(normal, view);
	float alpha = roughness * roughness;
	ao = SpecularOcclusion(saturate(NdotV), alpha, ao);

#	if defined(SSGI_AO_ONLY)
	il = 0;
#	elif defined(SSGI_SPECULAR)
	float4 hq_spec = SsgiSpecularTexture[pixCoord];
	ao *= 1 - hq_spec.a;
	il = hq_spec.rgb;
#	else
	float4 ssgiIlYSh = SsgiYTexture[pixCoord];
	float ssgiIlY = SphericalHarmonics::FuncProductIntegral(ssgiIlYSh, lobe);
	float2 ssgiIlCoCg = SsgiCoCgTexture[pixCoord].xy;

	// pi to compensate for the /pi in specularLobe
	// i don't think there really should be a 1/PI but without it the specular is too strong
	// reflectance being ambient reflectance doesn't help either
	il = max(0, Color::YCoCgToRGB(float3(ssgiIlY, ssgiIlCoCg / Math::PI)));
#	endif
}
#endif

#if defined(RADIANCE_REFLECTIONS)
// Radiance Reflections at full resolution: rgb traced specular radiance already weighted by its
// confidence (linear), w the weight left for the cubemap. Bound only while it reflects.
Texture2D<float4> RrTexture : register(t48);

bool RrActive()
{
	uint w, h;
	RrTexture.GetDimensions(w, h);
	return w > 0;
}
#endif

#if defined(RADIANCE_CASCADES)
// Radiance Cascades GI at full resolution: rgb irradiance / pi (linear), AO in w. Bound only while
// it lights the scene; an unbound slot reports zero size, which turns the whole path off.
Texture2D<float4> RcTexture : register(t46);

bool RcActive()
{
	uint w, h;
	RcTexture.GetDimensions(w, h);
	return w > 0;
}

// Visibility of the game's ambient traced by Radiance Cascades; bound only while it stands in for the AO there.
Texture2D<unorm float3> RcAmbientTexture : register(t47);

bool RcAmbientActive()
{
	uint w, h;
	RcAmbientTexture.GetDimensions(w, h);
	return w > 0;
}

// Depth-aware 3x3 gather for SSS skin, so the cascades' coarse probes do not print on faces.
float4 SampleRcSkin(uint2 pixCoord, out float3 ambient)
{
	const int2 maxCoord = int2(SharedData::BufferDim.xy) - 1;
	const float centerDepth = SharedData::GetScreenDepth(DepthTexture[pixCoord]);
	float4 sum = 0.0;
	ambient = 0.0;
	float totalWeight = 0.0;
	[unroll] for (int y = -3; y <= 3; y += 3)
	{
		[unroll] for (int x = -3; x <= 3; x += 3)
		{
			const int2 tap = clamp(int2(pixCoord) + int2(x, y), 0, maxCoord);
			const float difference = abs(SharedData::GetScreenDepth(DepthTexture[tap]) - centerDepth) / max(centerDepth * 0.01, 1.0);
			const float weight = exp2(-difference * difference) * (MasksTexture[tap].x > 0.0 ? 1.0 : 0.05);
			sum += RcTexture[tap] * weight;
			ambient += RcAmbientTexture[tap] * weight;
			totalWeight += weight;
		}
	}
	ambient /= max(totalWeight, EPSILON_DIVISION);
	return sum / max(totalWeight, EPSILON_DIVISION);
}
#endif

#if defined(IBL)
#	if !defined(DYNAMIC_CUBEMAPS)
#		undef IBL
#	else
#		define IBL_DEFERRED
#		include "IBL/IBL.hlsli"
#	endif
#endif

#if defined(PHYSICAL_SKY)
#	define PS_DEFERRED_RSRCS
#	define PS_DEFERRED_SAMPLERS
// t16 TexApLut, t17 TexApShadow, t18 TexVolTr, t19 TexVolLum, t20 TexShadowVolume, s1 SampSv
#	include "PhysicalSky/Common.hlsli"
#endif

[numthreads(8, 8, 1)] void main(uint3 dispatchID : SV_DispatchThreadID) {
	// Early exit if dispatch thread is outside screen bounds
	if (any(dispatchID.xy >= uint2(SharedData::BufferDim.xy)))
		return;

	float2 uv = float2(dispatchID.xy + 0.5) * SharedData::BufferDim.zw;
#if defined(CAPSULE_SHADOWS)
	float2 capsuleVisibility = 1.0 - UpsampleCapsuleOcclusion(dispatchID.xy);
#endif
	uv *= FrameBuffer::DynamicResolutionParams2.xy;  // adjust for dynamic res

	uint eyeIndex = Stereo::GetEyeIndexFromTexCoord(uv);

	uv = Stereo::ConvertFromStereoUV(uv, eyeIndex);

	float3 normalGlossiness = NormalRoughnessTexture[dispatchID.xy];
	float3 normalVS = GBuffer::DecodeNormal(normalGlossiness.xy);

	float3 diffuseColor = PreExposure::Decode(MainRW[dispatchID.xy].xyz);
	if (ENABLE_LL)
		diffuseColor = Color::SceneGammaToLinear(diffuseColor);
	float3 specularColor = PreExposure::Decode(SpecularTexture[dispatchID.xy]);
#if defined(CAPSULE_SHADOWS)
	specularColor *= capsuleVisibility.y;
#endif
	float3 albedo = AlbedoTexture[dispatchID.xy];
#if defined(SSGI) || defined(DEBUG) || defined(RADIANCE_CASCADES)
	const bool subsurfaceSkin = MasksTexture[dispatchID.xy].x > 0.0;
	const float masks2AO = 1.0 - Masks2Texture[dispatchID.xy].x;
	if (subsurfaceSkin)
		albedo *= masks2AO;
#endif

	float depth = DepthTexture[dispatchID.xy];
	float4 positionWS = float4(2 * float2(uv.x, -uv.y + 1) - 1, depth, 1);
	positionWS = mul(FrameBuffer::CameraViewProjInverse[eyeIndex], positionWS);
	positionWS.xyz = positionWS.xyz / positionWS.w;

	if (depth == FrameBuffer::FarPlaneDepth())
		MotionVectorsRW[dispatchID.xy] = MotionBlur::GetSSMotionVector(positionWS, positionWS, eyeIndex);  // Apply sky motion vectors

	float glossiness = normalGlossiness.z;

	float3 linDiffuseColor = Color::IrradianceToLinear(diffuseColor);
	float3 normalWS = normalize(mul(FrameBuffer::CameraViewInverse[eyeIndex], float4(normalVS, 0)).xyz);

#if defined(SKYLIGHTING)
#	if defined(VR)
	float3 positionMS = positionWS.xyz + FrameBuffer::CameraPosAdjust[eyeIndex].xyz - FrameBuffer::CameraPosAdjust[0].xyz;
#	else
	float3 positionMS = positionWS.xyz;
#	endif
	// Normal-biased, like forward Lighting.hlsl: a reflection-vector bias slides along grazing surfaces and shows the probe grid.
	sh2 skylightingSH = Skylighting::Sample(positionMS, normalWS);
#endif

#if defined(RADIANCE_CASCADES)
	const bool rcActive = depth != FrameBuffer::FarPlaneDepth() && RcActive();
#else
	const bool rcActive = false;
#endif
	float rcAo = 1.0;

#if defined(RADIANCE_CASCADES)
	if (rcActive)
	{
		float3 tracedAmbient = RcAmbientTexture[dispatchID.xy];
		float4 rc;
		[branch] if (subsurfaceSkin)
			rc = SampleRcSkin(dispatchID.xy, tracedAmbient);
		else
			rc = RcTexture[dispatchID.xy];
		float3 rcLinAlbedo = Color::IrradianceToLinear(albedo / Color::PBRLightingScale);
		float rcVertexAO = subsurfaceSkin ? 1.0 : masks2AO;
		rcAo = saturate(rc.a / max(rcVertexAO, EPSILON_DIVISION));
#	if defined(CAPSULE_SHADOWS)
		rcAo *= capsuleVisibility.x;
#	endif
		// Replace Ambient: the cascades supply the bounced light themselves, so the ambient gets the plain
		// traced visibility and only the kept share of the game's term.
		const bool replaceAmbient = SharedData::radianceCascadesSettings.ReplaceAmbient != 0;
		float3 ambientVisibility = replaceAmbient ? rcAo.xxx : MultiBounceAO(rcLinAlbedo, rcAo);
		[branch] if (RcAmbientActive())
		{
			float tracedLuminance = max(Color::RGBToLuminance(tracedAmbient), EPSILON_DIVISION);
			float tracedVisibility = saturate(tracedLuminance / max(rcVertexAO, EPSILON_DIVISION));
#	if defined(CAPSULE_SHADOWS)
			tracedVisibility *= capsuleVisibility.x;
#	endif
			ambientVisibility = min(1.0, (replaceAmbient ? tracedVisibility.xxx : MultiBounceAO(rcLinAlbedo, tracedVisibility)) * (tracedAmbient / tracedLuminance));
		}
		if (replaceAmbient)
			ambientVisibility *= SharedData::radianceCascadesSettings.AmbientKept;
		// Never below the plain AO: under canopy the trace sees almost no sky and would black out the game's ambient.
		ambientVisibility = max(ambientVisibility, MultiBounceAO(rcLinAlbedo, rcAo));

		// The ambient's share of the diffuse target is its luminance (Masks.z) over the target's, split off with the target's own colour.
		const float diffuseLuma = Color::RGBToYCoCg(diffuseColor).x;
		const float ambientShare = diffuseLuma > 0.0 ? saturate(MasksTexture[dispatchID.xy].z / diffuseLuma) : 0.0;
		float3 directionalAmbientColor = diffuseColor * ambientShare;
		diffuseColor -= directionalAmbientColor;
#	if defined(CAPSULE_SHADOWS)
		diffuseColor = Color::IrradianceToGamma(Color::IrradianceToLinear(diffuseColor) * capsuleVisibility.y);
#	endif
		diffuseColor += Color::IrradianceToGamma(Color::IrradianceToLinear(directionalAmbientColor) * ambientVisibility);
		linDiffuseColor = Color::IrradianceToLinear(diffuseColor);

		// Indirect light, after the AO above: the trace already accounts for occlusion.
		linDiffuseColor += max(rc.rgb, 0.0) * rcLinAlbedo;
	}
#endif

#if defined(SSGI)

	float ssgiAo = 1.0;
	float3 ssgiIl = 0.0;
	if (!rcActive)
	{
	SampleSSGI(dispatchID.xy, normalWS, ssgiAo, ssgiIl);

	// Masks2 is cleared to 0 for pixels with no vertex AO contribution, so vertexAO defaults to 1.
	float vertexAO = subsurfaceSkin ? 1.0 : masks2AO;
	ssgiAo = saturate(ssgiAo / max(vertexAO, EPSILON_DIVISION));
#	if defined(CAPSULE_SHADOWS)
	ssgiAo *= capsuleVisibility.x;
#	endif

	float3 linAlbedo = Color::IrradianceToLinear(albedo / Color::PBRLightingScale);
	float3 multiBounceSSGIAo = MultiBounceAO(linAlbedo, ssgiAo);

	float3 vanillaDALC = Color::Ambient(max(0, SharedData::GetAmbient(normalWS)));
	float3 directionalAmbientColor = vanillaDALC;

#	if defined(IBL)
	[branch] if (SharedData::iblSettings.EnableIBL)
	{
#		if defined(SKYLIGHTING)
		float skylightingDiffuse = Skylighting::EvaluateDiffuse(skylightingSH, normalWS, Skylighting::GetFadeOutFactor(positionMS));
		directionalAmbientColor = ImageBasedLighting::GetDiffuseIBLOccluded(vanillaDALC, -normalWS, skylightingDiffuse, positionWS.xyz);
#		else
		directionalAmbientColor = ImageBasedLighting::GetDiffuseIBL(vanillaDALC, -normalWS, positionWS.xyz);
#		endif
	}
#	endif

	float3 ambientYCoCg = Color::RGBToYCoCg(directionalAmbientColor * albedo);
	ambientYCoCg.x = MasksTexture[dispatchID.xy].z;
	directionalAmbientColor = max(0, Color::YCoCgToRGB(ambientYCoCg));

	{
		float maxScale = 1.0;
		if (directionalAmbientColor.x > 0.0)
			maxScale = min(maxScale, diffuseColor.x / directionalAmbientColor.x);
		if (directionalAmbientColor.y > 0.0)
			maxScale = min(maxScale, diffuseColor.y / directionalAmbientColor.y);
		if (directionalAmbientColor.z > 0.0)
			maxScale = min(maxScale, diffuseColor.z / directionalAmbientColor.z);
		directionalAmbientColor *= maxScale;

		diffuseColor = max(0.0, diffuseColor - directionalAmbientColor);
		linDiffuseColor = Color::IrradianceToLinear(diffuseColor);
		linDiffuseColor *= sqrt(multiBounceSSGIAo);
#	if defined(CAPSULE_SHADOWS)
		linDiffuseColor *= capsuleVisibility.y;
#	endif
		diffuseColor = Color::IrradianceToGamma(linDiffuseColor);
		diffuseColor += Color::IrradianceToGamma(Color::IrradianceToLinear(directionalAmbientColor) * multiBounceSSGIAo);
		linDiffuseColor = Color::IrradianceToLinear(diffuseColor);
	}

	linDiffuseColor += ssgiIl * linAlbedo;
	}
#elif defined(CAPSULE_SHADOWS)
	if (!rcActive)
		linDiffuseColor *= capsuleVisibility.x * capsuleVisibility.y;
#endif

	float3 color = linDiffuseColor + specularColor;

#if defined(DYNAMIC_CUBEMAPS)

	float3 reflectance = ReflectanceTexture[dispatchID.xy];

	if (any(reflectance > 0.0)) {
		float3 V = -normalize(positionWS.xyz);
		float3 R = reflect(-V, normalWS);

		float roughness = 1.0 - glossiness;
		float level = roughness * 8.0;

		sh2 specularLobe = SphericalHarmonics::FauxSpecularLobe(normalWS, V, roughness);

		float3 finalIrradiance = 0;

		float directionalAmbientColorSpecular = Color::RGBToLuminance(Color::Ambient(max(0, SharedData::GetAmbient(R)))) * Color::ReflectionNormalisationScale;
#	if defined(IBL) || defined(SKYLIGHTING)
		float skylightingSpecular = 1.0;
		float skylightingVisibility = 1.0;
#	endif

#	if defined(SKYLIGHTING)
		sh2 skylightingSpecularSH = Skylighting::SampleSpecular(skylightingSH, positionMS);
		float skylightingFadeOut = Skylighting::GetHorizontalFadeOutFactor(positionMS);
		skylightingSpecular = Skylighting::EvaluateSpecular(skylightingSpecularSH, specularLobe, skylightingFadeOut);
		skylightingVisibility = Skylighting::EvaluateVisibility(skylightingSpecularSH, skylightingFadeOut);
#	endif

#	if defined(IBL)
		[branch] if (SharedData::iblSettings.EnableIBL)
		{
			float3 envSpecular;
			float3 skySpecular;
			ImageBasedLighting::ComputeSpecularIBL(
				EnvTexture,
				EnvReflectionsTexture,
				LinearSampler,
				R,
				level,
				directionalAmbientColorSpecular,
				skylightingSpecular,
				skylightingVisibility,
				envSpecular,
				skySpecular);

			float3 reflectionsSpecular = Color::IrradianceToLinear(EnvReflectionsTexture.SampleLevel(LinearSampler, R, level)) * SharedData::iblSettings.SkyIBLScale;
#		if defined(SKYLIGHTING)
			reflectionsSpecular *= skylightingSpecular;
#		endif
			finalIrradiance = ImageBasedLighting::ApplyAmbientReflectionFallback(envSpecular, skySpecular, reflectionsSpecular, positionWS.xyz);
		}
		else
#	endif
		{
			// Fallback without IBL: normalize-by-luminance with DALC
#	if defined(INTERIOR)
			float3 specularIrradiance = EnvTexture.SampleLevel(LinearSampler, R, level);
			float specularIrradianceLuminance = Color::RGBToLuminance(EnvTexture.SampleLevel(LinearSampler, R, 15));
			specularIrradiance = (specularIrradiance / max(specularIrradianceLuminance, 0.001)) * directionalAmbientColorSpecular;
			finalIrradiance = Color::IrradianceToLinear(specularIrradiance);
#	elif defined(SKYLIGHTING)
			float3 specularIrradianceReflections = 0.0;
			if (skylightingSpecular > 0.0) {
				specularIrradianceReflections = EnvReflectionsTexture.SampleLevel(LinearSampler, R, level);
				float lum = Color::RGBToLuminance(EnvReflectionsTexture.SampleLevel(LinearSampler, R, 15));
				specularIrradianceReflections = (specularIrradianceReflections / max(lum, 0.001)) * directionalAmbientColorSpecular;
				specularIrradianceReflections = Color::IrradianceToLinear(specularIrradianceReflections);
			}
			float3 specularIrradiance = 0.0;
			if (skylightingSpecular < 1.0) {
				specularIrradiance = EnvTexture.SampleLevel(LinearSampler, R, level);
				float lum = Color::RGBToLuminance(EnvTexture.SampleLevel(LinearSampler, R, 15));
				float dalcScaled = Color::IrradianceToGamma(Color::IrradianceToLinear(directionalAmbientColorSpecular) * skylightingSpecular);
				specularIrradiance = (specularIrradiance / max(lum, 0.001)) * dalcScaled;
				specularIrradiance = Color::IrradianceToLinear(specularIrradiance);
			}
			finalIrradiance = lerp(specularIrradiance, specularIrradianceReflections, skylightingSpecular);
#	else
			float3 specularIrradiance = EnvReflectionsTexture.SampleLevel(LinearSampler, R, level);
			float specularIrradianceLuminance = Color::RGBToLuminance(EnvReflectionsTexture.SampleLevel(LinearSampler, R, 15));
			specularIrradiance = (specularIrradiance / max(specularIrradianceLuminance, 0.001)) * directionalAmbientColorSpecular;
			finalIrradiance = Color::IrradianceToLinear(specularIrradiance);
#	endif
		}

#	if defined(SSGI)
		if (rcActive)
			finalIrradiance *= rcAo;
		else
		{
		float3 ssgiIlSpecular;
		SampleSSGISpecular(dispatchID.xy, specularLobe, ssgiAo, ssgiIlSpecular, normalWS, V, roughness);

		finalIrradiance = (finalIrradiance * ssgiAo);

		ssgiIlSpecular = Color::RGBToYCoCg(ssgiIlSpecular);
		if (ssgiIlSpecular.x > 0.0) {
			ssgiIlSpecular = max(0, Color::YCoCgToRGB(float3(ssgiIlSpecular.x, lerp(ssgiIlSpecular.yz, Color::RGBToYCoCg(finalIrradiance).yz, 0.5))));
		} else {
			ssgiIlSpecular = 0;
		}

		finalIrradiance += ssgiIlSpecular;
		}
#	elif defined(CAPSULE_SHADOWS)
		finalIrradiance *= rcActive ? rcAo : capsuleVisibility.x;
#	else
		finalIrradiance *= rcAo;
#	endif

#	if defined(RADIANCE_REFLECTIONS)
		// Traced and probe light carry their own visibility; only the cubemap share takes the occlusion above.
		[branch] if (RrActive())
		{
			const float4 rr = RrTexture[dispatchID.xy];
			finalIrradiance = finalIrradiance * rr.a + max(rr.rgb, 0.0);
		}
#	endif

		color += reflectance * finalIrradiance;
	}

#endif

#if defined(PHYSICAL_SKY)
	if (SharedData::physSkyData.enabled && FrameBuffer::ToStandardDepth(depth) < 1 - 1e-6) {
		float3 workingColor = PhysSky::CompositeAerialPerspective(Color::IrradianceToGamma(color), normalize(positionWS.xyz), dispatchID.xy, length(positionWS.xyz), PhysSky::SampSv);
		color = Color::IrradianceToLinear(workingColor);
	}
#endif

	color = Color::SceneLinearToGamma(color);

#if defined(DEBUG)

#	if defined(VR)
	uv.x += (eyeIndex ? 0.1 : -0.1);
#	endif  // VR

	if (uv.x < 0.5 && uv.y < 0.5) {
		color = color;
	} else if (uv.x < 0.5) {
		color = albedo;
	} else if (uv.y < 0.5) {
		color = normalVS;
	} else {
		color = glossiness;
	}

#endif

	[branch] if (SharedData::windSettings.windFieldDebugEnabled != 0u && depth < 1.0f)
	{
		float3 worldPosition = positionWS.xyz + FrameBuffer::CameraPosAdjust[eyeIndex].xyz;
		uint debugView = SharedData::windSettings.windFieldDebugView;
		if (debugView == 5u) {
			color = 0.0f;
			if (SharedData::WindFieldSpringDebug.z > 0.0f) {
				float2 springUV = (worldPosition.xy - SharedData::WindFieldSpringDebug.xy) /
				                  SharedData::WindFieldSpringDebug.z;
				if (all(springUV >= 0.0f) && all(springUV <= 1.0f)) {
					uint springWidth, springHeight;
					GrassWindSpringDebug.GetDimensions(springWidth, springHeight);
					uint2 springCell = min(uint2(springUV * float2(springWidth, springHeight)),
						uint2(springWidth - 1u, springHeight - 1u));
					float3 springResponse = GrassWindSpringDebug.Load(int3(springCell, 0)).xyz;
					float springMagnitude = saturate(length(springResponse.xy) /
													 max(SharedData::WindFieldSpringDebug.w, EPSILON_WIND_GEOMETRY));
					color = lerp(Color::TurboColormap(springMagnitude), float3(1.0f, 1.0f, 1.0f), springResponse.z * 0.25f);
				}
			}
		} else if (debugView == 6u) {
			WindField::TransientImpulseSample impulseSample = WindField::SampleCurrentTransientImpulses(worldPosition);
			float intensity = saturate(impulseSample.intensity);
			color = Color::TurboColormap(intensity) * intensity;
		} else {
			WindField::WindSample currentSample = WindField::SampleField(
				worldPosition, SharedData::WindFieldCurrent, SharedData::WindFieldTuning);
			WindField::WindSample previousSample = currentSample;
			if (debugView >= 2u && SharedData::WindFieldTransitionData.x < 1.0f)
				previousSample = WindField::SampleField(
					worldPosition, SharedData::WindFieldTransition, SharedData::WindFieldTuning);
			WindField::WindSample displayedSample = WindField::SampleCurrent(worldPosition, 1.0f, 1.0f);
			if (debugView == 1u)
				displayedSample = currentSample;
			else if (debugView == 2u)
				displayedSample = previousSample;
			else if (debugView == 3u) {
				if (((dispatchID.x / 16u + dispatchID.y / 16u) & 1u) != 0u)
					displayedSample = previousSample;
			} else if (debugView == 4u) {
				if (dispatchID.x * 2u < uint(SharedData::BufferDim.x))
					displayedSample = previousSample;
			}
			float ambientPressure = saturate((displayedSample.ambientGust - 0.5f) * 2.0f);
			color = Color::TurboColormap(max(ambientPressure, saturate(displayedSample.transientImpulse)));
		}
	}

	MainRW[dispatchID.xy] = float4(PreExposure::Encode(color), 1.0);
	NormalTAAMaskSpecularMaskRW[dispatchID.xy] = float4(GBuffer::EncodeNormalVanilla(normalVS), 0.0, 0.0);
}
