#include "PhysicalRain.h"

#include "Deferred.h"
#include "Features/ScreenSpacePhysicalParticles/PhysicalSnow/SnowfallRate.h"
#include "Features/ScreenSpacePhysicalParticles/ScreenSpacePhysicalParticles.h"
#include "Globals.h"
#include "GpuPass.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/DebugSection.h"
#include "Utils/Game.h"
#include "Utils/MathUtils.h"
#include "Utils/RainWeather.h"
#include "Utils/UI.h"
#include "Utils/WorldCamera.h"

#include <algorithm>
#include <cmath>

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	PhysicalRain::Settings,
	enabled,
	replaceGameRain,
	beading,
	runoff,
	density,
	windInfluence,
	streakSeconds,
	dropWidth,
	splashScale,
	beadLifetime,
	opacity,
	brightness,
	runoffRate,
	infiltrationMmPerHour,
	rippleStrength,
	stormSwell,
	spawnRadiusMeters,
	spawnHeightMeters,
	maximumParticles)

using namespace ScreenSpacePhysicalParticles::Core;
namespace RainPhys = PhysicalRainPhysics;

namespace
{
	constexpr float kSplashSeconds = 0.12F;
	constexpr float kSplashOnlyLifetime = kSplashSeconds + 0.02F;
	constexpr float kRivuletLifetime = 2.5F;
	constexpr float kBeadFriction = 0.45F;
	constexpr float kRivuletFriction = 0.15F;
	constexpr float kSurfaceDrag = 1.5F;
	constexpr float kRivuletDrag = 0.8F;
	constexpr float kSeepSpeedUnits = 12.0F;
	constexpr float kCollisionSurfaceOffsetUnits = 0.1F;
	constexpr float kLaunchAngleDegrees = 4.0F;
	constexpr float kAirborneMargin = 1.6F;

	constexpr float kSectorMarginRadians = 0.52F;
	constexpr float kSectorBackground = 0.25F;
	constexpr float kPlayerMarginMeters = 3.0F;
	constexpr float kMinimumInnerMeters = 4.0F;
	constexpr float kSectorUpdateRadians = 0.035F;
	constexpr float kFallbackHalfFovRadians = 0.8F;
	constexpr std::uint32_t kEmitterSeed = 0x7A1D0FU;
	constexpr std::uint32_t kEmitterPriority = 44U;
	constexpr std::uint32_t kStreamPriority = 40U;

	constexpr float kRunoffCellUnits = 128.0F;
	constexpr int kRunoffRecentreCells = 6;
	constexpr std::uint32_t kRunoffSamplesPerFrame = 160U;
	constexpr float kRunoffStepSeconds = 0.1F;
	constexpr float kRippleFlushSeconds = 0.5F;
	constexpr std::uint32_t kRipplesPerFlush = 24U;
	constexpr float kMinimumRippleLitres = 0.05F;
	constexpr float kMinimumStreamLitres = 0.01F;
	constexpr float kStreamsPerLitre = 120.0F;
	constexpr float kMaximumStreamRate = 40.0F;
	constexpr float kSecondsPerHour = 3600.0F;
	// Stylised rain rate: real millimetres per hour would take game-days to run off.
	constexpr float kRunoffTimeScale = 20.0F;

	struct Limits
	{
		float minimum, maximum;
	};
	constexpr Limits kDensity{ 0.0F, 40.0F }, kWind{ 0.0F, 2.0F }, kStreak{ 0.0F, 0.08F }, kWidth{ 0.05F, 2.0F },
		kSplash{ 0.0F, 3.0F }, kBead{ 0.2F, 6.0F }, kUnit{ 0.0F, 1.0F }, kBrightness{ 0.0F, 3.0F },
		kRunoffRate{ 0.0F, 4.0F }, kInfiltration{ 0.0F, 120.0F }, kRipple{ 0.0F, 3.0F }, kRadius{ 4.0F, 30.0F },
		kHeight{ 4.0F, 25.0F };
	constexpr std::uint32_t kMinimumParticles = 4096U, kMaximumParticles = 262144U;

	float Clamp(float a_value, Limits a_limits) { return Util::ClampFinite(a_value, a_limits.minimum, a_limits.maximum, a_limits.minimum); }

	float WaterHeightAt(const RE::NiPoint3& a_position)
	{
		auto* tes = globals::game::tes;
		auto* cell = tes ? tes->GetCell(a_position) : nullptr;
		if (!cell)
			return RainPhys::RunoffGrid::kNoHeight;
		const float height = tes->GetWaterHeight(a_position, cell);
		return std::isfinite(height) && height > -1.0e6F && height < 1.0e6F ? height : RainPhys::RunoffGrid::kNoHeight;
	}

	bool Thundering(RE::TESWeather* a_weather)
	{
		return a_weather && std::ranges::any_of(a_weather->sounds, [](const auto* sound) {
			return sound && sound->type.get() == RE::TESWeather::SoundType::kThunder;
		});
	}

	struct RainTechnique
	{
		static constexpr std::uint32_t kRainRenderPass = 0x5C00006A;
		static bool thunk(RE::BSShader* shader, std::uint32_t technique)
		{
			if (technique == kRainRenderPass && globals::features::physicalRain.SuppressNativeRain())
				return false;
			return func(shader, technique);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

class PhysicalRain::Renderer final : public IParticleRenderer
{
public:
	explicit Renderer(PhysicalRain& a_owner) noexcept :
		owner(a_owner) {}

	void SetupResources() override { owner.SetupGraphics(); }
	void ClearShaderCache() override { owner.ClearShaderCache(); }
	[[nodiscard]] bool IsReady() const noexcept override { return owner.RendererReady(); }
	void Prepare(const ParticleRenderContext&) override {}
	void Draw(const ParticleRenderContext& a_context) override { owner.Draw(a_context); }

private:
	PhysicalRain& owner;
};

PhysicalRain::PhysicalRain()
{
	flightProfiles.fill(kInvalidRoute);
	dropTemplates.fill(kInvalidRoute);
	fallProfiles.fill(kInvalidRoute);
}

PhysicalRain::~PhysicalRain() = default;

std::pair<std::string, std::vector<std::string>> PhysicalRain::GetFeatureSummary()
{
	return {
		T("feature.physical_rain.description", "Replaces the game's rain with falling drops that splash, bead, drip and run downhill into rivers and lakes."),
		{ T("feature.physical_rain.key_feature_1", "Drops of three sizes fall at their real speed and follow the wind and the weather"),
			T("feature.physical_rain.key_feature_2", "Drops splash where they land, bead up, run down slopes and drip off edges"),
			T("feature.physical_rain.key_feature_3", "Water gathers on the ground and runs downhill, rippling rivers and lakes where it flows in") }
	};
}

void PhysicalRain::PostPostLoad()
{
	stl::write_vfunc<0x2, RainTechnique>(RE::VTABLE_BSParticleShader[0]);
}

void PhysicalRain::SetupResources()
{
	if (!globals::features::screenSpacePhysicalParticles.loaded) {
		loaded = false;
		failedLoadedMessage = T("feature.physical_rain.physical_particles_required", "Physical Rain requires Physical Particles");
		logger::error("[PhysicalRain] Physical Particles is not loaded");
		return;
	}
	runoffGrid.Reset(kRunoffGridSize, kRunoffCellUnits);
	SetupRuntime();
	ParticleRuntime::GetSingleton().AddObserver(this);
}

void PhysicalRain::SetupRuntime()
{
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!renderer)
		renderer = std::make_unique<Renderer>(*this);
	ownerFeature = runtime.RegisterFeature("PhysicalRain");
	RenderClassDesc desc{};
	desc.name = "Physical Rain";
	desc.stage = ParticleRenderStage::kPostComposite;
	desc.drawOrder = 325U;
	desc.cullRadiusScale = 8.0F;
	desc.cullingFlags = static_cast<std::uint32_t>(RenderCullFlags::kFrustum);
	desc.drawProfilerName = "PhysicalRain::ParticleRender";
	renderClass = runtime.RegisterRenderer("PhysicalRain.Drop", desc, renderer.get());
	ConfigureRuntime();
	SetupGraphics();
	logger::info("[PhysicalRain] registered: owner={:08X}, renderClass={}, configured={}", ownerFeature, renderClass, configured);
}

float PhysicalRain::AirborneSeconds(RainPhys::DropSize a_size) const noexcept
{
	const float speed = std::max(RainPhys::TerminalVelocity(RainPhys::BandDiameter(a_size)), 0.5F);
	return std::clamp(settings.spawnHeightMeters * kAirborneMargin / speed, 0.5F, 20.0F);
}

void PhysicalRain::ConfigureRuntime()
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
	const auto solidMask = static_cast<std::uint32_t>(CollisionChannel::kWorldSolid) | static_cast<std::uint32_t>(CollisionChannel::kWater);
	const float gravity = RainPhys::kGravity * Util::Units::METERS_TO_GAME_UNIT;

	CollisionRuleGPU vanish{};
	vanish.response = static_cast<std::uint32_t>(CollisionResponse::kKill);
	vanish.collisionRadiusScale = 0.0F;

	SimulationProfileGPU surface{};
	surface.acceleration = float3{ 0.0F, 0.0F, -gravity };
	surface.drag = kSurfaceDrag;
	surface.surfaceOffset = kCollisionSurfaceOffsetUnits;
	surface.collisionMask = solidMask | static_cast<std::uint32_t>(CollisionChannel::kPlayer);
	surface.queryPolicy = solidQueries | static_cast<std::uint32_t>(CollisionQueryPolicy::kActorCapsules);
	surface.simulationClass = static_cast<std::uint32_t>(SimulationClass::kWorldWater);
	beadProfile = runtime.RegisterSimulationProfile("PhysicalRain.Bead", surface);
	surface.drag = kRivuletDrag;
	rivuletProfile = runtime.RegisterSimulationProfile("PhysicalRain.Rivulet", surface);
	if (beadProfile == kInvalidRoute || rivuletProfile == kInvalidRoute)
		return;

	CollisionRuleGPU run{};
	run.response = static_cast<std::uint32_t>(CollisionResponse::kSlide);
	run.restitutionOverride = 0.0F;
	run.collisionRadiusScale = 0.0F;
	run.frictionOverride = kBeadFriction;
	runtime.SetCollisionRule(beadProfile, CollisionChannel::kWorldSolid, run);
	runtime.SetCollisionRule(beadProfile, CollisionChannel::kWater, vanish);
	runtime.SetCollisionRule(beadProfile, CollisionChannel::kPlayer, vanish);
	run.frictionOverride = kRivuletFriction;
	runtime.SetCollisionRule(rivuletProfile, CollisionChannel::kWorldSolid, run);
	runtime.SetCollisionRule(rivuletProfile, CollisionChannel::kWater, vanish);
	runtime.SetCollisionRule(rivuletProfile, CollisionChannel::kPlayer, vanish);

	CollisionRuleGPU land = run;
	land.frictionOverride = kBeadFriction;
	land.nextSimulationProfileID = beadProfile;
	land.flags = static_cast<std::uint32_t>(CollisionRuleFlags::kResetAge);
	land.nextLifetimeOverride = settings.beading ? settings.beadLifetime : kSplashOnlyLifetime;

	const float rate = RainPhys::RainRateMmPerHour(intensity);
	shares = RainPhys::DropShares(rate);
	bool ok = true;
	for (std::uint32_t i = 0; i < RainPhys::kDropSizeCount; ++i) {
		const auto size = static_cast<RainPhys::DropSize>(i);
		const float fallSpeed = RainPhys::TerminalVelocity(RainPhys::BandDiameter(size)) * Util::Units::METERS_TO_GAME_UNIT;
		SimulationProfileGPU flight{};
		flight.fallSpeed = fallSpeed;
		flight.windInfluence = settings.windInfluence;
		flight.aerodynamicVariation = 0.1F;
		flight.surfaceOffset = kCollisionSurfaceOffsetUnits;
		flight.collisionMask = solidMask | static_cast<std::uint32_t>(CollisionChannel::kPlayer) |
		                       static_cast<std::uint32_t>(CollisionChannel::kVegetation);
		flight.queryPolicy = solidQueries | static_cast<std::uint32_t>(CollisionQueryPolicy::kOverheadHeightField) |
		                     static_cast<std::uint32_t>(CollisionQueryPolicy::kActorCapsules);
		flight.simulationClass = static_cast<std::uint32_t>(SimulationClass::kWorldWater);
		constexpr std::array<const char*, RainPhys::kDropSizeCount> kFlightKeys{ "PhysicalRain.FlightDrizzle", "PhysicalRain.FlightMedium", "PhysicalRain.FlightLarge" };
		flightProfiles[i] = runtime.RegisterSimulationProfile(kFlightKeys[i], flight);
		if (flightProfiles[i] == kInvalidRoute) {
			ok = false;
			continue;
		}
		runtime.SetCollisionRule(flightProfiles[i], CollisionChannel::kWorldSolid, land);
		runtime.SetCollisionRule(flightProfiles[i], CollisionChannel::kWater, vanish);
		runtime.SetCollisionRule(flightProfiles[i], CollisionChannel::kPlayer, vanish);

		ParticleTemplateGPU particle{};
		particle.simulationProfile = flightProfiles[i];
		particle.renderClass = renderClass;
		particle.lifecyclePhase = static_cast<std::uint32_t>(LifecyclePhase::kDynamic);
		particle.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
		constexpr std::array<const char*, RainPhys::kDropSizeCount> kTemplateKeys{ "PhysicalRain.DropDrizzle", "PhysicalRain.DropMedium", "PhysicalRain.DropLarge" };
		dropTemplates[i] = runtime.RegisterParticleTemplate(kTemplateKeys[i], particle);

		const float width = settings.dropWidth * std::sqrt(RainPhys::BandDiameter(size) / RainPhys::BandDiameter(RainPhys::DropSize::kMedium));
		const float lifetime = AirborneSeconds(size);
		EmissionProfileGPU emission{};
		emission.initialSpeed = { { fallSpeed, fallSpeed }, static_cast<std::uint32_t>(DistributionType::kConstant), 1.0F };
		emission.horizontalAngleDegrees = { { -kLaunchAngleDegrees, kLaunchAngleDegrees }, static_cast<std::uint32_t>(DistributionType::kNormal), 1.0F };
		emission.verticalAngleDegrees = emission.horizontalAngleDegrees;
		emission.lifetime = { { lifetime, lifetime }, static_cast<std::uint32_t>(DistributionType::kConstant), 1.0F };
		emission.radius = { { width * 0.8F, width * 1.2F }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
		emission.opacity = { { 0.7F, 1.0F }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
		emission.spawnShape = static_cast<std::uint32_t>(EmitterShape::kViewSector);
		emission.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
		emission.trajectoryPolicy = static_cast<std::uint32_t>(EmissionTrajectoryPolicy::kBoundedIndependent);
		constexpr std::array<const char*, RainPhys::kDropSizeCount> kFallKeys{ "PhysicalRain.FallDrizzle", "PhysicalRain.FallMedium", "PhysicalRain.FallLarge" };
		fallProfiles[i] = runtime.RegisterEmissionProfile(kFallKeys[i], emission);
		ok = ok && dropTemplates[i] != kInvalidRoute && fallProfiles[i] != kInvalidRoute;
	}

	ParticleTemplateGPU rivulet{};
	rivulet.simulationProfile = rivuletProfile;
	rivulet.renderClass = renderClass;
	rivulet.lifecyclePhase = static_cast<std::uint32_t>(LifecyclePhase::kDynamic);
	rivulet.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
	rivuletTemplate = runtime.RegisterParticleTemplate("PhysicalRain.Rivulet", rivulet);

	EmissionProfileGPU seep{};
	seep.initialSpeed = { { kSeepSpeedUnits * 0.5F, kSeepSpeedUnits }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	seep.horizontalAngleDegrees = { { -30.0F, 30.0F }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	seep.verticalAngleDegrees = seep.horizontalAngleDegrees;
	seep.lifetime = { { kRivuletLifetime * 0.7F, kRivuletLifetime }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	seep.radius = { { settings.dropWidth * 0.8F, settings.dropWidth * 1.4F }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	seep.opacity = { { 0.5F, 0.9F }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	seep.spawnShape = static_cast<std::uint32_t>(EmitterShape::kBox);
	seep.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
	seep.trajectoryPolicy = static_cast<std::uint32_t>(EmissionTrajectoryPolicy::kBoundedIndependent);
	seepProfile = runtime.RegisterEmissionProfile("PhysicalRain.Seep", seep);

	configured = ok && rivuletTemplate != kInvalidRoute && seepProfile != kInvalidRoute;
	if (!configured)
		logger::error("[PhysicalRain] runtime registration incomplete; rain stays with the game");
	emittersDirty = true;
}

void PhysicalRain::SetupGraphics()
{
	auto* device = globals::d3d::device;
	if (graphicsFailed || !device || !ParticleRuntime::GetSingleton().Ready())
		return;
	try {
		if (!renderCB)
			renderCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<RenderCB>(), "PhysicalRain::RenderCB");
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
			Util::SetResourceName(blendState.get(), "PhysicalRain::BlendState");
		}
		if (!depthState) {
			D3D11_DEPTH_STENCIL_DESC depthDesc{};
			depthDesc.DepthEnable = true;
			depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, depthState.put()));
			Util::SetResourceName(depthState.get(), "PhysicalRain::DepthState");
		}
		if (!rasterizerState) {
			D3D11_RASTERIZER_DESC rasterDesc{};
			rasterDesc.FillMode = D3D11_FILL_SOLID;
			rasterDesc.CullMode = D3D11_CULL_NONE;
			rasterDesc.DepthClipEnable = true;
			DX::ThrowIfFailed(device->CreateRasterizerState(&rasterDesc, rasterizerState.put()));
			Util::SetResourceName(rasterizerState.get(), "PhysicalRain::RasterizerState");
		}
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::game::isVR)
			defines.emplace_back("VR", "");
		if (!vertexShader) {
			auto vsDefines = defines;
			vsDefines.emplace_back("VSHADER", "");
			vertexShader.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalRain\\PhysicalRain.hlsl", vsDefines, "vs_5_0", "VSMain")));
		}
		if (!pixelShader) {
			auto psDefines = defines;
			psDefines.emplace_back("PSHADER", "");
			pixelShader.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalRain\\PhysicalRain.hlsl", psDefines, "ps_5_0", "PSMain")));
		}
		graphicsFailed = !RendererReady();
		if (graphicsFailed)
			logger::error("[PhysicalRain] renderer resources are incomplete; rain stays with the game until shaders reload");
	} catch (const std::exception& error) {
		graphicsFailed = true;
		logger::error("[PhysicalRain] renderer setup failed: {}", error.what());
	}
}

bool PhysicalRain::RendererReady() const noexcept
{
	return settings.enabled && renderCB && vertexShader && pixelShader && blendState && depthState && rasterizerState;
}

void PhysicalRain::Draw(const ParticleRenderContext& a_context)
{
	CS_GPU_PASS("PhysicalRain::Draw");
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
	constants.streakSeconds = settings.streakSeconds;
	constants.splashSeconds = kSplashSeconds;
	for (std::uint32_t i = 0; i < RainPhys::kDropSizeCount; ++i) {
		constants.flightProfiles[i] = flightProfiles[i];
		constants.axisRatios[i] = RainPhys::AxisRatio(RainPhys::BandDiameter(static_cast<RainPhys::DropSize>(i)));
	}
	constants.flightProfiles[3] = kInvalidRoute;
	constants.axisRatios[3] = 1.0F;
	constants.beadProfile = beadProfile;
	constants.rivuletProfile = rivuletProfile;
	constants.splashScale = settings.splashScale;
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

void PhysicalRain::UpdateWeather()
{
	const auto* sky = globals::game::sky;
	float next = 0.0F;
	float nextStorm = 0.0F;
	if (sky && sky->mode.get() == RE::Sky::Mode::kFull) {
		const auto* precip = sky->precip;
		const auto current = Util::Rain::ReadWeatherRain(sky->currentWeather, precip ? precip->currentPrecip.get() : nullptr,
			precip ? precip->currentParticleDensity : 0.0F, globals::game::isVR);
		const auto previous = Util::Rain::ReadWeatherRain(sky->lastWeather, precip ? precip->lastPrecip.get() : nullptr,
			precip ? precip->lastParticleDensity : 0.0F, globals::game::isVR);
		const float blend = Util::ClampFinite(sky->currentWeatherPct, 0.0F, 1.0F, 1.0F);
		const float incoming = current.rain.intensity * Util::Rain::IncomingRainWeight(current.fadeIn, blend);
		const float outgoing = previous.rain.intensity * Util::Rain::OutgoingRainWeight(previous.fadeOut, blend);
		next = std::min(1.0F, incoming + outgoing);
		nextStorm = std::max(Thundering(sky->currentWeather) ? incoming : 0.0F, Thundering(sky->lastWeather) ? outgoing : 0.0F);
	}
	storm = std::clamp(nextStorm, 0.0F, 1.0F);
	if (std::abs(next - intensity) > 0.01F || (next == 0.0F) != (intensity == 0.0F)) {
		intensity = next;
		shares = RainPhys::DropShares(RainPhys::RainRateMmPerHour(intensity));
		emittersDirty = true;
	}
}

float PhysicalRain::RainfallRate() const noexcept
{
	return ScreenSpacePhysicalParticles::SnowfallRate(settings.density * intensity, settings.spawnRadiusMeters,
		settings.spawnHeightMeters, viewSector.y, viewSector.z, viewSector.w);
}

void PhysicalRain::StopStreams() noexcept
{
	auto& runtime = ParticleRuntime::GetSingleton();
	for (auto& stream : streamEmitters) {
		if (stream.Valid())
			static_cast<void>(runtime.DestroyEmitter(stream));
		stream = {};
	}
}

void PhysicalRain::StopRain(bool a_drain) noexcept
{
	auto& runtime = ParticleRuntime::GetSingleton();
	for (auto& emitter : dropEmitters) {
		if (emitter.Valid())
			static_cast<void>(runtime.DestroyEmitter(emitter));
		emitter = {};
	}
	StopStreams();
	emittersPlaced = false;
	emittersDirty = true;
	if (a_drain && ownerFeature != kInvalidRoute)
		static_cast<void>(runtime.RequestFeatureDrain(ownerFeature));
}

void PhysicalRain::UpdateEmitters()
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
	const bool moved = !emittersPlaced || center.x != emitterCenter.x || center.y != emitterCenter.y || center.z != emitterCenter.z;
	if (!emittersDirty && !moved && !turned)
		return;
	viewSector = sector;

	auto& runtime = ParticleRuntime::GetSingleton();
	const float total = RainfallRate();
	for (std::uint32_t i = 0; i < RainPhys::kDropSizeCount; ++i) {
		EmitterDesc desc{};
		desc.origin = center;
		desc.forward = float3{ 0.0F, 0.0F, -1.0F };
		desc.right = float3{ 1.0F, 0.0F, 0.0F };
		desc.vertical = float3{ 0.0F, 1.0F, 0.0F };
		desc.seed = kEmitterSeed + i * 0x9E37U;
		desc.particleTemplate = dropTemplates[i];
		desc.emissionProfile = fallProfiles[i];
		desc.boundsMin = float3{ center.x - radius, center.y - radius, position.z };
		desc.boundsMax = float3{ center.x + radius, center.y + radius, center.z };
		desc.shapeParameters = viewSector;
		desc.particlesPerSecond = total * shares[i];
		desc.priority = kEmitterPriority;
		desc.ownerFeature = ownerFeature;
		desc.flags = static_cast<std::uint32_t>(EmitterFlags::kEnabled);
		auto& emitter = dropEmitters[i];
		if (emitter.Valid() && !runtime.UpdateEmitter(emitter, desc))
			emitter = {};
		if (!emitter.Valid())
			emitter = runtime.CreateEmitter(desc);
	}
	emitterCenter = center;
	emittersPlaced = true;
	emittersDirty = false;
}

void PhysicalRain::SampleRunoffGround(float a_referenceZ)
{
	auto* tes = globals::game::tes;
	if (!tes)
		return;
	const std::uint32_t size = runoffGrid.Size();
	const std::uint32_t total = size * size;
	for (std::uint32_t n = 0; n < kRunoffSamplesPerFrame; ++n) {
		const std::uint32_t index = runoffSampleCursor;
		runoffSampleCursor = (runoffSampleCursor + 1U) % total;
		const std::uint32_t x = index % size;
		const std::uint32_t y = index / size;
		const RE::NiPoint3 sample{
			(static_cast<float>(runoffOriginX + static_cast<int>(x)) + 0.5F) * kRunoffCellUnits,
			(static_cast<float>(runoffOriginY + static_cast<int>(y)) + 0.5F) * kRunoffCellUnits,
			a_referenceZ
		};
		float height = RainPhys::RunoffGrid::kNoHeight;
		if (!tes->GetLandHeight(sample, height))
			height = RainPhys::RunoffGrid::kNoHeight;
		runoffGrid.SetGround(x, y, height);
		runoffGrid.SetWater(x, y, WaterHeightAt(RE::NiPoint3{ sample.x, sample.y, std::isfinite(height) ? height : a_referenceZ }));
	}
}

void PhysicalRain::UpdateRunoff(const RE::NiPoint3& a_player)
{
	const int half = static_cast<int>(kRunoffGridSize / 2U);
	const int cellX = static_cast<int>(std::floor(a_player.x / kRunoffCellUnits)) - half;
	const int cellY = static_cast<int>(std::floor(a_player.y / kRunoffCellUnits)) - half;
	if (!runoffPlaced || std::abs(cellX - runoffOriginX) >= static_cast<int>(kRunoffGridSize) || std::abs(cellY - runoffOriginY) >= static_cast<int>(kRunoffGridSize)) {
		runoffGrid.Reset(kRunoffGridSize, kRunoffCellUnits);
		runoffOriginX = cellX;
		runoffOriginY = cellY;
		runoffPlaced = true;
	} else if (std::abs(cellX - runoffOriginX) >= kRunoffRecentreCells || std::abs(cellY - runoffOriginY) >= kRunoffRecentreCells) {
		runoffGrid.Shift(cellX - runoffOriginX, cellY - runoffOriginY);
		runoffOriginX = cellX;
		runoffOriginY = cellY;
	}
	SampleRunoffGround(a_player.z);

	const bool paused = globals::game::ui && globals::game::ui->GameIsPaused();
	const float delta = paused ? 0.0F : std::clamp(RE::GetSecondsSinceLastFrame(), 0.0F, 0.25F);
	runoffStepAccumulator += delta;
	rippleAccumulator += delta;
	bool stepped = false;
	while (runoffStepAccumulator >= kRunoffStepSeconds) {
		runoffStepAccumulator -= kRunoffStepSeconds;
		RainPhys::RunoffParameters parameters{};
		parameters.rainMmPerSecond = RainPhys::RainRateMmPerHour(intensity) * (intensity > 0.0F ? 1.0F : 0.0F) * settings.runoffRate * kRunoffTimeScale / kSecondsPerHour;
		parameters.infiltrationMmPerSecond = settings.infiltrationMmPerHour * kRunoffTimeScale / kSecondsPerHour;
		parameters.deltaSeconds = kRunoffStepSeconds;
		deliveredLitres += runoffGrid.Step(parameters);
		stepped = true;
	}
	if (stepped)
		UpdateStreams();
	if (rippleAccumulator < kRippleFlushSeconds)
		return;
	rippleAccumulator = 0.0F;
	auto* waterSystem = RE::TESWaterSystem::GetSingleton();
	const auto ripples = runoffGrid.FlushRipples(static_cast<float>(runoffOriginX) * kRunoffCellUnits, static_cast<float>(runoffOriginY) * kRunoffCellUnits,
		kRipplesPerFlush, kMinimumRippleLitres, settings.rippleStrength, storm * settings.stormSwell);
	if (!waterSystem || !(settings.rippleStrength > 0.0F))
		return;
	for (const auto& ripple : ripples) {
		waterSystem->AddRipple(RE::NiPoint3{ ripple.x, ripple.y, ripple.z }, ripple.scale);
		++rippleCount;
	}
}

void PhysicalRain::UpdateStreams()
{
	auto& runtime = ParticleRuntime::GetSingleton();
	const auto streams = runoffGrid.StrongestStreams(kStreamCount, kMinimumStreamLitres);
	const std::uint32_t size = runoffGrid.Size();
	for (std::uint32_t s = 0; s < kStreamCount; ++s) {
		auto& emitter = streamEmitters[s];
		if (s >= streams.size()) {
			if (emitter.Valid())
				static_cast<void>(runtime.DestroyEmitter(emitter));
			emitter = {};
			continue;
		}
		const std::uint32_t cell = streams[s];
		const float minX = static_cast<float>(runoffOriginX + static_cast<int>(cell % size)) * kRunoffCellUnits;
		const float minY = static_cast<float>(runoffOriginY + static_cast<int>(cell / size)) * kRunoffCellUnits;
		const float ground = runoffGrid.Ground(cell);
		const float litresPerSecond = runoffGrid.Outflow(cell) / kRunoffStepSeconds;
		EmitterDesc desc{};
		desc.origin = float3{ minX + kRunoffCellUnits * 0.5F, minY + kRunoffCellUnits * 0.5F, ground + 3.0F };
		desc.forward = float3{ 0.0F, 0.0F, -1.0F };
		desc.right = float3{ 1.0F, 0.0F, 0.0F };
		desc.vertical = float3{ 0.0F, 1.0F, 0.0F };
		desc.seed = kEmitterSeed ^ (0x51ED27U + s * 0x2545U);
		desc.particleTemplate = rivuletTemplate;
		desc.emissionProfile = seepProfile;
		desc.boundsMin = float3{ minX, minY, ground + 1.0F };
		desc.boundsMax = float3{ minX + kRunoffCellUnits, minY + kRunoffCellUnits, ground + 6.0F };
		desc.particlesPerSecond = std::min(litresPerSecond * kStreamsPerLitre, kMaximumStreamRate);
		desc.priority = kStreamPriority;
		desc.ownerFeature = ownerFeature;
		desc.flags = static_cast<std::uint32_t>(EmitterFlags::kEnabled);
		if (emitter.Valid() && !runtime.UpdateEmitter(emitter, desc))
			emitter = {};
		if (!emitter.Valid())
			emitter = runtime.CreateEmitter(desc);
	}
}

void PhysicalRain::EarlyPrepass()
{
	suppressNative.store(false, std::memory_order_release);
	if (!loaded || !globals::features::screenSpacePhysicalParticles.IsEnabled() || !settings.enabled) {
		if (configured || dropEmitters[0].Valid())
			StopRain(true);
		return;
	}
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!runtime.Ready())
		return;
	if (resetPending.exchange(false, std::memory_order_acq_rel)) {
		StopRain(true);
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
		if (dropEmitters[0].Valid())
			StopRain(cell && cell->IsInteriorCell());
		runoffPlaced = false;
		return;
	}
	const auto* worldspace = cell->GetRuntimeData().worldSpace;
	const auto worldspaceKey = worldspace ? worldspace->GetFormID() : (cell->GetFormID() | 0x80000000U);
	if (lastWorldspaceKey != 0U && worldspaceKey != lastWorldspaceKey) {
		StopRain(true);
		runoffPlaced = false;
	}
	lastWorldspaceKey = worldspaceKey;
	UpdateWeather();

	const bool raining = configured && RendererReady() && intensity > 0.0F;
	if (raining && settings.density > 0.0F)
		UpdateEmitters();
	else if (dropEmitters[0].Valid() || dropEmitters[1].Valid() || dropEmitters[2].Valid()) {
		const bool keepStreams = settings.runoff;
		for (auto& emitter : dropEmitters) {
			if (emitter.Valid())
				static_cast<void>(runtime.DestroyEmitter(emitter));
			emitter = {};
		}
		emittersPlaced = false;
		emittersDirty = true;
		if (!keepStreams)
			StopStreams();
	}

	if (configured && settings.runoff)
		UpdateRunoff(player->GetPosition());
	else
		StopStreams();

	suppressNative.store(raining && settings.replaceGameRain && (settings.density <= 0.0F || dropEmitters[0].Valid()), std::memory_order_release);
}

void PhysicalRain::OnRuntimeReset()
{
	suppressNative.store(false, std::memory_order_release);
	resetPending.store(true, std::memory_order_release);
	dropEmitters.fill({});
	streamEmitters.fill({});
	emittersPlaced = false;
}

void PhysicalRain::ClearShaderCache()
{
	vertexShader = nullptr;
	pixelShader = nullptr;
	graphicsFailed = false;
}

#define I18N_KEY_PREFIX "feature.physical_rain."

void PhysicalRain::DrawSettings()
{
	bool reconfigure = false;
	if (ImGui::Checkbox(T(TKEY("enabled"), "Enable Physical Rain"), &settings.enabled))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Replaces the game's rain with drops that fall with the wind, splash, bead, drip and run off."));
	ImGui::Checkbox(T(TKEY("replace_game_rain"), "Hide the game's rain"), &settings.replaceGameRain);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("replace_game_rain_tooltip"), "Hides the game's rain streaks while Physical Rain is falling. Turn off to see both."));
	if (ImGui::Checkbox(T(TKEY("beading"), "Drops bead and drip"), &settings.beading))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("beading_tooltip"), "After splashing, drops bead up, run down slopes and drip off edges. Turn off to only splash, which costs less."));
	ImGui::Checkbox(T(TKEY("runoff"), "Runoff"), &settings.runoff);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("runoff_tooltip"), "Rain gathers on the ground and runs downhill. Where it reaches a river or lake it ripples the water and fades. Water levels never rise."));

	ImGui::SeparatorText(T(TKEY("fall"), "Rainfall"));
	ImGui::SliderFloat(T(TKEY("density"), "Density"), &settings.density, 0.0F, 40.0F, "%.1f drops/m3/s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("density_tooltip"), "Drops per cubic metre per second in the heaviest rain. Lighter rain scales it down. The biggest cost of the feature."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("wind_influence"), "Wind influence"), &settings.windInfluence, 0.0F, 2.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("wind_influence_tooltip"), "How strongly the wind slants the rain. Small drops blow further than large ones."));
	ImGui::SliderFloat(T(TKEY("streak_length"), "Streak length"), &settings.streakSeconds, 0.0F, 0.08F, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("streak_length_tooltip"), "How long a drop's streak is, as the distance it falls in this much time. Zero draws round drops."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("drop_width"), "Drop width"), &settings.dropWidth, 0.05F, 2.0F, "%.2f units", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("drop_width_tooltip"), "Drawn half-width of a medium drop. Drizzle is thinner and large drops wider."));

	ImGui::SeparatorText(T(TKEY("contact"), "Contact"));
	ImGui::SliderFloat(T(TKEY("splash_scale"), "Splash size"), &settings.splashScale, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("splash_scale_tooltip"), "Size of the crown a drop throws up where it lands. Zero hides splashes."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("bead_lifetime"), "Bead lifetime"), &settings.beadLifetime, 0.2F, 6.0F, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("bead_lifetime_tooltip"), "How long a landed drop stays as a bead, running and dripping, before it soaks in."));

	ImGui::SeparatorText(T(TKEY("runoff_section"), "Runoff"));
	ImGui::SliderFloat(T(TKEY("runoff_rate"), "Runoff amount"), &settings.runoffRate, 0.0F, 4.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("runoff_rate_tooltip"), "How much of the rain runs off the ground instead of soaking in."));
	ImGui::SliderFloat(T(TKEY("infiltration"), "Soaking in"), &settings.infiltrationMmPerHour, 0.0F, 120.0F, "%.0f mm/h", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("infiltration_tooltip"), "How fast standing water soaks into the ground. Higher means runoff stops sooner after the rain."));
	ImGui::SliderFloat(T(TKEY("ripple_strength"), "Ripple strength"), &settings.rippleStrength, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ripple_strength_tooltip"), "How strongly runoff ripples rivers and lakes where it flows in. 0 turns runoff ripples off."));
	ImGui::SliderFloat(T(TKEY("storm_swell"), "Storm swell"), &settings.stormSwell, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("storm_swell_tooltip"), "How much bigger the ripples get in thunderstorms. The water level itself never changes."));

	ImGui::SeparatorText(T(TKEY("look"), "Look"));
	ImGui::SliderFloat(T(TKEY("opacity"), "Opacity"), &settings.opacity, 0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("opacity_tooltip"), "How visible the drops are. Rain is mostly see-through."));
	ImGui::SliderFloat(T(TKEY("brightness"), "Brightness"), &settings.brightness, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("brightness_tooltip"), "Multiplies the lit colour of the drops."));

	ImGui::SeparatorText(T(TKEY("area"), "Area and budget"));
	reconfigure |= ImGui::SliderFloat(T(TKEY("spawn_radius"), "Spawn radius"), &settings.spawnRadiusMeters, 4.0F, 30.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("spawn_radius_tooltip"), "Rain falls within this distance of the camera. Larger costs more."));
	reconfigure |= ImGui::SliderFloat(T(TKEY("spawn_height"), "Spawn height"), &settings.spawnHeightMeters, 4.0F, 25.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("spawn_height_tooltip"), "How high above the player drops start."));
	if (ImGui::SliderScalar(T(TKEY("maximum_particles"), "Maximum drops"), ImGuiDataType_U32, &settings.maximumParticles, &kMinimumParticles, &kMaximumParticles, "%u", ImGuiSliderFlags_AlwaysClamp))
		reconfigure = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("maximum_particles_tooltip"), "Most drops alive at once, falling, beading and running off."));

	if (reconfigure)
		ConfigureRuntime();
}

void PhysicalRain::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;
	ImGui::Text("Intensity: %.2f, storm: %.2f, drops/s: %.0f", intensity, storm, dropEmitters[0].Valid() ? RainfallRate() : 0.0F);                                        // i18n-ignore
	ImGui::Text("Drop shares: drizzle %.2f, medium %.2f, large %.2f", shares[0], shares[1], shares[2]);                                                                   // i18n-ignore
	ImGui::Text("Game rain hidden: %s", SuppressNativeRain() ? "yes" : "no");                                                                                             // i18n-ignore
	ImGui::Text("Runoff water: %.0f L, delivered: %.0f L, ripples: %llu", runoffGrid.TotalWaterLitres(), deliveredLitres, static_cast<unsigned long long>(rippleCount));  // i18n-ignore
	const auto activeStreams = std::ranges::count_if(streamEmitters, [](const EmitterHandle& a_handle) { return a_handle.Valid(); });
	ImGui::Text("Runoff streams: %d", static_cast<int>(activeStreams));  // i18n-ignore
}

#undef I18N_KEY_PREFIX

json PhysicalRain::GetDiagnostics()
{
	return {
		{ "intensity", intensity },
		{ "storm", storm },
		{ "configured", configured },
		{ "dropsPerSecond", dropEmitters[0].Valid() ? RainfallRate() : 0.0F },
		{ "nativeRainHidden", SuppressNativeRain() },
		{ "runoffLitres", runoffGrid.TotalWaterLitres() },
		{ "deliveredLitres", deliveredLitres },
		{ "ripples", rippleCount },
	};
}

void PhysicalRain::LoadSettings(json& a_json)
{
	settings = a_json;
	auto& s = settings;
	s.density = Clamp(s.density, kDensity);
	s.windInfluence = Clamp(s.windInfluence, kWind);
	s.streakSeconds = Clamp(s.streakSeconds, kStreak);
	s.dropWidth = Clamp(s.dropWidth, kWidth);
	s.splashScale = Clamp(s.splashScale, kSplash);
	s.beadLifetime = Clamp(s.beadLifetime, kBead);
	s.opacity = Clamp(s.opacity, kUnit);
	s.brightness = Clamp(s.brightness, kBrightness);
	s.runoffRate = Clamp(s.runoffRate, kRunoffRate);
	s.infiltrationMmPerHour = Clamp(s.infiltrationMmPerHour, kInfiltration);
	s.rippleStrength = Clamp(s.rippleStrength, kRipple);
	s.stormSwell = Clamp(s.stormSwell, kUnit);
	s.spawnRadiusMeters = Clamp(s.spawnRadiusMeters, kRadius);
	s.spawnHeightMeters = Clamp(s.spawnHeightMeters, kHeight);
	s.maximumParticles = std::clamp(s.maximumParticles, kMinimumParticles, kMaximumParticles);
	if (ownerFeature != kInvalidRoute)
		ConfigureRuntime();
}

void PhysicalRain::SaveSettings(json& a_json)
{
	a_json = settings;
}

void PhysicalRain::RestoreDefaultSettings()
{
	settings = {};
	if (ownerFeature != kInvalidRoute)
		ConfigureRuntime();
}
