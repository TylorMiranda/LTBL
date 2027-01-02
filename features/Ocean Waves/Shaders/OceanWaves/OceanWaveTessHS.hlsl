#include "OceanWaves/OceanWaveTess.hlsli"

/** Camera distance to the nearest point of an edge; the ends are put in a fixed order so both triangles sharing the edge agree exactly. */
float EdgeDistance(float3 a, float3 b)
{
	[flatten] if (a.x > b.x || (a.x == b.x && a.y > b.y))
	{
		float3 swap = a;
		a = b;
		b = swap;
	}
	float3 edge = b - a;
	float t = saturate(dot(-a, edge) / max(dot(edge, edge), 1e-6));
	return length(a + edge * t);
}

float EdgeFactor(float3 a, float3 b)
{
	float distance = EdgeDistance(a, b);
	if (distance > OceanWaves::OceanGeometryFadeEnd)
		return 1.0;
	return OW_TessFactor(length(b - a), OW_GeometrySpacing(OceanWaves::OceanGeometrySpacing, distance), OceanWaves::OceanMaxTessellation);
}

/** True when the whole patch, grown by a margin for the waves, lies outside one side of the view. */
bool IsPatchCulled(float4 c0, float4 c1, float4 c2)
{
	static const float Margin = 1.25;
	if (c0.w <= 0.0 || c1.w <= 0.0 || c2.w <= 0.0)
		return false;
	float4 outside = float4(c0.x > c0.w * Margin, c0.x<-c0.w * Margin, c0.y> c0.w * Margin, c0.y < -c0.w * Margin);
	outside *= float4(c1.x > c1.w * Margin, c1.x<-c1.w * Margin, c1.y> c1.w * Margin, c1.y < -c1.w * Margin);
	outside *= float4(c2.x > c2.w * Margin, c2.x<-c2.w * Margin, c2.y> c2.w * Margin, c2.y < -c2.w * Margin);
	return any(outside);
}

OceanPatchConstants PatchConstantFunction(InputPatch<VS_OUTPUT, 3> patch)
{
	OceanPatchConstants output;
	output.Edges[0] = 0.0;
	output.Edges[1] = 0.0;
	output.Edges[2] = 0.0;
	output.Inside = 0.0;

	[branch] if (!IsPatchCulled(patch[0].HPosition, patch[1].HPosition, patch[2].HPosition))
	{
		float3 p0 = OCEAN_TESS_POSITION(patch[0]);
		float3 p1 = OCEAN_TESS_POSITION(patch[1]);
		float3 p2 = OCEAN_TESS_POSITION(patch[2]);
		output.Edges[0] = EdgeFactor(p1, p2);
		output.Edges[1] = EdgeFactor(p2, p0);
		output.Edges[2] = EdgeFactor(p0, p1);
		output.Inside = max(output.Edges[0], max(output.Edges[1], output.Edges[2]));
	}
	return output;
}

[domain("tri")]
	[partitioning("fractional_odd")]
	[outputtopology("triangle_cw")]
	[outputcontrolpoints(3)]
	[patchconstantfunc("PatchConstantFunction")]
	[maxtessfactor(64.0)] VS_OUTPUT
	main(InputPatch<VS_OUTPUT, 3> patch, uint id : SV_OutputControlPointID) {
		return patch[id];
	}
