#pragma once

#include "OceanWaveMath.h"

#include <algorithm>
#include <cmath>
#include <vector>

/** @brief Seabed depth around the player, shared by the water shader (as a texture) and gameplay code. */
namespace OceanBathymetry
{
	inline constexpr int kGridSize = 256;
	inline constexpr float kGridSpacing = 64.0f;
	inline constexpr float kRecentreDistance = 2048.0f;
	inline const float kDeepUnits = OceanWaveMath::OW_DEEP_METRES * OceanWaveMath::OW_UNITS_PER_METRE;
	inline constexpr float kFullSlope = 8.0f;

	/** @brief A finished grid: depth of the seabed below sea level in game units, row-major from the origin corner. */
	struct Grid
	{
		float originX = 0.0f;
		float originY = 0.0f;
		std::vector<float> depth;

		[[nodiscard]] bool Valid() const { return depth.size() == static_cast<size_t>(kGridSize) * kGridSize; }

		[[nodiscard]] float At(int a_x, int a_y) const
		{
			a_x = std::clamp(a_x, 0, kGridSize - 1);
			a_y = std::clamp(a_y, 0, kGridSize - 1);
			return depth[static_cast<size_t>(a_y) * kGridSize + a_x];
		}

		/** @brief Site at a world position, with the same bilinear depth and gradient as OceanWaves::GetSite in the shader. */
		[[nodiscard]] OceanWaveMath::OceanSite Site(float a_x, float a_y) const
		{
			OceanWaveMath::OceanSite site;
			site.position = { a_x, a_y };
			site.depth = kDeepUnits;
			site.shoreward = { 0.0f, 0.0f };
			if (!Valid())
				return site;

			const float gx = (a_x - originX) / kGridSpacing;
			const float gy = (a_y - originY) / kGridSpacing;
			if (gx < 0.0f || gy < 0.0f || gx > kGridSize - 1.0f || gy > kGridSize - 1.0f)
				return site;

			const int bx = static_cast<int>(std::floor(gx));
			const int by = static_cast<int>(std::floor(gy));
			const float fx = gx - bx;
			const float fy = gy - by;
			const float d00 = At(bx, by);
			const float d10 = At(bx + 1, by);
			const float d01 = At(bx, by + 1);
			const float d11 = At(bx + 1, by + 1);
			const auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
			site.depth = lerp(lerp(d00, d10, fx), lerp(d01, d11, fx), fy);

			const float gradX = lerp(d10 - d00, d11 - d01, fy) / kGridSpacing;
			const float gradY = lerp(d01 - d00, d11 - d10, fx) / kGridSpacing;
			const float slope = std::sqrt(gradX * gradX + gradY * gradY);
			if (slope > 1e-5f) {
				const float weight = std::clamp(slope * kFullSlope, 0.0f, 1.0f) / slope;
				site.shoreward = { -gradX * weight, -gradY * weight };
			}
			return site;
		}
	};

	/** @brief Grid origin (lower corner) for a grid centred on a position, snapped to the recentre step. */
	inline void OriginFor(float a_x, float a_y, float& o_originX, float& o_originY)
	{
		const float half = 0.5f * (kGridSize - 1) * kGridSpacing;
		o_originX = std::round(a_x / kRecentreDistance) * kRecentreDistance - half;
		o_originY = std::round(a_y / kRecentreDistance) * kRecentreDistance - half;
	}

	/** @brief Whether a grid with this origin should be rebuilt for a player at a position. */
	inline bool NeedsRecentre(const Grid& a_grid, float a_x, float a_y)
	{
		if (!a_grid.Valid())
			return true;
		const float half = 0.5f * (kGridSize - 1) * kGridSpacing;
		const float cx = a_grid.originX + half;
		const float cy = a_grid.originY + half;
		return std::abs(a_x - cx) > kRecentreDistance || std::abs(a_y - cy) > kRecentreDistance;
	}
}
