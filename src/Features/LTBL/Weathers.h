#pragma once

#include <unordered_map>

namespace AetheriusWeathers
{
	struct Table;
}

/**
 * @brief Aetherius Weathers: writes the Aetherius weather set into the game's weather and region forms at load.
 *
 * Values come from Data/SKSE/Plugins/LTBL/AetheriusWeathers.json (built by tools/aetherius-weathers) and replace
 * whatever any plugin set on those forms, whatever the load order. No plugin file is involved.
 */
struct LTBLWeathers : Feature
{
	virtual inline std::string GetName() override { return "LTBL Weathers"; }
	virtual std::string GetDisplayName() override { return T("feature.ltbl_weathers.name", "Aetherius Weathers"); }
	virtual inline std::string GetShortName() override { return "LTBLWeathers"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSky; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.ltbl_weathers.description", "Aetherius's own weather set, built around Physical Sky."),
			{ T("feature.ltbl_weathers.key_feature_1", "Replaces the weathers of any weather mod, whatever the load order"),
				T("feature.ltbl_weathers.key_feature_2", "Neutral ambient light and a fuller sun glare on fair days"),
				T("feature.ltbl_weathers.key_feature_3", "Each region gets its climate's mix of clear, cloudy, fog, rain, snow and ash"),
				T("feature.ltbl_weathers.key_feature_4", "Summer afternoon showers and thunderstorms over the Whiterun plains") } };
	}

	virtual void DrawSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void DataLoaded() override;
	virtual void OnWeatherColorsUpdated(RE::Sky* a_sky) override;

	struct Settings
	{
		bool Enabled = true;
		bool SummerStorms = true;
		float SummerStormChance = 0.6f;
	};

	Settings settings;

private:
	/** @brief A continental plains region's afternoon storm weathers and its full weather list. */
	struct StormPlan
	{
		RE::TESWeather* building = nullptr;
		RE::TESWeather* shower = nullptr;
		RE::TESWeather* thunderstorm = nullptr;
		RE::TESWeather* clearing = nullptr;
		std::vector<RE::TESWeather*> regionWeathers;
	};

	void Apply(const AetheriusWeathers::Table& a_table);
	void UpdateAfternoonStorm(RE::Sky* a_sky, float a_hour, std::uint64_t a_dayIndex);

	std::unordered_map<RE::TESRegion*, StormPlan> stormPlans;
	RE::TESRegion* stormRegion = nullptr;
	RE::TESWeather* stormWeather = nullptr;
	std::int32_t stormHour = -1;
	std::uint64_t stormDay = 0;

	std::uint32_t appliedWeathers = 0;
	std::uint32_t appliedRegions = 0;
	std::uint32_t failedEntries = 0;
	bool applied = false;
};
