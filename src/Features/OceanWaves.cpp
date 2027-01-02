#include "OceanWaves.h"

#include "Features/OceanWaves/OceanPhysics.h"
#include "Features/OceanWaves/OceanSeaState.h"
#include "Features/Wind/Wind.h"
#include "GpuPass.h"
#include "I18n/I18n.h"
#include "ShaderCache.h"
#include "State.h"
#include "TerrainHeightMap.h"
#include "Utils/ActorUtils.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

// Seasonal sea ice lives on its own branch; once both are in, its ice calms the waves.
#if __has_include("Features/LTBL/SeaIce.h")
#	include "Features/LTBL/SeaIce.h"
#	define OCEAN_WAVES_SEA_ICE 1
#endif

#define I18N_KEY_PREFIX "feature.ocean_waves."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	OceanWaves::Settings,
	SwellStrength,
	ChopStrength,
	TidalRange,
	FoamStrength,
	Geometry,
	SwimmersBob,
	SurfPush,
	FloatingObjects,
	WetSand,
	Lakes)

namespace
{
	constexpr uint32_t kOceanSurfaceBit = 1u << 14;
	constexpr uint32_t kLakeSurfaceBit = 1u << 15;
	// Skyrim's lakes are far smaller than the lakes they stand for; waves grow as if over this much more open water.
	constexpr float kLakeFetchScale = 3.0f;
	constexpr UINT kLakeMapRegister = 84;
	constexpr UINT kLakeMapSampler = 15;
	constexpr float kLakeBakeInterval = 0.5f;
	constexpr float kCalmWindSpeed = 2.0f;
	constexpr float kStormWindSpeed = 20.0f;
	constexpr UINT kWaveDataRegister = 7;
	constexpr UINT kBathymetryRegister = 82;
	constexpr int kGridRowsPerFrame = 8;
	constexpr float kSeaLevelTolerance = 1.0f;
	constexpr float kMaxStrength = 2.0f;
	constexpr float kMaxTidalRange = 2.0f;
	constexpr UINT kFrameBufferRegister = 12;

	// Moving geometry. Loaded cells reach at least two cells (8192 units) from the camera, so the surface is
	// flat again well before the far LOD water takes over.
	constexpr std::array<float, 4> kGeometrySpacing{ 0.0f, 128.0f, 96.0f, 64.0f };
	constexpr float kGeometryFadeStart = 5000.0f;
	constexpr float kGeometryFadeEnd = 7000.0f;
	constexpr float kMaxTessellation = 64.0f;

	constexpr float kWetSandFadeMetres = 0.3f;
	constexpr float kIceSearchRadius = 6144.0f;
	constexpr float kIceScanInterval = 2.0f;
	constexpr float kIceResponse = 10.0f;

	// Physics.
	constexpr float kMaxDeltaTime = 0.1f;
	constexpr float kSwimmerReach = 8192.0f;
	constexpr float kFloaterReach = 3072.0f;
	constexpr size_t kMaxFloaters = 32;
	constexpr uint32_t kFloaterScanFrames = 30;
	constexpr float kMaxFloaterMass = 60.0f;
	constexpr float kMaxFloaterRadius = 128.0f;
	constexpr float kSurfaceSpeedStep = 0.05f;

	REX::W32::D3D11_PRIMITIVE_TOPOLOGY& ShadowStateTopology()
	{
		auto* shadowState = globals::game::shadowState;
		return globals::game::isVR ? shadowState->GetVRRuntimeData().topology : shadowState->GetRuntimeData().topology;
	}

	bool IsDynamicMotion(RE::hkpMotion::MotionType a_type)
	{
		switch (a_type) {
		case RE::hkpMotion::MotionType::kDynamic:
		case RE::hkpMotion::MotionType::kSphereInertia:
		case RE::hkpMotion::MotionType::kBoxInertia:
		case RE::hkpMotion::MotionType::kThinBoxInertia:
			return true;
		default:
			return false;
		}
	}

	/** The node that carries an actor's skeleton under its root; moving it moves the whole body. */
	RE::NiAVObject* FindSkeletonHolder(RE::NiAVObject* a_root)
	{
		auto rootNode = a_root ? a_root->AsNode() : nullptr;
		if (!rootNode)
			return nullptr;
		static const RE::BSFixedString skeletonHolder{ "NPC" };
		for (const auto& child : rootNode->GetChildren()) {
			if (child && child->AsNode() && child->name == skeletonHolder)
				return child.get();
		}
		return nullptr;
	}

	/** Splits a "NAME NAME=VALUE " defines string into owned pairs. */
	std::vector<std::pair<std::string, std::string>> ParseDefines(const std::string& a_defines)
	{
		std::vector<std::pair<std::string, std::string>> out;
		std::istringstream stream(a_defines);
		std::string token;
		while (stream >> token) {
			const auto equals = token.find('=');
			if (equals == std::string::npos)
				out.emplace_back(token, std::string{});
			else
				out.emplace_back(token.substr(0, equals), token.substr(equals + 1));
		}
		return out;
	}

	OceanSeaStateModel::WeatherInput ReadWeather(const RE::TESWeather* a_weather, float a_windSpeed)
	{
		OceanSeaStateModel::WeatherInput input;
		input.windSpeed = a_windSpeed;
		if (!a_weather)
			return input;
		const auto& flags = a_weather->data.flags;
		using Flag = RE::TESWeather::WeatherDataFlag;
		input.pleasant = flags.any(Flag::kPleasant);
		input.cloudy = flags.any(Flag::kCloudy);
		input.rainy = flags.any(Flag::kRainy);
		input.snow = flags.any(Flag::kSnow);
		return input;
	}

	struct BSWaterShader_SetupGeometry
	{
		static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
		{
			func(a_shader, a_pass, a_renderFlags);
			globals::features::oceanWaves.SetupWaterDraw(a_pass);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct BSWaterShader_RestoreGeometry
	{
		static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
		{
			globals::features::oceanWaves.RestoreWaterDraw();
			func(a_shader, a_pass, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct Main_Update
	{
		static void thunk()
		{
			func();
			auto& oceanWaves = globals::features::oceanWaves;
			if (oceanWaves.loaded)
				oceanWaves.UpdatePhysics();
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void OceanWaves::DrawSettings()
{
	ImGui::SliderFloat(T(TKEY("swell_strength"), "Swell"), &settings.SwellStrength, 0.0f, kMaxStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("swell_strength_tooltip"), "Height of the swell rolling in from the open sea. The weather sets how big it is; this scales it."));
	ImGui::SliderFloat(T(TKEY("chop_strength"), "Wind waves"), &settings.ChopStrength, 0.0f, kMaxStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("chop_strength_tooltip"), "Short choppy waves and whitecaps raised by the wind out at sea. They fade near the shore."));
	ImGui::SliderFloat(T(TKEY("tidal_range"), "Tidal range (metres)"), &settings.TidalRange, 0.0f, kMaxTidalRange, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("tidal_range_tooltip"), "How far the tide moves the surf. Masser and Secunda each raise two tides a day; when they line up the tides are strongest. The water level itself never changes."));
	ImGui::SliderFloat(T(TKEY("foam_strength"), "Foam"), &settings.FoamStrength, 0.0f, kMaxStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("foam_strength_tooltip"), "Foam on breaking waves, whitecaps and the swash running up the beach."));

	const char* geometryNames[] = { T(TKEY("geometry_off"), "Flat"), T(TKEY("geometry_low"), "Low"), T(TKEY("geometry_medium"), "Medium"), T(TKEY("geometry_high"), "High") };
	ImGui::Combo(T(TKEY("geometry"), "Moving surface"), &settings.Geometry, geometryNames, IM_ARRAYSIZE(geometryNames));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("geometry_tooltip"), "Moves the sea surface itself near you, not just its shading. Higher settings use more triangles; Medium suits most cards. Flat keeps the old flat water. Not used in VR."));
	ImGui::Checkbox(T(TKEY("swimmers_bob"), "Swimmers bob"), &settings.SwimmersBob);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("swimmers_bob_tooltip"), "Swimmers in the sea rise and fall with the waves."));
	ImGui::SliderFloat(T(TKEY("surf_push"), "Surf push"), &settings.SurfPush, 0.0f, kMaxStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("surf_push_tooltip"), "How hard breaking waves carry swimmers towards the beach."));
	ImGui::Checkbox(T(TKEY("floating_objects"), "Floating objects ride the waves"), &settings.FloatingObjects);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("floating_objects_tooltip"), "Small loose objects floating in the sea rise and fall with the waves and drift in with the surf."));
	ImGui::Checkbox(T(TKEY("lakes"), "Waves on large lakes"), &settings.Lakes);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("lakes_tooltip"), "Large lakes get small wind waves that grow with the wind and the open water upwind, and the same look near and far as the sea. Rivers and ponds keep their own water."));
	ImGui::Checkbox(T(TKEY("wet_sand"), "Wet sand"), &settings.WetSand);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("wet_sand_tooltip"), "The swash leaves a band of wet sand up the beach that follows the tide. Needs Wetness Effects."));

	if (seaActive)
		ImGui::Text("%s %.1f m, %.0f s; %s %+.2f; %s %.0f%%", T(TKEY("status_swell"), "Swell:"), waveData.swellHeight, waveData.swellPeriod, T(TKEY("status_tide"), "tide:"), waveData.tide, T(TKEY("status_ice"), "ice:"), waveData.iceCover * 100.0f);
	else
		ImGui::TextDisabled("%s", T(TKEY("status_no_sea"), "No sea here."));
}

void OceanWaves::LoadSettings(json& o_json)
{
	settings = o_json;
	settings.SwellStrength = std::clamp(settings.SwellStrength, 0.0f, kMaxStrength);
	settings.ChopStrength = std::clamp(settings.ChopStrength, 0.0f, kMaxStrength);
	settings.TidalRange = std::clamp(settings.TidalRange, 0.0f, kMaxTidalRange);
	settings.FoamStrength = std::clamp(settings.FoamStrength, 0.0f, kMaxStrength);
	settings.Geometry = std::clamp(settings.Geometry, 0, static_cast<int>(GeometryQuality::kHigh));
	settings.SurfPush = std::clamp(settings.SurfPush, 0.0f, kMaxStrength);
}

void OceanWaves::SaveSettings(json& o_json) { o_json = settings; }
void OceanWaves::RestoreDefaultSettings() { settings = {}; }

void OceanWaves::SetupResources()
{
	waveDataCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<WaveData>(), "OceanWaves::WaveData");

	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = OceanBathymetry::kGridSize;
	desc.Height = OceanBathymetry::kGridSize;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R32_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	bathymetryTexture = std::make_unique<Texture2D>(desc, "OceanWaves::Bathymetry");

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Format = desc.Format;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MipLevels = 1;
	bathymetryTexture->CreateSRV(srvDesc);

	D3D11_TEXTURE2D_DESC lakeDesc = desc;
	lakeDesc.Width = OceanLakeMap::kSize;
	lakeDesc.Height = OceanLakeMap::kSize;
	lakeDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
	lakeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	D3D11_SHADER_RESOURCE_VIEW_DESC lakeSrv{};
	lakeSrv.Format = lakeDesc.Format;
	lakeSrv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	lakeSrv.Texture2D.MipLevels = 1;
	D3D11_UNORDERED_ACCESS_VIEW_DESC lakeUav{};
	lakeUav.Format = lakeDesc.Format;
	lakeUav.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
	lakeMapRaw = std::make_unique<Texture2D>(lakeDesc, "OceanWaves::LakeMapRaw");
	lakeMapRaw->CreateSRV(lakeSrv);
	lakeMapRaw->CreateUAV(lakeUav);
	lakeMap = std::make_unique<Texture2D>(lakeDesc, "OceanWaves::LakeMap");
	lakeMap->CreateSRV(lakeSrv);
	lakeMap->CreateUAV(lakeUav);

	lakePlaneBuffer = std::make_unique<StructuredBuffer>(StructuredBufferDesc<OceanLakeMap::Plane>(OceanLakeMap::kMaxPlanes, false, true), static_cast<UINT>(OceanLakeMap::kMaxPlanes), "OceanWaves::LakePlanes");
	lakePlaneBuffer->CreateSRV();
	lakeMapCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<LakeMapData>(), "OceanWaves::LakeMapData");

	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	DX::ThrowIfFailed(globals::d3d::device->CreateSamplerState(&samplerDesc, lakeMapSampler.put()));
	Util::SetResourceName(lakeMapSampler.get(), "OceanWaves::LakeMapSampler");

	lakeBakeCS.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\OceanWaves\\LakeMapCS.hlsl", {}, "cs_5_0", "main")));
	lakeDilateCS.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\OceanWaves\\LakeMapCS.hlsl", {}, "cs_5_0", "DilateMain")));
	if (!lakeBakeCS || !lakeDilateCS)
		logger::error("[OceanWaves] Lake map shaders failed to compile; lakes keep their own water");
}

void OceanWaves::PostPostLoad()
{
	stl::write_vfunc<0x6, BSWaterShader_SetupGeometry>(RE::VTABLE_BSWaterShader[0]);
	stl::write_vfunc<0x7, BSWaterShader_RestoreGeometry>(RE::VTABLE_BSWaterShader[0]);
	constexpr std::size_t kTrampolineHeadroom = 14;
	if (SKSE::GetTrampoline().free_size() >= kTrampolineHeadroom)
		stl::write_thunk_call<Main_Update>(Util::MainUpdateCallSite());
	else
		logger::warn("[OceanWaves] Trampoline has {} bytes free; swimmers and floating objects will not follow the waves", SKSE::GetTrampoline().free_size());
}

OceanWaveMath::float2 OceanWaves::WindDirection() const
{
	float angle = globals::game::sky ? globals::game::sky->windAngle : 0.0f;
	if (const auto& wind = globals::features::wind; wind.loaded) {
		float2 direction;
		float speed;
		if (wind.GetPublishedAmbientWind(direction, speed) && (direction.x != 0.0f || direction.y != 0.0f))
			angle = std::atan2(direction.y, direction.x);
	}
	return { std::cos(angle), std::sin(angle) };
}

void OceanWaves::UpdateSeaState()
{
	auto* sky = globals::game::sky;
	auto* calendar = globals::game::calendar;
	auto* player = globals::game::player;
	auto* cell = player ? player->GetParentCell() : nullptr;
	auto* worldSpace = player ? player->GetWorldspace() : nullptr;

	seaActive = sky && calendar && cell && worldSpace && cell->IsExteriorCell();
	if (!seaActive)
		return;
	seaLevel = worldSpace->GetDefaultWaterHeight();

	const float previousSeconds = static_cast<float>(seconds);
	if (globals::game::deltaTime)
		seconds += std::clamp(*globals::game::deltaTime, 0.0f, 0.25f);

	float windSpeed = std::clamp(sky->windSpeed, 0.0f, 1.0f);
	if (const auto& wind = globals::features::wind; wind.loaded) {
		float2 direction;
		float speed;
		if (wind.GetPublishedAmbientWind(direction, speed))
			windSpeed = std::clamp(speed, 0.0f, 1.0f);
	}

	const auto current = OceanSeaStateModel::FromWeather(ReadWeather(sky->currentWeather, windSpeed));
	const auto previous = OceanSeaStateModel::FromWeather(ReadWeather(sky->lastWeather ? sky->lastWeather : sky->currentWeather, windSpeed));
	const auto sea = OceanSeaStateModel::Blend(previous, current, sky->currentWeatherPct);

	const double days = calendar->GetDaysPassed();
	int phaseLength = 3;
	if (sky->currentClimate)
		phaseLength = std::max<int>(1, sky->currentClimate->timing.GetPhaseLength());
	const float cycle = static_cast<float>(std::fmod(days / phaseLength, 8.0) / 8.0);

	UpdateIceCover();

	OceanWaveMath::OceanSeaState state;
	state.swellDirection = OceanSeaStateModel::SwellDirection(days);
	state.swellHeight = sea.swellHeight * settings.SwellStrength;
	state.swellPeriod = sea.swellPeriod;
	state.windDirection = WindDirection();
	state.chopHeight = sea.chopHeight * settings.ChopStrength;
	state.chopPeriod = sea.chopPeriod;
	state.tide = OceanSeaStateModel::TideLevel(days * 24.0, cycle);
	state.tideRange = settings.TidalRange;
	state.time = static_cast<float>(seconds);
	state.iceCover = iceCover;
	state.windSpeed = kCalmWindSpeed + (kStormWindSpeed - kCalmWindSpeed) * windSpeed;

	const bool geometry = !globals::game::isVR && settings.Geometry > 0;
	OceanWaveMath::OceanGeometry shape;
	shape.baseSpacing = geometry ? kGeometrySpacing[static_cast<size_t>(std::clamp(settings.Geometry, 0, 3))] : 0.0f;
	shape.fadeStart = kGeometryFadeStart;
	shape.fadeEnd = kGeometryFadeEnd;

	const auto eye = Util::GetEyePosition(0);
	auto published = std::make_shared<Published>();
	published->state = state;
	published->geometry = shape;
	published->camera = { eye.x, eye.y, eye.z };
	published->seaLevel = seaLevel;
	publishedSea.store(std::move(published), std::memory_order_release);

	const float wetSandTop = OceanSeaStateModel::WetSandTop(state, days * 24.0, cycle) * OceanWaveMath::OW_UNITS_PER_METRE;
	commonData.seaLevel = seaLevel;
	commonData.wetSandTop = wetSandTop;
	commonData.wetSandFade = kWetSandFadeMetres * OceanWaveMath::OW_UNITS_PER_METRE;
	commonData.enabled = settings.WetSand ? 1u : 0u;

	waveData.swellDirection[0] = state.swellDirection.x;
	waveData.swellDirection[1] = state.swellDirection.y;
	waveData.swellHeight = state.swellHeight;
	waveData.swellPeriod = state.swellPeriod;
	waveData.windDirection[0] = state.windDirection.x;
	waveData.windDirection[1] = state.windDirection.y;
	waveData.chopHeight = state.chopHeight;
	waveData.chopPeriod = state.chopPeriod;
	waveData.tide = state.tide;
	waveData.tideRange = state.tideRange;
	waveData.time = state.time;
	waveData.iceCover = state.iceCover;
	waveData.foamStrength = settings.FoamStrength;
	waveData.previousTime = previousSeconds;
	waveData.wetSandTop = wetSandTop;
	waveData.geometrySpacing = shape.baseSpacing;
	waveData.geometryFadeStart = shape.fadeStart;
	waveData.geometryFadeEnd = shape.fadeEnd;
	waveData.maxTessellation = kMaxTessellation;
	waveData.windSpeed = state.windSpeed;
	waveData.seaLevel = seaLevel;
	waveData.lakeFetchScale = kLakeFetchScale;
	UpdateHeightMap();
}

void OceanWaves::UpdateHeightMap()
{
	auto* heightMap = globals::terrainHeightMap;
	auto* texture = heightMap ? heightMap->GetTexture() : nullptr;
	if (!heightMap || !texture || !heightMap->GetSRV() || !heightMap->IsReady()) {
		waveData.heightMapValid = 0.0f;
		return;
	}
	const auto scale = heightMap->GetScale();
	const auto offset = heightMap->GetOffset();
	const auto range = heightMap->GetPosRange();
	waveData.heightMapValid = 1.0f;
	waveData.heightMapScale[0] = scale.x;
	waveData.heightMapScale[1] = scale.y;
	waveData.heightMapOffset[0] = offset.x;
	waveData.heightMapOffset[1] = offset.y;
	waveData.heightMapRange[0] = range.x;
	waveData.heightMapRange[1] = range.y;
	waveData.heightMapSize[0] = static_cast<float>(texture->desc.Width);
	waveData.heightMapSize[1] = static_cast<float>(texture->desc.Height);
}

void OceanWaves::NoteLakePlane(const RE::BSGeometry* a_geometry)
{
	const auto& bound = a_geometry->worldBound;
	OceanLakeMap::Plane plane;
	plane.x = bound.radius > 0.0f ? bound.center.x : a_geometry->world.translate.x;
	plane.y = bound.radius > 0.0f ? bound.center.y : a_geometry->world.translate.y;
	plane.radius = std::max(bound.radius, 1.0f);
	plane.level = bound.radius > 0.0f ? bound.center.z : a_geometry->world.translate.z;
	if (OceanLakeMap::Overlaps(plane, lakeOrigin[0], lakeOrigin[1]) && lakePlanes.Add(plane))
		lakeMapDirty = true;
}

void OceanWaves::UpdateLakeMap()
{
	waveData.lakeMapOrigin[0] = lakeOrigin[0];
	waveData.lakeMapOrigin[1] = lakeOrigin[1];
	waveData.lakeMapTexelSize = OceanLakeMap::kTexelSize;
	waveData.lakeMapSize = lakeMapBaked ? static_cast<float>(OceanLakeMap::kSize) : 0.0f;

	auto* player = globals::game::player;
	auto* worldSpace = player ? player->GetWorldspace() : nullptr;
	if (!settings.Lakes || !lakeBakeCS || !lakeDilateCS || !worldSpace)
		return;

	// Start over in a new worldspace; move the window when the player leaves its middle.
	const auto position = player->GetPosition();
	if (worldSpace != lakeWorldSpace) {
		lakeWorldSpace = worldSpace;
		lakePlanes.Clear();
		OceanLakeMap::OriginFor(position.x, position.y, lakeOrigin[0], lakeOrigin[1]);
		lakeMapBaked = false;
		lakeMapDirty = true;
	} else if (OceanLakeMap::NeedsRecentre(lakeOrigin[0], lakeOrigin[1], position.x, position.y)) {
		OceanLakeMap::OriginFor(position.x, position.y, lakeOrigin[0], lakeOrigin[1]);
		lakePlanes.Prune(lakeOrigin[0], lakeOrigin[1]);
		lakeMapDirty = true;
	}

	// The seabed and shores it reads, and the wind it measures fetch along.
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	if (grid.get() != bakedGrid || waveData.heightMapValid != bakedHeightMapValid)
		lakeMapDirty = true;
	const float windCos = waveData.windDirection[0] * bakedWind[0] + waveData.windDirection[1] * bakedWind[1];
	if (windCos < OceanLakeMap::kWindTurnCos)
		lakeMapDirty = true;

	const float deltaTime = globals::game::deltaTime ? std::clamp(*globals::game::deltaTime, 0.0f, 0.25f) : 0.0f;
	lakeBakeCooldown = std::max(lakeBakeCooldown - deltaTime, 0.0f);
	if (!lakeMapDirty || lakeBakeCooldown > 0.0f || lakePlanes.Size() == 0)
		return;
	lakeMapDirty = false;
	lakeBakeCooldown = kLakeBakeInterval;
	bakedGrid = grid.get();
	bakedHeightMapValid = waveData.heightMapValid;
	bakedWind[0] = waveData.windDirection[0];
	bakedWind[1] = waveData.windDirection[1];

	std::vector<OceanLakeMap::Plane> planes(OceanLakeMap::kMaxPlanes);
	const auto known = lakePlanes.List();
	std::copy(known.begin(), known.end(), planes.begin());
	lakePlaneBuffer->Update(planes.data(), planes.size() * sizeof(OceanLakeMap::Plane));

	LakeMapData data{};
	data.origin[0] = lakeOrigin[0];
	data.origin[1] = lakeOrigin[1];
	data.texelSize = OceanLakeMap::kTexelSize;
	data.size = OceanLakeMap::kSize;
	data.planeCount = static_cast<uint32_t>(known.size());
	lakeMapCB->Update(data);
	// The bake reads the wave constants for the grid, heightmap and wind, so they must be current.
	waveDataCB->Update(waveData);

	CS_GPU_PASS("OceanWaves::LakeMap");
	auto* context = globals::d3d::context;
	const UINT groups = (OceanLakeMap::kSize + 7) / 8;
	ID3D11Buffer* buffers[1] = { lakeMapCB->CB() };
	ID3D11Buffer* waveBuffer = waveDataCB->CB();
	ID3D11ShaderResourceView* terrain[2] = { bathymetryTexture->srv.get(), waveData.heightMapValid > 0.0f && globals::terrainHeightMap ? globals::terrainHeightMap->GetSRV() : nullptr };
	ID3D11ShaderResourceView* planesView = lakePlaneBuffer->SRV();
	context->CSSetConstantBuffers(0, 1, buffers);
	context->CSSetConstantBuffers(kWaveDataRegister, 1, &waveBuffer);
	context->CSSetShaderResources(kBathymetryRegister, 2, terrain);

	context->CSSetShaderResources(0, 1, &planesView);
	ID3D11UnorderedAccessView* rawUav = lakeMapRaw->uav.get();
	context->CSSetUnorderedAccessViews(0, 1, &rawUav, nullptr);
	context->CSSetShader(lakeBakeCS.get(), nullptr, 0);
	context->Dispatch(groups, groups, 1);

	ID3D11UnorderedAccessView* nullUav = nullptr;
	context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
	ID3D11ShaderResourceView* rawView = lakeMapRaw->srv.get();
	context->CSSetShaderResources(1, 1, &rawView);
	ID3D11UnorderedAccessView* finalUav = lakeMap->uav.get();
	context->CSSetUnorderedAccessViews(0, 1, &finalUav, nullptr);
	context->CSSetShader(lakeDilateCS.get(), nullptr, 0);
	context->Dispatch(groups, groups, 1);

	ID3D11ShaderResourceView* nullViews[2] = { nullptr, nullptr };
	ID3D11Buffer* nullBuffer = nullptr;
	context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
	context->CSSetShaderResources(0, 2, nullViews);
	context->CSSetShaderResources(kBathymetryRegister, 2, nullViews);
	context->CSSetConstantBuffers(0, 1, &nullBuffer);
	context->CSSetConstantBuffers(kWaveDataRegister, 1, &nullBuffer);
	context->CSSetShader(nullptr, nullptr, 0);

	lakeMapBaked = true;
	waveData.lakeMapSize = static_cast<float>(OceanLakeMap::kSize);
}

void OceanWaves::BindWaveResources(bool a_tessellation)
{
	auto* context = globals::d3d::context;
	ID3D11Buffer* buffer = waveDataCB->CB();
	// t82 the near bathymetry grid, t83 the worldspace heightmap.
	ID3D11ShaderResourceView* views[2] = { bathymetryTexture->srv.get(), nullptr };
	if (waveData.heightMapValid > 0.0f && globals::terrainHeightMap)
		views[1] = globals::terrainHeightMap->GetSRV();
	if (!a_tessellation) {
		context->PSSetConstantBuffers(kWaveDataRegister, 1, &buffer);
		context->PSSetShaderResources(kBathymetryRegister, 2, views);
		ID3D11ShaderResourceView* lakeView = lakeMapBaked ? lakeMap->srv.get() : nullptr;
		context->PSSetShaderResources(kLakeMapRegister, 1, &lakeView);
		// s15 belongs to other shaders between water draws; keep theirs and give it back afterwards.
		if (!samplerBound) {
			context->PSGetSamplers(kLakeMapSampler, 1, &savedSampler);
			samplerBound = true;
		}
		ID3D11SamplerState* sampler = lakeMapSampler.get();
		context->PSSetSamplers(kLakeMapSampler, 1, &sampler);
		return;
	}
	context->HSSetConstantBuffers(kWaveDataRegister, 1, &buffer);
	context->DSSetConstantBuffers(kWaveDataRegister, 1, &buffer);
	context->DSSetShaderResources(kBathymetryRegister, 2, views);
}

void OceanWaves::UpdateIceCover()
{
	float target = 0.0f;
	const float deltaTime = globals::game::deltaTime ? std::clamp(*globals::game::deltaTime, 0.0f, 0.25f) : 0.0f;
#if defined(OCEAN_WAVES_SEA_ICE)
	const auto& seaIce = globals::features::ltblSeaIce;
	auto* player = globals::game::player;
	auto* tes = globals::game::tes;
	if (seaIce.loaded && seaIce.settings.Enabled && player && tes) {
		iceScanTimer -= deltaTime;
		if (iceScanTimer > 0.0f)
			return;
		iceScanTimer = kIceScanInterval;
		float summedRadiusSquared = 0.0f;
		tes->ForEachReferenceInRange(player, kIceSearchRadius, [&](RE::TESObjectREFR* a_ref) {
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base)
				return RE::BSContainer::ForEachResult::kContinue;
			auto found = iceBases.find(base);
			if (found == iceBases.end()) {
				auto* model = base->As<RE::TESModel>();
				const auto kind = model ? SeaIceMath::Classify(model->GetModel()) : SeaIceMath::IceKind::kNone;
				found = iceBases.emplace(base, kind != SeaIceMath::IceKind::kNone && kind != SeaIceMath::IceKind::kLakeFloe).first;
			}
			if (!found->second || a_ref->IsDisabled())
				return RE::BSContainer::ForEachResult::kContinue;
			auto* root = a_ref->Get3D();
			if (!root || root->GetAppCulled())
				return RE::BSContainer::ForEachResult::kContinue;
			const float radius = root->worldBound.radius;
			summedRadiusSquared += radius * radius;
			return RE::BSContainer::ForEachResult::kContinue;
		});
		target = OceanSeaStateModel::IceCover(summedRadiusSquared, kIceSearchRadius);
		iceCover = OceanPhysics::Approach(iceCover, target, kIceScanInterval, kIceResponse);
		return;
	}
#endif
	iceScanTimer = 0.0f;
	iceCover = OceanPhysics::Approach(iceCover, target, deltaTime, kIceResponse);
}

void OceanWaves::UpdateBathymetry()
{
	auto* player = globals::game::player;
	auto* tes = globals::game::tes;
	auto* worldSpace = player ? player->GetWorldspace() : nullptr;
	if (!seaActive || !tes || !worldSpace)
		return;

	const auto position = player->GetPosition();
	if (!build.active) {
		const auto grid = publishedGrid.load(std::memory_order_acquire);
		if (gridWorldSpace == worldSpace && grid && !OceanBathymetry::NeedsRecentre(*grid, position.x, position.y))
			return;
		build = {};
		build.active = true;
		build.worldSpace = worldSpace;
		build.seaLevel = seaLevel;
		OceanBathymetry::OriginFor(position.x, position.y, build.grid.originX, build.grid.originY);
		build.grid.depth.assign(static_cast<size_t>(OceanBathymetry::kGridSize) * OceanBathymetry::kGridSize, OceanBathymetry::kDeepUnits);
	}
	if (build.worldSpace != worldSpace) {
		build.active = false;
		return;
	}

	const int endRow = std::min(build.row + kGridRowsPerFrame, OceanBathymetry::kGridSize);
	for (; build.row < endRow; ++build.row) {
		const float y = build.grid.originY + build.row * OceanBathymetry::kGridSpacing;
		for (int x = 0; x < OceanBathymetry::kGridSize; ++x) {
			float land = 0.0f;
			const RE::NiPoint3 point{ build.grid.originX + x * OceanBathymetry::kGridSpacing, y, build.seaLevel };
			if (tes->GetLandHeight(point, land) && std::isfinite(land))
				build.grid.depth[static_cast<size_t>(build.row) * OceanBathymetry::kGridSize + x] = build.seaLevel - land;
		}
	}
	if (build.row < OceanBathymetry::kGridSize)
		return;

	globals::d3d::context->UpdateSubresource(bathymetryTexture->resource.get(), 0, nullptr, build.grid.depth.data(), OceanBathymetry::kGridSize * sizeof(float), 0);
	waveData.gridOrigin[0] = build.grid.originX;
	waveData.gridOrigin[1] = build.grid.originY;
	waveData.gridSpacing = OceanBathymetry::kGridSpacing;
	waveData.gridSize = static_cast<float>(OceanBathymetry::kGridSize);
	waveData.gridValid = 1.0f;
	gridWorldSpace = build.worldSpace;
	publishedGrid.store(std::make_shared<const OceanBathymetry::Grid>(std::move(build.grid)), std::memory_order_release);
	build = {};
}

void OceanWaves::Prepass()
{
	UpdateSeaState();
	UpdateBathymetry();
	if (!seaActive) {
		publishedSea.store(nullptr, std::memory_order_release);
		commonData = {};
		return;
	}
	if (gridWorldSpace != (globals::game::player ? globals::game::player->GetWorldspace() : nullptr))
		waveData.gridValid = 0.0f;
	UpdateLakeMap();
	waveDataCB->Update(waveData);
}

void OceanWaves::SetupWaterDraw(const RE::BSRenderPass* a_pass)
{
	auto& descriptor = globals::state->permutationData.ExtraFeatureDescriptor;
	descriptor &= ~(kOceanSurfaceBit | kLakeSurfaceBit);
	tessArmed = false;
	if (!loaded || !seaActive || !a_pass || !a_pass->geometry)
		return;

	// Sea water sits at the worldspace's water height. Any other exterior water may be a lake; the shader
	// measures how much open water surrounds it and leaves rivers and ponds alone.
	// Cell water carries its height in the transform; distant LOD water meshes may carry it in their vertices.
	const auto* geometry = a_pass->geometry;
	const bool sea = std::abs(geometry->world.translate.z - seaLevel) <= kSeaLevelTolerance ||
	                 (geometry->worldBound.radius > 0.0f && std::abs(geometry->worldBound.center.z - seaLevel) <= kSeaLevelTolerance);
	if (!sea && !settings.Lakes)
		return;
	if (!sea)
		NoteLakePlane(geometry);
	descriptor |= sea ? kOceanSurfaceBit : kLakeSurfaceBit;
	BindWaveResources(false);
	tessArmed = sea && waveData.geometrySpacing > 0.0f;
}

OceanWaves::TessShaders* OceanWaves::TessShadersFor()
{
	auto* shader = globals::state->currentShader;
	const auto key = SIE::ShaderCache::GetDefinesString(*shader, globals::state->modifiedVertexDescriptor);
	auto [found, inserted] = tessShaders.try_emplace(key);
	auto& entry = found->second;
	if (inserted) {
		entry.pending = std::async(std::launch::async, [defines = ParseDefines(key)]() {
			std::vector<std::pair<const char*, const char*>> macros;
			macros.reserve(defines.size());
			for (const auto& [name, value] : defines)
				macros.emplace_back(name.c_str(), value.empty() ? nullptr : value.c_str());
			auto hull = Util::CompileShaderBlob(L"Data\\Shaders\\OceanWaves\\OceanWaveTessHS.hlsl", macros, "hs_5_0");
			auto domain = Util::CompileShaderBlob(L"Data\\Shaders\\OceanWaves\\OceanWaveTessDS.hlsl", macros, "ds_5_0");
			return std::make_pair(std::move(hull), std::move(domain));
		});
		return nullptr;
	}
	if (entry.failed)
		return nullptr;
	if (entry.pending.valid()) {
		if (entry.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return nullptr;
		auto [hullBlob, domainBlob] = entry.pending.get();
		auto* device = globals::d3d::device;
		if (hullBlob && domainBlob &&
			SUCCEEDED(device->CreateHullShader(hullBlob->GetBufferPointer(), hullBlob->GetBufferSize(), nullptr, entry.hull.put())) &&
			SUCCEEDED(device->CreateDomainShader(domainBlob->GetBufferPointer(), domainBlob->GetBufferSize(), nullptr, entry.domain.put()))) {
			Util::SetResourceName(entry.hull.get(), "OceanWaves::Tessellation HS");
			Util::SetResourceName(entry.domain.get(), "OceanWaves::Tessellation DS");
		} else {
			entry.hull = nullptr;
			entry.domain = nullptr;
			entry.failed = true;
			logger::error("[OceanWaves] Wave geometry shaders failed to compile for water permutation {}; that water stays flat", key);
			return nullptr;
		}
	}
	return &entry;
}

void OceanWaves::OnDraw()
{
	if (!tessArmed || tessBound)
		return;
	tessArmed = false;
	auto* state = globals::state;
	if (!state->currentShader || state->currentShader->shaderType.get() != RE::BSShader::Type::Water)
		return;
	if (ShadowStateTopology() != REX::W32::D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)
		return;

	// Only our own water vertex shader's outputs match the hull shader's control points.
	auto* context = globals::d3d::context;
	ID3D11VertexShader* bound = nullptr;
	context->VSGetShader(&bound, nullptr, nullptr);
	if (bound)
		bound->Release();
	auto* replacement = globals::shaderCache->GetVertexShader(*state->currentShader, state->modifiedVertexDescriptor);
	if (!bound || !replacement || reinterpret_cast<ID3D11VertexShader*>(replacement->shader) != bound)
		return;

	auto* shaders = TessShadersFor();
	if (!shaders)
		return;

	ID3D11Buffer* frameBuffer = nullptr;
	context->VSGetConstantBuffers(kFrameBufferRegister, 1, &frameBuffer);
	BindWaveResources(true);
	context->DSSetConstantBuffers(kFrameBufferRegister, 1, &frameBuffer);
	if (frameBuffer)
		frameBuffer->Release();
	context->HSSetShader(shaders->hull.get(), nullptr, 0);
	context->DSSetShader(shaders->domain.get(), nullptr, 0);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
	tessBound = true;
}

void OceanWaves::RestoreWaterDraw()
{
	tessArmed = false;
	if (samplerBound) {
		globals::d3d::context->PSSetSamplers(kLakeMapSampler, 1, &savedSampler);
		if (savedSampler)
			savedSampler->Release();
		savedSampler = nullptr;
		samplerBound = false;
	}
	if (!tessBound)
		return;
	tessBound = false;
	auto* context = globals::d3d::context;
	ID3D11Buffer* nullBuffer = nullptr;
	ID3D11ShaderResourceView* nullViews[2] = { nullptr, nullptr };
	context->HSSetShader(nullptr, nullptr, 0);
	context->DSSetShader(nullptr, nullptr, 0);
	context->HSSetConstantBuffers(kWaveDataRegister, 1, &nullBuffer);
	context->DSSetConstantBuffers(kWaveDataRegister, 1, &nullBuffer);
	context->DSSetConstantBuffers(kFrameBufferRegister, 1, &nullBuffer);
	context->DSSetShaderResources(kBathymetryRegister, 2, nullViews);
	context->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(ShadowStateTopology()));
}

void OceanWaves::Reset()
{
	RestoreWaterDraw();
}

OceanWaves::CommonBufferData OceanWaves::GetCommonBufferData() const
{
	if (!loaded || !seaActive)
		return {};
	return commonData;
}

bool OceanWaves::SampleSurface(float a_x, float a_y, OceanWaveMath::OceanWaveSample& o_sample) const
{
	const auto sea = publishedSea.load(std::memory_order_acquire);
	if (!sea)
		return false;
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	OceanWaveMath::OceanSite site;
	site.position = { a_x, a_y };
	site.depth = OceanBathymetry::kDeepUnits;
	if (grid)
		site = grid->Site(a_x, a_y);
	o_sample = OceanWaveMath::OW_Evaluate(sea->state, site);
	return true;
}

OceanWaveMath::float3 OceanWaves::GeometryAt(const Published& a_sea, const OceanBathymetry::Grid* a_grid, float a_x, float a_y, float a_time) const
{
	OceanWaveMath::OceanSite site;
	site.position = { a_x, a_y };
	site.depth = OceanBathymetry::kDeepUnits;
	if (a_grid)
		site = a_grid->Site(a_x, a_y);
	auto state = a_sea.state;
	if (a_time >= 0.0f)
		state.time = a_time;
	const float dx = a_x - a_sea.camera.x;
	const float dy = a_y - a_sea.camera.y;
	const float dz = a_sea.seaLevel - a_sea.camera.z;
	return OceanWaveMath::OW_GeometryDisplacement(state, site, a_sea.geometry, std::sqrt(dx * dx + dy * dy + dz * dz));
}

bool OceanWaves::SampleGeometry(float a_x, float a_y, OceanWaveMath::float3& o_displacement, float a_time) const
{
	const auto sea = publishedSea.load(std::memory_order_acquire);
	if (!sea)
		return false;
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	o_displacement = GeometryAt(*sea, grid.get(), a_x, a_y, a_time);
	return true;
}

void OceanWaves::UpdatePhysics()
{
	if (clearPhysics.exchange(false, std::memory_order_acq_rel)) {
		RestoreBobs();
		floaters.clear();
	}
	const auto sea = publishedSea.load(std::memory_order_acquire);
	const bool paused = globals::game::ui && globals::game::ui->GameIsPaused();
	if (!sea || sea->geometry.baseSpacing <= 0.0f) {
		RestoreBobs();
		floaters.clear();
		return;
	}
	if (paused)
		return;
	const float deltaTime = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, kMaxDeltaTime);
	++physicsFrame;
	UpdateSwimmers(*sea, deltaTime);
	if (settings.FloatingObjects)
		UpdateFloatingObjects(*sea, deltaTime);
	else
		floaters.clear();
}

void OceanWaves::ApplyBob(RE::Actor* a_actor, Bob& a_bob, float a_offset)
{
	auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
	auto* node = FindSkeletonHolder(root);
	if (!node) {
		a_bob.active = false;
		return;
	}
	// Take off what we added last frame unless something else has rewritten the node since.
	const RE::NiPoint3 current = node->local.translate;
	const RE::NiPoint3 base = a_bob.active && current == a_bob.written ? current - a_bob.localOffset : current;
	RE::NiPoint3 offset;
	if (a_offset != 0.0f) {
		const auto& world = root->world;
		const float scale = world.scale > 1e-3f ? world.scale : 1.0f;
		offset = RE::NiPoint3(world.rotate.entry[2][0], world.rotate.entry[2][1], world.rotate.entry[2][2]) * (a_offset / scale);
	}
	node->local.translate = base + offset;
	a_bob.written = node->local.translate;
	a_bob.localOffset = offset;
	a_bob.active = a_offset != 0.0f;
}

void OceanWaves::RestoreBobs()
{
	for (auto& [id, bob] : bobs) {
		if (bob.active) {
			if (auto actor = bob.handle.get())
				ApplyBob(actor.get(), bob, 0.0f);
		}
	}
	bobs.clear();
}

void OceanWaves::UpdateSwimmers(const Published& a_sea, float a_deltaTime)
{
	auto* player = globals::game::player;
	if (!player)
		return;
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	std::vector<RE::ActorPtr> actors;
	if (auto handle = player->GetHandle().get())
		actors.push_back(handle);
	if (auto lists = RE::ProcessLists::GetSingleton()) {
		const auto anchor = player->GetPosition();
		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (actor && actor.get() != player && actor->Is3DLoaded() && anchor.GetDistance(actor->GetPosition()) < kSwimmerReach)
				actors.push_back(actor);
		}
	}

	const float havokScale = RE::bhkWorld::GetWorldScale();
	for (const auto& actor : actors) {
		auto* state = actor->AsActorState();
		const bool swimming = state && state->IsSwimming() && !actor->IsDead() && std::abs(actor->GetWaterHeight() - a_sea.seaLevel) < kSeaLevelTolerance;
		const RE::FormID id = actor->GetFormID();
		auto found = bobs.find(id);
		if (!swimming && found == bobs.end())
			continue;

		const auto position = actor->GetPosition();
		const auto displacement = GeometryAt(a_sea, grid.get(), position.x, position.y, -1.0f);
		if (found == bobs.end())
			found = bobs.emplace(id, Bob{ .handle = actor->GetHandle() }).first;
		auto& bob = found->second;
		bob.frame = physicsFrame;

		const float target = swimming && settings.SwimmersBob ? OceanPhysics::BobOffset(displacement.z) : 0.0f;
		bob.offset = OceanPhysics::Approach(bob.offset, target, a_deltaTime, OceanPhysics::kBobResponse);
		if (!swimming && std::abs(bob.offset) < 0.5f)
			bob.offset = 0.0f;
		ApplyBob(actor.get(), bob, bob.offset);

		if (!swimming || settings.SurfPush <= 0.0f || !grid)
			continue;
		const auto site = grid->Site(position.x, position.y);
		const auto wave = OceanWaveMath::OW_Evaluate(a_sea.state, site);
		const float surge = OceanPhysics::Surge(displacement.z, a_sea.state.swellHeight);
		const float speed = OceanPhysics::SurfPushSpeed(wave.breaking, a_sea.state.swellHeight, surge, settings.SurfPush);
		const float shoreLength = std::sqrt(site.shoreward.x * site.shoreward.x + site.shoreward.y * site.shoreward.y);
		if (speed <= 0.0f || shoreLength < 1e-3f)
			continue;
		const float vx = site.shoreward.x / shoreLength * speed * havokScale;
		const float vy = site.shoreward.y / shoreLength * speed * havokScale;
		actor->ApplyCurrent(a_deltaTime, RE::hkVector4{ vx, vy, 0.0f, 0.0f });
	}

	for (auto it = bobs.begin(); it != bobs.end();) {
		auto& bob = it->second;
		if (bob.frame == physicsFrame && (bob.active || bob.offset != 0.0f)) {
			++it;
			continue;
		}
		if (bob.active) {
			if (auto actor = bob.handle.get())
				ApplyBob(actor.get(), bob, 0.0f);
		}
		it = bobs.erase(it);
	}
}

void OceanWaves::UpdateFloatingObjects(const Published& a_sea, float a_deltaTime)
{
	auto* player = globals::game::player;
	auto* tes = globals::game::tes;
	if (!player || !tes || a_deltaTime <= 0.0f)
		return;

	if (floaterScanFrame == 0 || physicsFrame - floaterScanFrame >= kFloaterScanFrames) {
		floaterScanFrame = physicsFrame;
		const auto anchor = player->GetPosition();
		std::vector<std::pair<float, RE::ObjectRefHandle>> found;
		tes->ForEachReferenceInRange(player, kFloaterReach, [&](RE::TESObjectREFR* a_ref) {
			if (a_ref && !a_ref->As<RE::Actor>() && a_ref->Is3DLoaded() && !a_ref->IsDisabled() && !a_ref->IsMarkedForDeletion()) {
				const auto position = a_ref->GetPosition();
				if (std::abs(position.z - a_sea.seaLevel) < kMaxFloaterRadius * 2.0f)
					found.emplace_back(anchor.GetSquaredDistance(position), a_ref->CreateRefHandle());
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		std::sort(found.begin(), found.end(), [](const auto& a_lhs, const auto& a_rhs) { return a_lhs.first < a_rhs.first; });
		floaters.clear();
		for (const auto& entry : found) {
			if (floaters.size() >= kMaxFloaters)
				break;
			floaters.push_back(entry.second);
		}
	}

	// Without the seabed there is no telling a floating object from one lying on the beach.
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	if (!grid)
		return;
	const float scale = RE::bhkWorld::GetWorldScale();
	const float previousTime = std::max(a_sea.state.time - kSurfaceSpeedStep, 0.0f);
	for (const auto& handle : floaters) {
		auto ref = handle.get();
		auto* root = ref ? ref->Get3D() : nullptr;
		if (!root)
			continue;
		const auto& bound = root->worldBound;
		if (!(bound.radius > 0.1f) || bound.radius > kMaxFloaterRadius)
			continue;
		const auto site = grid->Site(bound.center.x, bound.center.y);
		if (site.depth < std::max(bound.radius, OceanPhysics::kMinFloatDepth))
			continue;

		const auto displacement = GeometryAt(a_sea, grid.get(), bound.center.x, bound.center.y, -1.0f);
		const float surfaceZ = a_sea.seaLevel + displacement.z;
		if (!OceanPhysics::IsAtSurface(bound.center.z, surfaceZ, bound.radius))
			continue;
		const auto before = GeometryAt(a_sea, grid.get(), bound.center.x, bound.center.y, previousTime);
		const float surfaceSpeed = (displacement.z - before.z) / std::max(a_sea.state.time - previousTime, 1e-3f);

		float drift[2] = { 0.0f, 0.0f };
		if (settings.SurfPush > 0.0f) {
			const auto wave = OceanWaveMath::OW_Evaluate(a_sea.state, site);
			const float surge = OceanPhysics::Surge(displacement.z, a_sea.state.swellHeight);
			const float speed = OceanPhysics::SurfPushSpeed(wave.breaking, a_sea.state.swellHeight, surge, settings.SurfPush) * OceanPhysics::kObjectDriftShare;
			const float shoreLength = std::sqrt(site.shoreward.x * site.shoreward.x + site.shoreward.y * site.shoreward.y);
			if (speed > 0.0f && shoreLength > 1e-3f) {
				drift[0] = site.shoreward.x / shoreLength * speed;
				drift[1] = site.shoreward.y / shoreLength * speed;
			}
		}

		Util::TraverseCollision(root, [&](RE::bhkNiCollisionObject* a_object) -> RE::BSVisit::BSVisitControl {
			auto rigid = a_object && a_object->body ? a_object->body->AsBhkRigidBody() : nullptr;
			auto body = rigid ? skyrim_cast<RE::hkpRigidBody*>(rigid->referencedObject.get()) : nullptr;
			if (!body || !IsDynamicMotion(body->motion.type.get()))
				return RE::BSVisit::BSVisitControl::kContinue;
			float inertia[4];
			_mm_storeu_ps(inertia, body->motion.inertiaAndMassInv.quad);
			if (inertia[3] <= 0.0f || 1.0f / inertia[3] > kMaxFloaterMass)
				return RE::BSVisit::BSVisitControl::kContinue;

			float linear[4];
			_mm_storeu_ps(linear, body->motion.linearVelocity.quad);
			const float vz = OceanPhysics::RideVelocity(linear[2] / scale, bound.center.z, surfaceZ, surfaceSpeed, a_deltaTime);
			const float blend = 1.0f - std::exp(-a_deltaTime * OceanPhysics::kRideResponse);
			const float vx = linear[0] / scale + (drift[0] - linear[0] / scale) * (drift[0] != 0.0f ? blend : 0.0f);
			const float vy = linear[1] / scale + (drift[1] - linear[1] / scale) * (drift[1] != 0.0f ? blend : 0.0f);
			rigid->SetLinearVelocity(RE::hkVector4{ vx * scale, vy * scale, vz * scale, 0.0f });
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}
}
