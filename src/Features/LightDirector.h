#pragma once

#include "Feature.h"
#include "FeatureCategories.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @brief Gives real light to things in the world that visibly glow but have none.
 *
 * Loaded references near the camera are matched against light source rules (fire, magic, Dwemer,
 * nature, creatures, placed glow cards). Each match gets real point lights attached to its 3D: one
 * per flame of a fire, a grid across lava and coal beds, or one at the object, with colour,
 * brightness, reach and flicker from the rule. They are engine lights, so they follow the object,
 * reach Light Limit Fix's clustered lighting and can cast shadows through its shadow atlas. Objects
 * that already carry a light, or sit next to a placed light, are left alone so nothing is lit twice.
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
		float forward = 0.0f;                              ///< Share of the bound radius to push the light out along the object's facing (hearth openings).
		float area = 0.0f;                                 ///< Grid spacing in game units across the object's footprint; 0 is one light.
		std::uint32_t maxLights = 1;                       ///< Most lights on one object (flames or grid points).
		bool flames = false;                               ///< One light per flame particle emitter in the mesh, when it has any.
		bool shadows = true;                               ///< Whether its lights ask to cast shadows.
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
		bool shadows{ true };
		float intensity{ 1.0F };
		float radiusScale{ 1.0F };
		float flicker{ 1.0F };
		float rangeMeters{ 60.0F };
		float placedLightDistance{ 200.0F };
		std::uint32_t maximumLights{ 384U };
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

	/** @brief True while this feature lights glowing plants, crystals and torchbugs, so World Light's Living Light stands down. */
	[[nodiscard]] bool LightsLivingThings() const;

	Settings settings;

private:
	struct PlacedLight
	{
		RE::NiPointer<RE::NiPointLight> light;
		float baseFade;
		float phase;
	};

	struct Source
	{
		RE::NiPointer<RE::NiNode> root;
		std::vector<PlacedLight> lights;
		const Rule* rule = nullptr;
		float distanceSq = 0.0f;
	};

	void LoadRules();
	[[nodiscard]] bool CategoryEnabled(Category a_category) const;
	/** @brief Main thread: adds lights to sources newly in range and removes those gone. */
	void Scan();
	/** @brief Main thread: applies flicker and the brightness setting to every placed light. */
	void Animate();
	void Attach(Source& a_source, RE::TESObjectREFR* a_ref, RE::NiNode* a_root, const Rule& a_rule, const std::array<float, 3>& a_color);
	void Remove(Source& a_source);
	void RemoveAll();
	[[nodiscard]] const Rule* FindRule(RE::TESObjectREFR* a_ref, std::string& a_scratch) const;

	std::vector<Rule> rules;
	std::string rulesSource = "built-in";

	std::unordered_map<RE::FormID, Source> sources;  ///< Main thread only.
	std::atomic<bool> scanPending{ false };
	std::atomic<bool> animatePending{ false };
	std::chrono::steady_clock::time_point lastScan{};
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

	std::atomic<std::uint32_t> lastSourceCount{ 0 };
	std::atomic<std::uint32_t> lastSkippedLit{ 0 };
	std::atomic<std::uint32_t> lastLightCount{ 0 };
	std::array<std::atomic<std::uint32_t>, static_cast<size_t>(Category::Count)> categoryCounts{};
};
