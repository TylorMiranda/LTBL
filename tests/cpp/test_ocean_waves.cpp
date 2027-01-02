#include <algorithm>
#include <cmath>

#include "Features/OceanWaves/OceanBathymetry.h"
#include "Features/OceanWaves/OceanLakeMap.h"
#include "Features/OceanWaves/OceanPhysics.h"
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
		state.windSpeed = 8.0f;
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

namespace
{
	OceanGeometry MakeGeometry(float a_spacing = 96.0f)
	{
		OceanGeometry geometry{};
		geometry.baseSpacing = a_spacing;
		geometry.fadeStart = 5000.0f;
		geometry.fadeEnd = 7000.0f;
		return geometry;
	}
}

TEST_CASE("Moving geometry flattens with distance and switches off", "[oceanwaves][geometry]")
{
	const auto state = MakeState();
	const auto site = MakeSite(4000.0f);
	const auto near = OW_GeometryDisplacement(state, site, MakeGeometry(), 100.0f);
	CHECK(Length(near) > 1.0f);
	const auto far = OW_GeometryDisplacement(state, site, MakeGeometry(), 7500.0f);
	CHECK(Length(far) == 0.0f);
	const auto off = OW_GeometryDisplacement(state, site, MakeGeometry(0.0f), 100.0f);
	CHECK(Length(off) == 0.0f);

	CHECK(OW_GeometryFade(0.0f, 5000.0f, 7000.0f) == 1.0f);
	CHECK(OW_GeometryFade(6000.0f, 5000.0f, 7000.0f) == 0.5f);
	CHECK(OW_GeometryFade(8000.0f, 5000.0f, 7000.0f) == 0.0f);
	CHECK(OW_GeometrySpacing(64.0f, 2048.0f) == 128.0f);
}

TEST_CASE("Geometry matches the full surface for long swell and drops chop it cannot carry", "[oceanwaves][geometry]")
{
	// Swell only: the mesh carries every train, so the geometry is the full surface.
	const auto swellOnly = MakeState(1.5f, 0.0f);
	const auto site = MakeSite(4000.0f);
	const auto full = OW_Evaluate(swellOnly, site);
	const auto geometry = OW_GeometryDisplacement(swellOnly, site, MakeGeometry(64.0f), 0.0f);
	CHECK(std::abs(geometry.z - full.displacement.z) < 1e-3f);

	// A train a few metres long needs at least OW_GEOMETRY_MIN_SAMPLES vertices per wavelength.
	const float shortChop = OW_DeepWavenumber(1.5f);
	CHECK(OW_TrainFilter(shortChop, 0.0f) == 1.0f);
	CHECK(OW_TrainFilter(shortChop, 256.0f) == 0.0f);
	CHECK(OW_TrainFilter(OW_DeepWavenumber(9.0f), 128.0f) == 1.0f);

	// Chop that the mesh cannot carry is left to the pixel shader.
	auto choppy = MakeState(0.0f, 1.0f);
	choppy.chopPeriod = 1.5f;
	const auto coarse = OW_GeometryDisplacement(choppy, site, MakeGeometry(400.0f), 0.0f);
	CHECK(Length(coarse) < 1e-3f);
}

TEST_CASE("Tessellation factors follow spacing and stay within the hardware range", "[oceanwaves][geometry]")
{
	CHECK(OW_TessFactor(4096.0f, 64.0f, 64.0f) == 64.0f);
	CHECK(OW_TessFactor(4096.0f, 128.0f, 64.0f) == 32.0f);
	CHECK(OW_TessFactor(4096.0f, 100000.0f, 64.0f) == 1.0f);
	CHECK(OW_TessFactor(100000.0f, 1.0f, 64.0f) == 64.0f);
}

TEST_CASE("Swimmers bob with the surface and the surf carries them in only where it breaks", "[oceanwaves][physics]")
{
	CHECK(OceanPhysics::BobOffset(20.0f) == 20.0f);
	CHECK(OceanPhysics::BobOffset(500.0f) == OceanPhysics::kMaxBob);
	CHECK(OceanPhysics::BobOffset(-500.0f) == -OceanPhysics::kMaxBob);

	const float settled = OceanPhysics::Approach(0.0f, 10.0f, 1.0f, OceanPhysics::kBobResponse);
	CHECK(settled > 9.9f);
	CHECK(OceanPhysics::Approach(3.0f, 10.0f, 0.0f, OceanPhysics::kBobResponse) == 3.0f);

	CHECK(OceanPhysics::SurfPushSpeed(0.0f, 2.0f, 1.0f, 1.0f) == 0.0f);
	CHECK(OceanPhysics::SurfPushSpeed(1.0f, 2.0f, 0.0f, 1.0f) == 0.0f);
	const float push = OceanPhysics::SurfPushSpeed(1.0f, 2.0f, 1.0f, 1.0f);
	CHECK(push > 50.0f);   // over 0.7 m/s for a 2 m breaker
	CHECK(push < 250.0f);  // under 3.6 m/s
	CHECK(OceanPhysics::SurfPushSpeed(1.0f, 2.0f, 1.0f, 2.0f) == push * 2.0f);

	CHECK(OceanPhysics::Surge(70.0f, 2.0f) == 1.0f);
	CHECK(OceanPhysics::Surge(-70.0f, 2.0f) == 0.0f);
	CHECK(OceanPhysics::Surge(0.0f, 2.0f) == 0.5f);

	// Breaking at the swimmer's site drives the push: none in deep water, some in the surf zone.
	const auto state = MakeState(2.0f, 0.2f);
	CHECK(OW_Evaluate(state, MakeSite(50000.0f)).breaking == 0.0f);
	CHECK(OW_Evaluate(state, MakeSite(120.0f)).breaking > 0.5f);
}

TEST_CASE("Floating bodies settle onto the moving surface", "[oceanwaves][physics]")
{
	// A body below the surface rises, one above sinks, and one on it follows the surface speed.
	CHECK(OceanPhysics::RideVelocity(0.0f, -20.0f, 0.0f, 0.0f, 0.1f) > 0.0f);
	CHECK(OceanPhysics::RideVelocity(0.0f, 20.0f, 0.0f, 0.0f, 0.1f) < 0.0f);
	float speed = 0.0f;
	for (int i = 0; i < 100; ++i)
		speed = OceanPhysics::RideVelocity(speed, 0.0f, 0.0f, 30.0f, 0.05f);
	CHECK(std::abs(speed - 30.0f) < 0.01f);

	// Simulate a body riding a 1 m, 8 s swell: it stays close to the surface.
	const float amplitude = 35.0f;
	const float omega = OW_TAU / 8.0f;
	float z = 0.0f;
	float v = 0.0f;
	float worst = 0.0f;
	const float dt = 1.0f / 60.0f;
	for (int i = 0; i < 60 * 30; ++i) {
		const float t = i * dt;
		const float surface = amplitude * std::sin(omega * t);
		const float surfaceSpeed = amplitude * omega * std::cos(omega * t);
		v = OceanPhysics::RideVelocity(v, z, surface, surfaceSpeed, dt);
		z += v * dt;
		if (t > 5.0f)
			worst = std::max(worst, std::abs(z - surface));
	}
	CHECK(worst < 5.0f);

	CHECK(OceanPhysics::IsAtSurface(10.0f, 0.0f, 20.0f));
	CHECK_FALSE(OceanPhysics::IsAtSurface(-200.0f, 0.0f, 20.0f));
	CHECK_FALSE(OceanPhysics::IsAtSurface(200.0f, 0.0f, 20.0f));
}

TEST_CASE("Wet sand reaches the swash top and stays wet as the tide falls", "[oceanwaves][wetsand]")
{
	auto state = MakeState(1.5f, 0.2f);
	state.tide = 0.0f;
	CHECK(std::abs(OW_SwashTop(state) - OW_RunUp(state)) < 1e-6f);
	state.tide = 1.0f;
	CHECK(OW_SwashTop(state) > OW_RunUp(state));

	// The swash term in OW_Evaluate reaches just below the swash top at the top of a set.
	auto calm = MakeState(1.5f, 0.2f);
	const float top = OW_SwashTop(calm) * OW_UNITS_PER_METRE;
	CHECK(OW_Evaluate(calm, MakeSite(-top * 1.2f)).swash == 0.0f);

	// Find a falling tide and check the band holds its earlier, higher reach.
	double falling = 0.0;
	for (double h = 0.0; h < 30.0; h += 0.25) {
		if (OceanSeaStateModel::TideLevel(h, 0.0f) < OceanSeaStateModel::TideLevel(h - 1.0, 0.0f) - 0.2f) {
			falling = h;
			break;
		}
	}
	REQUIRE(falling > 0.0);
	auto now = MakeState(1.5f, 0.2f);
	now.tide = OceanSeaStateModel::TideLevel(falling, 0.0f);
	const float band = OceanSeaStateModel::WetSandTop(now, falling, 0.0f);
	CHECK(band > OW_SwashTop(now));
	auto earlier = now;
	earlier.tide = OceanSeaStateModel::TideLevel(falling - 1.0, 0.0f);
	CHECK(band >= OW_SwashTop(earlier) - 1e-5f);
}

TEST_CASE("Sea ice cover follows the ice around and calms the geometry", "[oceanwaves][ice]")
{
	CHECK(OceanSeaStateModel::IceCover(0.0f, 6144.0f) == 0.0f);
	CHECK(OceanSeaStateModel::IceCover(6144.0f * 6144.0f * 0.25f, 6144.0f) == 0.25f);
	CHECK(OceanSeaStateModel::IceCover(1e12f, 6144.0f) == 1.0f);
	CHECK(OceanSeaStateModel::IceCover(100.0f, 0.0f) == 0.0f);

	auto state = MakeState();
	const auto site = MakeSite(4000.0f);
	const float open = Length(OW_GeometryDisplacement(state, site, MakeGeometry(), 100.0f));
	state.iceCover = 0.5f;
	const float half = Length(OW_GeometryDisplacement(state, site, MakeGeometry(), 100.0f));
	state.iceCover = 1.0f;
	const float frozen = Length(OW_GeometryDisplacement(state, site, MakeGeometry(), 100.0f));
	CHECK(half < open);
	CHECK(frozen == 0.0f);
}

TEST_CASE("Foam ramps average correctly over unresolved detail", "[oceanwaves][filtering]")
{
	// Sharp limit: no spread is the ramp itself.
	CHECK(OW_MeanRamp(0.0f, 0.0f, 0.1f, 0.3f) == 0.0f);
	CHECK(std::abs(OW_MeanRamp(0.2f, 0.0f, 0.1f, 0.3f) - 0.5f) < 1e-5f);
	CHECK(OW_MeanRamp(0.5f, 0.0f, 0.1f, 0.3f) == 1.0f);

	// Against a numerical average over a normal distribution.
	for (float mean : { -0.2f, 0.0f, 0.15f, 0.4f }) {
		for (float deviation : { 0.05f, 0.2f, 0.6f }) {
			double sum = 0.0, weight = 0.0;
			for (int i = -4000; i <= 4000; ++i) {
				const double z = i / 500.0;
				const double w = std::exp(-0.5 * z * z);
				const double x = mean + deviation * z;
				sum += w * std::clamp((x - 0.1) / 0.2, 0.0, 1.0);
				weight += w;
			}
			CHECK(std::abs(OW_MeanRamp(mean, deviation, 0.1f, 0.3f) - sum / weight) < 2e-3);
		}
	}
	CHECK(std::abs(OW_Erf(0.5f) - 0.5204999f) < 1e-5f);
	CHECK(std::abs(OW_Erf(-1.5f) + 0.9661051f) < 1e-5f);
}

TEST_CASE("Slopes the pixel cannot show become roughness, so the sea keeps one slope budget at every distance", "[oceanwaves][filtering]")
{
	const auto state = MakeState(1.2f, 0.4f);
	auto site = MakeSite(50000.0f);

	// Measure the slope variance the full normal carries over many positions.
	double sx = 0.0, sy = 0.0, sxx = 0.0, syy = 0.0;
	const int count = 4000;
	for (int i = 0; i < count; ++i) {
		site.position = { 37.0f * i, 91.0f * i + 13.0f * (i % 17) };
		const auto wave = OW_Evaluate(state, site);
		const double x = -wave.normal.x / wave.normal.z;
		const double y = -wave.normal.y / wave.normal.z;
		sx += x;
		sy += y;
		sxx += x * x;
		syy += y * y;
	}
	const double carried = 0.5 * ((sxx / count - (sx / count) * (sx / count)) + (syy / count - (sy / count) * (sy / count)));

	site.position = { 1000.0f, 2000.0f };
	const float near = OW_EvaluateFiltered(state, site, 0.0f).slopeVariance;
	const float mid = OW_EvaluateFiltered(state, site, 400.0f).slopeVariance;
	const float far = OW_EvaluateFiltered(state, site, 100000.0f).slopeVariance;
	CHECK(near <= mid);
	CHECK(mid <= far);
	// Everything the near normal carried is roughness far away.
	CHECK(std::abs((far - near) - carried) < 0.3 * carried);
	// And never less than Cox and Munk's open-sea slopes for this wind.
	CHECK(far >= OW_CoxMunkVariance(state.windSpeed) - 1e-6f);

	// Far away the normal is flat: all its slope has gone into the variance.
	const auto distant = OW_EvaluateFiltered(state, site, 100000.0f);
	CHECK(distant.normal.z > 0.9999f);
}

TEST_CASE("Whitecap cover far away matches its average close up", "[oceanwaves][filtering]")
{
	auto state = MakeState(0.5f, 1.2f);
	state.chopPeriod = 3.5f;
	auto site = MakeSite(50000.0f);
	double sum = 0.0;
	const int count = 6000;
	for (int i = 0; i < count; ++i) {
		site.position = { 23.0f * i + 7.0f * (i % 11), 57.0f * i };
		sum += OW_EvaluateFiltered(state, site, 0.0f).whitecap;
	}
	const double nearAverage = sum / count;
	site.position = { 1000.0f, 2000.0f };
	const float farCover = OW_EvaluateFiltered(state, site, 100000.0f).whitecap;
	INFO("near average " << nearAverage << " far " << farCover);
	REQUIRE(nearAverage > 0.005);
	CHECK(farCover > 0.5 * nearAverage);
	CHECK(farCover < 2.0 * nearAverage);
}

TEST_CASE("Lake waves grow with fetch and wind and stop at a fully developed sea", "[oceanwaves][lakes]")
{
	const auto small = OW_LakeChop(10.0f, 1000.0f);
	CHECK(std::abs(small.x - 0.16f) < 0.02f);
	CHECK(std::abs(small.y - 1.34f) < 0.1f);

	const auto longer = OW_LakeChop(10.0f, 8000.0f);
	CHECK(longer.x > small.x);
	CHECK(longer.y > small.y);
	const auto windier = OW_LakeChop(15.0f, 1000.0f);
	CHECK(windier.x > small.x);

	const auto endless = OW_LakeChop(10.0f, 1.0e9f);
	CHECK(std::abs(endless.x - 0.243f * 100.0f / OW_GRAVITY) < 1e-3f);
	CHECK(std::abs(endless.y - 8.13f * 10.0f / OW_GRAVITY) < 1e-3f);

	// A lake has no swell and no tide: its waves come from the wind alone.
	auto lake = MakeState(0.0f, small.x);
	lake.chopPeriod = small.y;
	lake.tide = 0.0f;
	lake.tideRange = 0.0f;
	const auto wave = OW_Evaluate(lake, MakeSite(700.0f));
	CHECK(wave.breaking == 0.0f);
	CHECK(std::abs(wave.displacement.z) < small.x * OW_UNITS_PER_METRE);
}

TEST_CASE("Lake map window follows the player on a fixed grid", "[oceanwaves][lakemap]")
{
	float ox = 0.0f, oy = 0.0f;
	OceanLakeMap::OriginFor(10000.0f, -20000.0f, ox, oy);
	CHECK(std::fmod(ox, OceanLakeMap::kOriginSnap) == 0.0f);
	CHECK(std::fmod(oy, OceanLakeMap::kOriginSnap) == 0.0f);
	CHECK(10000.0f > ox);
	CHECK(10000.0f < ox + OceanLakeMap::kWindowSize);
	CHECK_FALSE(OceanLakeMap::NeedsRecentre(ox, oy, 10000.0f, -20000.0f));
	CHECK(OceanLakeMap::NeedsRecentre(ox, oy, 10000.0f + OceanLakeMap::kWindowSize * 0.5f, -20000.0f));
	// Texel centres stay on the same grid after a move.
	float ox2 = 0.0f, oy2 = 0.0f;
	OceanLakeMap::OriginFor(60000.0f, -20000.0f, ox2, oy2);
	CHECK(std::fmod(ox2 - ox, OceanLakeMap::kTexelSize) == 0.0f);
}

TEST_CASE("Lake map picks the water level the bake uses and keeps each plane once", "[oceanwaves][lakemap]")
{
	OceanLakeMap::PlaneSet set;
	OceanLakeMap::Plane lake{ 0.0f, 0.0f, 3000.0f, 500.0f };
	OceanLakeMap::Plane river{ 5000.0f, 0.0f, 3000.0f, 800.0f };
	CHECK(set.Add(lake));
	CHECK_FALSE(set.Add(lake));
	CHECK(set.Add(river));
	CHECK(set.Size() == 2);

	const auto planes = set.List();
	float level = 0.0f;
	REQUIRE(OceanLakeMap::LevelAt(planes, 1000.0f, 0.0f, level));
	CHECK(level == 500.0f);
	// Covered by both: the nearer centre wins.
	REQUIRE(OceanLakeMap::LevelAt(planes, 2600.0f, 0.0f, level));
	CHECK(level == 800.0f);
	CHECK_FALSE(OceanLakeMap::LevelAt(planes, 0.0f, 9000.0f, level));

	// Planes that leave the window are dropped when it moves.
	CHECK(set.Prune(100000.0f, 100000.0f) == 2);
	CHECK(set.Size() == 0);
}
