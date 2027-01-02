#pragma once

#include <cmath>

namespace WeatherTransitionMath
{
	constexpr float SecondsPerHour = 3600.0f;

	/** @brief Game hours a weather transition needs to last at least a_realSeconds at a_timescale; 0 when either is not positive. */
	[[nodiscard]] inline float MinimumTransitionHours(float a_realSeconds, float a_timescale) noexcept
	{
		if (!std::isfinite(a_realSeconds) || !std::isfinite(a_timescale) || a_realSeconds <= 0.0f || a_timescale <= 0.0f)
			return 0.0f;
		return a_realSeconds * a_timescale / SecondsPerHour;
	}
}
