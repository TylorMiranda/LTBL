#include "Features/ScreenSpacePhysicalParticles/PhysicalRain/RainPhysics.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace PhysicalRainPhysics;

TEST_CASE("Raindrops fall faster and flatten as they grow", "[physical_rain]")
{
	CHECK(TerminalVelocity(0.0F) == 0.0F);
	CHECK(TerminalVelocity(1.0F) == Catch::Approx(4.0F).margin(0.1F));
	CHECK(TerminalVelocity(5.0F) == Catch::Approx(9.1F).margin(0.2F));
	CHECK(TerminalVelocity(BandDiameter(DropSize::kDrizzle)) < TerminalVelocity(BandDiameter(DropSize::kLarge)));
	CHECK(AxisRatio(0.8F) == 1.0F);
	CHECK(AxisRatio(4.0F) < AxisRatio(2.0F));
	CHECK(AxisRatio(20.0F) == 0.5F);
}

TEST_CASE("Storms carry a larger share of big drops", "[physical_rain]")
{
	const auto drizzle = DropShares(RainRateMmPerHour(0.0F));
	const auto storm = DropShares(RainRateMmPerHour(1.0F));
	float total = 0.0F;
	for (const float share : storm)
		total += share;
	CHECK(total == Catch::Approx(1.0F));
	CHECK(storm[2] > drizzle[2]);
	CHECK(drizzle[0] > drizzle[2]);
	CHECK(RainRateMmPerHour(0.5F) < RainRateMmPerHour(1.0F));
}

namespace
{
	RunoffGrid Slope(std::uint32_t a_size, bool a_lakeAtBottom)
	{
		RunoffGrid grid;
		grid.Reset(a_size, 128.0F);
		for (std::uint32_t y = 0; y < a_size; ++y)
			for (std::uint32_t x = 0; x < a_size; ++x) {
				grid.SetGround(x, y, static_cast<float>(x) * 40.0F);
				if (a_lakeAtBottom && x == 0)
					grid.SetWater(x, y, 10.0F);
			}
		return grid;
	}

	RunoffParameters Rain(float a_mmPerSecond)
	{
		RunoffParameters parameters{};
		parameters.rainMmPerSecond = a_mmPerSecond;
		parameters.infiltrationMmPerSecond = 0.0F;
		parameters.deltaSeconds = 0.1F;
		return parameters;
	}
}

TEST_CASE("Runoff runs downhill into the lake and the lake never rises", "[physical_rain]")
{
	auto grid = Slope(8, true);
	float delivered = 0.0F;
	for (int step = 0; step < 600; ++step)
		delivered += grid.Step(Rain(1.0F));
	CHECK(delivered > 0.0F);
	for (std::uint32_t y = 0; y < 8; ++y)
		CHECK(grid.Depth(grid.Index(0, y)) == 0.0F);
	CHECK(grid.Depth(grid.Index(1, 4)) > grid.Depth(grid.Index(7, 4)));

	const auto ripples = grid.FlushRipples(0.0F, 0.0F, 4, 0.0F, 1.0F, 0.0F);
	REQUIRE(ripples.size() == 4);
	for (const auto& ripple : ripples) {
		CHECK(ripple.z == 10.0F);
		CHECK(ripple.x == Catch::Approx(64.0F));
		CHECK(ripple.scale <= 1.5F);
	}
	CHECK(grid.FlushRipples(0.0F, 0.0F, 4, 0.0F, 1.0F, 0.0F).empty());
}

TEST_CASE("Storm swell only enlarges ripples a little", "[physical_rain]")
{
	auto calm = Slope(6, true);
	auto stormy = Slope(6, true);
	for (int step = 0; step < 200; ++step) {
		calm.Step(Rain(2.0F));
		stormy.Step(Rain(2.0F));
	}
	const auto calmRipples = calm.FlushRipples(0.0F, 0.0F, 1, 0.0F, 1.0F, 0.0F);
	const auto stormRipples = stormy.FlushRipples(0.0F, 0.0F, 1, 0.0F, 1.0F, 1.0F);
	REQUIRE(calmRipples.size() == 1);
	REQUIRE(stormRipples.size() == 1);
	CHECK(stormRipples[0].scale == Catch::Approx(calmRipples[0].scale * 1.35F));
}

TEST_CASE("Runoff pools in hollows, is capped, and soaks away after the rain", "[physical_rain]")
{
	RunoffGrid grid;
	grid.Reset(5, 128.0F);
	for (std::uint32_t y = 0; y < 5; ++y)
		for (std::uint32_t x = 0; x < 5; ++x)
			grid.SetGround(x, y, (x == 2 && y == 2) ? 0.0F : 50.0F);
	auto parameters = Rain(0.5F);
	for (int step = 0; step < 100; ++step)
		grid.Step(parameters);
	CHECK(grid.Depth(grid.Index(2, 2)) > grid.Depth(grid.Index(0, 0)));
	parameters.rainMmPerSecond = 5.0F;
	for (int step = 0; step < 2000; ++step)
		grid.Step(parameters);
	CHECK(grid.Depth(grid.Index(2, 2)) <= parameters.maximumDepthMm);

	parameters.rainMmPerSecond = 0.0F;
	parameters.infiltrationMmPerSecond = 2.0F;
	for (int step = 0; step < 2000; ++step)
		grid.Step(parameters);
	CHECK(grid.TotalWaterLitres() == 0.0F);
}

TEST_CASE("Shifting the grid keeps water under the same ground", "[physical_rain]")
{
	auto grid = Slope(6, false);
	for (int step = 0; step < 20; ++step)
		grid.Step(Rain(1.0F));
	const float ground = grid.Ground(grid.Index(3, 2));
	const float depth = grid.Depth(grid.Index(3, 2));
	grid.Shift(1, 0);
	CHECK(grid.Ground(grid.Index(2, 2)) == ground);
	CHECK(grid.Depth(grid.Index(2, 2)) == depth);
	CHECK_FALSE(grid.Sampled(grid.Index(5, 2)));
	CHECK(grid.Depth(grid.Index(5, 2)) == 0.0F);
}
