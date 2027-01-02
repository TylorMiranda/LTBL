#pragma once

#include <algorithm>
#include <cstdint>

/**
 * @brief Summer afternoon storm schedule for continental plains regions (Whiterun): from Sun's Height to early
 * Hearthfire, clouds build late in the morning, showers or a thunderstorm pass in the afternoon, and the sky
 * clears by evening, on a share of days that peaks in midsummer and tapers at both ends of the season.
 */
namespace AetheriusWeathers::AfternoonStorms
{
	inline constexpr std::uint32_t kMonthSunsHeight = 6;
	inline constexpr std::uint32_t kMonthLastSeed = 7;
	inline constexpr std::uint32_t kMonthHearthfire = 8;
	/** @brief Days the season takes to reach full strength after it starts, and to fade out before it ends. */
	inline constexpr float kRampDays = 10.0f;
	/** @brief Last day of Hearthfire with any storm chance. */
	inline constexpr float kHearthfireLastDay = 10.0f;

	inline constexpr float kBuildStartHour = 11.0f;
	inline constexpr float kStormStartHour = 13.0f;
	inline constexpr float kStormEndHour = 18.0f;
	inline constexpr float kClearEndHour = 20.0f;

	/** @brief Share of storm days that bring a thunderstorm rather than showers. */
	inline constexpr float kThunderstormShare = 0.6f;
	inline constexpr float kDefaultPeakChance = 0.6f;

	enum class Phase : std::uint8_t
	{
		kNormal,
		kBuilding,
		kStorm,
		kClearing
	};

	/**
	 * @brief How strong the storm season is on a calendar date, from 0 outside it to 1 at its height.
	 * @param a_month Game month, 0 = Morning Star.
	 * @param a_day Day of the month, starting at 1.
	 */
	inline float SeasonWeight(std::uint32_t a_month, float a_day)
	{
		switch (a_month) {
		case kMonthSunsHeight:
			return std::clamp(a_day / kRampDays, 0.0f, 1.0f);
		case kMonthLastSeed:
			return 1.0f;
		case kMonthHearthfire:
			return std::clamp((kHearthfireLastDay + 1.0f - a_day) / kRampDays, 0.0f, 1.0f);
		default:
			return 0.0f;
		}
	}

	/** @brief Chance that a given date is a storm day, for a peak chance set in the settings. */
	inline float DailyStormChance(std::uint32_t a_month, float a_day, float a_peakChance)
	{
		return std::clamp(a_peakChance, 0.0f, 1.0f) * SeasonWeight(a_month, a_day);
	}

	/** @brief A fixed roll in [0, 1) for one game day, so a day's outcome never changes mid-day or on reload. */
	inline float DayRoll(std::uint64_t a_dayIndex, std::uint32_t a_salt)
	{
		std::uint64_t z = a_dayIndex * 0x9E3779B97F4A7C15ull + a_salt;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
		z ^= z >> 31;
		return static_cast<float>(z >> 40) / static_cast<float>(1ull << 24);
	}

	inline constexpr std::uint32_t kStormDaySalt = 0x53544D31;
	inline constexpr std::uint32_t kThunderSalt = 0x54484E44;

	inline bool IsStormDay(std::uint64_t a_dayIndex, float a_chance) { return DayRoll(a_dayIndex, kStormDaySalt) < a_chance; }
	inline bool IsThunderstormDay(std::uint64_t a_dayIndex) { return DayRoll(a_dayIndex, kThunderSalt) < kThunderstormShare; }

	/** @brief Part of a storm day at a game hour (0-24). */
	inline Phase PhaseAt(float a_hour)
	{
		if (a_hour < kBuildStartHour || a_hour >= kClearEndHour)
			return Phase::kNormal;
		if (a_hour < kStormStartHour)
			return Phase::kBuilding;
		if (a_hour < kStormEndHour)
			return Phase::kStorm;
		return Phase::kClearing;
	}

	/** @brief Phase for a date and hour, or kNormal on a day without a storm. */
	inline Phase PhaseFor(std::uint64_t a_dayIndex, std::uint32_t a_month, float a_day, float a_hour, float a_peakChance)
	{
		if (!IsStormDay(a_dayIndex, DailyStormChance(a_month, a_day, a_peakChance)))
			return Phase::kNormal;
		return PhaseAt(a_hour);
	}
}
