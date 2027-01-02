#pragma once

#include "OceanWaveMath.h"

#include <algorithm>
#include <cmath>

/**
 * @brief How swimmers and floating objects follow the moving sea surface.
 * Pure math, shared by OceanWaves and its tests; distances in game units, times in seconds.
 */
namespace OceanPhysics
{
	/** Seconds for a swimmer's visible bob to settle onto the surface. */
	inline constexpr float kBobResponse = 0.2f;
	/** Largest bob either way, in game units: about a metre and a half. */
	inline constexpr float kMaxBob = 105.0f;
	/** Pull, per second, of a floating body towards the surface height. */
	inline constexpr float kRideStiffness = 3.0f;
	/** How fast, per second, a floating body's vertical speed settles onto the surface's. */
	inline constexpr float kRideResponse = 4.0f;
	/** Share of a breaking bore's speed that reaches a swimmer. */
	inline constexpr float kSurfPushShare = 0.35f;
	/** Shallowest water, in game units, an object is left to float in rather than treated as lying on the beach. */
	inline constexpr float kMinFloatDepth = 20.0f;
	/** Floating bodies drift with the surf more slowly than swimmers are pushed. */
	inline constexpr float kObjectDriftShare = 0.5f;

	/** @brief Exponential approach of a value to its target over one step. */
	inline float Approach(float a_current, float a_target, float a_deltaTime, float a_responseTime)
	{
		if (a_deltaTime <= 0.0f)
			return a_current;
		if (a_responseTime <= 0.0f)
			return a_target;
		return a_current + (a_target - a_current) * (1.0f - std::exp(-a_deltaTime / a_responseTime));
	}

	/** @brief Vertical offset of a swimmer's body from the still-water plane for a surface height. */
	inline float BobOffset(float a_surfaceOffset)
	{
		return std::clamp(a_surfaceOffset, -kMaxBob, kMaxBob);
	}

	/**
	 * @brief Vertical speed that carries a floating body along the surface.
	 * The body is pulled towards the surface height and its speed settles onto the surface's own rise and fall.
	 */
	inline float RideVelocity(float a_currentSpeed, float a_bodyZ, float a_surfaceZ, float a_surfaceSpeed, float a_deltaTime)
	{
		const float desired = a_surfaceSpeed + (a_surfaceZ - a_bodyZ) * kRideStiffness;
		if (a_deltaTime <= 0.0f)
			return a_currentSpeed;
		return a_currentSpeed + (desired - a_currentSpeed) * (1.0f - std::exp(-a_deltaTime * kRideResponse));
	}

	/**
	 * @brief Where in a passing wave the surface is, 0 in the trough to 1 on the crest.
	 * The surf pushes shoreward as a crest goes by and lets go in the trough.
	 */
	inline float Surge(float a_surfaceOffset, float a_swellHeightMetres)
	{
		const float halfHeight = std::max(0.5f * a_swellHeightMetres * OceanWaveMath::OW_UNITS_PER_METRE, 1.0f);
		return std::clamp(0.5f + 0.5f * a_surfaceOffset / halfHeight, 0.0f, 1.0f);
	}

	/**
	 * @brief Speed the surf pushes a swimmer towards shore, in game units per second.
	 * A breaking wave runs in as a bore at about sqrt(g H); part of that carries the swimmer.
	 */
	inline float SurfPushSpeed(float a_breaking, float a_swellHeightMetres, float a_surge, float a_strength)
	{
		const float bore = std::sqrt(OceanWaveMath::OW_GRAVITY * std::max(a_swellHeightMetres, 0.0f));
		const float push = kSurfPushShare * bore * std::clamp(a_breaking, 0.0f, 1.0f) * std::clamp(a_surge, 0.0f, 1.0f) * std::max(a_strength, 0.0f);
		return push * OceanWaveMath::OW_UNITS_PER_METRE;
	}

	/** @brief Whether a body at this height is floating at the surface, rather than lying on the seabed or held above it. */
	inline bool IsAtSurface(float a_bodyZ, float a_surfaceZ, float a_radius)
	{
		const float reach = std::max(a_radius, 30.0f);
		return a_bodyZ > a_surfaceZ - reach && a_bodyZ < a_surfaceZ + reach;
	}
}
