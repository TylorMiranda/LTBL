#include "OceanWaves/OceanWaveTess.hlsli"

// Moves each tessellated vertex onto the wave surface. Everything the pixel shader reads from the
// position (depth, refraction, reflections, fog distance, motion vectors) follows the moved vertex.
[domain("tri")] VS_OUTPUT main(OceanPatchConstants constants, float3 bary : SV_DomainLocation, const OutputPatch<VS_OUTPUT, 3> patch) {
	VS_OUTPUT output = (VS_OUTPUT)0;
	WATER_VS_OUTPUT_LERP(output, patch, bary)

	float3 position = OCEAN_TESS_POSITION(output);
	float3 displacement = OceanWaves::GetGeometryDisplacement(position, OceanWaves::OceanTime);
	output.HPosition += mul(FrameBuffer::CameraViewProj[0], float4(displacement, 0.0));

#if defined(STENCIL)
	output.WorldPosition.xyz += displacement;
	output.PreviousWorldPosition.xyz += OceanWaves::GetGeometryDisplacement(position, OceanWaves::OceanPreviousTime);
#else
	output.WPosition.xyz += displacement;
	output.WPosition.w = length(output.WPosition.xyz);
#	if defined(WATER_VS_HAS_MPOSITION)
	output.MPosition.xyz += displacement;
#	endif
#endif
	return output;
}
