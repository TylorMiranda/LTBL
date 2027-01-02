#pragma once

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
				T("feature.ltbl_weathers.key_feature_3", "Each region gets its climate's mix of clear, cloudy, fog, rain, snow and ash") } };
	}

	virtual void DrawSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void DataLoaded() override;

	struct Settings
	{
		bool Enabled = true;
	};

	Settings settings;

private:
	void Apply(const AetheriusWeathers::Table& a_table);

	std::uint32_t appliedWeathers = 0;
	std::uint32_t appliedRegions = 0;
	std::uint32_t failedEntries = 0;
	bool applied = false;
};
