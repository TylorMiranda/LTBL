#pragma once

#include "OceanWaveMath.h"

#include <algorithm>
#include <cmath>

/** @brief Builds the ocean sea state from the weather, the wind, the calendar and the moons. */
namespace OceanSeaStateModel
{
	inline constexpr double kTau = 6.283185307179586;
	inline constexpr double kMasserLunarDayHours = 24.8;
	inline constexpr double kSecundaLunarDayHours = 25.6;
	inline constexpr double kMasserTidePhase = 0.0;
	inline constexpr double kSecundaTidePhase = 1.9;
	inline constexpr float kMasserTideShare = 0.6f;
	inline constexpr float kSecundaTideShare = 0.4f;
	inline constexpr float kQuarterMoonTide = 0.8f;
	inline constexpr double kSwellDriftDays = 11.3;
	inline constexpr float kSwellDriftRadians = 0.35f;
	inline constexpr OceanWaveMath::float2 kPrevailingSwell{ 0.32f, -0.947f };

	/** @brief What the weather contributes, blended by the caller across a weather change. */
	struct WeatherInput
	{
		bool pleasant = true;
		bool cloudy = false;
		bool rainy = false;
		bool snow = false;
		float windSpeed = 0.0f;  ///< 0 to 1, the weather's wind speed
	};

	struct SwellAndChop
	{
		float swellHeight = 0.0f;
		float swellPeriod = 0.0f;
		float chopHeight = 0.0f;
		float chopPeriod = 0.0f;
	};

	/**
	 * @brief Tide level from -1 (low water) to 1 (high water).
	 * Each moon raises a twice-daily tide; spring tides when they line up, and full and new moons
	 * (phase fraction 0 and 0.5) are stronger than quarters.
	 * @param a_hoursPassed game hours since the start of the calendar
	 * @param a_moonPhaseFraction 0 full, 0.25 waning quarter, 0.5 new, 0.75 waxing quarter
	 */
	inline float TideLevel(double a_hoursPassed, float a_moonPhaseFraction)
	{
		const double masser = std::cos(2.0 * kTau * a_hoursPassed / kMasserLunarDayHours + kMasserTidePhase);
		const double secunda = std::cos(2.0 * kTau * a_hoursPassed / kSecundaLunarDayHours + kSecundaTidePhase);
		const float phaseStrength = kQuarterMoonTide + (1.0f - kQuarterMoonTide) * std::abs(std::cos(static_cast<float>(kTau) * a_moonPhaseFraction));
		const float level = static_cast<float>(kMasserTideShare * masser + kSecundaTideShare * secunda) * phaseStrength;
		return std::clamp(level, -1.0f, 1.0f);
	}

	/** @brief Direction the swell travels: from the north-northwest, drifting slowly over days. */
	inline OceanWaveMath::float2 SwellDirection(double a_daysPassed)
	{
		const float drift = kSwellDriftRadians * static_cast<float>(std::sin(kTau * a_daysPassed / kSwellDriftDays));
		return OceanWaveMath::OW_Normalize2(OceanWaveMath::OW_Rotate(kPrevailingSwell, drift), kPrevailingSwell);
	}

	/** @brief Swell height and period and wind-wave height and period for one weather. */
	inline SwellAndChop FromWeather(const WeatherInput& a_weather)
	{
		const float wind = std::clamp(a_weather.windSpeed, 0.0f, 1.0f);
		float base = 0.5f;
		if (a_weather.cloudy)
			base = 0.8f;
		if (a_weather.snow)
			base = 1.1f;
		if (a_weather.rainy)
			base = 1.3f;

		SwellAndChop out;
		out.swellHeight = base + 2.2f * wind * wind;
		if (a_weather.rainy && wind > 0.5f)
			out.swellHeight *= 1.4f;
		out.swellPeriod = std::clamp(5.5f + 2.6f * out.swellHeight, 5.0f, 14.0f);
		out.chopHeight = 0.02f + 1.6f * wind * wind;
		out.chopPeriod = 1.5f + 3.0f * wind;
		return out;
	}

	/** @brief Blends two weathers' sea by the weather transition, 0 = from, 1 = to. */
	inline SwellAndChop Blend(const SwellAndChop& a_from, const SwellAndChop& a_to, float a_t)
	{
		const float t = std::clamp(a_t, 0.0f, 1.0f);
		const auto mix = [t](float a, float b) { return a + (b - a) * t; };
		return { mix(a_from.swellHeight, a_to.swellHeight), mix(a_from.swellPeriod, a_to.swellPeriod),
			mix(a_from.chopHeight, a_to.chopHeight), mix(a_from.chopPeriod, a_to.chopPeriod) };
	}

	/** Hours of falling tide the sand above the swash stays wet for. */
	inline constexpr double kWetSandHoldHours = 2.0;
	inline constexpr int kWetSandSamples = 5;

	/**
	 * @brief Top of the wet sand band above the still-water plane, in metres.
	 * The swash wets the beach up to its highest reach, and the sand stays wet for a while as the tide falls,
	 * so the band's top is the highest swash reach over the last couple of hours.
	 * @param a_state The sea now; its tide is replaced by the tide at each earlier hour.
	 */
	inline float WetSandTop(OceanWaveMath::OceanSeaState a_state, double a_hoursPassed, float a_moonPhaseFraction)
	{
		float top = OceanWaveMath::OW_SwashTop(a_state);
		for (int i = 1; i < kWetSandSamples; ++i) {
			const double hours = a_hoursPassed - kWetSandHoldHours * i / (kWetSandSamples - 1);
			a_state.tide = TideLevel(hours, a_moonPhaseFraction);
			top = std::max(top, OceanWaveMath::OW_SwashTop(a_state));
		}
		return top;
	}

	/** @brief Share of the sea covered by ice from the ice pieces around, each counted by its bounding radius. */
	inline float IceCover(float a_summedRadiusSquared, float a_searchRadius)
	{
		if (a_searchRadius <= 0.0f)
			return 0.0f;
		return std::clamp(a_summedRadiusSquared / (a_searchRadius * a_searchRadius), 0.0f, 1.0f);
	}
}
