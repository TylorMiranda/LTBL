#include "PhysicalAsh.h"

#include "Deferred.h"
#include "Features/ScreenSpacePhysicalParticles/Actors/ActorCoatings.h"
#include "Features/ScreenSpacePhysicalParticles/PhysicalSnow/PhysicalSnow.h"
#include "Features/ScreenSpacePhysicalParticles/PhysicalSnow/SnowfallRate.h"
#include "Features/ScreenSpacePhysicalParticles/ScreenSpacePhysicalParticles.h"
#include "Globals.h"
#include "GpuPass.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/DebugSection.h"
#include "Utils/Form.h"
#include "Utils/Game.h"
#include "Utils/MathUtils.h"
#include "Utils/StringUtils.h"
#include "Utils/UI.h"
#include "Utils/WorldCamera.h"

#include <algorithm>
#include <array>
#include <cmath>

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	PhysicalAsh::Settings,
	enabled,
	solstheimOnly,
	coatCharacters,
	ashSkyAshfall,
	ashSkyStrength,
	density,
	fallSpeedMeters,
	windInfluence,
	flutterStrength,
	flutterFrequency,
	flakeVariation,
	minimumSize,
	maximumSize,
	lifetime,
	groundFade,
	waterFade,
	opacity,
	brightness,
	tone,
	coatingDuration,
	coatingBrightness,
	spawnRadiusMeters,
	spawnHeightMeters,
	maximumParticles)

using namespace ScreenSpacePhysicalParticles::Core;

namespace
{
	using PrecipitationData = RE::BGSShaderParticleGeometryData;

	// Snow-typed precipitation slower than this is ash, spores or dust rather than snow (matches Physical Snow).
	constexpr float kMaximumAshGravityVelocity = 60.0F;
	// Precipitation density of a full ash storm; lighter ash weathers scale emission down from it.
	constexpr float kAshStormParticleDensity = 6.0F;
	constexpr float kMinimumIntensity = 0.15F;
	constexpr float kMaximumIntensity = 2.0F;
	constexpr std::string_view kSolstheimWorldspace = "DLC2SolstheimWorld";
	constexpr std::string_view kDragonborn = "Dragonborn.esm";
	// DLC02VolcanicAshStorm01: the only vanilla weather with ash precipitation (DLC02AshParticlesLite).
	constexpr RE::FormID kVolcanicAshStorm = 0x032336;
	struct AshSkyWeather
	{
		RE::FormID id;
		float strength;
	};
	// Vanilla ash-sky weathers carry no precipitation; Physical Ash gives them light ashfall, half as much on the tundra.
	constexpr std::array kAshSkyWeathers{
		AshSkyWeather{ 0x018471, 1.0F },  // DLC02VolcanicAsh01
		AshSkyWeather{ 0x031AC0, 1.0F },  // DLC02VolcanicAsh02
		AshSkyWeather{ 0x0374B8, 1.0F },  // DLC02VolcanicAsh01_A
		AshSkyWeather{ 0x0374B9, 1.0F },  // DLC02VolcanicAsh02_A
		AshSkyWeather{ 0x01D760, 0.5F },  // DLC02VolcanicAshTundra01
		AshSkyWeather{ 0x0374BA, 0.5F },  // DLC02VolcanicAshTundra01_A
	};

	constexpr float kLaunchAngleDegrees = 12.0F;
	constexpr float kSectorMarginRadians = 0.52F;
	constexpr float kSectorBackground = 0.25F;
	constexpr float kPlayerMarginMeters = 3.0F;
	constexpr float kMinimumInnerMeters = 4.0F;
	constexpr float kSectorUpdateRadians = 0.035F;
	constexpr float kFallbackHalfFovRadians = 0.8F;
	constexpr float kCollisionSurfaceOffsetUnits = 0.10F;
	constexpr float kRestFallSpeedUnits = 4.0F;
	constexpr float kRestWindInfluence = 0.06F;
	constexpr std::uint32_t kEmitterSeed = 0xA5F1A5U;
	constexpr std::uint32_t kEmitterPriority = 45U;
	constexpr std::uint32_t kSnowCoatingPayload = 1U;

	struct Limits
	{
		float minimum, maximum;
	};
	constexpr Limits kDensity{ 0.0F, 20.0F }, kFallSpeed{ 0.1F, 4.0F }, kWind{ 0.0F, 3.0F }, kFlutter{ 0.0F, 3.0F },
		kFlutterFrequency{ 0.1F, 4.0F }, kVariation{ 0.0F, 0.8F }, kSize{ 0.1F, 6.0F }, kLifetime{ 2.0F, 60.0F },
		kGroundFade{ 0.2F, 120.0F }, kWaterFade{ 0.1F, 30.0F }, kUnit{ 0.0F, 1.0F }, kBrightness{ 0.0F, 3.0F },
		kTone{ 0.02F, 0.8F }, kCoatingDuration{ 0.0F, 300.0F }, kCoatingBrightness{ 0.0F, 1.0F }, kRadius{ 4.0F, 30.0F },
		kHeight{ 2.0F, 20.0F };
	constexpr std::uint32_t kMinimumParticles = 1024U, kMaximumParticles = 262144U;

	float Clamp(float a_value, Limits a_limits) { return Util::ClampFinite(a_value, a_limits.minimum, a_limits.maximum, a_limits.minimum); }

	bool SnowTyped(RE::TESWeather* a_weather)
	{
		const auto type = Util::GetPrecipitationSetting(a_weather, PrecipitationData::DataID::kParticleType);
		return type && type->i == static_cast<unsigned>(PrecipitationData::ParticleType::kSnow);
	}

	bool InSolstheim(const RE::TESObjectCELL* a_cell)
	{
		const auto* worldspace = a_cell ? a_cell->GetRuntimeData().worldSpace : nullptr;
		const char* editorID = worldspace ? worldspace->GetFormEditorID() : nullptr;
		return editorID && Util::IEquals(editorID, kSolstheimWorldspace);
	}

	struct AshTechnique
	{
		static constexpr std::uint32_t kSnowRenderPass = 0x5C000069;
		static bool thunk(RE::BSShader* shader, std::uint32_t technique)
		{
			if (technique == kSnowRenderPass && globals::features::physicalAsh.SuppressNativeAsh())
				return false;
			return func(shader, technique);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

class PhysicalAsh::Renderer final : public IParticleRenderer
{
public:
	explicit Renderer(PhysicalAsh& a_owner) noexcept :
		owner(a_owner) {}

	void SetupResources() override { owner.SetupGraphics(); }
	void ClearShaderCache() override { owner.ClearShaderCache(); }
	[[nodiscard]] bool IsReady() const noexcept override { return owner.RendererReady(); }
	void Prepare(const ParticleRenderContext&) override {}
	void Draw(const ParticleRenderContext& a_context) override { owner.Draw(a_context); }

private:
	PhysicalAsh& owner;
};

PhysicalAsh::PhysicalAsh() = default;
PhysicalAsh::~PhysicalAsh() = default;

std::pair<std::string, std::vector<std::string>> PhysicalAsh::GetFeatureSummary()
{
	return {
		T("feature.physical_ash.description", "Replaces Solstheim's falling ash with drifting flakes that follow the wind, settle on the ground and dust characters."),
		{ T("feature.physical_ash.key_feature_1", "Follows the ash weather: light ashfall to full ash storms"),
			T("feature.physical_ash.key_feature_2", "Light flakes flutter and ride the wind, then settle and fade"),
			T("feature.physical_ash.key_feature_3", "Ash that lands on people and creatures leaves a grey coating") }
	};
}

bool PhysicalAsh::HasAshTexture(RE::TESWeather* a_weather)
{
	auto* precipitation = a_weather ? a_weather->precipitationData : nullptr;
	if (!precipitation)
		return false;
	const auto& texture = globals::game::isVR ? precipitation->GetVRRuntimeData().particleTexture : precipitation->GetRuntimeData().particleTexture;
	const char* path = texture.textureName.c_str();
	return path && Util::IContains(path, "ash");
}

void PhysicalAsh::ResolveDragonbornWeathers()
{
	dragonbornResolved = true;
	auto* dataHandler = RE::TESDataHandler::GetSingleton();
	if (!dataHandler)
		return;
	if (auto* storm = dataHandler->LookupForm<RE::TESWeather>(kVolcanicAshStorm, kDragonborn))
		vanillaAshPrecipitation = storm->precipitationData;
	for (const auto& entry : kAshSkyWeathers)
		if (auto* weather = dataHandler->LookupForm<RE::TESWeather>(entry.id, kDragonborn))
			ashSkyWeathers.emplace_back(weather, entry.strength);
	logger::info("[PhysicalAsh] Dragonborn ash storm precipitation {}, {} ash-sky weathers", vanillaAshPrecipitation ? "found" : "missing", ashSkyWeathers.size());
}

float PhysicalAsh::AshIntensity(RE::TESWeather* a_weather, bool a_inSolstheim)
{
	if (!a_weather)
		return 0.0F;
	if (!dragonbornResolved)
		ResolveDragonbornWeathers();
	if (SnowTyped(a_weather)) {
		const auto gravity = Util::GetPrecipitationSetting(a_weather, PrecipitationData::DataID::kGravityVelocity);
		const bool ash = HasAshTexture(a_weather) ||
		                 (vanillaAshPrecipitation && a_weather->precipitationData == vanillaAshPrecipitation) ||
		                 (a_inSolstheim && gravity && gravity->f < kMaximumAshGravityVelocity);
		if (ash) {
			const auto density = Util::GetPrecipitationSetting(a_weather, PrecipitationData::DataID::kParticleDensity);
			const float scale = density && std::isfinite(density->f) && density->f > 0.0F ? density->f / kAshStormParticleDensity : 1.0F;
			return std::clamp(scale, kMinimumIntensity, kMaximumIntensity);
		}
	}
	if (!settings.ashSkyAshfall || a_weather->precipitationData)
		return 0.0F;
	const auto found = std::ranges::find(ashSkyWeathers, a_weather, &std::pair<RE::TESWeather*, float>::first);
	return found != ashSkyWeathers.end() ? found->second * settings.ashSkyStrength : 0.0F;
}

void PhysicalAsh::PostPostLoad()
{
	stl::write_vfunc<0x2, AshTechnique>(RE::VTABLE_BSParticleShader[0]);
}

void PhysicalAsh::SetupResources()
{
	if (!globals::features::screenSpacePhysicalParticles.loaded) {
		loaded = false;
		failedLoadedMessage = T("feature.physical_ash.physical_particles_required", "Physical Ash requires Physical Particles");
		logger::error("[PhysicalAsh] Physical Particles is not loaded");
		return;
	}
	SetupRuntime();
	ParticleRuntime::GetSingleton().AddObserver(this);
}

void PhysicalAsh::SetupRuntime()
{
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!renderer)
		renderer = std::make_unique<Renderer>(*this);
	ownerFeature = runtime.RegisterFeature("PhysicalAsh");
	RenderClassDesc desc{};
	desc.name = "Physical Ash";
	desc.stage = ParticleRenderStage::kPostComposite;
	desc.drawOrder = 330U;
	desc.cullRadiusScale = 8.0F;
	desc.cullingFlags = static_cast<std::uint32_t>(RenderCullFlags::kFrustum);
	desc.drawProfilerName = "PhysicalAsh::ParticleRender";
	renderClass = runtime.RegisterRenderer("PhysicalAsh.Flake", desc, renderer.get());
	ConfigureRuntime();
	SetupGraphics();
	logger::info("[PhysicalAsh] registered: owner={:08X}, renderClass={}, template={}", ownerFeature, renderClass, particleTemplate);
}

void PhysicalAsh::ConfigureRuntime()
{
	configured = false;
	if (ownerFeature == kInvalidRoute || renderClass == kInvalidRoute)
		return;
	auto& runtime = ParticleRuntime::GetSingleton();
	static_cast<void>(runtime.SetFeatureLiveParticleBudget(ownerFeature, settings.maximumParticles));
	static_cast<void>(runtime.SetRendererEnabled(renderClass, settings.enabled));

	const auto solidQueries = static_cast<std::uint32_t>(CollisionQueryPolicy::kRadialDepth) |
	                          static_cast<std::uint32_t>(CollisionQueryPolicy::kSolidHeightField) |
	                          static_cast<std::uint32_t>(CollisionQueryPolicy::kWaterHeightField);

	SimulationProfileGPU rest{};
	rest.fallSpeed = kRestFallSpeedUnits;
	rest.windInfluence = kRestWindInfluence;
	rest.surfaceOffset = kCollisionSurfaceOffsetUnits;
	rest.collisionMask = static_cast<std::uint32_t>(CollisionChannel::kWorldSolid) | static_cast<std::uint32_t>(CollisionChannel::kWater);
	rest.queryPolicy = solidQueries;
	rest.simulationClass = static_cast<std::uint32_t>(SimulationClass::kWorldWater);
	restProfile = runtime.RegisterSimulationProfile("PhysicalAsh.Rest", rest);
	if (restProfile == kInvalidRoute)
		return;
	CollisionRuleGPU lie{};
	lie.response = static_cast<std::uint32_t>(CollisionResponse::kSlide);
	lie.restitutionOverride = 0.0F;
	lie.frictionOverride = 1.0F;
	lie.collisionRadiusScale = 0.0F;
	runtime.SetCollisionRule(restProfile, CollisionChannel::kWorldSolid, lie);
	runtime.SetCollisionRule(restProfile, CollisionChannel::kWater, lie);

	SimulationProfileGPU flight{};
	flight.fallSpeed = settings.fallSpeedMeters * Util::Units::METERS_TO_GAME_UNIT;
	flight.windInfluence = settings.windInfluence;
	flight.flutterStrength = settings.flutterStrength;
	flight.flutterFrequency = settings.flutterFrequency;
	flight.aerodynamicVariation = settings.flakeVariation;
	flight.surfaceOffset = kCollisionSurfaceOffsetUnits;
	flight.collisionMask = rest.collisionMask | static_cast<std::uint32_t>(CollisionChannel::kPlayer) |
	                       static_cast<std::uint32_t>(CollisionChannel::kVegetation);
	flight.queryPolicy = solidQueries | static_cast<std::uint32_t>(CollisionQueryPolicy::kOverheadHeightField) |
	                     static_cast<std::uint32_t>(CollisionQueryPolicy::kActorCapsules);
	flight.simulationClass = static_cast<std::uint32_t>(SimulationClass::kWorldWater);
	flightProfile = runtime.RegisterSimulationProfile("PhysicalAsh.Flight", flight);
	if (flightProfile == kInvalidRoute)
		return;

	CollisionRuleGPU land = lie;
	land.nextSimulationProfileID = restProfile;
	land.flags = static_cast<std::uint32_t>(CollisionRuleFlags::kResetAge);
	land.nextLifetimeOverride = settings.groundFade;
	runtime.SetCollisionRule(flightProfile, CollisionChannel::kWorldSolid, land);
	land.nextLifetimeOverride = settings.waterFade;
	runtime.SetCollisionRule(flightProfile, CollisionChannel::kWater, land);

	CollisionRuleGPU actorRule{};
	if (settings.coatCharacters) {
		actorRule.response = static_cast<std::uint32_t>(CollisionResponse::kEmitEventAndKill);
		actorRule.eventRoute = ScreenSpacePhysicalParticles::ActorCoatings::GetSingleton().Register().index;
		actorRule.eventPayloadID = kSnowCoatingPayload;
		actorRule.flags = static_cast<std::uint32_t>(CollisionRuleFlags::kBounceUnpaintable);
	} else {
		actorRule.response = static_cast<std::uint32_t>(CollisionResponse::kBounce);
	}
	actorRule.restitutionOverride = 0.1F;
	actorRule.frictionOverride = 0.3F;
	runtime.SetCollisionRule(flightProfile, CollisionChannel::kPlayer, actorRule);

	ParticleTemplateGPU particle{};
	particle.simulationProfile = flightProfile;
	particle.renderClass = renderClass;
	particle.lifecyclePhase = static_cast<std::uint32_t>(LifecyclePhase::kDynamic);
	particle.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
	particleTemplate = runtime.RegisterParticleTemplate("PhysicalAsh.Flake", particle);
	if (particleTemplate == kInvalidRoute)
		return;

	const float fallSpeed = settings.fallSpeedMeters * Util::Units::METERS_TO_GAME_UNIT;
	EmissionProfileGPU emission{};
	emission.initialSpeed = { { fallSpeed, fallSpeed }, static_cast<std::uint32_t>(DistributionType::kConstant), 1.0F };
	emission.horizontalAngleDegrees = { { -kLaunchAngleDegrees, kLaunchAngleDegrees }, static_cast<std::uint32_t>(DistributionType::kNormal), 1.0F };
	emission.verticalAngleDegrees = emission.horizontalAngleDegrees;
	emission.lifetime = { { settings.lifetime, settings.lifetime }, static_cast<std::uint32_t>(DistributionType::kConstant), 1.0F };
	emission.radius = { { std::min(settings.minimumSize, settings.maximumSize), std::max(settings.minimumSize, settings.maximumSize) },
		static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	emission.opacity = { { 1.0F, 1.0F }, static_cast<std::uint32_t>(DistributionType::kConstant), 1.0F };
	emission.spawnShape = static_cast<std::uint32_t>(EmitterShape::kViewSector);
	emission.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
	emission.trajectoryPolicy = static_cast<std::uint32_t>(EmissionTrajectoryPolicy::kBoundedIndependent);
	emissionProfile = runtime.RegisterEmissionProfile("PhysicalAsh.Fall", emission);
	configured = emissionProfile != kInvalidRoute;
	emitterDirty = true;
}

void PhysicalAsh::SetupGraphics()
{
	auto* device = globals::d3d::device;
	if (graphicsFailed || !device || !ParticleRuntime::GetSingleton().Ready())
		return;
	try {
		if (!renderCB)
			renderCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<RenderCB>(), "PhysicalAsh::RenderCB");
		if (!blendState) {
			D3D11_BLEND_DESC blendDesc{};
			auto& target = blendDesc.RenderTarget[0];
			target.BlendEnable = true;
			target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
			target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
			target.BlendOp = D3D11_BLEND_OP_ADD;
			target.SrcBlendAlpha = D3D11_BLEND_ONE;
			target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
			target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			DX::ThrowIfFailed(device->CreateBlendState(&blendDesc, blendState.put()));
			Util::SetResourceName(blendState.get(), "PhysicalAsh::BlendState");
		}
		if (!depthState) {
			D3D11_DEPTH_STENCIL_DESC depthDesc{};
			depthDesc.DepthEnable = true;
			depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, depthState.put()));
			Util::SetResourceName(depthState.get(), "PhysicalAsh::DepthState");
		}
		if (!rasterizerState) {
			D3D11_RASTERIZER_DESC rasterDesc{};
			rasterDesc.FillMode = D3D11_FILL_SOLID;
			rasterDesc.CullMode = D3D11_CULL_NONE;
			rasterDesc.DepthClipEnable = true;
			DX::ThrowIfFailed(device->CreateRasterizerState(&rasterDesc, rasterizerState.put()));
			Util::SetResourceName(rasterizerState.get(), "PhysicalAsh::RasterizerState");
		}
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::game::isVR)
			defines.emplace_back("VR", "");
		if (!vertexShader) {
			auto vsDefines = defines;
			vsDefines.emplace_back("VSHADER", "");
			vertexShader.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalAsh\\PhysicalAsh.hlsl", vsDefines, "vs_5_0", "VSMain")));
		}
		if (!pixelShader) {
			auto psDefines = defines;
			psDefines.emplace_back("PSHADER", "");
			pixelShader.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalAsh\\PhysicalAsh.hlsl", psDefines, "ps_5_0", "PSMain")));
		}
		graphicsFailed = !RendererReady();
		if (graphicsFailed)
			logger::error("[PhysicalAsh] renderer resources are incomplete; ash stays hidden until shaders reload");
	} catch (const std::exception& error) {
		graphicsFailed = true;
		logger::error("[PhysicalAsh] renderer setup failed: {}", error.what());
	}
}

bool PhysicalAsh::RendererReady() const noexcept
{
	return settings.enabled && renderCB && vertexShader && pixelShader && blendState && depthState && rasterizerState;
}

void PhysicalAsh::Draw(const ParticleRenderContext& a_context)
{
	CS_GPU_PASS("PhysicalAsh::Draw");
	auto* renderer3D = globals::game::renderer;
	if (!RendererReady() || !a_context.context || !renderer3D || !globals::deferred)
		return;
	auto* context = a_context.context;
	const auto mainTarget = globals::deferred->forwardRenderTargets[0];
	auto& targets = renderer3D->GetRuntimeData().renderTargets;
	auto& depth = renderer3D->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
	ID3D11RenderTargetView* rtv = Util::AsReal(targets[mainTarget].RTV);
	ID3D11DepthStencilView* dsv = Util::AsReal(depth.readOnlyViews[0] ? depth.readOnlyViews[0] : depth.views[0]);
	if (!rtv)
		return;
	context->OMSetRenderTargets(1, &rtv, dsv);
	const auto resolution = Util::ConvertToDynamic(globals::state->screenSize, true);
	const D3D11_VIEWPORT viewport{ 0.0F, 0.0F, resolution.x, resolution.y, 0.0F, 1.0F };
	context->RSSetViewports(1, &viewport);
	context->RSSetState(rasterizerState.get());
	context->OMSetBlendState(blendState.get(), nullptr, 0xFFFFFFFFU);
	context->OMSetDepthStencilState(depthState.get(), 0);
	ID3D11Buffer* nullVertexBuffer{};
	UINT stride{};
	UINT offset{};
	context->IASetInputLayout(nullptr);
	context->IASetVertexBuffers(0, 1, &nullVertexBuffer, &stride, &offset);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	RenderCB constants{};
	constants.visibleSegmentBase = a_context.visibleSegmentBase;
	constants.particleCapacity = a_context.particleCapacity;
	constants.sceneGammaTarget = a_context.sceneGammaTarget ? 1U : 0U;
	constants.time = globals::state->timer;
	constants.opacity = settings.opacity;
	constants.brightness = settings.brightness;
	constants.tone = settings.tone;
	renderCB->Update(constants);
	ID3D11Buffer* constantBuffer = renderCB->CB();
	context->VSSetConstantBuffers(0, 1, &constantBuffer);
	context->PSSetConstantBuffers(0, 1, &constantBuffer);
	context->VSSetConstantBuffers(12, 1, &a_context.gamePerFrameConstants);
	context->PSSetConstantBuffers(12, 1, &a_context.gamePerFrameConstants);
	if (a_context.stereoConstants) {
		context->VSSetConstantBuffers(13, 1, &a_context.stereoConstants);
		context->PSSetConstantBuffers(13, 1, &a_context.stereoConstants);
	}
	ID3D11Buffer* lighting[]{
		globals::state->sharedDataCB ? globals::state->sharedDataCB->CB() : nullptr,
		globals::state->featureDataCB ? globals::state->featureDataCB->CB() : nullptr
	};
	context->PSSetConstantBuffers(5, 2, lighting);
	ID3D11ShaderResourceView* srvs[]{ a_context.positionAge, a_context.velocityLifetime, a_context.appearance,
		a_context.metadata, a_context.contactData, a_context.visibleParticleIDs };
	context->VSSetShaderResources(0, static_cast<UINT>(std::size(srvs)), srvs);
	context->VSSetShader(vertexShader.get(), nullptr, 0);
	context->PSSetShader(pixelShader.get(), nullptr, 0);
	a_context.DrawInstancedIndirect();
	ID3D11ShaderResourceView* nullSRVs[std::size(srvs)]{};
	context->VSSetShaderResources(0, static_cast<UINT>(std::size(srvs)), nullSRVs);
}

void PhysicalAsh::UpdateWeather(bool a_inSolstheim)
{
	const auto* sky = globals::game::sky;
	currentWeather = sky ? sky->currentWeather : nullptr;
	previousWeather = sky ? sky->lastWeather : nullptr;
	weatherProgress = previousWeather ? Util::ClampFinite(sky->currentWeatherPct, 0.0F, 1.0F, 1.0F) : 1.0F;
	const bool allowed = a_inSolstheim || !settings.solstheimOnly;
	const auto strength = [&](RE::TESWeather* weather) {
		return allowed ? AshIntensity(weather, a_inSolstheim) : 0.0F;
	};
	const float next = std::lerp(strength(previousWeather), strength(currentWeather), weatherProgress);
	if (std::abs(next - intensity) > 0.01F || (next == 0.0F) != (intensity == 0.0F)) {
		intensity = next;
		emitterDirty = true;
	}
}

float PhysicalAsh::AshfallRate() const noexcept
{
	return ScreenSpacePhysicalParticles::SnowfallRate(settings.density * intensity, settings.spawnRadiusMeters,
		settings.spawnHeightMeters, viewSector.y, viewSector.z, viewSector.w);
}

void PhysicalAsh::StopAshfall(bool a_drain) noexcept
{
	auto& runtime = ParticleRuntime::GetSingleton();
	if (emitter.Valid())
		static_cast<void>(runtime.DestroyEmitter(emitter));
	emitter = {};
	emitterPlaced = false;
	emitterDirty = true;
	if (a_drain && ownerFeature != kInvalidRoute)
		static_cast<void>(runtime.RequestFeatureDrain(ownerFeature));
}

void PhysicalAsh::UpdateEmitter()
{
	const auto* player = globals::game::player;
	if (!player)
		return;
	const auto position = player->GetPosition();
	Util::WorldCameraData worldCamera{};
	const bool cameraValid = Util::GetWorldCameraData(worldCamera) && std::isfinite(worldCamera.eyes[0].posAdjust.x);
	const float2 camera = cameraValid ? float2{ worldCamera.eyes[0].posAdjust.x, worldCamera.eyes[0].posAdjust.y } : float2{ position.x, position.y };
	const float radius = settings.spawnRadiusMeters * Util::Units::METERS_TO_GAME_UNIT;
	const float3 center{ camera.x, camera.y, position.z + settings.spawnHeightMeters * Util::Units::METERS_TO_GAME_UNIT };

	const auto& viewProjection = worldCamera.eyes[0].viewProj;
	const float3 depthAxis{ viewProjection._41, viewProjection._42, viewProjection._43 };
	const float depthScale = depthAxis.Length();
	const bool perspective = cameraValid && depthScale > Util::kDivisionEpsilon && std::isfinite(depthScale);
	const float3 forward = perspective ? depthAxis / depthScale : float3{};
	const float xScale = perspective ? float3{ viewProjection._11, viewProjection._12, viewProjection._13 }.Length() / depthScale : 0.0F;
	const float halfFov = xScale > 0.0F && std::isfinite(xScale) ? std::atan(1.0F / xScale) : kFallbackHalfFovRadians;
	const float playerDistance = std::hypot(position.x - camera.x, position.y - camera.y);
	float4 sector{
		std::hypot(forward.x, forward.y) > Util::kMinimumHorizontalComponent ? std::atan2(forward.y, forward.x) : viewSector.x,
		std::lerp(std::min(halfFov + kSectorMarginRadians, RE::NI_PI), RE::NI_PI, std::clamp((std::abs(forward.z) - 0.5F) / 0.4F, 0.0F, 1.0F)),
		std::min(std::max(playerDistance + kPlayerMarginMeters * Util::Units::METERS_TO_GAME_UNIT, kMinimumInnerMeters * Util::Units::METERS_TO_GAME_UNIT) / radius, 1.0F),
		kSectorBackground
	};
	if (!std::isfinite(sector.x) || !std::isfinite(sector.y) || !std::isfinite(sector.z))
		sector = float4{ 0.0F, RE::NI_PI, 1.0F, 1.0F };
	const bool turned = std::abs(std::remainder(sector.x - viewSector.x, 2.0F * RE::NI_PI)) > kSectorUpdateRadians ||
	                    std::abs(sector.y - viewSector.y) > kSectorUpdateRadians;
	const bool moved = !emitterPlaced || center.x != emitterCenter.x || center.y != emitterCenter.y || center.z != emitterCenter.z;
	if (emitter.Valid() && !emitterDirty && !moved && !turned)
		return;
	viewSector = sector;

	EmitterDesc desc{};
	desc.origin = center;
	desc.forward = float3{ 0.0F, 0.0F, -1.0F };
	desc.right = float3{ 1.0F, 0.0F, 0.0F };
	desc.vertical = float3{ 0.0F, 1.0F, 0.0F };
	desc.seed = kEmitterSeed;
	desc.particleTemplate = particleTemplate;
	desc.emissionProfile = emissionProfile;
	desc.boundsMin = float3{ center.x - radius, center.y - radius, position.z };
	desc.boundsMax = float3{ center.x + radius, center.y + radius, center.z };
	desc.shapeParameters = viewSector;
	desc.particlesPerSecond = AshfallRate();
	desc.priority = kEmitterPriority;
	desc.ownerFeature = ownerFeature;
	desc.flags = static_cast<std::uint32_t>(EmitterFlags::kEnabled);
	auto& runtime = ParticleRuntime::GetSingleton();
	if (emitter.Valid() && !runtime.UpdateEmitter(emitter, desc))
		emitter = {};
	if (!emitter.Valid())
		emitter = runtime.CreateEmitter(desc);
	if (!emitter.Valid())
		return;
	emitterCenter = center;
	emitterPlaced = true;
	emitterDirty = false;
}

ScreenSpacePhysicalParticles::CoatingChannelState PhysicalAsh::CoatingState() const noexcept
{
	return {
		.enabled = loaded && settings.enabled && settings.coatCharacters,
		.lifetime = settings.coatingDuration,
		.depositScale = 2.0F,
		.roughness = 0.9F,
		.brightness = settings.coatingBrightness,
		.rainWash = kActorRainRinsePerSecond,
	};
}

void PhysicalAsh::UpdateCoatingProvider(bool a_active)
{
	const bool want = a_active && settings.coatCharacters;
	if (want == coatingProvider)
		return;
	coatingProvider = want;
	auto& coatings = ScreenSpacePhysicalParticles::ActorCoatings::GetSingleton();
	if (want)
		coatings.SetChannelProvider(ScreenSpacePhysicalParticles::CoatingChannel::kSnow, this);
	else
		coatings.SetChannelProvider(ScreenSpacePhysicalParticles::CoatingChannel::kSnow,
			globals::features::physicalSnow.loaded ? &globals::features::physicalSnow : nullptr);
}

void PhysicalAsh::EarlyPrepass()
{
	suppressNative.store(false, std::memory_order_release);
	if (!loaded || !globals::features::screenSpacePhysicalParticles.IsEnabled() || !settings.enabled) {
		if (configured || emitter.Valid())
			StopAshfall(true);
		UpdateCoatingProvider(false);
		return;
	}
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!runtime.Ready())
		return;
	if (resetPending.exchange(false, std::memory_order_acq_rel)) {
		StopAshfall(true);
		ConfigureRuntime();
	}
	if (!configured)
		ConfigureRuntime();
	if (!RendererReady())
		SetupGraphics();
	static_cast<void>(runtime.SetRendererEnabled(renderClass, settings.enabled));

	auto* player = globals::game::player;
	const auto* cell = player ? player->GetParentCell() : nullptr;
	if (!player || !cell || cell->IsInteriorCell()) {
		if (emitter.Valid())
			StopAshfall(cell && cell->IsInteriorCell());
		UpdateCoatingProvider(false);
		return;
	}
	const auto* worldspace = cell->GetRuntimeData().worldSpace;
	const auto worldspaceKey = worldspace ? worldspace->GetFormID() : (cell->GetFormID() | 0x80000000U);
	if (lastWorldspaceKey != 0U && worldspaceKey != lastWorldspaceKey)
		StopAshfall(true);
	lastWorldspaceKey = worldspaceKey;
	inSolstheim = InSolstheim(cell);
	UpdateWeather(inSolstheim);

	const bool ashing = configured && RendererReady() && intensity > 0.0F;
	if (ashing && settings.density > 0.0F)
		UpdateEmitter();
	else if (emitter.Valid())
		StopAshfall(false);
	UpdateCoatingProvider(ashing);
	suppressNative.store(ashing && (settings.density <= 0.0F || emitter.Valid()), std::memory_order_release);
}

void PhysicalAsh::OnRuntimeReset()
{
	suppressNative.store(false, std::memory_order_release);
	resetPending.store(true, std::memory_order_release);
	emitter = {};
	emitterPlaced = false;
}

void PhysicalAsh::ClearShaderCache()
{
	vertexShader = nullptr;
	pixelShader = nullptr;
	graphicsFailed = false;
}

#define I18N_KEY_PREFIX "feature.physical_ash."

void PhysicalAsh::DrawSettings()
{
	bool reconfigure = false;
	if (ImGui::Checkbox(T(TKEY("enabled"), "Enable Physical Ash"), &settings.enabled))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Replaces the game's falling ash with flakes that drift on the wind, settle and dust characters."));
	ImGui::Checkbox(T(TKEY("solstheim_only"), "Solstheim only"), &settings.solstheimOnly);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("solstheim_only_tooltip"), "Only replace ash on Solstheim. Turn off to also replace ash weathers that mods add elsewhere."));
	if (ImGui::Checkbox(T(TKEY("coat_characters"), "Dust characters"), &settings.coatCharacters))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("coat_characters_tooltip"), "Ash that lands on people and creatures leaves a grey coating that fades over time."));

	ImGui::Checkbox(T(TKEY("ash_sky_ashfall"), "Ashfall in ashen skies"), &settings.ashSkyAshfall);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ash_sky_ashfall_tooltip"), "Solstheim's grey ash-sky weathers have no falling ash in the base game; only the ash storm does. This adds light ashfall to them."));
	ImGui::SliderFloat(T(TKEY("ash_sky_strength"), "Ashen sky ashfall"), &settings.ashSkyStrength, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ash_sky_strength_tooltip"), "How heavy that light ashfall is compared with a full ash storm. The northern tundra gets half."));

	ImGui::SeparatorText(T(TKEY("fall"), "Ashfall"));
	ImGui::SliderFloat(T(TKEY("density"), "Density"), &settings.density, 0.0F, 20.0F, "%.2f flakes/m3/s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("density_tooltip"), "Flakes per cubic metre per second in a full ash storm. Lighter ash weathers scale it down."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("fall_speed"), "Fall speed"), &settings.fallSpeedMeters, 0.1F, 4.0F, "%.2f m/s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("fall_speed_tooltip"), "How fast ash sinks in still air. Ash is much lighter than snow."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("wind_influence"), "Wind influence"), &settings.windInfluence, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("wind_influence_tooltip"), "How strongly the wind carries the ash. Ash storms blow it sideways."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("flutter"), "Flutter"), &settings.flutterStrength, 0.0F, 3.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("flutter_tooltip"), "How much each flake wanders and tumbles as it falls. Zero falls straight."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("flutter_frequency"), "Flutter frequency"), &settings.flutterFrequency, 0.1F, 4.0F, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("flutter_frequency_tooltip"), "How quickly flakes wander back and forth."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("flake_variation"), "Flake variation"), &settings.flakeVariation, 0.0F, 0.8F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("flake_variation_tooltip"), "How much fall speed differs from flake to flake."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("minimum_size"), "Smallest flake"), &settings.minimumSize, 0.1F, 6.0F, "%.2f units", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("minimum_size_tooltip"), "Half-width of the smallest flake. 70 units is 1 metre."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("maximum_size"), "Largest flake"), &settings.maximumSize, 0.1F, 6.0F, "%.2f units", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("maximum_size_tooltip"), "Half-width of the largest flake. Each flake picks a size between the two."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("lifetime"), "Airborne lifetime"), &settings.lifetime, 2.0F, 60.0F, "%.0f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("lifetime_tooltip"), "Longest a flake stays in the air before it fades."));

	ImGui::SeparatorText(T(TKEY("landing"), "Landing"));
	reconfigure |= ImGui::SliderFloat(T(TKEY("ground_fade"), "Time on the ground"), &settings.groundFade, 0.2F, 120.0F, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ground_fade_tooltip"), "How long landed ash stays visible on the ground before fading."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("water_fade"), "Time on water"), &settings.waterFade, 0.1F, 30.0F, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("water_fade_tooltip"), "How long ash floats on water before it soaks through and disappears."));
	ImGui::SliderFloat(T(TKEY("coating_duration"), "Character dust duration"), &settings.coatingDuration, 0.0F, 300.0F, "%.0f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("coating_duration_tooltip"), "How long ash dust stays on characters. Zero keeps it until they enter water."));
	ImGui::SliderFloat(T(TKEY("coating_brightness"), "Character dust brightness"), &settings.coatingBrightness, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("coating_brightness_tooltip"), "How light the ash dust on characters is. Low values are dark grey."));

	ImGui::SeparatorText(T(TKEY("look"), "Look"));
	ImGui::SliderFloat(T(TKEY("opacity"), "Opacity"), &settings.opacity, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("opacity_tooltip"), "How solid the flakes look. Zero is invisible."));
	ImGui::SliderFloat(T(TKEY("tone"), "Ash colour"), &settings.tone, 0.02F, 0.8F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("tone_tooltip"), "Base shade of the ash, from near-black cinders to pale grey."));
	ImGui::SliderFloat(T(TKEY("brightness"), "Brightness"), &settings.brightness, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("brightness_tooltip"), "Multiplies the lit colour of the flakes."));

	ImGui::SeparatorText(T(TKEY("area"), "Area and budget"));
	ImGui::SliderFloat(T(TKEY("spawn_radius"), "Spawn radius"), &settings.spawnRadiusMeters, 4.0F, 30.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("spawn_radius_tooltip"), "Ash falls within this distance of the camera. Larger costs more."));
	ImGui::SliderFloat(T(TKEY("spawn_height"), "Spawn height"), &settings.spawnHeightMeters, 2.0F, 20.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("spawn_height_tooltip"), "How high above the player flakes start."));
	if (ImGui::SliderScalar(T(TKEY("maximum_particles"), "Maximum flakes"), ImGuiDataType_U32, &settings.maximumParticles, &kMinimumParticles, &kMaximumParticles, "%u", ImGuiSliderFlags_AlwaysClamp))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("maximum_particles_tooltip"), "Most ash flakes alive at once, airborne and landed."));

	if (reconfigure)
		ConfigureRuntime();
}

void PhysicalAsh::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;
	const auto describe = [&](RE::TESWeather* weather) {
		if (!weather)
			return std::string("none");
		const float ash = AshIntensity(weather, inSolstheim);
		return ash > 0.0F ? std::format("{} (ash {:.2f})", Util::GetFormFileKey(weather), ash) : std::format("{} (no ash)", Util::GetFormFileKey(weather));
	};
	ImGui::Text("Solstheim: %s", inSolstheim ? "yes" : "no");
	ImGui::TextWrapped("Current weather: %s", describe(currentWeather).c_str());
	if (weatherProgress < 1.0F)
		ImGui::TextWrapped("Outgoing weather: %s (%.0f%%)", describe(previousWeather).c_str(), (1.0F - weatherProgress) * 100.0F);
	ImGui::Text("Intensity: %.2f, flakes/s: %.0f", intensity, emitter.Valid() ? AshfallRate() : 0.0F);
	ImGui::Text("Game ash hidden: %s", SuppressNativeAsh() ? "yes" : "no");
}

#undef I18N_KEY_PREFIX

json PhysicalAsh::GetDiagnostics()
{
	return {
		{ "inSolstheim", inSolstheim },
		{ "currentWeather", currentWeather ? Util::GetFormFileKey(currentWeather) : std::string{} },
		{ "currentAsh", AshIntensity(currentWeather, inSolstheim) },
		{ "vanillaAshStormFound", vanillaAshPrecipitation != nullptr },
		{ "ashSkyWeathersFound", ashSkyWeathers.size() },
		{ "intensity", intensity },
		{ "emitterActive", emitter.Valid() },
		{ "flakesPerSecond", emitter.Valid() ? AshfallRate() : 0.0F },
		{ "nativeAshHidden", SuppressNativeAsh() },
	};
}

void PhysicalAsh::LoadSettings(json& a_json)
{
	settings = a_json;
	auto& s = settings;
	s.density = Clamp(s.density, kDensity);
	s.ashSkyStrength = Clamp(s.ashSkyStrength, kUnit);
	s.fallSpeedMeters = Clamp(s.fallSpeedMeters, kFallSpeed);
	s.windInfluence = Clamp(s.windInfluence, kWind);
	s.flutterStrength = Clamp(s.flutterStrength, kFlutter);
	s.flutterFrequency = Clamp(s.flutterFrequency, kFlutterFrequency);
	s.flakeVariation = Clamp(s.flakeVariation, kVariation);
	s.minimumSize = Clamp(s.minimumSize, kSize);
	s.maximumSize = Clamp(s.maximumSize, kSize);
	if (s.minimumSize > s.maximumSize)
		std::swap(s.minimumSize, s.maximumSize);
	s.lifetime = Clamp(s.lifetime, kLifetime);
	s.groundFade = Clamp(s.groundFade, kGroundFade);
	s.waterFade = Clamp(s.waterFade, kWaterFade);
	s.opacity = Clamp(s.opacity, kUnit);
	s.brightness = Clamp(s.brightness, kBrightness);
	s.tone = Clamp(s.tone, kTone);
	s.coatingDuration = Clamp(s.coatingDuration, kCoatingDuration);
	s.coatingBrightness = Clamp(s.coatingBrightness, kCoatingBrightness);
	s.spawnRadiusMeters = Clamp(s.spawnRadiusMeters, kRadius);
	s.spawnHeightMeters = Clamp(s.spawnHeightMeters, kHeight);
	s.maximumParticles = std::clamp(s.maximumParticles, kMinimumParticles, kMaximumParticles);
	if (ownerFeature != kInvalidRoute)
		ConfigureRuntime();
}

void PhysicalAsh::SaveSettings(json& a_json)
{
	a_json = settings;
}

void PhysicalAsh::RestoreDefaultSettings()
{
	settings = {};
	if (ownerFeature != kInvalidRoute)
		ConfigureRuntime();
}
