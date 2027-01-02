#ifndef __FIRE_MELT_HLSLI__
#define __FIRE_MELT_HLSLI__

namespace FireMelt
{
	static const uint MaxSources = 8;

	/** Melt at p from fire spheres (xyz centre, w radius), full within half the scaled radius and none past it, times strength. */
	float At(float3 p, float4 spheres[MaxSources], uint count, float radiusScale, float strength)
	{
		float melt = 0;
		[loop] for (uint i = 0; i < min(count, MaxSources); i++)
		{
			float radius = spheres[i].w * radiusScale;
			float3 delta = p - spheres[i].xyz;
			melt = max(melt, 1 - smoothstep(radius * radius * 0.25, radius * radius, dot(delta, delta)));
		}
		return melt * strength;
	}
}

#endif
