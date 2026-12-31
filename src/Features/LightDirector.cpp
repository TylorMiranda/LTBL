#include "LightDirector.h"

#include "Features/LinearLighting.h"
#include "Globals.h"
#include "State.h"
#include "Utils/DebugSection.h"
#include "Utils/StringUtils.h"
#include "Utils/UI.h"
#include "Features/LightLimitFix/ShadowCasterManager.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <unordered_set>

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	LightDirector::Settings,
	enabled,
	fire,
	magic,
	dwemer,
	nature,
	creatures,
	glowCards,
	skipAlreadyLit,
	shadows,
	intensity,
	radiusScale,
	flicker,
	rangeMeters,
	placedLightDistance,
	maximumLights)

namespace
{
	using Category = LightDirector::Category;
	using Match = LightDirector::Match;
	using Rule = LightDirector::Rule;

	constexpr std::string_view kRulesPath = "Data\\SKSE\\Plugins\\LTBL\\LightDirector.json";
	constexpr std::array<std::string_view, static_cast<size_t>(Category::Count)> kCategoryNames{ "fire", "magic", "dwemer", "nature", "creature", "glowcard" };
	constexpr float kUnitsPerMeter = 70.0f;
	constexpr const char* kLightName = "LTBL_LightDirector";
	constexpr auto kScanInterval = std::chrono::milliseconds(1000);
	constexpr size_t kMaxRules = 256;
	constexpr size_t kMaxPatterns = 16;

	std::array<float, 3> Hex(std::uint32_t a_rgb)
	{
		return { ((a_rgb >> 16) & 0xFF) / 255.0f, ((a_rgb >> 8) & 0xFF) / 255.0f, (a_rgb & 0xFF) / 255.0f };
	}

	Rule MakeRule(std::string a_name, Category a_category, std::vector<std::string> a_patterns, std::vector<std::string> a_excludes, std::uint32_t a_rgb,
		float a_brightness, float a_radius, float a_flickerSpeed, float a_flickerAmount, float a_height = 0.0f, Match a_match = Match::Model)
	{
		Rule rule;
		rule.name = std::move(a_name);
		rule.category = a_category;
		rule.match = a_match;
		rule.patterns = std::move(a_patterns);
		rule.excludes = std::move(a_excludes);
		rule.color = Hex(a_rgb);
		rule.brightness = a_brightness;
		rule.radius = a_radius;
		rule.flickerSpeed = a_flickerSpeed;
		rule.flickerAmount = a_flickerAmount;
		rule.height = a_height;
		return rule;
	}

	Rule&& Area(Rule&& a_rule, float a_spacing, std::uint32_t a_max)
	{
		a_rule.area = a_spacing;
		a_rule.maxLights = a_max;
		return std::move(a_rule);
	}

	Rule&& Flames(Rule&& a_rule, std::uint32_t a_max, float a_forward = 0.0f)
	{
		a_rule.flames = true;
		a_rule.maxLights = a_max;
		a_rule.forward = a_forward;
		return std::move(a_rule);
	}

	Rule&& NoShadow(Rule&& a_rule)
	{
		a_rule.shadows = false;
		return std::move(a_rule);
	}

	/** @brief The light source spec's table; earlier rules win, so specific names come before general ones. */
	std::vector<Rule> BuiltInRules()
	{
		const std::vector<std::string> unlit{ "off.nif", "unlit", "extinguished", "_off" };
		std::vector<Rule> r;
		r.push_back(Flames(MakeRule("Chandelier", Category::Fire, { "chandelier" }, unlit, 0xFF8A12, 4.0f, 450.0f, 6.0f, 0.10f, 0.2f), 8));
		r.push_back(MakeRule("Candle", Category::Fire, { "candle" }, unlit, 0xFF8A12, 1.0f, 250.0f, 7.0f, 0.12f, 0.6f));
		r.push_back(MakeRule("Dwemer lamp", Category::Dwemer, { "dwelamp", "dwelantern", "dwemerlamp", "dwelight", "dweglobe" }, unlit, 0xFFC060, 5.0f, 700.0f, 0.0f, 0.0f));
		r.push_back(MakeRule("Dwemer furnace", Category::Dwemer, { "dwefurnace", "dweboiler", "dwemerfurnace" }, {}, 0xFF7A20, 15.0f, 900.0f, 0.4f, 0.15f));
		r.push_back(MakeRule("Dwemer lens", Category::Dwemer, { "dwelens", "focusingcrystal", "dwecrystal" }, {}, 0xCFF4FF, 6.0f, 700.0f, 0.0f, 0.0f));
		r.push_back(MakeRule("Oil lantern", Category::Fire, { "lantern", "oillamp" }, unlit, 0xFFA14E, 3.0f, 400.0f, 1.5f, 0.05f));
		r.push_back(Flames(MakeRule("Bonfire", Category::Fire, { "bonfire", "pyre" }, unlit, 0xFF7A0A, 40.0f, 1500.0f, 1.2f, 0.18f, 0.3f), 6));
		r.push_back(Flames(MakeRule("Campfire", Category::Fire, { "campfire", "fxfirewithembers", "firewithembers" }, unlit, 0xFF8212, 15.0f, 900.0f, 2.5f, 0.16f, 0.3f), 3));
		r.push_back(Flames(MakeRule("Hearth", Category::Fire, { "hearth", "fireplace" }, unlit, 0xFF8212, 20.0f, 1000.0f, 2.5f, 0.14f), 3, 0.35f));
		r.push_back(Flames(MakeRule("Cooking fire", Category::Fire, { "cookingspit", "cookpot", "cookingfire" }, unlit, 0xFF8212, 12.0f, 800.0f, 2.5f, 0.14f), 3));
		r.push_back(Flames(MakeRule("Forge", Category::Fire, { "blacksmithforge", "forge" }, { "atronachforge" }, 0xFF6D00, 25.0f, 1100.0f, 0.3f, 0.12f), 3));
		r.push_back(MakeRule("Smelter", Category::Fire, { "smelter", "kiln" }, {}, 0xFF6D00, 20.0f, 900.0f, 0.3f, 0.12f));
		r.push_back(Flames(MakeRule("Brazier", Category::Fire, { "brazier" }, unlit, 0xFF8912, 8.0f, 700.0f, 3.0f, 0.15f, 0.3f), 2));
		r.push_back(MakeRule("Torch", Category::Fire, { "torch" }, { "torchbug", "off.nif", "unlit" }, 0xFF8912, 6.0f, 600.0f, 3.5f, 0.15f, 0.4f));
		r.push_back(Area(MakeRule("Embers", Category::Fire, { "embers", "coals" }, {}, 0xFF4A00, 3.0f, 400.0f, 0.4f, 0.2f), 96.0f, 8));
		r.push_back(Flames(MakeRule("Fire", Category::Fire, { "fxfire", "firesmall", "firemedium", "firelarge" }, { "fireball", "firestorm" }, 0xFF8912, 8.0f, 700.0f, 3.0f, 0.15f, 0.3f), 3));
		r.push_back(Area(MakeRule("Lava", Category::Fire, { "lava" }, {}, 0xFF5A00, 6.0f, 500.0f, 0.3f, 0.2f), 256.0f, 16));
		r.push_back(MakeRule("Word wall", Category::Magic, { "wordwall" }, {}, 0xBFD8FF, 6.0f, 900.0f, 0.0f, 0.0f, 0.3f));
		r.push_back(MakeRule("Standing stone", Category::Magic, { "standingstone", "doomstone" }, {}, 0x8FB8FF, 8.0f, 1000.0f, 0.2f, 0.1f, 0.3f));
		r.push_back(MakeRule("Atronach Forge", Category::Magic, { "atronachforge" }, {}, 0xC060FF, 12.0f, 1000.0f, 0.3f, 0.15f));
		r.push_back(MakeRule("Eye of Magnus", Category::Magic, { "eyeofmagnus", "magnuseye" }, {}, 0x9FE8FF, 30.0f, 2500.0f, 0.15f, 0.12f));
		r.push_back(MakeRule("Enchanting table", Category::Magic, { "enchantingworkstation", "enchantingtable" }, {}, 0xB48CFF, 2.0f, 300.0f, 0.5f, 0.1f));
		r.push_back(MakeRule("Aetherium", Category::Magic, { "aetherium" }, {}, 0x8FF0FF, 4.0f, 500.0f, 0.0f, 0.0f));
		r.push_back(MakeRule("Shrine", Category::Magic, { "shrine" }, {}, 0xFFE9C8, 3.0f, 500.0f, 0.0f, 0.0f, 0.3f));
		r.push_back(NoShadow(MakeRule("Crimson nirnroot", Category::Nature, { "nirnrootred", "crimsonnirnroot", "nirnroot01red" }, {}, 0xFF3838, 0.6f, 110.0f, 0.0f, 0.0f)));
		r.push_back(NoShadow(MakeRule("Nirnroot", Category::Nature, { "nirnroot" }, {}, 0x73A6FF, 0.6f, 110.0f, 0.0f, 0.0f)));
		r.push_back(NoShadow(MakeRule("Glowing mushrooms", Category::Nature, { "glowingmushroom", "mushroomglow", "glowshroom", "bluemushroom" }, {}, 0x59D9FF, 0.8f, 140.0f, 0.0f, 0.0f)));
		r.push_back(MakeRule("Blackreach crystal", Category::Nature, { "glowcrystal", "crystalglow", "blackreachcrystal" }, {}, 0x8CBFFF, 2.0f, 220.0f, 0.0f, 0.0f));
		r.push_back(NoShadow(MakeRule("Luna moth", Category::Nature, { "lunamoth" }, {}, 0xCFE8FF, 0.2f, 50.0f, 0.0f, 0.0f)));
		r.push_back(NoShadow(MakeRule("Torchbug", Category::Creature, { "torchbug", "firefly" }, {}, 0xF2EB73, 0.4f, 70.0f, 0.8f, 0.6f)));
		r.push_back(MakeRule("Wisp", Category::Creature, { "wisp" }, {}, 0xCFE0FF, 2.0f, 300.0f, 0.3f, 0.1f, 0.4f, Match::Race));
		r.push_back(MakeRule("Spriggan", Category::Creature, { "spriggan" }, {}, 0x8FFF9F, 1.5f, 250.0f, 0.3f, 0.1f, 0.3f, Match::Race));
		r.push_back(MakeRule("Centurion core", Category::Creature, { "dwarvencenturion" }, {}, 0xFF9A40, 3.0f, 300.0f, 0.3f, 0.1f, 0.0f, Match::Race));
		r.push_back(NoShadow(MakeRule("Glow card", Category::GlowCard, { "fxglow" }, {}, 0xFFFFFF, 1.5f, 300.0f, 0.0f, 0.0f)));
		return r;
	}

	std::optional<Rule> ParseRule(const json& a_entry)
	{
		if (!a_entry.is_object() || !a_entry.contains("patterns") || !a_entry["patterns"].is_array())
			return std::nullopt;
		Rule rule;
		rule.name = a_entry.value("name", std::string("Unnamed"));
		const auto category = Util::ToLowerAscii(a_entry.value("category", std::string("fire")));
		const auto found = std::ranges::find(kCategoryNames, category);
		if (found == kCategoryNames.end())
			return std::nullopt;
		rule.category = static_cast<Category>(std::distance(kCategoryNames.begin(), found));
		rule.match = Util::ToLowerAscii(a_entry.value("match", std::string("model"))) == "race" ? Match::Race : Match::Model;
		const auto readList = [](const json& a_list, std::vector<std::string>& a_out) {
			if (!a_list.is_array())
				return;
			for (const auto& item : a_list) {
				if (item.is_string() && !item.get<std::string>().empty() && a_out.size() < kMaxPatterns)
					a_out.push_back(Util::ToLowerAscii(item.get<std::string>()));
			}
		};
		readList(a_entry["patterns"], rule.patterns);
		if (a_entry.contains("excludes"))
			readList(a_entry["excludes"], rule.excludes);
		if (rule.patterns.empty())
			return std::nullopt;
		const auto color = a_entry.value("color", std::string("#FFFFFF"));
		if (color.size() == 7 && color[0] == '#') {
			try {
				rule.color = Hex(static_cast<std::uint32_t>(std::stoul(color.substr(1), nullptr, 16)));
			} catch (const std::exception&) {
				return std::nullopt;
			}
		}
		const auto finite = [](float a_value, float a_low, float a_high, float a_default) {
			return std::isfinite(a_value) ? std::clamp(a_value, a_low, a_high) : a_default;
		};
		rule.brightness = finite(a_entry.value("brightness", 1.0f), 0.0f, 100.0f, 1.0f);
		rule.radius = finite(a_entry.value("radius", 250.0f), 16.0f, 5000.0f, 250.0f);
		rule.flickerSpeed = finite(a_entry.value("flickerSpeed", 0.0f), 0.0f, 20.0f, 0.0f);
		rule.flickerAmount = finite(a_entry.value("flickerAmount", 0.0f), 0.0f, 1.0f, 0.0f);
		rule.height = finite(a_entry.value("height", 0.0f), -1.0f, 2.0f, 0.0f);
		rule.forward = finite(a_entry.value("forward", 0.0f), -2.0f, 2.0f, 0.0f);
		rule.area = finite(a_entry.value("area", 0.0f), 0.0f, 4096.0f, 0.0f);
		rule.maxLights = std::clamp<std::uint32_t>(a_entry.value("maxLights", 1u), 1u, 32u);
		rule.flames = a_entry.value("flames", false);
		rule.shadows = a_entry.value("shadows", true);
		return rule;
	}

	bool Matches(const Rule& a_rule, std::string_view a_text)
	{
		const auto contains = [&](const std::string& a_pattern) { return a_text.find(a_pattern) != std::string_view::npos; };
		return std::ranges::any_of(a_rule.patterns, contains) && std::ranges::none_of(a_rule.excludes, contains);
	}

	/** @brief The colour a placed glow card was faking, from its effect shader, or null when it has none. */
	std::optional<std::array<float, 3>> GlowCardColor(RE::NiAVObject* a_root)
	{
		std::optional<std::array<float, 3>> color;
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			auto* effect = netimmerse_cast<RE::BSEffectShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get());
			auto* material = effect ? static_cast<RE::BSEffectShaderMaterial*>(effect->material) : nullptr;
			if (!material)
				return RE::BSVisit::BSVisitControl::kContinue;
			const float scale = std::max(material->baseColorScale, 0.0f);
			const float peak = std::max({ material->baseColor.red, material->baseColor.green, material->baseColor.blue, 1e-4f });
			color = std::array<float, 3>{ material->baseColor.red / peak, material->baseColor.green / peak, material->baseColor.blue / peak };
			if (scale <= 0.0f)
				color.reset();
			return color ? RE::BSVisit::BSVisitControl::kStop : RE::BSVisit::BSVisitControl::kContinue;
		});
		return color;
	}

	bool CarriesLight(RE::NiAVObject* a_root)
	{
		bool found = false;
		RE::BSVisit::TraverseScenegraphLights(a_root, [&](RE::NiPointLight* a_light) {
			const std::string_view name = a_light->name.c_str() ? a_light->name.c_str() : "";
			if (name == kLightName || name == "LTBL_LivingLight")
				return RE::BSVisit::BSVisitControl::kContinue;
			found = true;
			return RE::BSVisit::BSVisitControl::kStop;
		});
		return found;
	}

	float Hash01(std::uint32_t a_value)
	{
		a_value ^= a_value >> 16;
		a_value *= 0x7FEB352Du;
		a_value ^= a_value >> 15;
		a_value *= 0x846CA68Bu;
		a_value ^= a_value >> 16;
		return (a_value & 0xFFFFFF) / static_cast<float>(0x1000000);
	}
}

std::pair<std::string, std::vector<std::string>> LightDirector::GetFeatureSummary()
{
	return {
		T("feature.light_director.description", "Gives real light to everything in the world that visibly glows but has none: candles, fires, forges, lava, word walls, standing stones, Dwemer lamps, glowing plants and creatures."),
		{ T("feature.light_director.key_feature_1", "Colour and brightness from each source's physics or lore"),
			T("feature.light_director.key_feature_2", "Flames flicker, embers and lava breathe, creatures carry their glow"),
			T("feature.light_director.key_feature_3", "Fake glow cards become real light; nothing is lit twice") }
	};
}

void LightDirector::DataLoaded()
{
	LoadRules();
}

void LightDirector::LoadRules()
{
	RemoveAll();
	rules = BuiltInRules();
	rulesSource = "built-in";
	std::ifstream file{ std::filesystem::path(kRulesPath) };
	if (!file)
		return;
	try {
		const json document = json::parse(file);
		const auto& list = document.contains("rules") ? document["rules"] : document;
		if (!list.is_array())
			throw std::runtime_error("expected a rules array");
		std::vector<Rule> parsed;
		for (const auto& entry : list) {
			if (parsed.size() >= kMaxRules)
				break;
			if (auto rule = ParseRule(entry))
				parsed.push_back(std::move(*rule));
			else
				logger::warn("[LightDirector] Skipped an invalid rule in {}", kRulesPath);
		}
		if (!parsed.empty()) {
			rules = std::move(parsed);
			rulesSource = std::string(kRulesPath);
		}
	} catch (const std::exception& e) {
		logger::warn("[LightDirector] {} could not be read ({}); using the built-in rules", kRulesPath, e.what());
	}
	logger::info("[LightDirector] {} light source rules from {}", rules.size(), rulesSource);
}

bool LightDirector::CategoryEnabled(Category a_category) const
{
	switch (a_category) {
	case Category::Fire:
		return settings.fire;
	case Category::Magic:
		return settings.magic;
	case Category::Dwemer:
		return settings.dwemer;
	case Category::Nature:
		return settings.nature;
	case Category::Creature:
		return settings.creatures;
	case Category::GlowCard:
		return settings.glowCards;
	default:
		return false;
	}
}

const LightDirector::Rule* LightDirector::FindRule(RE::TESObjectREFR* a_ref, std::string& a_scratch) const
{
	auto* base = a_ref->GetBaseObject();
	if (!base)
		return nullptr;
	std::string race;
	if (auto* actor = a_ref->As<RE::Actor>()) {
		if (auto* r = actor->GetRace(); r && r->GetFormEditorID())
			race = Util::ToLowerAscii(r->GetFormEditorID());
	}
	a_scratch.clear();
	if (auto* model = base->As<RE::TESModel>(); model && model->GetModel())
		a_scratch = Util::ToLowerAscii(model->GetModel());
	for (const auto& rule : rules) {
		if (!CategoryEnabled(rule.category))
			continue;
		const std::string_view text = rule.match == Match::Race ? std::string_view(race) : std::string_view(a_scratch);
		if (!text.empty() && Matches(rule, text))
			return &rule;
	}
	return nullptr;
}

namespace
{
	RE::ShadowSceneNode* SceneNode()
	{
		auto* state = globals::game::smState;
		return state ? state->shadowSceneNode[0] : nullptr;
	}

	/** @brief World positions of the fire's flame emitters, at most a_max, when its mesh has any. */
	std::vector<RE::NiPoint3> FlamePoints(RE::NiAVObject* a_root, std::uint32_t a_max)
	{
		std::vector<RE::NiPoint3> points;
		RE::BSVisit::TraverseScenegraphObjects(a_root, [&](RE::NiAVObject* a_object) {
			if (points.size() >= a_max)
				return RE::BSVisit::BSVisitControl::kStop;
			if (!netimmerse_cast<RE::NiParticleSystem*>(a_object))
				return RE::BSVisit::BSVisitControl::kContinue;
			const auto name = Util::ToLowerAscii(a_object->name.c_str() ? a_object->name.c_str() : "");
			if (name.find("smoke") != std::string::npos || name.find("spark") != std::string::npos || name.find("steam") != std::string::npos)
				return RE::BSVisit::BSVisitControl::kContinue;
			const auto& p = a_object->world.translate;
			const bool distinct = std::ranges::none_of(points, [&](const RE::NiPoint3& a_other) { return a_other.GetSquaredDistance(p) < 24.0f * 24.0f; });
			if (distinct)
				points.push_back(p);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return points;
	}

	/** @brief A grid across the object's footprint, a_spacing apart, nearest the centre first. */
	std::vector<RE::NiPoint3> GridPoints(const RE::NiBound& a_bound, float a_spacing, std::uint32_t a_max)
	{
		std::vector<RE::NiPoint3> points;
		const int steps = std::clamp(static_cast<int>(a_bound.radius / std::max(a_spacing, 16.0f)), 0, 8);
		for (int y = -steps; y <= steps; ++y) {
			for (int x = -steps; x <= steps; ++x) {
				const float dx = x * a_spacing;
				const float dy = y * a_spacing;
				if (dx * dx + dy * dy <= a_bound.radius * a_bound.radius)
					points.push_back({ a_bound.center.x + dx, a_bound.center.y + dy, a_bound.center.z });
			}
		}
		std::ranges::sort(points, {}, [&](const RE::NiPoint3& a_point) { return a_point.GetSquaredDistance(a_bound.center); });
		if (points.size() > a_max)
			points.resize(a_max);
		return points;
	}
}

void LightDirector::Attach(Source& a_source, RE::TESObjectREFR* a_ref, RE::NiNode* a_root, const Rule& a_rule, const std::array<float, 3>& a_color)
{
	auto* scene = SceneNode();
	if (!scene)
		return;
	const auto& bound = a_root->worldBound;
	const bool hasBound = bound.radius > 0.0f;
	std::vector<RE::NiPoint3> points;
	if (a_rule.flames)
		points = FlamePoints(a_root, a_rule.maxLights);
	else if (a_rule.area > 0.0f && hasBound)
		points = GridPoints(bound, a_rule.area, a_rule.maxLights);
	if (points.empty())
		points.push_back(hasBound ? bound.center : a_ref->GetPosition());

	const RE::NiPoint3 up{ 0.0f, 0.0f, a_rule.height * bound.radius };
	const auto& rootWorld = a_root->world;
	const RE::NiPoint3 facing = rootWorld.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
	const auto inverse = rootWorld.rotate.Transpose();
	const float invScale = rootWorld.scale > 0.0f ? 1.0f / rootWorld.scale : 1.0f;
	// Several lights share the source's brightness so a fire is not brighter for having more flames.
	const float share = 1.0f / std::sqrt(static_cast<float>(points.size()));

	for (size_t i = 0; i < points.size(); ++i) {
		const auto world = points[i] + up + facing * (a_rule.forward * bound.radius);
		RE::NiPointer<RE::NiPointLight> light(RE::NiPointLight::Create());
		if (!light)
			continue;
		light->name = kLightName;
		auto& data = light->GetLightRuntimeData();
		data.ambient = { 0.0f, 0.0f, 0.0f };
		data.diffuse = { a_color[0], a_color[1], a_color[2] };
		const float radius = a_rule.radius * std::clamp(settings.radiusScale, 0.1f, 5.0f) * (points.size() > 1 && !a_rule.flames ? 0.75f : 1.0f);
		data.radius = { radius, radius, radius };
		const float fade = 0.8f * std::sqrt(a_rule.brightness) * share;
		data.fade = fade * std::clamp(settings.intensity, 0.0f, 10.0f);
		light->SetLightAttenuation(radius);
		light->local.translate = (inverse * (world - rootWorld.translate)) * invScale;
		a_root->AttachChild(light.get(), true);
		RE::NiUpdateData update{};
		light->UpdateWorldData(&update);

		// Grid lights share the centre light's shadow so a lava field does not render one per point.
		if (settings.shadows && a_rule.shadows && (i == 0 || a_rule.flames))
			ShadowCasterManager::RequestShadowCaster(light.get());
		RE::ShadowSceneNode::LIGHT_CREATE_PARAMS params{};
		params.dynamic = true;
		params.affectLand = true;
		params.affectWater = true;
		params.falloff = 1.0f;
		params.nearDistance = 5.0f;
		scene->AddLight(light.get(), params);
		a_source.lights.push_back({ light, fade, Hash01(a_ref->GetFormID() * 31u + static_cast<std::uint32_t>(i)) * 1000.0f });
	}
	a_source.root.reset(a_root);
	a_source.rule = &a_rule;
}

void LightDirector::Remove(Source& a_source)
{
	auto* scene = SceneNode();
	for (auto& placed : a_source.lights) {
		if (!placed.light)
			continue;
		if (scene)
			scene->RemoveLight(placed.light.get());
		if (placed.light->parent)
			placed.light->parent->DetachChild(placed.light.get());
	}
	a_source.lights.clear();
	a_source.root.reset();
}

void LightDirector::RemoveAll()
{
	for (auto& [id, source] : sources)
		Remove(source);
	sources.clear();
	lastLightCount.store(0, std::memory_order_relaxed);
}

void LightDirector::Scan()
{
	struct ScanGuard
	{
		std::atomic<bool>& flag;
		~ScanGuard() { flag.store(false, std::memory_order_release); }
	} guard{ scanPending };

	try {
		auto* player = globals::game::player;
		auto* tes = RE::TES::GetSingleton();
		if (!settings.enabled || !player || !tes || !player->Get3D() || !SceneNode()) {
			RemoveAll();
			return;
		}
		const auto origin = player->GetPosition();
		const float range = std::clamp(settings.rangeMeters, 10.0f, 300.0f) * kUnitsPerMeter;
		const float placedDistanceSq = settings.placedLightDistance * settings.placedLightDistance;

		std::vector<RE::NiPoint3> placedLights;
		std::vector<std::pair<RE::TESObjectREFR*, const Rule*>> candidates;
		std::string scratch;
		tes->ForEachReferenceInRange(player, range, [&](RE::TESObjectREFR* a_ref) {
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted() || !a_ref->Get3D())
				return RE::BSContainer::ForEachResult::kContinue;
			auto* base = a_ref->GetBaseObject();
			if (base && base->Is(RE::FormType::Light)) {
				placedLights.push_back(a_ref->GetPosition());
				return RE::BSContainer::ForEachResult::kContinue;
			}
			if (const auto* rule = FindRule(a_ref, scratch))
				candidates.emplace_back(a_ref, rule);
			return RE::BSContainer::ForEachResult::kContinue;
		});
		std::ranges::sort(candidates, {}, [&](const auto& a_pair) { return a_pair.first->GetPosition().GetSquaredDistance(origin); });

		std::unordered_set<RE::FormID> seen;
		std::uint32_t skipped = 0;
		std::uint32_t lightCount = 0;
		std::array<std::uint32_t, static_cast<size_t>(Category::Count)> counts{};
		const std::uint32_t cap = std::clamp<std::uint32_t>(settings.maximumLights, 16, 1024);
		for (const auto& [ref, rule] : candidates) {
			auto* root = ref->Get3D() ? ref->Get3D()->AsNode() : nullptr;
			if (!root)
				continue;
			const auto id = ref->GetFormID();
			auto existing = sources.find(id);
			if (existing != sources.end() && (existing->second.root.get() != root || existing->second.rule != rule)) {
				Remove(existing->second);
				sources.erase(existing);
				existing = sources.end();
			}
			if (existing == sources.end()) {
				if (lightCount >= cap)
					continue;
				const bool isActor = ref->Is(RE::FormType::ActorCharacter);
				if (settings.skipAlreadyLit && !isActor) {
					const auto position = ref->GetPosition();
					const bool nearPlaced = std::ranges::any_of(placedLights, [&](const RE::NiPoint3& a_light) { return a_light.GetSquaredDistance(position) < placedDistanceSq; });
					if (nearPlaced || CarriesLight(root)) {
						++skipped;
						continue;
					}
				}
				std::array<float, 3> color = rule->color;
				if (rule->category == Category::GlowCard) {
					const auto cardColor = GlowCardColor(root);
					if (!cardColor)
						continue;
					color = *cardColor;
				}
				Source source;
				Attach(source, ref, root, *rule, color);
				if (source.lights.empty())
					continue;
				existing = sources.emplace(id, std::move(source)).first;
			}
			seen.insert(id);
			lightCount += static_cast<std::uint32_t>(existing->second.lights.size());
			++counts[static_cast<size_t>(rule->category)];
		}

		for (auto it = sources.begin(); it != sources.end();) {
			if (!seen.contains(it->first)) {
				Remove(it->second);
				it = sources.erase(it);
			} else {
				++it;
			}
		}

		lastSourceCount.store(static_cast<std::uint32_t>(sources.size()), std::memory_order_relaxed);
		lastLightCount.store(lightCount, std::memory_order_relaxed);
		lastSkippedLit.store(skipped, std::memory_order_relaxed);
		for (size_t i = 0; i < counts.size(); ++i)
			categoryCounts[i].store(counts[i], std::memory_order_relaxed);
	} catch (const std::exception& e) {
		logger::error("[LightDirector] Scan failed: {}", e.what());
	}
}

void LightDirector::Animate()
{
	struct Guard
	{
		std::atomic<bool>& flag;
		~Guard() { flag.store(false, std::memory_order_release); }
	} guard{ animatePending };

	const float time = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
	const float intensity = std::clamp(settings.intensity, 0.0f, 10.0f);
	const float flicker = std::clamp(settings.flicker, 0.0f, 2.0f);
	for (auto& [id, source] : sources) {
		const Rule* rule = source.rule;
		if (!rule)
			continue;
		for (auto& placed : source.lights) {
			float wave = 1.0f;
			if (rule->flickerSpeed > 0.0f && rule->flickerAmount > 0.0f) {
				const float t = time * rule->flickerSpeed * 2.0f * std::numbers::pi_v<float> + placed.phase;
				const float noise = 0.5f * std::sin(t) + 0.3f * std::sin(t * 2.31f + 1.7f) + 0.2f * std::sin(t * 5.17f + 4.1f);
				wave = std::max(0.0f, 1.0f + noise * rule->flickerAmount * flicker);
			}
			placed.light->GetLightRuntimeData().fade = placed.baseFade * intensity * wave;
		}
	}
}

void LightDirector::EarlyPrepass()
{
	auto* tasks = SKSE::GetTaskInterface();
	if (!tasks || globals::state->isMapMenuOpen)
		return;
	const auto now = std::chrono::steady_clock::now();
	if (now - lastScan >= kScanInterval && !scanPending.exchange(true)) {
		lastScan = now;
		tasks->AddTask([this] { Scan(); });
	}
	if (settings.enabled && !animatePending.exchange(true))
		tasks->AddTask([this] { Animate(); });
}

bool LightDirector::LightsLivingThings() const
{
	return loaded && settings.enabled && (settings.nature || settings.creatures);
}

#define I18N_KEY_PREFIX "feature.light_director."

void LightDirector::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enable Light Director"), &settings.enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Adds real light to things that visibly glow but give off none in the base game."));

	ImGui::SeparatorText(T(TKEY("sources"), "Light sources"));
	ImGui::Checkbox(T(TKEY("fire"), "Fire and hot matter"), &settings.fire);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("fire_tooltip"), "Candles, lanterns, torches, braziers, campfires, hearths, forges, smelters, embers and lava."));
	ImGui::Checkbox(T(TKEY("magic"), "Magic"), &settings.magic);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("magic_tooltip"), "Word walls, standing stones, shrines, the Atronach Forge, the Eye of Magnus, enchanting tables and Aetherium."));
	ImGui::Checkbox(T(TKEY("dwemer"), "Dwemer"), &settings.dwemer);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("dwemer_tooltip"), "Dwemer lamps, furnaces and focusing lenses."));
	ImGui::Checkbox(T(TKEY("nature"), "Nature"), &settings.nature);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("nature_tooltip"), "Nirnroot, glowing mushrooms, Blackreach crystals and luna moths."));
	ImGui::Checkbox(T(TKEY("creatures"), "Creatures"), &settings.creatures);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("creatures_tooltip"), "Torchbugs, wisps, spriggans and Dwarven Centurions carry their glow with them."));
	ImGui::Checkbox(T(TKEY("glow_cards"), "Replace fake glow"), &settings.glowCards);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("glow_cards_tooltip"), "Bethesda's flat glow meshes get a real light in the colour they were faking."));

	ImGui::SeparatorText(T(TKEY("look"), "Look"));
	ImGui::SliderFloat(T(TKEY("intensity"), "Brightness"), &settings.intensity, 0.0F, 4.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("intensity_tooltip"), "Scales the brightness of every added light."));
	ImGui::SliderFloat(T(TKEY("radius_scale"), "Reach"), &settings.radiusScale, 0.25F, 3.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("radius_scale_tooltip"), "Scales how far every added light reaches."));
	ImGui::SliderFloat(T(TKEY("flicker"), "Flicker"), &settings.flicker, 0.0F, 2.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("flicker_tooltip"), "How much flames flicker and embers breathe. 0 holds every light steady."));

	ImGui::SeparatorText(T(TKEY("limits"), "Coverage"));
	ImGui::SliderFloat(T(TKEY("range"), "Range"), &settings.rangeMeters, 10.0F, 300.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("range_tooltip"), "Light sources within this distance of the player get lights."));
	constexpr std::uint32_t kFewestLights = 16;
	constexpr std::uint32_t kMostLights = 1024;
	ImGui::SliderScalar(T(TKEY("maximum_lights"), "Most lights"), ImGuiDataType_U32, &settings.maximumLights, &kFewestLights, &kMostLights, "%u", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("maximum_lights_tooltip"), "The most lights added at once; the nearest sources win."));
	ImGui::Checkbox(T(TKEY("skip_already_lit"), "Leave lit objects alone"), &settings.skipAlreadyLit);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("skip_already_lit_tooltip"), "Skips objects that carry their own light or sit next to a placed light, so nothing is lit twice."));
	ImGui::Checkbox(T(TKEY("shadows"), "Cast shadows"), &settings.shadows);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("shadows_tooltip"), "Fires, magic and other strong sources cast shadows through LTBL's shadow atlas. Lava and coal beds share one shadow per patch. Small glows like nirnroot stay shadowless. Applies to lights placed after the change."));
	ImGui::SliderFloat(T(TKEY("placed_light_distance"), "Placed light distance"), &settings.placedLightDistance, 0.0F, 600.0F, "%.0f units", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("placed_light_distance_tooltip"), "An object this close to a placed light counts as already lit."));
}

#undef I18N_KEY_PREFIX

void LightDirector::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;
	ImGui::Text("Rules: %zu from %s", rules.size(), rulesSource.c_str());
	ImGui::Text("Sources: %u, lights: %u, skipped as already lit: %u", lastSourceCount.load(), lastLightCount.load(), lastSkippedLit.load());
	for (size_t i = 0; i < categoryCounts.size(); ++i)
		ImGui::BulletText("%s: %u", kCategoryNames[i].data(), categoryCounts[i].load());
	if (ImGui::Button("Reload rules")) {
		if (auto* tasks = SKSE::GetTaskInterface())
			tasks->AddTask([this] { LoadRules(); });
	}
}

json LightDirector::GetDiagnostics()
{
	json counts = json::object();
	for (size_t i = 0; i < categoryCounts.size(); ++i)
		counts[std::string(kCategoryNames[i])] = categoryCounts[i].load();
	return { { "rules", rules.size() }, { "rulesSource", rulesSource }, { "sources", lastSourceCount.load() }, { "lights", lastLightCount.load() },
		{ "skippedAlreadyLit", lastSkippedLit.load() }, { "categories", counts } };
}

void LightDirector::LoadSettings(json& a_json)
{
	settings = a_json;
	settings.maximumLights = std::clamp<std::uint32_t>(settings.maximumLights, 16, 1024);
}

void LightDirector::SaveSettings(json& a_json)
{
	a_json = settings;
}

void LightDirector::RestoreDefaultSettings()
{
	settings = {};
}
