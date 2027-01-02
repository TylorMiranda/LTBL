#include "Weathers.h"

#include "I18n/I18n.h"
#include "WeatherTable.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

#define I18N_KEY_PREFIX "feature.ltbl_weathers."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	LTBLWeathers::Settings,
	Enabled)

namespace
{
	constexpr std::string_view kTablePath = "Data\\SKSE\\Plugins\\LTBL\\AetheriusWeathers.json";

	using namespace AetheriusWeathers;

	void SetRGB(RE::Color& a_target, const RGB& a_value)
	{
		a_target.red = a_value[0];
		a_target.green = a_value[1];
		a_target.blue = a_value[2];
	}

	void SetRGB(RE::TESWeather::Data::Color3& a_target, const RGB& a_value)
	{
		a_target.red = a_value[0];
		a_target.green = a_value[1];
		a_target.blue = a_value[2];
	}

	template <class T>
	T* Lookup(RE::TESDataHandler* a_handler, const FormRef& a_form)
	{
		return a_handler->LookupForm<T>(a_form.localID, a_form.plugin);
	}

	/** Resolves a reference field; returns false when a named form is missing, leaving the game's value. */
	template <class T>
	bool ResolveRef(RE::TESDataHandler* a_handler, const RefField& a_field, T*& a_target)
	{
		if (!a_field.present)
			return true;
		if (!a_field.form) {
			a_target = nullptr;
			return true;
		}
		auto* form = Lookup<T>(a_handler, *a_field.form);
		if (!form)
			return false;
		a_target = form;
		return true;
	}

	void ApplyData(RE::TESWeather::Data& a_data, const WeatherData& a_value)
	{
		a_data.windSpeed = a_value.windSpeed;
		a_data.transDelta = a_value.transDelta;
		a_data.sunGlare = a_value.sunGlare;
		a_data.sunDamage = a_value.sunDamage;
		a_data.precipitationBeginFadeIn = a_value.precipitationBeginFadeIn;
		a_data.precipitationEndFadeOut = a_value.precipitationEndFadeOut;
		a_data.thunderLightningBeginFadeIn = a_value.thunderLightningBeginFadeIn;
		a_data.thunderLightningEndFadeOut = a_value.thunderLightningEndFadeOut;
		a_data.thunderLightningFrequency = a_value.thunderLightningFrequency;
		static_assert(sizeof(a_data.flags) == sizeof(a_value.flags));
		std::memcpy(&a_data.flags, &a_value.flags, sizeof(a_value.flags));
		SetRGB(a_data.lightningColor, a_value.lightningColor);
		a_data.visualEffectBegin = a_value.visualEffectBegin;
		a_data.visualEffectEnd = a_value.visualEffectEnd;
		a_data.windDirection = a_value.windDirection;
		a_data.windDirectionRange = a_value.windDirectionRange;
	}

	void ApplyClouds(RE::TESWeather* a_weather, const Clouds& a_clouds)
	{
		for (std::size_t layer = 0; layer < kCloudLayers; ++layer) {
			a_weather->cloudTextures[layer].textureName = a_clouds.textures[layer].c_str();
			if (a_clouds.speedX)
				a_weather->cloudLayerSpeedX[layer] = (*a_clouds.speedX)[layer];
			if (a_clouds.speedY)
				a_weather->cloudLayerSpeedY[layer] = (*a_clouds.speedY)[layer];
			for (std::size_t t = 0; t < kTimes; ++t) {
				if (a_clouds.colors)
					SetRGB(a_weather->cloudColorData[layer][t], (*a_clouds.colors)[layer][t]);
				if (a_clouds.alpha)
					a_weather->cloudAlpha[layer][t] = (*a_clouds.alpha)[layer][t];
			}
		}
		if (a_clouds.layerCount)
			a_weather->numCloudLayers = *a_clouds.layerCount;
		if (a_clouds.disabledBits)
			a_weather->cloudLayerDisabledBits = *a_clouds.disabledBits;
	}

	/** Returns the number of references that named a form the game doesn't have. */
	std::uint32_t ApplyWeather(RE::TESDataHandler* a_handler, RE::TESWeather* a_weather, const Weather& a_value)
	{
		if (a_value.colors) {
			for (std::size_t type = 0; type < kColorTypes; ++type)
				for (std::size_t t = 0; t < kTimes; ++t)
					SetRGB(a_weather->colorData[type][t], (*a_value.colors)[type][t]);
		}
		if (a_value.fog) {
			const auto& fog = *a_value.fog;
			auto& target = a_weather->fogData;
			target = { fog[0], fog[1], fog[2], fog[3], fog[4], fog[5], fog[6], fog[7] };
		}
		if (a_value.data)
			ApplyData(a_weather->data, *a_value.data);
		if (a_value.directionalAmbient) {
			for (std::size_t t = 0; t < kTimes; ++t) {
				const auto& source = (*a_value.directionalAmbient)[t];
				auto& target = a_weather->directionalAmbientLightingColors[t];
				SetRGB(target.directional.x.max, source.xMax);
				SetRGB(target.directional.x.min, source.xMin);
				SetRGB(target.directional.y.max, source.yMax);
				SetRGB(target.directional.y.min, source.yMin);
				SetRGB(target.directional.z.max, source.zMax);
				SetRGB(target.directional.z.min, source.zMin);
				SetRGB(target.specular, source.specular);
				target.fresnelPower = source.fresnelPower;
			}
		}
		if (a_value.clouds)
			ApplyClouds(a_weather, *a_value.clouds);
		std::uint32_t missing = 0;
		auto resolve = [&](const RefField& a_field, auto*& a_target) {
			if (!ResolveRef(a_handler, a_field, a_target))
				++missing;
		};
		for (std::size_t t = 0; t < kTimes; ++t) {
			resolve(a_value.imageSpaces[t], a_weather->imageSpaces[t]);
			resolve(a_value.volumetricLighting[t], a_weather->volumetricLighting[t]);
		}
		resolve(a_value.precipitation, a_weather->precipitationData);
		resolve(a_value.visualEffect, a_weather->referenceEffect);
		resolve(a_value.lensFlare, a_weather->sunGlareLensFlare);
		return missing;
	}

	RE::TESRegionDataWeather* FindWeatherData(RE::TESRegion* a_region)
	{
		if (!a_region->dataList)
			return nullptr;
		for (auto* data : a_region->dataList->regionDataList) {
			if (data && data->GetType() == RE::TESRegionData::Type::kWeather)
				return static_cast<RE::TESRegionDataWeather*>(data);
		}
		return nullptr;
	}

	/** Replaces the region's weather list. Existing entries are reused; the game owns them, so none are freed. */
	bool ApplyRegion(RE::TESDataHandler* a_handler, RE::TESRegionDataWeather* a_data, const Region& a_value, std::string& a_missing)
	{
		std::vector<std::pair<RE::TESWeather*, std::uint32_t>> wanted;
		wanted.reserve(a_value.weathers.size());
		for (const auto& entry : a_value.weathers) {
			auto* weather = Lookup<RE::TESWeather>(a_handler, entry.weather);
			if (!weather) {
				a_missing = std::format("{:06X} in {}", entry.weather.localID, entry.weather.plugin);
				return false;
			}
			wanted.emplace_back(weather, entry.chance);
		}
		std::vector<RE::WeatherType*> entries;
		for (auto* type : a_data->weatherTypes) {
			if (type)
				entries.push_back(type);
		}
		while (entries.size() < wanted.size()) {
			auto* type = RE::malloc<RE::WeatherType>();
			if (!type)
				return false;
			*type = {};
			entries.push_back(type);
		}
		for (std::size_t i = 0; i < wanted.size(); ++i) {
			entries[i]->weather = wanted[i].first;
			entries[i]->chance = wanted[i].second;
			entries[i]->global = nullptr;
		}
		a_data->weatherTypes.clear();
		for (auto i = wanted.size(); i-- > 0;)
			a_data->weatherTypes.push_front(entries[i]);
		return true;
	}
}

void LTBLWeathers::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Use the Aetherius weathers"), &settings.Enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Replaces the weathers of any weather mod with the Aetherius set, built for Physical Sky. Takes effect the next time the game starts."));
	if (applied)
		ImGui::Text("%s %u, %s %u", T(TKEY("applied_weathers"), "Weathers set:"), appliedWeathers, T(TKEY("applied_regions"), "regions set:"), appliedRegions);
	else
		ImGui::TextDisabled("%s", T(TKEY("not_applied"), "Not applied this session."));
	if (failedEntries > 0)
		ImGui::TextDisabled("%s %u", T(TKEY("failed_entries"), "Entries skipped (see log):"), failedEntries);
}

void LTBLWeathers::LoadSettings(json& o_json) { settings = o_json; }
void LTBLWeathers::SaveSettings(json& o_json) { o_json = settings; }
void LTBLWeathers::RestoreDefaultSettings() { settings = {}; }

void LTBLWeathers::DataLoaded()
{
	if (!settings.Enabled) {
		logger::info("[Aetherius Weathers] Off; the game's weathers are left as they are");
		return;
	}
	try {
		std::ifstream file{ std::filesystem::path(kTablePath) };
		if (!file) {
			logger::warn("[Aetherius Weathers] {} is missing; weathers are left as they are", kTablePath);
			return;
		}
		const auto table = AetheriusWeathers::ParseTable(json::parse(file));
		for (const auto& reason : table.skipped)
			logger::warn("[Aetherius Weathers] Skipped {}", reason);
		failedEntries = static_cast<std::uint32_t>(table.skipped.size());
		Apply(table);
	} catch (const std::exception& e) {
		logger::error("[Aetherius Weathers] {} could not be read ({}); weathers are left as they are", kTablePath, e.what());
	}
}

void LTBLWeathers::Apply(const AetheriusWeathers::Table& a_table)
{
	auto* handler = RE::TESDataHandler::GetSingleton();
	if (!handler)
		return;
	for (const auto& entry : a_table.weathers) {
		auto* weather = Lookup<RE::TESWeather>(handler, entry.form);
		if (!weather) {
			logger::warn("[Aetherius Weathers] Weather {} ({:06X} in {}) not found", entry.editorID, entry.form.localID, entry.form.plugin);
			++failedEntries;
			continue;
		}
		if (const auto missing = ApplyWeather(handler, weather, entry); missing > 0)
			logger::warn("[Aetherius Weathers] Weather {}: {} referenced forms not found, kept the game's", entry.editorID, missing);
		logger::info("[Aetherius Weathers] Set weather {} ({:08X})", entry.editorID, weather->GetFormID());
		++appliedWeathers;
	}
	for (const auto& entry : a_table.regions) {
		auto* region = Lookup<RE::TESRegion>(handler, entry.form);
		auto* data = region ? FindWeatherData(region) : nullptr;
		std::string missing;
		if (!data || !ApplyRegion(handler, data, entry, missing)) {
			logger::warn("[Aetherius Weathers] Region {} not set ({})", entry.editorID, missing.empty() ? "region or its weather list not found" : "weather " + missing + " not found");
			++failedEntries;
			continue;
		}
		logger::info("[Aetherius Weathers] Set region {} ({:08X}) to {} with {} weathers", entry.editorID, region->GetFormID(), entry.climate, entry.weathers.size());
		++appliedRegions;
	}
	applied = true;
	logger::info("[Aetherius Weathers] {} weathers and {} regions set from {}", appliedWeathers, appliedRegions, kTablePath);
}

#undef I18N_KEY_PREFIX
