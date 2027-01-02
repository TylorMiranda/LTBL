#include "Features/LTBL/WeatherTable.h"

#include <catch2/catch_test_macros.hpp>

using nlohmann::json;

namespace
{
	json Form(const char* a_plugin, const char* a_form) { return { { "plugin", a_plugin }, { "form", a_form } }; }

	json TimeColors(int a_value)
	{
		return json::array({ { a_value, a_value, a_value }, { a_value, a_value, a_value }, { a_value, a_value, a_value }, { a_value, a_value, a_value } });
	}

	json MinimalWeather()
	{
		json colors = json::object();
		for (const auto name : AetheriusWeathers::kColorTypeNames)
			colors[std::string(name)] = TimeColors(10);
		colors["ambient"] = TimeColors(77);
		return { { "form", Form("Skyrim.esm", "0x10A7A8") }, { "editorID", "SkyrimClear" }, { "colors", colors },
			{ "references", { { "precipitation", nullptr }, { "visualEffect", nullptr },
								{ "imageSpaces", json::array({ Form("Skyrim.esm", "0x000001"), nullptr, Form("Update.esm", "0x000D5B"), Form("Skyrim.esm", "0x000002") }) } } } };
	}

	json Document(json a_weathers, json a_regions)
	{
		return { { "version", 1 }, { "weathers", std::move(a_weathers) }, { "regions", std::move(a_regions) } };
	}
}

TEST_CASE("Aetherius weather table reads weathers and regions", "[aetherius-weathers]")
{
	const json region = { { "form", Form("Skyrim.esm", "0x10FE79") }, { "editorID", "WeatherCoastFog" }, { "climate", "Coast" },
		{ "weathers", json::array({ { { "plugin", "Skyrim.esm" }, { "form", "0x00081A" }, { "chance", 60 } },
						  { { "plugin", "Dragonborn.esm" }, { "form", "0x0104F2" }, { "chance", 40 } } }) } };
	const auto table = AetheriusWeathers::ParseTable(Document(json::array({ MinimalWeather() }), json::array({ region })));

	REQUIRE(table.skipped.empty());
	REQUIRE(table.weathers.size() == 1);
	const auto& weather = table.weathers[0];
	CHECK(weather.form.plugin == "Skyrim.esm");
	CHECK(weather.form.localID == 0x10A7A8);
	REQUIRE(weather.colors);
	CHECK((*weather.colors)[3][1] == AetheriusWeathers::RGB{ 77, 77, 77 });
	CHECK((*weather.colors)[0][0] == AetheriusWeathers::RGB{ 10, 10, 10 });
	CHECK(weather.precipitation.present);
	CHECK_FALSE(weather.precipitation.form);
	CHECK_FALSE(weather.lensFlare.present);
	CHECK(weather.imageSpaces[1].present);
	CHECK_FALSE(weather.imageSpaces[1].form);
	REQUIRE(weather.imageSpaces[2].form);
	CHECK(weather.imageSpaces[2].form->plugin == "Update.esm");
	CHECK(weather.imageSpaces[2].form->localID == 0xD5B);
	CHECK_FALSE(weather.clouds);

	REQUIRE(table.regions.size() == 1);
	REQUIRE(table.regions[0].weathers.size() == 2);
	CHECK(table.regions[0].weathers[1].weather.plugin == "Dragonborn.esm");
	CHECK(table.regions[0].weathers[1].chance == 40);
}

TEST_CASE("Aetherius weather table skips bad entries and keeps the rest", "[aetherius-weathers]")
{
	auto badColor = MinimalWeather();
	badColor["colors"]["sun"][0] = json::array({ 300, 0, 0 });
	auto badForm = MinimalWeather();
	badForm["form"]["form"] = "0x1000000";
	auto badTexture = MinimalWeather();
	badTexture["clouds"] = { { "textures", json::array() } };
	for (int i = 0; i < 32; ++i)
		badTexture["clouds"]["textures"].push_back(i == 3 ? "..\\..\\Windows\\x.dds" : "");
	const json badRegion = { { "form", Form("Skyrim.esm", "0x000100") }, { "weathers", json::array({ { { "plugin", "Skyrim.esm" }, { "form", "0x1" }, { "chance", 101 } } }) } };
	const json emptyRegion = { { "form", Form("Skyrim.esm", "0x000101") }, { "weathers", json::array() } };

	const auto table = AetheriusWeathers::ParseTable(
		Document(json::array({ badColor, MinimalWeather(), badForm, badTexture }), json::array({ badRegion, emptyRegion })));

	CHECK(table.weathers.size() == 1);
	CHECK(table.regions.empty());
	CHECK(table.skipped.size() == 5);
}

TEST_CASE("Aetherius weather table rejects other versions", "[aetherius-weathers]")
{
	auto document = Document(json::array(), json::array());
	document["version"] = 2;
	CHECK_THROWS(AetheriusWeathers::ParseTable(document));
	CHECK_THROWS(AetheriusWeathers::ParseTable(json::object()));
}
