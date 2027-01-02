#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <string_view>

namespace SnowCoverMath
{
	constexpr float MonthsPerYear = 12.0f;
	constexpr float MaxWeatherAccumulation = 2.0f;

	/** @brief Interpolates the cyclic snow line between the summer and winter peaks. */
	inline float SeasonalAltitude(float month, unsigned summerMonth, unsigned winterMonth, float summerHeight, float winterHeight)
	{
		if (summerMonth == winterMonth)
			return -0.5f * (summerHeight + winterHeight);
		const float phase = std::fmod(month - static_cast<float>(summerMonth) + MonthsPerYear, MonthsPerYear);
		const float winterPhase = std::fmod(static_cast<float>(winterMonth) - static_cast<float>(summerMonth) + MonthsPerYear, MonthsPerYear);
		const float weight = phase <= winterPhase ? phase / winterPhase : (MonthsPerYear - phase) / (MonthsPerYear - winterPhase);
		return -std::lerp(summerHeight, winterHeight, weight);
	}

	constexpr float PermanentSnowMapStart = 0.6f;
	constexpr float PermanentSnowMapFull = 0.72f;

	/** @brief Seasonal snow line for a snow map value; the map's cold north keeps its snow through summer. Mirrors SnowCover.hlsli. */
	inline float PermanentSeasonalAltitude(float seasonal, float map)
	{
		const float t = std::clamp((map - PermanentSnowMapStart) / (PermanentSnowMapFull - PermanentSnowMapStart), 0.0f, 1.0f);
		return std::lerp(seasonal, std::max(seasonal, 0.0f), t * t * (3.0f - 2.0f * t));
	}

	/** @brief True for a conifer texture path: evergreens keep their green through autumn and winter. */
	inline bool IsEvergreenTexture(std::string_view a_path)
	{
		constexpr std::array<std::string_view, 6> words{ "pine", "spruce", "conifer", "juniper", "evergreen", "cedar" };
		std::string lower(a_path);
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return std::ranges::any_of(words, [&](std::string_view w) { return lower.find(w) != std::string::npos; });
	}

	/** @brief Advances weather snow by elapsed game hours, with rain melting twice as quickly. */
	inline float Accumulate(float snow, float hours, bool snowing, bool raining, float snowSpeed, float meltSpeed)
	{
		if (snowing)
			snow += hours * snowSpeed;
		else if (raining)
			snow -= 2.0f * hours * meltSpeed;
		else if (snow > 0.0f)
			snow = std::max(snow - hours * meltSpeed, 0.0f);
		else
			snow = std::min(snow + hours * meltSpeed, 0.0f);
		return std::clamp(snow, -MaxWeatherAccumulation, MaxWeatherAccumulation);
	}
}
