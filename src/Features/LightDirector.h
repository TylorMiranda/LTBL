#pragma once

#include "Feature.h"
#include "FeatureCategories.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

/**
 * @brief Gives real light to things in the world that visibly glow but have none.
 *
 * Loaded references near the camera are matched against light source rules (fire, magic, Dwemer,
 * nature, creatures, placed glow cards). Each match gets a light at the object, with a colour,
 * brightness, reach and flicker from the rule. The lights go through Light Limit Fix's clustered
 * lighting, so there is no engine light limit. Objects that already carry a light, or sit next to a
 * placed light, are left alone so nothing is lit twice.
 *
 * Rules ship in Data/SKSE/Plugins/LTBL/LightDirector.json and can be edited there; built-in rules are
 * used when the file is missing or unreadable.
 */
struct LightDirector final : Feature
{
public:
	enum class Category : std::uint8_t
	{
		Fire,
		Magic,
		Dwemer,
		Nature,
		Creature,
		GlowCard,
		Count
	};

	enum class Match : std::uint8_t
	{
		Model,  ///< Lowercase model path of the base object.
		Race,   ///< Lowercase editor ID of an actor's race.
	};

	/** @brief One kind of light source. */
	struct Rule
	{
		std::string name;
		Category category = Category::Fire;
		Match match = Match::Model;
		std::vector<std::string> patterns;  ///< Any one must appear in the matched text.
		std::vector<std::string> excludes;  ///< None may appear.
		std::array<float, 3> color{ 1.0f, 1.0f, 1.0f };  ///< Display sRGB, 0-1.
		float brightness = 1.0f;                           ///< One candle = 1.
		float radius = 250.0f;                             ///< Game units.
		float flickerSpeed = 0.0f;                         ///< Cycles per second; 0 is steady.
		float flickerAmount = 0.0f;                        ///< Share of the brightness that flickers, 0-1.
		float height = 0.0f;                               ///< Share of the object's bound radius to lift the light above its centre.
	};

	struct Settings
	{
		bool enabled{ true };
		bool fire{ true };
		bool magic{ true };
		bool dwemer{ true };
		bool nature{ true };
		bool creatures{ true };
		bool glowCards{ true };
		bool skipAlreadyLit{ true };
		float intensity{ 1.0F };
		float radiusScale{ 1.0F };
		float flicker{ 1.0F };
		float rangeMeters{ 60.0F };
		float placedLightDistance{ 200.0F };
		std::uint32_t maximumLights{ 384U };
	};

	/** @brief A light ready for the clustered light list. Colour is linear when linear is set, else game gamma. */
	struct OutputLight
	{
		RE::NiPoint3 position;
		std::array<float, 3> color;
		float fade;
		float radius;
		bool linear;
	};

	std::string GetName() override { return "Light Director"; }
	std::string GetDisplayName() override { return T("feature.light_director.name", "Light Director"); }
	std::string GetShortName() override { return "LightDirector"; }
	bool SupportsVR() override { return true; }
	std::string_view GetCategory() const override { return FeatureCategories::kLighting; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	void DataLoaded() override;
	void EarlyPrepass() override;
	void DrawSettings() override;
	bool HasDebugSection() const override { return true; }
	void DrawDebugSection() override;
	json GetDiagnostics() override;
	void LoadSettings(json& a_json) override;
	void SaveSettings(json& a_json) override;
	void RestoreDefaultSettings() override;

	/** @brief Appends this frame's lights, nearest first, up to the light cap. Called from Light Limit Fix's light gather. */
	void CollectLights(std::vector<OutputLight>& a_out);

	Settings settings;

private:
	struct Source
	{
		RE::ObjectRefHandle actor;  ///< Set for creatures, whose position is refreshed every frame.
		RE::NiPoint3 position;
		std::array<float, 3> color;
		float brightness;
		float radius;
		float flickerSpeed;
		float flickerAmount;
		float phase;
		float lift;
		float distanceSq;
	};

	void LoadRules();
	[[nodiscard]] bool CategoryEnabled(Category a_category) const;
	/** @brief Main thread: rebuilds the source list from references in range. */
	void Scan();
	/** @brief Main thread: refreshes the positions of creature sources. */
	void RefreshActors();
	[[nodiscard]] const Rule* FindRule(RE::TESObjectREFR* a_ref, std::string& a_scratch) const;

	std::vector<Rule> rules;
	std::string rulesSource = "built-in";

	std::mutex sourcesLock;
	std::vector<Source> sources;
	std::atomic<bool> scanPending{ false };
	std::atomic<bool> actorsPending{ false };
	std::chrono::steady_clock::time_point lastScan{};
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

	std::atomic<std::uint32_t> lastSourceCount{ 0 };
	std::atomic<std::uint32_t> lastSkippedLit{ 0 };
	std::atomic<std::uint32_t> lastEmitted{ 0 };
	std::array<std::atomic<std::uint32_t>, static_cast<size_t>(Category::Count)> categoryCounts{};
};
