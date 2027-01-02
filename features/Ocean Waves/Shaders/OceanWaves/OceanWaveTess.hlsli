#ifndef OCEAN_WAVE_TESS_HLSLI
#define OCEAN_WAVE_TESS_HLSLI

// Tessellates sea draws between the water vertex and pixel shaders so the surface moves with the
// waves. Compiled with the water permutation defines of the vertex shader it follows (see
// OceanWaves::TessShadersFor), so its control points are that shader's VS_OUTPUT.

#include "Common/FrameBuffer.hlsli"
#include "Common/Permutation.hlsli"
#include "Common/WaterVertexOutput.hlsli"
#include "OceanWaves/OceanWaves.hlsli"

struct OceanPatchConstants
{
	float Edges[3]: SV_TessFactor;
	float Inside: SV_InsideTessFactor;
};

#if defined(STENCIL)
#	define OCEAN_TESS_POSITION(cp) (cp).WorldPosition.xyz
#else
#	define OCEAN_TESS_POSITION(cp) (cp).WPosition.xyz
#endif

#endif
