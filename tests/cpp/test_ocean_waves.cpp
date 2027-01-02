#include <cmath>

#include "Features/OceanWaves/OceanBathymetry.h"
#include "Features/OceanWaves/OceanSeaState.h"
#include "Features/OceanWaves/OceanWaveMath.h"

#include <catch2/catch_test_macros.hpp>

using namespace OceanWaveMath;

namespace
{
	OceanSeaState MakeState(float a_swellHeight = 1.2f, float a_chopHeight = 0.3f)
	{
		OceanSeaState state{};
		state.swellDirection = { 0.32f, -0.947f };
		state.swellHeight = a_swellHeight;
		state.swellPeriod = 9.0f;
		state.windDirection = { 1.0f, 0.0f };
		state.chopHeight = a_chopHeight;
		state.chopPeriod = 3.0f;
		state.tide = 0.0f;
		state.tideRange = 0.6f;
		state.time = 12.5f;
		state.iceCover = 0.0f;
		return state;
	}

	OceanSite MakeSite(float a_depthUnits, OceanWaveMath::float2 a_shoreward = { 0.0f, 0.0f })
	{
		OceanSite site{};
		site.position = { 1000.0f, 2000.0f };
		site.depth = a_depthUnits;
		site.shoreward = a_shoreward;
		return site;
	}

	float Length(OceanWaveMath::float3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
}

TEST_CASE("Wavelength shortens and shoaling rises as the water shallows", "[oceanwaves]")
{
	const float deep = OW_DeepWavenumber(9.0f);
	CHECK(std::abs(deep - (OW_TAU / 9.0f) * (OW_TAU / 9.0f) / OW_GRAVITY) < 1e-6f);
	CHECK(std::abs(OW_ShallowWavenumber(deep, 500.0f) - deep) < deep * 1e-3f);
	CHECK(OW_ShallowWavenumber(deep, 2.0f) > 2.0f * deep);

	CHECK(std::abs(OW_Shoaling(deep, 500.0f) - 1.0f) < 1e-3f);
	const float shallowK = OW_ShallowWavenumber(deep, 1.5f);
	CHECK(OW_Shoaling(shallowK, 1.5f) > 1.1f);
	CHECK(OW_Shoaling(OW_ShallowWavenumber(deep, 0.01f), 0.01f) <= OW_MAX_SHOALING);
}

TEST_CASE("Waves break where they reach the breaker index and the swash runs up dry sand", "[oceanwaves]")
{
	const auto state = MakeState();
	const auto deep = OW_Evaluate(state, MakeSite(100000.0f));
	CHECK(deep.breaking == 0.0f);
	CHECK(deep.swash == 0.0f);

	const auto surf = OW_Evaluate(state, MakeSite(0.6f * OW_UNITS_PER_METRE));
	CHECK(surf.breaking > 0.9f);
	CHECK(OW_Abs(surf.displacement.z) <= 0.5f * OW_BREAKER_INDEX * 0.6f * OW_UNITS_PER_METRE + 1e-3f);

	const auto beach = OW_Evaluate(state, MakeSite(-0.05f * OW_UNITS_PER_METRE));
	CHECK(beach.breaking == 0.0f);
	const auto highBeach = OW_Evaluate(state, MakeSite(-3.0f * OW_UNITS_PER_METRE));
	CHECK(highBeach.swash == 0.0f);
}

TEST_CASE("High tide pushes the swash further up the beach", "[oceanwaves]")
{
	auto state = MakeState();
	const auto site = MakeSite(-0.35f * OW_UNITS_PER_METRE);
	float lowCover = 0.0f;
	float highCover = 0.0f;
	for (int step = 0; step < 90; ++step) {
		state.time = step * 0.1f;
		state.tide = -1.0f;
		lowCover += OW_Evaluate(state, site).swash;
		state.tide = 1.0f;
		highCover += OW_Evaluate(state, site).swash;
	}
	CHECK(highCover > lowCover);
}

TEST_CASE("Swell turns toward the shore in shallow water but not at sea", "[oceanwaves]")
{
	auto state = MakeState(1.2f, 0.0f);
	const OceanWaveMath::float2 shoreward{ -1.0f, 0.0f };

	const auto seaFlat = OW_Evaluate(state, MakeSite(100000.0f));
	const auto seaSloped = OW_Evaluate(state, MakeSite(100000.0f, shoreward));
	CHECK(std::abs(seaFlat.displacement.x - seaSloped.displacement.x) < 1e-3f);

	float shallowAlongShore = 0.0f;
	float deepAlongShore = 0.0f;
	for (int step = 0; step < 60; ++step) {
		state.time = step * 0.15f;
		shallowAlongShore += std::abs(OW_Evaluate(state, MakeSite(1.5f * OW_UNITS_PER_METRE, shoreward)).normal.x);
		deepAlongShore += std::abs(OW_Evaluate(state, MakeSite(1.5f * OW_UNITS_PER_METRE)).normal.x);
	}
	CHECK(shallowAlongShore > deepAlongShore);
}

TEST_CASE("Normals stay unit length and ice flattens the sea", "[oceanwaves]")
{
	auto state = MakeState(3.0f, 1.2f);
	for (int step = 0; step < 50; ++step) {
		state.time = step * 0.37f;
		const auto sample = OW_Evaluate(state, MakeSite(static_cast<float>(step) * 40.0f));
		CHECK(std::abs(Length(sample.normal) - 1.0f) < 1e-4f);
		CHECK(sample.normal.z > 0.0f);
	}
	state.iceCover = 1.0f;
	const auto frozen = OW_Evaluate(state, MakeSite(100000.0f));
	CHECK(Length(frozen.displacement) < 1e-4f);
	CHECK(frozen.whitecap == 0.0f);
}

TEST_CASE("Tides follow two moons and are strongest at full and new moon", "[oceanwaves][tide]")
{
	using namespace OceanSeaStateModel;
	float maxFull = 0.0f;
	float maxQuarter = 0.0f;
	for (int hour = 0; hour < 24 * 40; ++hour) {
		maxFull = std::max(maxFull, std::abs(TideLevel(hour, 0.0f)));
		maxQuarter = std::max(maxQuarter, std::abs(TideLevel(hour, 0.25f)));
		CHECK(std::abs(TideLevel(hour, 0.5f)) <= 1.0f);
	}
	CHECK(maxFull > 0.95f);
	CHECK(maxQuarter < maxFull);

	int rises = 0;
	float previous = TideLevel(0.0, 0.0f);
	for (int step = 1; step <= 24 * 4; ++step) {
		const float level = TideLevel(step * 0.25, 0.0f);
		if (previous < 0.0f && level >= 0.0f)
			++rises;
		previous = level;
	}
	CHECK(rises == 2);
}

TEST_CASE("Weather sets swell height and period but not direction", "[oceanwaves][weather]")
{
	using namespace OceanSeaStateModel;
	WeatherInput calm;
	WeatherInput storm;
	storm.rainy = true;
	storm.pleasant = false;
	storm.windSpeed = 0.9f;
	const auto calmSea = FromWeather(calm);
	const auto stormSea = FromWeather(storm);
	CHECK(stormSea.swellHeight > 2.0f * calmSea.swellHeight);
	CHECK(stormSea.swellPeriod > calmSea.swellPeriod);
	CHECK(stormSea.chopHeight > calmSea.chopHeight);

	const auto direction = SwellDirection(3.0);
	CHECK(direction.y < -0.75f);
	CHECK(std::abs(direction.x * direction.x + direction.y * direction.y - 1.0f) < 1e-4f);

	const auto half = Blend(calmSea, stormSea, 0.5f);
	CHECK(std::abs(half.swellHeight - 0.5f * (calmSea.swellHeight + stormSea.swellHeight)) < 1e-5f);
}

TEST_CASE("Bathymetry grid reads depth and the up-slope direction", "[oceanwaves][bathymetry]")
{
	using namespace OceanBathymetry;
	Grid grid;
	OriginFor(0.0f, 0.0f, grid.originX, grid.originY);
	grid.depth.resize(static_cast<size_t>(kGridSize) * kGridSize);
	for (int y = 0; y < kGridSize; ++y)
		for (int x = 0; x < kGridSize; ++x)
			grid.depth[static_cast<size_t>(y) * kGridSize + x] = 2000.0f - (grid.originX + x * kGridSpacing) * 0.5f;

	const auto site = grid.Site(100.0f, 0.0f);
	CHECK(std::abs(site.depth - (2000.0f - 50.0f)) < 0.5f);
	CHECK(site.shoreward.x > 0.99f);
	CHECK(std::abs(site.shoreward.y) < 1e-4f);

	const auto outside = grid.Site(1.0e6f, 0.0f);
	CHECK(outside.depth == kDeepUnits);
	CHECK(!NeedsRecentre(grid, 100.0f, -100.0f));
	CHECK(NeedsRecentre(grid, 5000.0f, 0.0f));
	CHECK(NeedsRecentre(Grid{}, 0.0f, 0.0f));
}
