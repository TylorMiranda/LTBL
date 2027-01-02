#include "OceanWaves.h"

#include "Features/OceanWaves/OceanSeaState.h"
#include "Features/Wind/Wind.h"
#include "I18n/I18n.h"
#include "State.h"

#include <algorithm>
#include <cmath>

#define I18N_KEY_PREFIX "feature.ocean_waves."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	OceanWaves::Settings,
	SwellStrength,
	ChopStrength,
	TidalRange,
	FoamStrength)

namespace
{
	constexpr uint32_t kOceanSurfaceBit = 1u << 14;
	constexpr UINT kWaveDataRegister = 7;
	constexpr UINT kBathymetryRegister = 82;
	constexpr int kGridRowsPerFrame = 8;
	constexpr float kSeaLevelTolerance = 1.0f;
	constexpr float kMaxStrength = 2.0f;
	constexpr float kMaxTidalRange = 2.0f;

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

	if (seaActive)
		ImGui::Text("%s %.1f m, %.0f s; %s %+.2f", T(TKEY("status_swell"), "Swell:"), waveData.swellHeight, waveData.swellPeriod, T(TKEY("status_tide"), "tide:"), waveData.tide);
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
}

void OceanWaves::PostPostLoad()
{
	stl::write_vfunc<0x6, BSWaterShader_SetupGeometry>(RE::VTABLE_BSWaterShader[0]);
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
	const auto last = OceanSeaStateModel::FromWeather(ReadWeather(sky->lastWeather ? sky->lastWeather : sky->currentWeather, windSpeed));
	const auto sea = OceanSeaStateModel::Blend(last, current, sky->currentWeatherPct);

	const double days = calendar->GetDaysPassed();
	int phaseLength = 3;
	if (sky->currentClimate)
		phaseLength = std::max<int>(1, sky->currentClimate->timing.GetPhaseLength());
	const double cycle = std::fmod(days / phaseLength, 8.0) / 8.0;

	OceanWaveMath::OceanSeaState state;
	state.swellDirection = OceanSeaStateModel::SwellDirection(days);
	state.swellHeight = sea.swellHeight * settings.SwellStrength;
	state.swellPeriod = sea.swellPeriod;
	state.windDirection = WindDirection();
	state.chopHeight = sea.chopHeight * settings.ChopStrength;
	state.chopPeriod = sea.chopPeriod;
	state.tide = OceanSeaStateModel::TideLevel(days * 24.0, static_cast<float>(cycle));
	state.tideRange = settings.TidalRange;
	state.time = static_cast<float>(seconds);
	state.iceCover = 0.0f;
	publishedState.store(std::make_shared<const OceanWaveMath::OceanSeaState>(state), std::memory_order_release);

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
		publishedState.store(nullptr, std::memory_order_release);
		return;
	}
	if (gridWorldSpace != (globals::game::player ? globals::game::player->GetWorldspace() : nullptr))
		waveData.gridValid = 0.0f;
	waveDataCB->Update(waveData);
}

void OceanWaves::SetupWaterDraw(const RE::BSRenderPass* a_pass)
{
	auto& descriptor = globals::state->permutationData.ExtraFeatureDescriptor;
	descriptor &= ~kOceanSurfaceBit;
	if (!loaded || !seaActive || !a_pass || !a_pass->geometry)
		return;
	if (std::abs(a_pass->geometry->world.translate.z - seaLevel) > kSeaLevelTolerance)
		return;

	descriptor |= kOceanSurfaceBit;
	auto* context = globals::d3d::context;
	ID3D11Buffer* buffer = waveDataCB->CB();
	ID3D11ShaderResourceView* srv = bathymetryTexture->srv.get();
	context->PSSetConstantBuffers(kWaveDataRegister, 1, &buffer);
	context->PSSetShaderResources(kBathymetryRegister, 1, &srv);
}

bool OceanWaves::SampleSurface(float a_x, float a_y, OceanWaveMath::OceanWaveSample& o_sample) const
{
	const auto state = publishedState.load(std::memory_order_acquire);
	if (!state)
		return false;
	const auto grid = publishedGrid.load(std::memory_order_acquire);
	OceanWaveMath::OceanSite site;
	site.position = { a_x, a_y };
	site.depth = OceanBathymetry::kDeepUnits;
	if (grid)
		site = grid->Site(a_x, a_y);
	o_sample = OceanWaveMath::OW_Evaluate(*state, site);
	return true;
}
