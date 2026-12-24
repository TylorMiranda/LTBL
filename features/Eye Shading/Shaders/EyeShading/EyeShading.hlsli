#ifndef EYE_SHADING_HLSLI
#define EYE_SHADING_HLSLI

namespace EyeShading
{
	bool IsActive() { return SharedData::eyeShadingSettings.Enabled != 0; }

	static const float CorneaF0 = 0.025;
	static const float IrisRadius = 0.165;
	static const float2 EyeballExtent = float2(0.5, 0.25);

	float2 GetEyeballOffset(float2 uv)
	{
		const float v = frac(uv.y);
		return float2(uv.x - 0.5, v - (v < 0.5 ? 0.245 : 0.745));
	}

	float2 GetIrisUV(float2 uv, float3 viewDirection, float3x3 tbnTr)
	{
		if (!SharedData::eyeShadingSettings.Enabled)
			return uv;
		const float iris = 1.0 - smoothstep(0.85, 1.0, length(GetEyeballOffset(uv)) / IrisRadius);
		const float3 viewTS = mul(tbnTr, viewDirection);
		const float2 offset = viewTS.xy / max(viewTS.z, 0.3);
		return uv - offset * (SharedData::eyeShadingSettings.IrisDepth * iris);
	}

	float GetLidOcclusion(float2 uv)
	{
		if (!SharedData::eyeShadingSettings.Enabled)
			return 1.0;
		const float lid = length(GetEyeballOffset(uv) / EyeballExtent);
		return lerp(1.0, 1.0 - SharedData::eyeShadingSettings.ScleraOcclusion, smoothstep(0.4, 1.0, lid));
	}

	void ApplyCornea(inout MaterialProperties material)
	{
		if (!SharedData::eyeShadingSettings.Enabled)
			return;
		material.F0 = CorneaF0 * SharedData::eyeShadingSettings.CorneaReflectance;
		material.Roughness = SharedData::eyeShadingSettings.CorneaRoughness;
	}
}

#endif
