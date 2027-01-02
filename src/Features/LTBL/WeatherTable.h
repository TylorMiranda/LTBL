#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

/**
 * @brief Aetherius weather table: the values the Aetherius Weathers feature writes into the game's weather and
 * region forms at load. Parsed from Data/SKSE/Plugins/LTBL/AetheriusWeathers.json (tools/aetherius-weathers).
 */
namespace AetheriusWeathers
{
	inline constexpr std::size_t kTimes = 4;
	inline constexpr std::size_t kColorTypes = 17;
	inline constexpr std::size_t kCloudLayers = 32;
	inline constexpr std::size_t kFogValues = 8;
	inline constexpr std::size_t kMaxWeathers = 4096;
	inline constexpr std::size_t kMaxRegions = 4096;
	inline constexpr std::size_t kMaxRegionWeathers = 64;
	inline constexpr std::size_t kMaxPathLength = 260;
	inline constexpr std::uint32_t kMaxLocalFormID = 0xFFFFFF;

	/** @brief JSON names of the weather colour types, in the engine's colour type order. */
	inline constexpr std::array<std::string_view, kColorTypes> kColorTypeNames{
		"skyUpper", "fogNear", "unknown", "ambient", "sunlight", "sun", "stars", "skyLower", "horizon",
		"effectLighting", "cloudLodDiffuse", "cloudLodAmbient", "fogFar", "skyStatics", "waterMultiplier",
		"sunGlare", "moonGlare"
	};
	inline constexpr std::array<std::string_view, kFogValues> kFogNames{
		"dayNear", "dayFar", "nightNear", "nightFar", "dayPower", "nightPower", "dayMax", "nightMax"
	};

	using RGB = std::array<std::uint8_t, 3>;

	/** @brief A form named by its plugin and its ID inside that plugin. */
	struct FormRef
	{
		std::string plugin;
		std::uint32_t localID = 0;
	};

	/** @brief A reference field: absent leaves the game's value, present with no form clears it. */
	struct RefField
	{
		bool present = false;
		std::optional<FormRef> form;
	};

	struct DirectionalAmbient
	{
		RGB xMax{}, xMin{}, yMax{}, yMin{}, zMax{}, zMin{}, specular{};
		float fresnelPower = 0.0f;
	};

	struct WeatherData
	{
		std::uint8_t windSpeed = 0, transDelta = 0, sunGlare = 0, sunDamage = 0;
		std::uint8_t precipitationBeginFadeIn = 0, precipitationEndFadeOut = 0;
		std::uint8_t thunderLightningBeginFadeIn = 0, thunderLightningEndFadeOut = 0, thunderLightningFrequency = 0;
		std::uint8_t flags = 0, visualEffectBegin = 0, visualEffectEnd = 0, windDirection = 0, windDirectionRange = 0;
		RGB lightningColor{};
	};

	struct Clouds
	{
		std::array<std::string, kCloudLayers> textures;
		std::optional<std::uint32_t> layerCount;
		std::optional<std::uint32_t> disabledBits;
		std::optional<std::array<std::int8_t, kCloudLayers>> speedX;
		std::optional<std::array<std::int8_t, kCloudLayers>> speedY;
		std::optional<std::array<std::array<RGB, kTimes>, kCloudLayers>> colors;
		std::optional<std::array<std::array<float, kTimes>, kCloudLayers>> alpha;
	};

	struct Weather
	{
		FormRef form;
		std::string editorID;
		std::optional<std::array<std::array<RGB, kTimes>, kColorTypes>> colors;
		std::optional<std::array<float, kFogValues>> fog;
		std::optional<WeatherData> data;
		std::optional<std::array<DirectionalAmbient, kTimes>> directionalAmbient;
		std::optional<Clouds> clouds;
		std::array<RefField, kTimes> imageSpaces;
		std::array<RefField, kTimes> volumetricLighting;
		RefField precipitation;
		RefField visualEffect;
		RefField lensFlare;
	};

	struct RegionWeather
	{
		FormRef weather;
		std::uint32_t chance = 0;
	};

	/** @brief Weathers a continental plains region uses for summer afternoon storms. */
	struct StormRoles
	{
		FormRef building;
		FormRef shower;
		FormRef thunderstorm;
		FormRef clearing;
	};

	struct Region
	{
		FormRef form;
		std::string editorID;
		std::string climate;
		std::vector<RegionWeather> weathers;
		std::optional<StormRoles> afternoonStorms;
	};

	struct Table
	{
		std::vector<Weather> weathers;
		std::vector<Region> regions;
		std::vector<std::string> skipped;
	};

	namespace detail
	{
		using nlohmann::json;

		inline std::uint32_t ParseLocalID(const json& a_value)
		{
			const auto text = a_value.get<std::string>();
			std::size_t used = 0;
			const auto value = std::stoul(text, &used, 16);
			if (used != text.size() || value > kMaxLocalFormID)
				throw std::invalid_argument("form ID out of range: " + text);
			return static_cast<std::uint32_t>(value);
		}

		inline FormRef ParseForm(const json& a_value)
		{
			FormRef form{ a_value.at("plugin").get<std::string>(), ParseLocalID(a_value.at("form")) };
			if (form.plugin.empty() || form.plugin.size() > kMaxPathLength)
				throw std::invalid_argument("bad plugin name");
			return form;
		}

		inline RefField ParseRef(const json& a_object, const char* a_key)
		{
			RefField field;
			if (const auto it = a_object.find(a_key); it != a_object.end()) {
				field.present = true;
				if (!it->is_null())
					field.form = ParseForm(*it);
			}
			return field;
		}

		inline std::uint8_t ParseByte(const json& a_value)
		{
			const auto value = a_value.get<int>();
			if (value < 0 || value > 255)
				throw std::invalid_argument("byte out of range");
			return static_cast<std::uint8_t>(value);
		}

		inline RGB ParseRGB(const json& a_value)
		{
			if (!a_value.is_array() || a_value.size() != 3)
				throw std::invalid_argument("colour needs 3 values");
			return { ParseByte(a_value[0]), ParseByte(a_value[1]), ParseByte(a_value[2]) };
		}

		inline float ParseFloat(const json& a_value)
		{
			const auto value = a_value.get<float>();
			if (!std::isfinite(value))
				throw std::invalid_argument("value is not finite");
			return value;
		}

		template <class T, std::size_t N, class F>
		std::array<T, N> ParseArray(const json& a_value, F&& a_parse)
		{
			if (!a_value.is_array() || a_value.size() != N)
				throw std::invalid_argument("array needs " + std::to_string(N) + " values");
			std::array<T, N> out{};
			for (std::size_t i = 0; i < N; ++i)
				out[i] = a_parse(a_value[i]);
			return out;
		}

		inline std::array<RGB, kTimes> ParseTimeColors(const json& a_value)
		{
			return ParseArray<RGB, kTimes>(a_value, ParseRGB);
		}

		inline std::string ParseTexturePath(const json& a_value)
		{
			auto path = a_value.get<std::string>();
			if (path.size() > kMaxPathLength || path.find("..") != std::string::npos || path.find(':') != std::string::npos ||
				(!path.empty() && (path.front() == '\\' || path.front() == '/')))
				throw std::invalid_argument("bad texture path: " + path);
			return path;
		}

		inline WeatherData ParseData(const json& a_value)
		{
			WeatherData data;
			auto byte = [&](const char* a_key) { return ParseByte(a_value.at(a_key)); };
			data.windSpeed = byte("windSpeed");
			data.transDelta = byte("transDelta");
			data.sunGlare = byte("sunGlare");
			data.sunDamage = byte("sunDamage");
			data.precipitationBeginFadeIn = byte("precipitationBeginFadeIn");
			data.precipitationEndFadeOut = byte("precipitationEndFadeOut");
			data.thunderLightningBeginFadeIn = byte("thunderLightningBeginFadeIn");
			data.thunderLightningEndFadeOut = byte("thunderLightningEndFadeOut");
			data.thunderLightningFrequency = byte("thunderLightningFrequency");
			data.flags = byte("flags");
			data.visualEffectBegin = byte("visualEffectBegin");
			data.visualEffectEnd = byte("visualEffectEnd");
			data.windDirection = byte("windDirection");
			data.windDirectionRange = byte("windDirectionRange");
			data.lightningColor = ParseRGB(a_value.at("lightningColor"));
			return data;
		}

		inline DirectionalAmbient ParseDirectionalAmbient(const json& a_value)
		{
			return { ParseRGB(a_value.at("xMax")), ParseRGB(a_value.at("xMin")), ParseRGB(a_value.at("yMax")),
				ParseRGB(a_value.at("yMin")), ParseRGB(a_value.at("zMax")), ParseRGB(a_value.at("zMin")),
				ParseRGB(a_value.at("specular")), ParseFloat(a_value.at("fresnelPower")) };
		}

		inline std::int8_t ParseSpeed(const json& a_value)
		{
			const auto value = a_value.get<int>();
			if (value < -128 || value > 127)
				throw std::invalid_argument("cloud speed out of range");
			return static_cast<std::int8_t>(value);
		}

		inline Clouds ParseClouds(const json& a_value)
		{
			Clouds clouds;
			clouds.textures = ParseArray<std::string, kCloudLayers>(a_value.at("textures"), ParseTexturePath);
			if (const auto it = a_value.find("layerCount"); it != a_value.end()) {
				const auto count = it->get<std::uint32_t>();
				if (count > kCloudLayers)
					throw std::invalid_argument("too many cloud layers");
				clouds.layerCount = count;
			}
			if (const auto it = a_value.find("disabledBits"); it != a_value.end())
				clouds.disabledBits = it->get<std::uint32_t>();
			if (const auto it = a_value.find("speedX"); it != a_value.end())
				clouds.speedX = ParseArray<std::int8_t, kCloudLayers>(*it, ParseSpeed);
			if (const auto it = a_value.find("speedY"); it != a_value.end())
				clouds.speedY = ParseArray<std::int8_t, kCloudLayers>(*it, ParseSpeed);
			if (const auto it = a_value.find("colors"); it != a_value.end())
				clouds.colors = ParseArray<std::array<RGB, kTimes>, kCloudLayers>(*it, ParseTimeColors);
			if (const auto it = a_value.find("alpha"); it != a_value.end())
				clouds.alpha = ParseArray<std::array<float, kTimes>, kCloudLayers>(*it,
					[](const json& a_times) { return ParseArray<float, kTimes>(a_times, ParseFloat); });
			return clouds;
		}

		inline std::array<RefField, kTimes> ParseTimeRefs(const json& a_references, const char* a_key)
		{
			std::array<RefField, kTimes> refs{};
			const auto it = a_references.find(a_key);
			if (it == a_references.end() || it->is_null())
				return refs;
			if (!it->is_array() || it->size() != kTimes)
				throw std::invalid_argument(std::string(a_key) + " needs 4 values");
			for (std::size_t t = 0; t < kTimes; ++t) {
				refs[t].present = true;
				if (!(*it)[t].is_null())
					refs[t].form = ParseForm((*it)[t]);
			}
			return refs;
		}

		inline Weather ParseWeather(const json& a_value)
		{
			Weather weather;
			weather.form = ParseForm(a_value.at("form"));
			weather.editorID = a_value.value("editorID", std::string{});
			if (const auto it = a_value.find("colors"); it != a_value.end()) {
				std::array<std::array<RGB, kTimes>, kColorTypes> colors{};
				for (std::size_t type = 0; type < kColorTypes; ++type)
					colors[type] = ParseTimeColors(it->at(std::string(kColorTypeNames[type])));
				weather.colors = colors;
			}
			if (const auto it = a_value.find("fog"); it != a_value.end()) {
				std::array<float, kFogValues> fog{};
				for (std::size_t i = 0; i < kFogValues; ++i)
					fog[i] = ParseFloat(it->at(std::string(kFogNames[i])));
				weather.fog = fog;
			}
			if (const auto it = a_value.find("data"); it != a_value.end())
				weather.data = ParseData(*it);
			if (const auto it = a_value.find("directionalAmbient"); it != a_value.end())
				weather.directionalAmbient = ParseArray<DirectionalAmbient, kTimes>(*it, ParseDirectionalAmbient);
			if (const auto it = a_value.find("clouds"); it != a_value.end())
				weather.clouds = ParseClouds(*it);
			if (const auto it = a_value.find("references"); it != a_value.end()) {
				weather.imageSpaces = ParseTimeRefs(*it, "imageSpaces");
				weather.volumetricLighting = ParseTimeRefs(*it, "volumetricLighting");
				weather.precipitation = ParseRef(*it, "precipitation");
				weather.visualEffect = ParseRef(*it, "visualEffect");
				weather.lensFlare = ParseRef(*it, "lensFlare");
			}
			return weather;
		}

		inline Region ParseRegion(const json& a_value)
		{
			Region region;
			region.form = ParseForm(a_value.at("form"));
			region.editorID = a_value.value("editorID", std::string{});
			region.climate = a_value.value("climate", std::string{});
			const auto& list = a_value.at("weathers");
			if (!list.is_array() || list.empty() || list.size() > kMaxRegionWeathers)
				throw std::invalid_argument("weather list needs 1 to 64 entries");
			for (const auto& entry : list) {
				const auto chance = entry.at("chance").get<std::uint32_t>();
				if (chance > 100)
					throw std::invalid_argument("chance above 100");
				region.weathers.push_back({ ParseForm(entry), chance });
			}
			if (const auto it = a_value.find("afternoonStorms"); it != a_value.end())
				region.afternoonStorms = StormRoles{ ParseForm(it->at("building")), ParseForm(it->at("shower")),
					ParseForm(it->at("thunderstorm")), ParseForm(it->at("clearing")) };
			return region;
		}

		inline std::string Describe(const json& a_value, const std::exception& a_error)
		{
			const auto name = a_value.is_object() ? a_value.value("editorID", std::string{ "(unnamed)" }) : std::string{ "(not an object)" };
			return name + ": " + a_error.what();
		}
	}

	/**
	 * @brief Parses and validates a weather table. Invalid entries are skipped and named in Table::skipped.
	 * @throws std::exception when the document itself is not a version 1 weather table.
	 */
	inline Table ParseTable(const nlohmann::json& a_document)
	{
		if (a_document.at("version").get<int>() != 1)
			throw std::invalid_argument("unsupported weather table version");
		const auto& weathers = a_document.at("weathers");
		const auto& regions = a_document.at("regions");
		if (!weathers.is_array() || weathers.size() > kMaxWeathers || !regions.is_array() || regions.size() > kMaxRegions)
			throw std::invalid_argument("weather table lists are missing or too long");
		Table table;
		for (const auto& entry : weathers) {
			try {
				table.weathers.push_back(detail::ParseWeather(entry));
			} catch (const std::exception& error) {
				table.skipped.push_back("weather " + detail::Describe(entry, error));
			}
		}
		for (const auto& entry : regions) {
			try {
				table.regions.push_back(detail::ParseRegion(entry));
			} catch (const std::exception& error) {
				table.skipped.push_back("region " + detail::Describe(entry, error));
			}
		}
		return table;
	}
}
