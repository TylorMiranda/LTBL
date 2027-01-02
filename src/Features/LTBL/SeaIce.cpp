#include "SeaIce.h"

#include "Features/SnowCover.h"
#include "I18n/I18n.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#define I18N_KEY_PREFIX "feature.ltbl_sea_ice."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	LTBLSeaIce::Settings,
	Enabled)

namespace
{
	constexpr float kScanInterval = 1.0f;
	constexpr float kScanRadius = 40000.0f;
	constexpr float kNearChangeDistance = 3000.0f;
	constexpr float kFarChangeDistance = 12000.0f;
	constexpr float kScreenMargin = 0.25f;
	constexpr float kScreenProjectionEpsilon = 1e-5f;
	constexpr float kSnowMapProbe = 512.0f;
	constexpr float kScaleTolerance = 1e-3f;
	constexpr RE::FormID kTamrielWorld = 0x3C;
	constexpr RE::FormID kSolstheimWorld = 0x800;
}

void LTBLSeaIce::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Seasonal sea ice"), &settings.Enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Sea ice thaws through spring and freezes again from late autumn. The far north of the Sea of Ghosts, the Winterhold coast, glacier bays and Solstheim's snowy north-east keep ice all year, and large icebergs always stay. Pieces only change while out of sight."));
	ImGui::Text("%s %u, %s %u, %s %u", T(TKEY("managed_count"), "Ice pieces nearby:"), managedCount, T(TKEY("shrunk_count"), "thawing:"), shrunkCount, T(TKEY("hidden_count"), "melted:"), hiddenCount);
}

void LTBLSeaIce::LoadSettings(json& o_json) { settings = o_json; }
void LTBLSeaIce::SaveSettings(json& o_json) { o_json = settings; }
void LTBLSeaIce::RestoreDefaultSettings() { settings = {}; }

void LTBLSeaIce::DataLoaded()
{
	auto* handler = RE::TESDataHandler::GetSingleton();
	if (!handler)
		return;
	for (auto* stat : handler->GetFormArray<RE::TESObjectSTAT>()) {
		const char* model = stat ? stat->GetModel() : nullptr;
		if (!model || !*model)
			continue;
		if (const auto kind = SeaIceMath::Classify(model); kind != SeaIceMath::IceKind::kNone)
			iceBases.emplace(stat, kind);
	}
	tamriel = handler->LookupForm<RE::TESWorldSpace>(kTamrielWorld, "Skyrim.esm");
	solstheim = handler->LookupForm<RE::TESWorldSpace>(kSolstheimWorld, "Dragonborn.esm");
	logger::info("[Seasonal Sea Ice] {} ice objects; Tamriel {}, Solstheim {}", iceBases.size(), tamriel != nullptr, solstheim != nullptr);
}

void LTBLSeaIce::GameLoaded()
{
	tracked.clear();
	hiddenCount = 0;
	shrunkCount = 0;
	managedCount = 0;
	timeSinceScan = kScanInterval;
}

void LTBLSeaIce::EarlyPrepass()
{
	float dt = globals::game::deltaTime ? *globals::game::deltaTime : (1.0f / 60.0f);
	timeSinceScan += std::clamp(dt, 0.0f, 0.25f);
	if (timeSinceScan < kScanInterval || scanQueued.load() || iceBases.empty())
		return;
	timeSinceScan = 0.0f;
	const bool enabled = settings.Enabled;
	if (!enabled && placedScales.empty() && hiddenCount == 0)
		return;
	auto* tasks = SKSE::GetTaskInterface();
	if (!tasks)
		return;
	scanQueued = true;
	tasks->AddTask([this, enabled]() {
		Scan(enabled);
		scanQueued = false;
	});
}

float LTBLSeaIce::SummerKeep(RE::TESObjectREFR* a_ref, SeaIceMath::IceKind a_kind) const
{
	const auto position = a_ref->GetPosition();
	auto* world = a_ref->GetWorldspace();
	if (world == solstheim)
		return SeaIceMath::SolstheimSummerKeep(a_kind, position.x, position.y);

	float map = -1.0f;
	if (const auto& snowCover = globals::features::snowCover; snowCover.loaded) {
		if (auto value = snowCover.GetSnowMapMaximumAt(position, kSnowMapProbe))
			map = *value;
	}
	return SeaIceMath::TamrielSummerKeep(a_kind, position.x, position.y, map);
}

bool LTBLSeaIce::IsInView(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root)
{
	auto* camera = RE::Main::WorldRootCamera();
	const RE::NiPoint3 eye = camera ? camera->world.translate : Util::GetCameraPosition();
	const auto& bound = a_root->worldBound;
	const RE::NiPoint3 center = bound.radius > 0.0f ? bound.center : a_ref->GetPosition();
	const float distance = std::max(eye.GetDistance(center) - bound.radius, 0.0f);
	if (distance < kNearChangeDistance)
		return true;
	if (!camera || globals::game::isVR)
		return distance < kFarChangeDistance;

	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	if (!camera->WorldPtToScreenPt3(center, x, y, z, kScreenProjectionEpsilon) || !std::isfinite(x) || !std::isfinite(y) || z <= 0.0f)
		return false;
	const float margin = kScreenMargin + bound.radius / std::max(distance, 1.0f);
	return x > -margin && x < 1.0f + margin && y > -margin && y < 1.0f + margin;
}

void LTBLSeaIce::SetShown(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root, bool a_shown)
{
	a_root->SetAppCulled(!a_shown);
	auto* cell = a_ref->GetParentCell();
	auto* world = cell ? cell->GetbhkWorld() : nullptr;
	if (!world)
		return;
	RE::BSWriteLockGuard lock(world->worldLock);
	RE::BSVisit::TraverseScenegraphCollision(a_root, [&](RE::bhkNiCollisionObject* a_collision) {
		auto* body = a_collision ? a_collision->body.get() : nullptr;
		if (!body)
			return RE::BSVisit::BSVisitControl::kContinue;
		const bool inWorld = body->GetWorld1() != nullptr;
		if (a_shown && !inWorld)
			body->MoveToWorld(world);
		else if (!a_shown && inWorld)
			body->RemoveFromCurrentWorld();
		return RE::BSVisit::BSVisitControl::kContinue;
	});
}

void LTBLSeaIce::ApplySize(RE::TESObjectREFR* a_ref, TrackedIce& a_entry, float a_size)
{
	auto* root = a_entry.root;
	if (a_size <= 0.0f) {
		SetShown(a_ref, root, false);
		a_entry.size = 0.0f;
		return;
	}

	const float scale = a_entry.baseScale * a_size;
	const float z = a_entry.baseZ - SeaIceMath::SinkDepth(a_size);
	if (std::abs(root->local.scale - scale) > kScaleTolerance || std::abs(root->local.translate.z - z) > kScaleTolerance) {
		const auto id = a_ref->GetFormID();
		auto& refScale = a_ref->GetReferenceRuntimeData().refScale;
		const auto placed = placedScales.try_emplace(id, refScale).first->second;
		root->SetAppCulled(true);
		a_ref->DetachHavok(root);
		refScale = static_cast<std::uint16_t>(std::lround(placed * a_size));
		root->local.scale = scale;
		root->local.translate.z = z;
		RE::NiUpdateData update{};
		root->Update(update);
		a_ref->InitHavok();
		if (a_size >= 1.0f)
			placedScales.erase(id);
	}
	SetShown(a_ref, root, true);
	a_entry.size = a_size;
}

void LTBLSeaIce::Scan(bool a_enabled)
{
	auto* player = globals::game::player;
	auto* tes = RE::TES::GetSingleton();
	auto* calendar = globals::game::calendar;
	if (!player || !tes || !calendar || !player->Is3DLoaded())
		return;

	const auto& snowCover = globals::features::snowCover;
	const unsigned summerMonth = snowCover.loaded ? snowCover.GetPeakSummerMonth() : SeaIceMath::DefaultPeakSummerMonth;
	const unsigned winterMonth = snowCover.loaded ? snowCover.GetPeakWinterMonth() : SeaIceMath::DefaultPeakWinterMonth;
	const float seasonal = SeaIceMath::SeasonalCover(Util::GetFractionalGameMonth(*calendar), summerMonth, winterMonth);
	std::unordered_set<RE::FormID> seen;
	std::uint32_t hidden = 0;
	std::uint32_t shrunk = 0;

	tes->ForEachReferenceInRange(player, kScanRadius, [&](RE::TESObjectREFR* a_ref) {
		auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		const auto it = base ? iceBases.find(base) : iceBases.end();
		if (it == iceBases.end() || it->second == SeaIceMath::IceKind::kIceberg || a_ref->IsDisabled())
			return RE::BSContainer::ForEachResult::kContinue;
		auto* world = a_ref->GetWorldspace();
		auto* root = a_ref->Get3D();
		if (!root || !world || (world != tamriel && world != solstheim))
			return RE::BSContainer::ForEachResult::kContinue;

		const auto id = a_ref->GetFormID();
		float size = 1.0f;
		if (a_enabled) {
			const float keep = SummerKeep(a_ref, it->second);
			size = SeaIceMath::SizeStep(it->second, SeaIceMath::Coverage(keep, seasonal), SeaIceMath::MeltRank(id), keep);
		}
		auto& entry = tracked[id];
		if (entry.root != root) {
			const auto placed = placedScales.find(id);
			const float current = a_ref->GetReferenceRuntimeData().refScale;
			const float toPlaced = placed != placedScales.end() && current > 0.0f ? placed->second / current : 1.0f;
			entry = { root, root->local.scale * toPlaced, root->local.translate.z, 1.0f };
			ApplySize(a_ref, entry, size);
		} else if (entry.size != size && (!a_enabled || !IsInView(a_ref, root))) {
			ApplySize(a_ref, entry, size);
		}
		seen.insert(id);
		hidden += entry.size <= 0.0f ? 1u : 0u;
		shrunk += entry.size > 0.0f && entry.size < 1.0f ? 1u : 0u;
		return RE::BSContainer::ForEachResult::kContinue;
	});

	std::erase_if(tracked, [&](const auto& a_entry) { return !seen.contains(a_entry.first); });
	managedCount = a_enabled ? static_cast<std::uint32_t>(tracked.size()) : 0u;
	hiddenCount = hidden;
	shrunkCount = shrunk;
}

#undef I18N_KEY_PREFIX
