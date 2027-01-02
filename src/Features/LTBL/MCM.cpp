#include "MCM.h"

#include "Feature.h"
#include "FeatureCategories.h"
#include "Globals.h"
#include "State.h"
#include "Utils/StringUtils.h"

#include <fstream>
#include <numbers>

namespace
{
	constexpr auto kCatalogPath = "Data\\SKSE\\Plugins\\LTBL\\MCMCatalog.json";
	constexpr auto kConfigDir = "Data\\MCM\\Config\\LTBL";
	constexpr auto kSettingsDir = "Data\\MCM\\Settings";
	constexpr auto kUserIniPath = "Data\\MCM\\Settings\\LTBL.ini";
	constexpr auto kBootSection = "Boot";
	constexpr auto kJournalMenu = "Journal Menu";
	constexpr std::size_t kMaxCatalogEntries = 4096;

	struct Entry
	{
		std::string feature;
		std::string path;
		std::string type;
		std::string label;
		std::string help;
		double min = 0.0;
		double max = 1.0;
		bool inverted = false;
		bool angle = false;
		std::vector<std::string> options;
		std::string key;
	};

	constexpr std::size_t kMaxEnumOptions = 64;
	constexpr int kMaxColor = 0xFFFFFF;

	bool IsIndexed(const Entry& a_entry) { return a_entry.type == "int" || a_entry.type == "enum" || a_entry.type == "color"; }

	json* FindUnique(json& a_node, std::string_view a_name, json*& a_found, int& a_count)
	{
		if (!a_node.is_object())
			return a_found;
		for (auto it = a_node.begin(); it != a_node.end(); ++it) {
			if (Util::IEquals(it.key(), a_name)) {
				a_found = &*it;
				++a_count;
			}
			FindUnique(*it, a_name, a_found, a_count);
		}
		return a_found;
	}

	/** @brief Color channels of a saved color, as an array [r, g, b, ...] or an object with x/y/z or r/g/b keys. */
	std::array<json*, 3> ColorChannels(json& a_value)
	{
		std::array<json*, 3> channels{};
		if (a_value.is_array() && a_value.size() >= 3) {
			for (std::size_t i = 0; i < 3; ++i)
				channels[i] = &a_value[i];
		} else if (a_value.is_object()) {
			for (const auto names : { std::array{ "x", "y", "z" }, std::array{ "r", "g", "b" } }) {
				if (a_value.contains(names[0]) && a_value.contains(names[1]) && a_value.contains(names[2])) {
					for (std::size_t i = 0; i < 3; ++i)
						channels[i] = &a_value[names[i]];
					break;
				}
			}
		}
		for (auto* channel : channels)
			if (!channel || !channel->is_number())
				return {};
		return channels;
	}

	std::vector<Entry> active;
	std::vector<Feature*> bootFeatures;
	std::unordered_map<std::string, std::string> lastValues;
	std::mutex stateMutex;

	json* Resolve(json& a_root, std::string_view a_path)
	{
		json* node = &a_root;
		for (const auto part : std::views::split(a_path, '.')) {
			const std::string name(part.begin(), part.end());
			if (node->is_object()) {
				auto it = node->find(name);
				if (it == node->end()) {
					for (it = node->begin(); it != node->end() && !Util::IEquals(it.key(), name); ++it) {}
					if (it == node->end())
						return nullptr;
				}
				node = &*it;
			} else if (node->is_array() && name.size() == 1) {
				constexpr std::string_view axes = "xyzw";
				const auto index = axes.find(name[0]);
				if (index == std::string_view::npos || index >= node->size())
					return nullptr;
				node = &(*node)[index];
			} else {
				return nullptr;
			}
		}
		return node;
	}

	/** @brief Resolve, or for a one-segment path the only key of that name anywhere in the settings' objects. */
	json* ResolveSetting(json& a_root, std::string_view a_path)
	{
		if (json* node = Resolve(a_root, a_path))
			return node;
		if (a_path.find('.') != std::string_view::npos)
			return nullptr;
		json* found = nullptr;
		int count = 0;
		FindUnique(a_root, a_path, found, count);
		return count == 1 ? found : nullptr;
	}

	std::string MakeKey(const Entry& a_entry)
	{
		const char prefix = a_entry.type == "bool" ? 'b' : (IsIndexed(a_entry) ? 'i' : 'f');
		std::string key(1, prefix);
		for (char c : a_entry.path)
			key += c == '.' ? std::string("__") : std::string(1, c);
		return key;
	}

	std::string FormatValue(const Entry& a_entry, json& a_value)
	{
		if (a_entry.type == "color") {
			const auto channels = ColorChannels(a_value);
			if (!channels[0])
				return {};
			int rgb = 0;
			for (auto* channel : channels) {
				const double c = channel->get<double>();
				if (!std::isfinite(c) || c < 0.0 || c > 1.0)
					return {};
				rgb = (rgb << 8) | static_cast<int>(std::lround(c * 255.0));
			}
			return std::to_string(rgb);
		}
		if (a_entry.type == "enum") {
			if (!a_value.is_number_integer() && !a_value.is_number_unsigned())
				return {};
			const auto index = a_value.get<std::int64_t>();
			if (index < 0 || index >= static_cast<std::int64_t>(a_entry.options.size()))
				return {};
			return std::to_string(index);
		}
		if (a_entry.type == "bool") {
			bool on = a_value.is_boolean() ? a_value.get<bool>() : (a_value.is_number() && a_value.get<double>() != 0.0);
			return (on != a_entry.inverted) ? "1" : "0";
		}
		if (!a_value.is_number())
			return {};
		double value = a_value.get<double>();
		if (a_entry.angle)
			value *= 180.0 / std::numbers::pi;
		if (a_entry.type == "int")
			return std::to_string(static_cast<long long>(std::llround(value)));
		return std::format("{:.6g}", value);
	}

	bool StoreValue(const Entry& a_entry, json& a_target, std::string_view a_text)
	{
		try {
			if (a_entry.type == "bool") {
				const bool on = (a_text == "1" || a_text == "true") != a_entry.inverted;
				if (a_target.is_number())
					a_target = on ? 1 : 0;
				else
					a_target = on;
				return true;
			}
			if (a_entry.type == "color") {
				const int rgb = std::clamp(std::stoi(std::string(a_text)), 0, kMaxColor);
				const auto channels = ColorChannels(a_target);
				if (!channels[0])
					return false;
				for (int i = 0; i < 3; ++i)
					*channels[i] = ((rgb >> (16 - 8 * i)) & 0xFF) / 255.0;
				return true;
			}
			if (a_entry.type == "enum") {
				const auto last = static_cast<int>(a_entry.options.size()) - 1;
				a_target = std::clamp(std::stoi(std::string(a_text)), 0, last);
				return true;
			}
			double value = std::clamp(std::stod(std::string(a_text)), a_entry.min, a_entry.max);
			if (!std::isfinite(value))
				return false;
			if (a_entry.angle)
				value *= std::numbers::pi / 180.0;
			if (a_entry.type == "int" || a_target.is_number_integer())
				a_target = static_cast<std::int64_t>(std::llround(value));
			else
				a_target = value;
			return true;
		} catch (const std::exception& e) {
			logger::warn("[LTBL MCM] Bad value '{}' for {}.{}: {}", a_text, a_entry.feature, a_entry.path, e.what());
			return false;
		}
	}

	std::vector<Entry> ReadCatalog()
	{
		std::vector<Entry> entries;
		std::ifstream stream(kCatalogPath);
		if (!stream.is_open()) {
			logger::warn("[LTBL MCM] {} not found, MCM pages not written", kCatalogPath);
			return entries;
		}
		try {
			const auto catalog = json::parse(stream);
			if (!catalog.is_array() || catalog.size() > kMaxCatalogEntries)
				throw std::runtime_error("catalog must be an array of at most 4096 options");
			for (const auto& item : catalog) {
				Entry e;
				e.feature = item.at("feature").get<std::string>();
				e.path = item.at("path").get<std::string>();
				e.type = item.at("type").get<std::string>();
				e.label = item.value("label", e.path);
				e.help = item.value("help", "");
				e.min = item.value("min", 0.0);
				e.max = item.value("max", 1.0);
				e.inverted = item.value("inverted", false);
				e.angle = item.value("angle", false);
				if (item.contains("options") && item["options"].is_array()) {
					for (const auto& option : item["options"])
						if (option.is_string() && e.options.size() < kMaxEnumOptions)
							e.options.push_back(option.get<std::string>());
				}
				if (e.type == "enum" ? e.options.size() < 2 : (e.type != "bool" && e.type != "color" && !(e.max > e.min)))
					continue;
				e.key = MakeKey(e);
				entries.push_back(std::move(e));
			}
		} catch (const std::exception& e) {
			logger::error("[LTBL MCM] Failed to read {}: {}", kCatalogPath, e.what());
			entries.clear();
		}
		return entries;
	}

	json SliderOptions(const Entry& a_entry)
	{
		const double range = a_entry.max - a_entry.min;
		double step = a_entry.type == "int" ? 1.0 : std::pow(10.0, std::floor(std::log10(range)) - 2.0);
		if (a_entry.angle)
			step = 1.0;
		const int decimals = step >= 1.0 ? 0 : std::clamp(static_cast<int>(std::ceil(-std::log10(step))), 0, 4);
		return {
			{ "min", a_entry.min },
			{ "max", a_entry.max },
			{ "step", step },
			{ "formatString", std::format("{{{}}}", decimals) },
			{ "sourceType", a_entry.type == "int" ? "ModSettingInt" : "ModSettingFloat" },
		};
	}

	json BuildConfig(const std::vector<std::pair<Feature*, std::vector<const Entry*>>>& a_pages)
	{
		json pages = json::array();

		json boot = json::array();
		boot.push_back({ { "type", "header" }, { "text", "Turn features on or off" } });
		boot.push_back({ { "type", "text" }, { "text", "Takes effect after restarting the game." } });
		for (auto* feature : bootFeatures) {
			boot.push_back({
				{ "id", std::format("b{}:{}", feature->GetShortName(), kBootSection) },
				{ "text", feature->GetDisplayName() },
				{ "type", "toggle" },
				{ "help", std::format("Turns {} on or off. {} Restart the game after changing this.", feature->GetDisplayName(), feature->GetFeatureSummary().first) },
				{ "valueOptions", { { "sourceType", "ModSettingBool" } } },
			});
		}
		pages.push_back({ { "pageDisplayName", "Features" }, { "content", boot } });

		for (const auto& [feature, entries] : a_pages) {
			json content = json::array();
			content.push_back({ { "type", "header" }, { "text", feature->GetDisplayName() } });
			for (const auto* e : entries) {
				json control = {
					{ "id", std::format("{}:{}", e->key, e->feature) },
					{ "text", e->label },
					{ "help", e->help },
				};
				if (e->type == "bool") {
					control["type"] = "toggle";
					control["valueOptions"] = { { "sourceType", "ModSettingBool" } };
				} else if (e->type == "enum") {
					control["type"] = "enum";
					control["valueOptions"] = { { "options", e->options }, { "sourceType", "ModSettingInt" } };
				} else if (e->type == "color") {
					control["type"] = "color";
					control["valueOptions"] = { { "sourceType", "ModSettingInt" } };
				} else {
					control["type"] = "slider";
					control["valueOptions"] = SliderOptions(*e);
				}
				content.push_back(std::move(control));
			}
			pages.push_back({ { "pageDisplayName", feature->GetDisplayName() }, { "content", std::move(content) } });
		}

		return {
			{ "modName", "LTBL" },
			{ "displayName", "Mundus Creations, Aetherius" },
			{ "minMcmVersion", 1 },
			{ "pages", std::move(pages) },
		};
	}

	class JournalSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (a_event && !a_event->opening && a_event->menuName == kJournalMenu) {
				if (auto* tasks = SKSE::GetTaskInterface())
					tasks->AddTask([] { LTBLMCM::ApplyChanges(); });
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		static JournalSink* GetSingleton()
		{
			static JournalSink singleton;
			return &singleton;
		}
	};
}

namespace LTBLMCM
{
	void WriteFiles()
	{
		std::lock_guard lock(stateMutex);
		active.clear();
		bootFeatures.clear();
		lastValues.clear();

		const auto catalog = ReadCatalog();

		std::vector<std::pair<Feature*, std::vector<const Entry*>>> pages;
		std::unordered_map<std::string, std::size_t> pageIndex;
		CSimpleIniA ini;
		ini.SetUnicode();

		for (auto* feature : Feature::GetFeatureList()) {
			if (feature->installed && !feature->IsAlwaysEnabled() && !feature->IsHiddenUnreleased())
				bootFeatures.push_back(feature);
		}
		std::ranges::sort(bootFeatures, {}, [](Feature* f) { return f->GetDisplayName(); });
		for (auto* feature : bootFeatures) {
			const auto& disabled = globals::state->disabledFeatures;
			const auto it = disabled.find(feature->GetShortName());
			const std::string value = (it != disabled.end() && it->second) ? "0" : "1";
			const auto key = "b" + feature->GetShortName();
			ini.SetValue(kBootSection, key.c_str(), value.c_str());
			lastValues[std::string(kBootSection) + "/" + key] = value;
		}

		active.reserve(catalog.size());
		for (const auto& entry : catalog) {
			auto* feature = Feature::FindFeatureByShortName(entry.feature);
			if (!feature || !feature->loaded)
				continue;
			json settings;
			feature->SaveSettings(settings);
			json* node = ResolveSetting(settings, entry.path);
			if (!node)
				continue;
			const auto value = FormatValue(entry, *node);
			if (value.empty())
				continue;
			active.push_back(entry);
			ini.SetValue(entry.feature.c_str(), entry.key.c_str(), value.c_str());
			lastValues[entry.feature + "/" + entry.key] = value;
		}

		for (const auto& entry : active) {
			auto* feature = Feature::FindFeatureByShortName(entry.feature);
			auto [it, added] = pageIndex.try_emplace(entry.feature, pages.size());
			if (added)
				pages.push_back({ feature, {} });
			pages[it->second].second.push_back(&entry);
		}
		std::ranges::sort(pages, {}, [](const auto& page) { return std::make_pair(std::string(page.first->GetCategory()), page.first->GetDisplayName()); });

		try {
			std::filesystem::create_directories(kConfigDir);
			std::filesystem::create_directories(kSettingsDir);
			std::ofstream(std::filesystem::path(kConfigDir) / "config.json") << BuildConfig(pages).dump(1);
			const auto defaults = (std::filesystem::path(kConfigDir) / "settings.ini").string();
			if (ini.SaveFile(defaults.c_str()) < 0 || ini.SaveFile(kUserIniPath) < 0)
				throw std::runtime_error("could not write the MCM settings files");
			logger::info("[LTBL MCM] Wrote {} options on {} pages", active.size(), pages.size() + 1);
		} catch (const std::exception& e) {
			logger::error("[LTBL MCM] Failed to write MCM files: {}", e.what());
		}
	}

	void Register()
	{
		if (auto* ui = RE::UI::GetSingleton())
			ui->AddEventSink<RE::MenuOpenCloseEvent>(JournalSink::GetSingleton());
	}

	void ApplyChanges()
	{
		std::lock_guard lock(stateMutex);
		CSimpleIniA ini;
		ini.SetUnicode();
		if (ini.LoadFile(kUserIniPath) < 0)
			return;

		bool changed = false;
		for (auto* feature : bootFeatures) {
			const auto key = "b" + feature->GetShortName();
			const std::string value = ini.GetValue(kBootSection, key.c_str(), "");
			auto& last = lastValues[std::string(kBootSection) + "/" + key];
			if (value.empty() || value == last)
				continue;
			globals::state->disabledFeatures[feature->GetShortName()] = value == "0";
			last = value;
			changed = true;
			logger::info("[LTBL MCM] {} {} at next start", feature->GetShortName(), value == "0" ? "off" : "on");
		}

		std::unordered_map<Feature*, json> edited;
		for (const auto& entry : active) {
			const std::string value = ini.GetValue(entry.feature.c_str(), entry.key.c_str(), "");
			auto& last = lastValues[entry.feature + "/" + entry.key];
			if (value.empty() || value == last)
				continue;
			auto* feature = Feature::FindFeatureByShortName(entry.feature);
			if (!feature || !feature->loaded)
				continue;
			auto [it, added] = edited.try_emplace(feature);
			if (added)
				feature->SaveSettings(it->second);
			if (json* node = ResolveSetting(it->second, entry.path); node && StoreValue(entry, *node, value)) {
				last = value;
				changed = true;
			}
		}

		for (auto& [feature, settings] : edited) {
			try {
				feature->LoadSettings(settings);
				logger::info("[LTBL MCM] Applied MCM changes to {}", feature->GetShortName());
			} catch (const std::exception& e) {
				logger::error("[LTBL MCM] {} rejected the MCM changes: {}", feature->GetShortName(), e.what());
			}
		}

		if (changed)
			globals::state->Save();
	}
}
