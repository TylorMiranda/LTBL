#include "Features/LTBL/AfternoonStorms.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

namespace Storms = AetheriusWeathers::AfternoonStorms;

TEST_CASE("Afternoon storm season runs from Sun's Height to early Hearthfire", "[afternoon-storms]")
{
	CHECK(Storms::SeasonWeight(5, 30.0f) == 0.0f);
	CHECK(Storms::SeasonWeight(Storms::kMonthSunsHeight, 1.0f) == Catch::Approx(0.1f));
	CHECK(Storms::SeasonWeight(Storms::kMonthSunsHeight, 5.0f) == Catch::Approx(0.5f));
	CHECK(Storms::SeasonWeight(Storms::kMonthSunsHeight, 20.0f) == 1.0f);
	CHECK(Storms::SeasonWeight(Storms::kMonthLastSeed, 15.0f) == 1.0f);
	CHECK(Storms::SeasonWeight(Storms::kMonthHearthfire, 1.0f) == 1.0f);
	CHECK(Storms::SeasonWeight(Storms::kMonthHearthfire, 10.0f) == Catch::Approx(0.1f));
	CHECK(Storms::SeasonWeight(Storms::kMonthHearthfire, 11.0f) == 0.0f);
	CHECK(Storms::SeasonWeight(9, 5.0f) == 0.0f);
	CHECK(Storms::SeasonWeight(0, 5.0f) == 0.0f);

	CHECK(Storms::DailyStormChance(Storms::kMonthLastSeed, 10.0f, 0.6f) == Catch::Approx(0.6f));
	CHECK(Storms::DailyStormChance(Storms::kMonthSunsHeight, 5.0f, 0.6f) == Catch::Approx(0.3f));
	CHECK(Storms::DailyStormChance(Storms::kMonthLastSeed, 10.0f, 2.0f) == 1.0f);
	CHECK(Storms::DailyStormChance(Storms::kMonthLastSeed, 10.0f, -1.0f) == 0.0f);
}

TEST_CASE("Afternoon storm days follow the hour plan", "[afternoon-storms]")
{
	CHECK(Storms::PhaseAt(6.0f) == Storms::Phase::kNormal);
	CHECK(Storms::PhaseAt(10.99f) == Storms::Phase::kNormal);
	CHECK(Storms::PhaseAt(11.0f) == Storms::Phase::kBuilding);
	CHECK(Storms::PhaseAt(12.5f) == Storms::Phase::kBuilding);
	CHECK(Storms::PhaseAt(13.0f) == Storms::Phase::kStorm);
	CHECK(Storms::PhaseAt(17.9f) == Storms::Phase::kStorm);
	CHECK(Storms::PhaseAt(18.0f) == Storms::Phase::kClearing);
	CHECK(Storms::PhaseAt(19.9f) == Storms::Phase::kClearing);
	CHECK(Storms::PhaseAt(20.0f) == Storms::Phase::kNormal);
	CHECK(Storms::PhaseAt(23.5f) == Storms::Phase::kNormal);
}

TEST_CASE("Afternoon storm days come at the set chance and never change within a day", "[afternoon-storms]")
{
	constexpr std::uint64_t kDays = 20000;
	std::uint64_t storms = 0, thunder = 0;
	for (std::uint64_t day = 0; day < kDays; ++day) {
		const float roll = Storms::DayRoll(day, Storms::kStormDaySalt);
		REQUIRE(roll >= 0.0f);
		REQUIRE(roll < 1.0f);
		CHECK(Storms::IsStormDay(day, 0.6f) == Storms::IsStormDay(day, 0.6f));
		if (Storms::IsStormDay(day, 0.6f)) {
			++storms;
			thunder += Storms::IsThunderstormDay(day);
		}
		CHECK_FALSE(Storms::IsStormDay(day, 0.0f));
		CHECK(Storms::IsStormDay(day, 1.0f));
	}
	CHECK(static_cast<float>(storms) / kDays == Catch::Approx(0.6f).margin(0.02f));
	CHECK(static_cast<float>(thunder) / storms == Catch::Approx(Storms::kThunderstormShare).margin(0.03f));
}

TEST_CASE("Afternoon storms only come on storm days in the season", "[afternoon-storms]")
{
	for (std::uint64_t day = 0; day < 200; ++day) {
		CHECK(Storms::PhaseFor(day, 2, 15.0f, 15.0f, 1.0f) == Storms::Phase::kNormal);
		CHECK(Storms::PhaseFor(day, Storms::kMonthLastSeed, 15.0f, 15.0f, 1.0f) == Storms::Phase::kStorm);
		CHECK(Storms::PhaseFor(day, Storms::kMonthLastSeed, 15.0f, 8.0f, 1.0f) == Storms::Phase::kNormal);
		CHECK(Storms::PhaseFor(day, Storms::kMonthLastSeed, 15.0f, 15.0f, 0.0f) == Storms::Phase::kNormal);
	}
}
