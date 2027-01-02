#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

/**
 * @brief Bookkeeping for the baked lake map: the window it covers around the player and the lake
 * water planes it knows of. The bake itself runs on the GPU (OceanWaves/LakeMapCS.hlsl).
 */
namespace OceanLakeMap
{
	inline constexpr int kSize = 512;
	inline constexpr float kTexelSize = 256.0f;
	inline constexpr float kWindowSize = kSize * kTexelSize;
	/** The window moves once the player is this far from its centre. */
	inline constexpr float kRecentreDistance = kWindowSize * 0.25f;
	/** Texels the window origin snaps to, so a move keeps texels on the same grid. */
	inline constexpr float kOriginSnap = kTexelSize * 16.0f;
	inline constexpr size_t kMaxPlanes = 512;
	/** Rebake once the wind has turned by more than this (cosine of about 15 degrees). */
	inline constexpr float kWindTurnCos = 0.966f;

	/** @brief One lake water plane: centre and radius of its bounds, and its water level. */
	struct Plane
	{
		float x = 0.0f;
		float y = 0.0f;
		float radius = 0.0f;
		float level = 0.0f;
	};

	/** @brief Lower-left corner of a window centred near a position, snapped to the origin grid. */
	inline void OriginFor(float a_x, float a_y, float& o_x, float& o_y)
	{
		o_x = std::floor((a_x - 0.5f * kWindowSize) / kOriginSnap) * kOriginSnap;
		o_y = std::floor((a_y - 0.5f * kWindowSize) / kOriginSnap) * kOriginSnap;
	}

	inline bool NeedsRecentre(float a_originX, float a_originY, float a_x, float a_y)
	{
		const float dx = a_x - (a_originX + 0.5f * kWindowSize);
		const float dy = a_y - (a_originY + 0.5f * kWindowSize);
		return std::abs(dx) > kRecentreDistance || std::abs(dy) > kRecentreDistance;
	}

	/** @brief Key for a plane, so the same cell water seen again is not a new plane. */
	inline uint64_t PlaneKey(const Plane& a_plane)
	{
		const auto quantise = [](float v, float step) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / step)) & 0x1FFFFF); };
		return quantise(a_plane.x, 64.0f) | (quantise(a_plane.y, 64.0f) << 21) | (quantise(a_plane.level, 4.0f) << 42);
	}

	/** @brief Whether a plane's bounds reach into the window at all. */
	inline bool Overlaps(const Plane& a_plane, float a_originX, float a_originY)
	{
		const float nearestX = std::clamp(a_plane.x, a_originX, a_originX + kWindowSize);
		const float nearestY = std::clamp(a_plane.y, a_originY, a_originY + kWindowSize);
		const float dx = a_plane.x - nearestX;
		const float dy = a_plane.y - nearestY;
		return dx * dx + dy * dy <= a_plane.radius * a_plane.radius;
	}

	/**
	 * @brief Water level at a point: the plane with the nearest centre among those whose bounds contain it,
	 * exactly as the bake picks it. False when no plane covers the point.
	 */
	inline bool LevelAt(const std::vector<Plane>& a_planes, float a_x, float a_y, float& o_level)
	{
		float best = 3.0e38f;
		bool found = false;
		for (const auto& plane : a_planes) {
			const float dx = a_x - plane.x;
			const float dy = a_y - plane.y;
			const float distance = dx * dx + dy * dy;
			if (distance <= plane.radius * plane.radius && distance < best) {
				best = distance;
				o_level = plane.level;
				found = true;
			}
		}
		return found;
	}

	/** @brief Known planes, keyed so each is kept once; Add reports whether the plane is new. */
	class PlaneSet
	{
	public:
		bool Add(const Plane& a_plane)
		{
			if (planes.size() >= kMaxPlanes)
				return false;
			return planes.try_emplace(PlaneKey(a_plane), a_plane).second;
		}

		/** @brief Drops planes that no longer reach the window; returns how many went. */
		size_t Prune(float a_originX, float a_originY)
		{
			return std::erase_if(planes, [&](const auto& a_entry) { return !Overlaps(a_entry.second, a_originX, a_originY); });
		}

		void Clear() { planes.clear(); }
		size_t Size() const { return planes.size(); }

		std::vector<Plane> List() const
		{
			std::vector<Plane> out;
			out.reserve(planes.size());
			for (const auto& [key, plane] : planes)
				out.push_back(plane);
			return out;
		}

	private:
		std::unordered_map<uint64_t, Plane> planes;
	};
}
