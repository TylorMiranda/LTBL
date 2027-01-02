#pragma once

#include "SnowCoverMath.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace SeaIceMath
{
	/** @brief What a piece of ice is, which decides how it follows the seasons. */
	enum class IceKind : std::uint8_t
	{
		kNone,
		kIceberg,    ///< Large icebergs and ledges: stay all year.
		kSmallBerg,  ///< Small icebergs: last longer than floes, melt only where the sea opens fully.
		kPackFloe,   ///< Sea pack ice floes.
		kLakeFloe    ///< Floes on rivers, lakes and marshes.
	};

	/** @brief Sorts a mesh path into an ice kind from its file name; anything else is kNone. */
	inline IceKind Classify(std::string_view a_modelPath)
	{
		std::string lower(a_modelPath);
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		const auto slash = lower.find_last_of("\\/");
		const std::string_view file = slash == std::string::npos ? std::string_view(lower) : std::string_view(lower).substr(slash + 1);
		if (file.starts_with("frozenmarshicefloe"))
			return IceKind::kLakeFloe;
		if (file.starts_with("icefloes"))
			return IceKind::kPackFloe;
		if (file.starts_with("icebergsmall") || file.starts_with("dlc2icebergsmall"))
			return IceKind::kSmallBerg;
		if (file.starts_with("iceberglarge") || file.starts_with("icebergledge") || file.starts_with("dlc2iceberglarge") || file.starts_with("dlc2icebergledge"))
			return IceKind::kIceberg;
		return IceKind::kNone;
	}

	inline float SmoothStep(float a_edge0, float a_edge1, float a_x)
	{
		const float t = std::clamp((a_x - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	/** Season peaks used when Snow Cover is not loaded; they match its defaults. */
	constexpr unsigned DefaultPeakSummerMonth = 6;
	constexpr unsigned DefaultPeakWinterMonth = 0;

	/** Sea ice lags the air: thickest about a month after midwinter, thinnest a month after midsummer. */
	constexpr float SeasonLagMonths = 1.0f;
	/** Winter weight below which no seasonal ice forms, and above which it is complete. */
	constexpr float FreezeStart = 0.3f;
	constexpr float FreezeFull = 0.9f;

	/**
	 * @brief Seasonal ice cover from 0 (open water) to 1 (full winter ice), on Snow Cover's season curve.
	 * @param a_month Fractional game month (0 = Morning Star).
	 */
	inline float SeasonalCover(float a_month, unsigned a_summerMonth, unsigned a_winterMonth)
	{
		const float winterWeight = SnowCoverMath::SeasonalAltitude(a_month - SeasonLagMonths, a_summerMonth, a_winterMonth, 0.0f, -1.0f);
		return SmoothStep(FreezeStart, FreezeFull, winterWeight);
	}

	/** Tamriel world units: the open Sea of Ghosts far north keeps its pack ice. */
	constexpr float NorthSeaStartY = 135000.0f;
	constexpr float NorthSeaFullY = 165000.0f;
	/** The Winterhold and northeastern coast, down to the sea north of Windhelm. */
	constexpr float NortheastStartX = 70000.0f;
	constexpr float NortheastFullX = 110000.0f;
	constexpr float NortheastStartY = 40000.0f;
	constexpr float NortheastFullY = 70000.0f;
	/** Glacier-fed bays: where Snow Cover's altitude map is coldest along the north coast. */
	constexpr float GlacierMapStart = 0.76f;
	constexpr float GlacierMapFull = 0.84f;
	constexpr float GlacierCoastStartY = 70000.0f;
	constexpr float GlacierCoastFullY = 90000.0f;
	/** Only the coldest inland water stays frozen in summer. */
	constexpr float LakeMapStart = 0.78f;
	constexpr float LakeMapFull = 0.86f;
	/** Solstheim world units: the snowy north-east around the Skaal keeps ice; the south and west thaw. */
	constexpr float SolstheimNorthStartY = 85000.0f;
	constexpr float SolstheimNorthFullY = 100000.0f;
	constexpr float SolstheimEastStartX = 20000.0f;
	constexpr float SolstheimEastFullX = 45000.0f;

	/**
	 * @brief Share of a Tamriel ice field that survives summer.
	 * @param a_snowMap Snow Cover altitude map value at the ice, or a negative value when unknown.
	 */
	inline float TamrielSummerKeep(IceKind a_kind, float a_x, float a_y, float a_snowMap)
	{
		if (a_kind == IceKind::kIceberg)
			return 1.0f;
		const float map = std::max(a_snowMap, 0.0f);
		if (a_kind == IceKind::kLakeFloe)
			return SmoothStep(LakeMapStart, LakeMapFull, map);
		const float north = SmoothStep(NorthSeaStartY, NorthSeaFullY, a_y);
		const float northeast = SmoothStep(NortheastStartX, NortheastFullX, a_x) * SmoothStep(NortheastStartY, NortheastFullY, a_y);
		const float glacier = SmoothStep(GlacierMapStart, GlacierMapFull, map) * SmoothStep(GlacierCoastStartY, GlacierCoastFullY, a_y);
		return std::max({ north, northeast, glacier });
	}

	/** @brief Share of a Solstheim ice field that survives summer. */
	inline float SolstheimSummerKeep(IceKind a_kind, float a_x, float a_y)
	{
		if (a_kind == IceKind::kIceberg)
			return 1.0f;
		return SmoothStep(SolstheimNorthStartY, SolstheimNorthFullY, a_y) * SmoothStep(SolstheimEastStartX, SolstheimEastFullX, a_x);
	}

	/** @brief Share of an ice field present now: the summer keep, topped up by the seasonal cover. */
	inline float Coverage(float a_summerKeep, float a_seasonalCover)
	{
		return std::lerp(std::clamp(a_summerKeep, 0.0f, 1.0f), 1.0f, std::clamp(a_seasonalCover, 0.0f, 1.0f));
	}

	/** @brief A reference's fixed place in the melt order, in [0, 1): low values melt last. */
	inline float MeltRank(std::uint32_t a_formID)
	{
		std::uint32_t h = a_formID * 0x9E3779B9u;
		h ^= h >> 16;
		h *= 0x85EBCA6Bu;
		h ^= h >> 13;
		h *= 0xC2B2AE35u;
		h ^= h >> 16;
		return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
	}

	/** Small icebergs hold on until the field is down to this share of its pieces' ranks. */
	constexpr float SmallBergHold = 0.6f;

	/** @brief Whether a piece of ice should be there at the given field coverage. */
	inline bool IsPresent(IceKind a_kind, float a_coverage, float a_meltRank)
	{
		switch (a_kind) {
		case IceKind::kNone:
		case IceKind::kIceberg:
			return true;
		case IceKind::kSmallBerg:
			return a_meltRank * SmallBergHold < a_coverage;
		default:
			return a_meltRank < a_coverage;
		}
	}
}
