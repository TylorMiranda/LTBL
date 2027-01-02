#ifndef WATER_VERTEX_OUTPUT_HLSLI
#define WATER_VERTEX_OUTPUT_HLSLI

// The water vertex shader's output, shared with the Ocean Waves hull and domain shaders that
// tessellate the sea between the vertex and pixel shaders. Keep WATER_VS_OUTPUT_LERP in step.

#if (defined(SPECULAR) || defined(UNDERWATER)) && !defined(WADING_RT)
#	define WADING_RT
#endif

struct VS_OUTPUT
{
#if defined(SPECULAR) || defined(UNDERWATER)
	float4 HPosition: SV_POSITION0;
	float4 FogParam: COLOR0;
	float4 WPosition: TEXCOORD0;
	float4 TexCoord1: TEXCOORD1;
	float4 TexCoord2: TEXCOORD2;
#	if defined(WADING_RT) || defined(WADING) || (defined(FLOWMAP) && (defined(REFRACTIONS) || defined(BLEND_NORMALS))) || (defined(VERTEX_ALPHA_DEPTH) && defined(VC)) || ((defined(SPECULAR) && NUM_SPECULAR_LIGHTS == 0) && defined(FLOWMAP) /*!defined(NORMAL_TEXCOORD) && !defined(BLEND_NORMALS) && !defined(VC)*/)
	float4 TexCoord3: TEXCOORD3;
#	endif
#	if defined(FLOWMAP)
	nointerpolation float2 TexCoord4: TEXCOORD4;
#	endif
#	if NUM_SPECULAR_LIGHTS == 0
	float4 MPosition: TEXCOORD5;
#	endif
#endif

#if defined(SIMPLE)
	float4 HPosition: SV_POSITION0;
	float4 FogParam: COLOR0;
	float4 WPosition: TEXCOORD0;
	float4 TexCoord1: TEXCOORD1;
	float4 TexCoord2: TEXCOORD2;
	float4 MPosition: TEXCOORD5;
#endif

#if defined(LOD)
	float4 HPosition: SV_POSITION0;
	float4 FogParam: COLOR0;
	float4 WPosition: TEXCOORD0;
	float4 TexCoord1: TEXCOORD1;
#endif

#if defined(STENCIL)
	float4 HPosition: SV_POSITION0;
	float4 WorldPosition: POSITION1;
	float4 PreviousWorldPosition: POSITION2;
#endif

	float4 NormalsScale: TEXCOORD8;
#if defined(VR)
	float ClipDistance: SV_ClipDistance0;  // o11
	float CullDistance: SV_CullDistance0;  // p11
#endif                                      // VR
};

#if defined(SPECULAR) || defined(UNDERWATER)
#	if defined(WADING_RT) || defined(WADING) || (defined(FLOWMAP) && (defined(REFRACTIONS) || defined(BLEND_NORMALS))) || (defined(VERTEX_ALPHA_DEPTH) && defined(VC)) || ((defined(SPECULAR) && NUM_SPECULAR_LIGHTS == 0) && defined(FLOWMAP))
#		define WATER_VS_LERP_TEXCOORD3(o, p, b) o.TexCoord3 = p[0].TexCoord3 * b.x + p[1].TexCoord3 * b.y + p[2].TexCoord3 * b.z;
#	else
#		define WATER_VS_LERP_TEXCOORD3(o, p, b)
#	endif
#	if defined(FLOWMAP)
#		define WATER_VS_LERP_TEXCOORD4(o, p, b) o.TexCoord4 = p[0].TexCoord4;
#	else
#		define WATER_VS_LERP_TEXCOORD4(o, p, b)
#	endif
#	if NUM_SPECULAR_LIGHTS == 0
#		define WATER_VS_HAS_MPOSITION
#		define WATER_VS_LERP_MPOSITION(o, p, b) o.MPosition = p[0].MPosition * b.x + p[1].MPosition * b.y + p[2].MPosition * b.z;
#	else
#		define WATER_VS_LERP_MPOSITION(o, p, b)
#	endif
#	define WATER_VS_LERP_TECHNIQUE(o, p, b)                                              \
		o.FogParam = p[0].FogParam * b.x + p[1].FogParam * b.y + p[2].FogParam * b.z;     \
		o.WPosition = p[0].WPosition * b.x + p[1].WPosition * b.y + p[2].WPosition * b.z; \
		o.TexCoord1 = p[0].TexCoord1 * b.x + p[1].TexCoord1 * b.y + p[2].TexCoord1 * b.z; \
		o.TexCoord2 = p[0].TexCoord2 * b.x + p[1].TexCoord2 * b.y + p[2].TexCoord2 * b.z; \
		WATER_VS_LERP_TEXCOORD3(o, p, b)                                                  \
		WATER_VS_LERP_TEXCOORD4(o, p, b) WATER_VS_LERP_MPOSITION(o, p, b)
#elif defined(SIMPLE)
#	define WATER_VS_HAS_MPOSITION
#	define WATER_VS_LERP_TECHNIQUE(o, p, b)                                              \
		o.FogParam = p[0].FogParam * b.x + p[1].FogParam * b.y + p[2].FogParam * b.z;     \
		o.WPosition = p[0].WPosition * b.x + p[1].WPosition * b.y + p[2].WPosition * b.z; \
		o.TexCoord1 = p[0].TexCoord1 * b.x + p[1].TexCoord1 * b.y + p[2].TexCoord1 * b.z; \
		o.TexCoord2 = p[0].TexCoord2 * b.x + p[1].TexCoord2 * b.y + p[2].TexCoord2 * b.z; \
		o.MPosition = p[0].MPosition * b.x + p[1].MPosition * b.y + p[2].MPosition * b.z;
#elif defined(LOD)
#	define WATER_VS_LERP_TECHNIQUE(o, p, b)                                              \
		o.FogParam = p[0].FogParam * b.x + p[1].FogParam * b.y + p[2].FogParam * b.z;     \
		o.WPosition = p[0].WPosition * b.x + p[1].WPosition * b.y + p[2].WPosition * b.z; \
		o.TexCoord1 = p[0].TexCoord1 * b.x + p[1].TexCoord1 * b.y + p[2].TexCoord1 * b.z;
#elif defined(STENCIL)
#	define WATER_VS_LERP_TECHNIQUE(o, p, b)                                                              \
		o.WorldPosition = p[0].WorldPosition * b.x + p[1].WorldPosition * b.y + p[2].WorldPosition * b.z; \
		o.PreviousWorldPosition = p[0].PreviousWorldPosition * b.x + p[1].PreviousWorldPosition * b.y + p[2].PreviousWorldPosition * b.z;
#else
#	define WATER_VS_LERP_TECHNIQUE(o, p, b)
#endif

#if defined(VR)
#	define WATER_VS_LERP_CLIP(o, p, b)                                                               \
		o.ClipDistance = p[0].ClipDistance * b.x + p[1].ClipDistance * b.y + p[2].ClipDistance * b.z; \
		o.CullDistance = p[0].CullDistance * b.x + p[1].CullDistance * b.y + p[2].CullDistance * b.z;
#else
#	define WATER_VS_LERP_CLIP(o, p, b)
#endif

/** @brief Interpolates every water vertex output across a tessellated triangle (b: barycentric weights). */
#define WATER_VS_OUTPUT_LERP(o, p, b)                                                 \
	o.HPosition = p[0].HPosition * b.x + p[1].HPosition * b.y + p[2].HPosition * b.z; \
	o.NormalsScale = p[0].NormalsScale;                                               \
	WATER_VS_LERP_TECHNIQUE(o, p, b)                                                  \
	WATER_VS_LERP_CLIP(o, p, b)

#endif
