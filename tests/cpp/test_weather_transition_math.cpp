#include <cmath>
#include <limits>

#include "Features/WeatherTransitionMath.h"

#include <catch2/catch_test_macros.hpp>

using namespace WeatherTransitionMath;

TEST_CASE("Minimum weather transition converts real seconds to game hours", "[skysync][weather]")
{
	CHECK(std::abs(MinimumTransitionHours(20.0f, 20.0f) - 20.0f * 20.0f / 3600.0f) < 1e-7f);
	CHECK(std::abs(MinimumTransitionHours(36.0f, 100.0f) - 1.0f) < 1e-6f);
	CHECK(MinimumTransitionHours(0.0f, 20.0f) == 0.0f);
	CHECK(MinimumTransitionHours(20.0f, 0.0f) == 0.0f);
	CHECK(MinimumTransitionHours(-5.0f, 20.0f) == 0.0f);
	CHECK(MinimumTransitionHours(std::numeric_limits<float>::quiet_NaN(), 20.0f) == 0.0f);
	CHECK(MinimumTransitionHours(20.0f, std::numeric_limits<float>::infinity()) == 0.0f);
}
