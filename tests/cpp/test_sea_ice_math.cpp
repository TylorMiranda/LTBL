#include "Features/SeaIceMath.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using SeaIceMath::IceKind;

namespace
{
	constexpr unsigned kSummer = 6;
	constexpr unsigned kWinter = 0;
}

TEST_CASE("Sea ice meshes sort into kinds", "[sea-ice]")
{
	REQUIRE(SeaIceMath::Classify("Landscape\\Ice\\IceFloes01.nif") == IceKind::kPackFloe);
	REQUIRE(SeaIceMath::Classify("landscape/ice/IceFloesSolid02.nif") == IceKind::kPackFloe);
	REQUIRE(SeaIceMath::Classify("Landscape\\Ice\\FrozenMarshIceFloeChunkS01.nif") == IceKind::kLakeFloe);
	REQUIRE(SeaIceMath::Classify("Landscape\\Ice\\IcebergSmall02.nif") == IceKind::kSmallBerg);
	REQUIRE(SeaIceMath::Classify("DLC02\\Landscape\\Glaciers\\DLC2IcebergSmall01.nif") == IceKind::kSmallBerg);
	REQUIRE(SeaIceMath::Classify("Landscape\\Ice\\IcebergLarge.nif") == IceKind::kIceberg);
	REQUIRE(SeaIceMath::Classify("DLC02\\Landscape\\Glaciers\\DLC2IcebergLedge01.nif") == IceKind::kIceberg);
	REQUIRE(SeaIceMath::Classify("Landscape\\Rocks\\RockCliff01.nif") == IceKind::kNone);
	REQUIRE(SeaIceMath::Classify("Clutter\\Ice\\IceSpike01.nif") == IceKind::kNone);
}

TEST_CASE("Seasonal cover follows the seasons with a lag", "[sea-ice]")
{
	REQUIRE(SeaIceMath::SeasonalCover(1.0f, kSummer, kWinter) == Approx(1.0f));
	REQUIRE(SeaIceMath::SeasonalCover(7.0f, kSummer, kWinter) == Approx(0.0f));
	REQUIRE(SeaIceMath::SeasonalCover(8.5f, kSummer, kWinter) == Approx(0.0f));
	const float spring = SeaIceMath::SeasonalCover(4.0f, kSummer, kWinter);
	const float autumn = SeaIceMath::SeasonalCover(10.0f, kSummer, kWinter);
	REQUIRE(spring > 0.0f);
	REQUIRE(spring < 1.0f);
	REQUIRE(autumn > 0.0f);
	REQUIRE(autumn < 1.0f);
	float previous = SeaIceMath::SeasonalCover(1.0f, kSummer, kWinter);
	for (float month = 1.1f; month <= 7.0f; month += 0.1f) {
		const float cover = SeaIceMath::SeasonalCover(month, kSummer, kWinter);
		REQUIRE(cover <= previous + 1e-5f);
		previous = cover;
	}
	REQUIRE(SeaIceMath::SeasonalCover(11.999f, kSummer, kWinter) == Approx(SeaIceMath::SeasonalCover(0.001f, kSummer, kWinter)).margin(1e-3f));
}

TEST_CASE("Cold places keep their ice through summer", "[sea-ice]")
{
	constexpr float noMap = -1.0f;
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kPackFloe, -20000.0f, 170000.0f, noMap) == Approx(1.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kPackFloe, 115000.0f, 110000.0f, noMap) == Approx(1.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kSmallBerg, 170000.0f, 75000.0f, noMap) == Approx(1.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kPackFloe, 20000.0f, 95000.0f, 0.86f) == Approx(1.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kLakeFloe, 0.0f, 0.0f, 0.9f) == Approx(1.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kIceberg, -60000.0f, 100000.0f, noMap) == Approx(1.0f));
	REQUIRE(SeaIceMath::SolstheimSummerKeep(IceKind::kPackFloe, 50000.0f, 102000.0f) == Approx(1.0f));
}

TEST_CASE("Milder coasts thaw in summer", "[sea-ice]")
{
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kPackFloe, -60000.0f, 110000.0f, 0.71f) == Approx(0.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kPackFloe, 35000.0f, 110000.0f, 0.74f) == Approx(0.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kLakeFloe, 130000.0f, 35000.0f, 0.74f) == Approx(0.0f));
	REQUIRE(SeaIceMath::TamrielSummerKeep(IceKind::kLakeFloe, -50000.0f, 75000.0f, 0.70f) == Approx(0.0f));
	REQUIRE(SeaIceMath::SolstheimSummerKeep(IceKind::kPackFloe, 15000.0f, 95000.0f) == Approx(0.0f));
	REQUIRE(SeaIceMath::SolstheimSummerKeep(IceKind::kPackFloe, 50000.0f, 60000.0f) == Approx(0.0f));
	REQUIRE(SeaIceMath::SolstheimSummerKeep(IceKind::kIceberg, 15000.0f, 60000.0f) == Approx(1.0f));
}

TEST_CASE("Ice pieces melt one at a time in a fixed order", "[sea-ice]")
{
	REQUIRE(SeaIceMath::Coverage(0.0f, 0.0f) == Approx(0.0f));
	REQUIRE(SeaIceMath::Coverage(0.0f, 1.0f) == Approx(1.0f));
	REQUIRE(SeaIceMath::Coverage(1.0f, 0.0f) == Approx(1.0f));
	REQUIRE(SeaIceMath::Coverage(0.5f, 0.5f) == Approx(0.75f));

	for (std::uint32_t id = 0x00010000; id < 0x00010400; ++id) {
		const float rank = SeaIceMath::MeltRank(id);
		REQUIRE(rank >= 0.0f);
		REQUIRE(rank < 1.0f);
		REQUIRE(rank == SeaIceMath::MeltRank(id));
		REQUIRE(SeaIceMath::IsPresent(IceKind::kPackFloe, 1.0f, rank));
		REQUIRE_FALSE(SeaIceMath::IsPresent(IceKind::kPackFloe, 0.0f, rank));
		REQUIRE(SeaIceMath::IsPresent(IceKind::kIceberg, 0.0f, rank));
		if (SeaIceMath::IsPresent(IceKind::kPackFloe, 0.4f, rank))
			REQUIRE(SeaIceMath::IsPresent(IceKind::kSmallBerg, 0.4f, rank));
	}

	int present = 0;
	constexpr int kPieces = 4096;
	for (int i = 0; i < kPieces; ++i)
		present += SeaIceMath::IsPresent(IceKind::kPackFloe, 0.5f, SeaIceMath::MeltRank(0x000E0000u + static_cast<std::uint32_t>(i))) ? 1 : 0;
	REQUIRE(present > kPieces * 45 / 100);
	REQUIRE(present < kPieces * 55 / 100);
}
