#include "PhysicalWaterSplashes.h"

#include "Deferred.h"
#include "Features/ScreenSpacePhysicalParticles/ScreenSpacePhysicalParticles.h"
#include "Globals.h"
#include "GpuPass.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/DebugSection.h"
#include "Utils/Game.h"
#include "Utils/StringUtils.h"
#include "Utils/UI.h"

#include "RE/B/bhkPickData.h"

#include <xmmintrin.h>

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	PhysicalWaterSplashes::Settings,
	enabled,
	waterfalls,
	actorSplashes,
	projectileSplashes,
	sourceRangeMeters,
	flowScale,
	sheetThicknessCm,
	visualDensity,
	maximumDroplets,
	dropSizeScale,
	dropletLifetime,
	rippleStrength,
	rippleCellSize)

namespace
{
	using namespace ScreenSpacePhysicalParticles::Core;

	constexpr float kEmitInterval = 0.1F;              // seconds between a continuous source's bursts
	constexpr float kRippleWindow = 0.12F;             // impacts inside one window and one cell make one ripple
	constexpr double kWaterfallRescanSeconds = 2.0;
	constexpr std::uint32_t kParcelsPerClass = 4;      // CPU parcels per class that carry the water's response
	constexpr float kMaximumSheetSpeed = 25.0F * WaterSplash::kUnitsPerMeter;  // a falling sheet stops accelerating near here
	constexpr float kSheetLaunchSpeed = 1.5F * WaterSplash::kUnitsPerMeter;    // outward speed at a waterfall's lip
	constexpr float kContactSearchUp = 40.0F;
	constexpr float kContactSearchDown = 800.0F;
	constexpr float kPoolSearchStep = 24.0F;
	constexpr std::uint32_t kPoolSearchSteps = 20;
	constexpr float kWaterlineBand = 4.0F;
	constexpr float kWadeSpraySpeed = 150.0F;          // units/s an actor must move through water to kick up spray
	constexpr float kActorEntryVolume = 0.06F;         // m^3 a standing adult pushes aside entering water
	constexpr float kProjectileVolume = 0.0008F;       // m^3 an arrow-sized projectile throws up
	constexpr std::array<float, WaterSplash::kSizeClassCount> kVisualCountScale{ 20.0F, 45.0F, 70.0F };
	constexpr std::array<float, WaterSplash::kSizeClassCount> kLifetimeScale{ 1.0F, 1.0F, 1.6F };
	constexpr std::uint32_t kMaximumBurstCount = 600;

	RE::NiPoint3 CurrentWind()
	{
		auto* sky = globals::game::sky;
		if (!sky)
			return {};
		const float speed = std::clamp(sky->windSpeed, 0.0F, 1.0F) * 20.0F * WaterSplash::kUnitsPerMeter;
		return { std::cos(sky->windAngle) * speed, std::sin(sky->windAngle) * speed, 0.0F };
	}

	float WaterHeightAt(const RE::NiPoint3& a_position)
	{
		auto* tes = RE::TES::GetSingleton();
		if (!tes)
			return WaterSplash::kNoWater;
		auto* cell = tes->GetCell(a_position);
		if (!cell)
			return WaterSplash::kNoWater;
		const float height = tes->GetWaterHeight(a_position, cell);
		return std::isfinite(height) && height > -1.0e6F && height < 1.0e6F ? height : WaterSplash::kNoWater;
	}

	struct RayHit
	{
		RE::NiPoint3 position{};
		RE::NiPoint3 normal{ 0.0F, 0.0F, 1.0F };
		bool hit{};
	};

	RayHit CastRay(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
	{
		RayHit result{};
		auto* tes = RE::TES::GetSingleton();
		if (!tes)
			return result;
		const float scale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pick{};
		pick.rayInput.from = RE::hkVector4(a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0F);
		pick.rayInput.to = RE::hkVector4(a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.0F);
		pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
		tes->Pick(pick);
		if (!pick.rayOutput.HasHit())
			return result;
		alignas(16) float normal[4]{};
		_mm_store_ps(normal, pick.rayOutput.normal.quad);
		result.position = a_from + (a_to - a_from) * std::clamp(pick.rayOutput.hitFraction, 0.0F, 1.0F);
		result.normal = WaterSplash::Normalized({ normal[0], normal[1], normal[2] }, { 0.0F, 0.0F, 1.0F });
		result.hit = true;
		return result;
	}

	bool IsWaterfallModel(std::string_view a_path)
	{
		const auto lower = Util::ToLowerAscii(a_path);
		if (lower.find("waterfall") == std::string::npos)
			return false;
		for (std::string_view skip : { "mist", "splash", "spray", "foam", "rapids", "ripple" }) {
			if (lower.find(skip) != std::string::npos)
				return false;
		}
		return true;
	}

	ScalarDistributionGPU Uniform(float a_minimum, float a_maximum)
	{
		return { float2{ a_minimum, a_maximum }, static_cast<std::uint32_t>(DistributionType::kUniform), 1.0F };
	}

	float3 ToFloat3(const RE::NiPoint3& a_point)
	{
		return { a_point.x, a_point.y, a_point.z };
	}
}

class PhysicalWaterSplashes::Renderer final : public IParticleRenderer
{
public:
	explicit Renderer(PhysicalWaterSplashes& a_owner) noexcept :
		owner(a_owner) {}

	void SetupResources() override { owner.SetupGraphics(); }
	void ClearShaderCache() override
	{
		owner.vertexShader = nullptr;
		owner.pixelShader = nullptr;
	}
	[[nodiscard]] bool IsReady() const noexcept override { return owner.RendererReady(); }
	void Prepare(const ParticleRenderContext&) override {}
	void Draw(const ParticleRenderContext& a_context) override { owner.Draw(a_context); }

private:
	PhysicalWaterSplashes& owner;
};

PhysicalWaterSplashes::PhysicalWaterSplashes() = default;
PhysicalWaterSplashes::~PhysicalWaterSplashes() = default;

std::pair<std::string, std::vector<std::string>> PhysicalWaterSplashes::GetFeatureSummary()
{
	return {
		T("feature.physical_water_splashes.description", "Water thrown up where it strikes: waterfalls on rock and pools, and anything that breaks still water."),
		{ T("feature.physical_water_splashes.key_feature_1", "Spray direction, droplet size and amount follow the water's speed, the surface it hits and how much water there is"),
			T("feature.physical_water_splashes.key_feature_2", "Large drops carry their momentum; fine spray drifts with the wind"),
			T("feature.physical_water_splashes.key_feature_3", "Droplets falling back in ripple the water, merged per area, the same whatever the camera sees") }
	};
}

void PhysicalWaterSplashes::SetupResources()
{
	if (!globals::features::screenSpacePhysicalParticles.loaded) {
		loaded = false;
		failedLoadedMessage = T("feature.physical_water_splashes.physical_particles_required", "Physical Water Splashes requires Physical Particles");
		logger::error("[Physical Water Splashes] Physical Particles is not loaded");
		return;
	}
	SetupRuntime();
	ParticleRuntime::GetSingleton().AddObserver(this);
}

void PhysicalWaterSplashes::SetupRuntime()
{
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!renderer)
		renderer = std::make_unique<Renderer>(*this);
	ownerFeature = runtime.RegisterFeature("PhysicalWaterSplashes");
	RenderClassDesc desc{};
	desc.name = "Physical water splashes";
	desc.stage = ParticleRenderStage::kPostComposite;
	desc.drawOrder = 120U;
	desc.cullRadiusScale = 3.0F;
	desc.cullingFlags = static_cast<std::uint32_t>(RenderCullFlags::kFrustum);
	desc.drawProfilerName = "PhysicalWaterSplashes::ParticleRender";
	renderClass = runtime.RegisterRenderer("PhysicalWaterSplashes.Droplets", desc, renderer.get());
	ConfigureRuntime();
	SetupGraphics();
	logger::info("[Physical Water Splashes] registered: owner={:08X}, renderClass={}", ownerFeature, renderClass);
}

void PhysicalWaterSplashes::ConfigureRuntime()
{
	auto& runtime = ParticleRuntime::GetSingleton();
	if (ownerFeature == kInvalidRoute || renderClass == kInvalidRoute)
		return;
	static_cast<void>(runtime.SetFeatureLiveParticleBudget(ownerFeature, settings.maximumDroplets));
	static_cast<void>(runtime.SetRendererEnabled(renderClass, settings.enabled));

	constexpr std::array<const char*, WaterSplash::kSizeClassCount> kKeys{ "PhysicalWaterSplashes.Drops", "PhysicalWaterSplashes.Droplets", "PhysicalWaterSplashes.Mist" };
	bool ok = true;
	for (std::uint32_t i = 0; i < WaterSplash::kSizeClassCount; ++i) {
		const auto sizeClass = static_cast<WaterSplash::SizeClass>(i);
		SimulationProfileGPU profile{};
		profile.acceleration = float3{ 0.0F, 0.0F, -WaterSplash::kGravity };
		profile.aerodynamicDragCoefficient = WaterSplash::kSphereDragCoefficient;
		profile.massPerArea = WaterSplash::MassPerArea(sizeClass);
		profile.materialDensity = WaterSplash::kWaterDensity;
		profile.aerodynamicVariation = 0.25F;
		profile.collisionMask = static_cast<std::uint32_t>(CollisionChannel::kWorldSolid) | static_cast<std::uint32_t>(CollisionChannel::kWater);
		profile.queryPolicy = static_cast<std::uint32_t>(CollisionQueryPolicy::kRadialDepth) |
		                      static_cast<std::uint32_t>(CollisionQueryPolicy::kSolidHeightField) |
		                      static_cast<std::uint32_t>(CollisionQueryPolicy::kWaterHeightField);
		profile.simulationClass = static_cast<std::uint32_t>(SimulationClass::kWorldWater);
		profiles[i] = runtime.RegisterSimulationProfile(kKeys[i], profile);
		if (profiles[i] == kInvalidRoute) {
			ok = false;
			continue;
		}
		CollisionRuleGPU absorb{};
		absorb.response = static_cast<std::uint32_t>(CollisionResponse::kKill);
		absorb.collisionRadiusScale = 0.0F;
		runtime.SetCollisionRule(profiles[i], CollisionChannel::kWorldSolid, absorb);
		runtime.SetCollisionRule(profiles[i], CollisionChannel::kWater, absorb);

		ParticleTemplateGPU particleTemplate{};
		particleTemplate.simulationProfile = profiles[i];
		particleTemplate.renderClass = renderClass;
		particleTemplate.lifecyclePhase = static_cast<std::uint32_t>(LifecyclePhase::kDynamic);
		particleTemplate.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
		templates[i] = runtime.RegisterParticleTemplate(kKeys[i], particleTemplate);
		ok = ok && templates[i] != kInvalidRoute;
	}
	runtimeConfigured = ok;
	if (!ok)
		logger::error("[Physical Water Splashes] runtime registration incomplete; splashes stay off");
}

void PhysicalWaterSplashes::SetupGraphics()
{
	auto* device = globals::d3d::device;
	if (graphicsFailed || !device || !ParticleRuntime::GetSingleton().Ready())
		return;
	try {
		if (!renderCB)
			renderCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<RenderCB>(), "PhysicalWaterSplashes::RenderCB");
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
			Util::SetResourceName(blendState.get(), "PhysicalWaterSplashes::BlendState");
		}
		if (!depthState) {
			D3D11_DEPTH_STENCIL_DESC depthDesc{};
			depthDesc.DepthEnable = true;
			depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, depthState.put()));
			Util::SetResourceName(depthState.get(), "PhysicalWaterSplashes::DepthState");
		}
		if (!rasterizerState) {
			D3D11_RASTERIZER_DESC rasterDesc{};
			rasterDesc.FillMode = D3D11_FILL_SOLID;
			rasterDesc.CullMode = D3D11_CULL_NONE;
			rasterDesc.DepthClipEnable = true;
			DX::ThrowIfFailed(device->CreateRasterizerState(&rasterDesc, rasterizerState.put()));
			Util::SetResourceName(rasterizerState.get(), "PhysicalWaterSplashes::RasterizerState");
		}
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::game::isVR)
			defines.emplace_back("VR", "");
		if (!vertexShader) {
			auto vsDefines = defines;
			vsDefines.emplace_back("VSHADER", "");
			vertexShader.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalWaterSplashes\\PhysicalWaterSplashes.hlsl", vsDefines, "vs_5_0", "VSMain")));
		}
		if (!pixelShader) {
			auto psDefines = defines;
			psDefines.emplace_back("PSHADER", "");
			pixelShader.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(
				L"Data\\Shaders\\PhysicalWaterSplashes\\PhysicalWaterSplashes.hlsl", psDefines, "ps_5_0", "PSMain")));
		}
		graphicsFailed = !RendererReady();
		if (graphicsFailed)
			logger::error("[Physical Water Splashes] renderer resources are incomplete; droplets stay hidden until shaders reload");
	} catch (const std::exception& error) {
		graphicsFailed = true;
		logger::error("[Physical Water Splashes] renderer setup failed: {}", error.what());
	}
}

bool PhysicalWaterSplashes::RendererReady() const noexcept
{
	return settings.enabled && renderCB && vertexShader && pixelShader && blendState && depthState && rasterizerState;
}

void PhysicalWaterSplashes::Draw(const ParticleRenderContext& a_context)
{
	CS_GPU_PASS("PhysicalWaterSplashes::Draw");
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

	renderCB->Update(RenderCB{ a_context.visibleSegmentBase, a_context.particleCapacity, a_context.sceneGammaTarget ? 1U : 0U, 0U });
	ID3D11Buffer* constants = renderCB->CB();
	context->VSSetConstantBuffers(0, 1, &constants);
	context->PSSetConstantBuffers(0, 1, &constants);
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

void PhysicalWaterSplashes::ResetState()
{
	waterfalls.clear();
	scannedCells.clear();
	trackedBodies.clear();
	ripples.Clear();
}

void PhysicalWaterSplashes::OnRuntimeReset()
{
	ripples.Clear();
}

void PhysicalWaterSplashes::ClearShaderCache()
{
	vertexShader = nullptr;
	pixelShader = nullptr;
	graphicsFailed = false;
}

void PhysicalWaterSplashes::EarlyPrepass()
{
	if (!settings.enabled || !globals::features::screenSpacePhysicalParticles.IsEnabled()) {
		if (!waterfalls.empty() || !trackedBodies.empty())
			ResetState();
		return;
	}
	auto& runtime = ParticleRuntime::GetSingleton();
	if (!runtime.Ready() || renderClass == kInvalidRoute)
		return;
	if (!runtimeConfigured)
		ConfigureRuntime();
	if (!runtimeConfigured)
		return;
	if (!RendererReady() && !graphicsFailed)
		SetupGraphics();

	auto* player = globals::game::player;
	auto* ui = RE::UI::GetSingleton();
	if (!player || !player->Is3DLoaded() || (ui && ui->GameIsPaused()))
		return;

	const float delta = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0F, 0.25F);
	clockSeconds += delta;
	++frame;

	const auto* cell = player->GetParentCell();
	const auto* worldspace = cell ? cell->GetRuntimeData().worldSpace : nullptr;
	const RE::FormID worldspaceKey = worldspace ? worldspace->GetFormID() : (cell ? cell->GetFormID() | 0x80000000U : 0U);
	if (worldspaceKey != lastWorldspaceKey) {
		ResetState();
		lastWorldspaceKey = worldspaceKey;
	}

	const auto center = player->GetPosition();
	const float range = std::max(settings.sourceRangeMeters, 5.0F) * WaterSplash::kUnitsPerMeter;
	if (settings.waterfalls) {
		RefreshWaterfalls(center, range);
		EmitWaterfalls(clockSeconds, range, center);
	}
	if (settings.actorSplashes || settings.projectileSplashes)
		TrackDisturbances(center, range);
	if (clockSeconds - lastRippleFlushSeconds >= kRippleWindow)
		FlushRipples(clockSeconds);
}

void PhysicalWaterSplashes::RefreshWaterfalls(const RE::NiPoint3& a_center, float a_range)
{
	static double lastScan = -1.0e9;
	if (clockSeconds - lastScan < kWaterfallRescanSeconds)
		return;
	lastScan = clockSeconds;

	std::erase_if(waterfalls, [&](const Waterfall& a_waterfall) {
		const auto reference = a_waterfall.reference.get();
		return !reference || !reference->Is3DLoaded() || reference->IsDisabled() ||
		       reference->GetPosition().GetDistance(a_center) > a_range * 1.25F;
	});

	auto* tes = RE::TES::GetSingleton();
	auto* player = globals::game::player;
	if (!tes || !player)
		return;
	std::unordered_set<std::uint32_t> known;
	for (const auto& waterfall : waterfalls)
		known.insert(waterfall.reference.native_handle());

	tes->ForEachReferenceInRange(player, a_range, [&](RE::TESObjectREFR* a_reference) {
		if (!a_reference || !a_reference->Is3DLoaded() || a_reference->IsDisabled())
			return RE::BSContainer::ForEachResult::kContinue;
		auto* base = a_reference->GetBaseObject();
		auto* model = base ? base->As<RE::TESModel>() : nullptr;
		auto* bound = base ? base->As<RE::TESBoundObject>() : nullptr;
		if (!model || !bound || !model->GetModel() || !IsWaterfallModel(model->GetModel()))
			return RE::BSContainer::ForEachResult::kContinue;
		const auto handle = a_reference->GetHandle();
		if (known.contains(handle.native_handle()))
			return RE::BSContainer::ForEachResult::kContinue;
		auto* root = a_reference->Get3D();
		if (!root)
			return RE::BSContainer::ForEachResult::kContinue;

		const auto& data = bound->boundData;
		const RE::NiPoint3 localMin{ static_cast<float>(data.boundMin.x), static_cast<float>(data.boundMin.y), static_cast<float>(data.boundMin.z) };
		const RE::NiPoint3 localMax{ static_cast<float>(data.boundMax.x), static_cast<float>(data.boundMax.y), static_cast<float>(data.boundMax.z) };
		const auto extent = localMax - localMin;
		if (extent.z < 64.0F)
			return RE::BSContainer::ForEachResult::kContinue;
		const auto& world = root->world;
		const auto toWorld = [&](const RE::NiPoint3& a_local) { return world.translate + world.rotate * (a_local * world.scale); };
		const RE::NiPoint3 localCenter = (localMin + localMax) * 0.5F;
		const auto bottom = toWorld({ localCenter.x, localCenter.y, localMin.z });
		const auto top = toWorld({ localCenter.x, localCenter.y, localMax.z });
		const bool wideAlongX = extent.x >= extent.y;
		const float widthM = (wideAlongX ? extent.x : extent.y) * world.scale / WaterSplash::kUnitsPerMeter;
		auto outward = WaterSplash::Normalized(world.rotate * (wideAlongX ? RE::NiPoint3{ 0, 1, 0 } : RE::NiPoint3{ 1, 0, 0 }), { 0, 1, 0 });
		outward.z = 0.0F;
		outward = WaterSplash::Normalized(outward, { 0, 1, 0 });

		Waterfall waterfall{};
		waterfall.reference = handle;
		waterfall.seed = a_reference->GetFormID() * 2654435761U;
		waterfall.nextEmitSeconds = clockSeconds + WaterSplash::Hash01(waterfall.seed, 7U) * kEmitInterval;

		const auto hit = CastRay(bottom + RE::NiPoint3{ 0, 0, kContactSearchUp }, bottom - RE::NiPoint3{ 0, 0, kContactSearchDown });
		const auto contactPoint = hit.hit ? hit.position : bottom;
		const float water = WaterHeightAt(contactPoint);
		WaterSplash::Contact first{};
		first.continuous = true;
		first.waterHeight = water;
		if (water > WaterSplash::kNoWater * 0.5F && water >= contactPoint.z - kWaterlineBand) {
			first.position = { contactPoint.x, contactPoint.y, water };
			first.normal = { 0.0F, 0.0F, 1.0F };
			first.onWater = true;
		} else {
			first.position = contactPoint;
			first.normal = hit.normal;
		}
		if (outward.Dot(first.normal) < 0.0F)
			outward = outward * -1.0F;
		const float drop = std::max(top.z - first.position.z, 50.0F);
		const float fallSpeed = std::min(std::sqrt(2.0F * WaterSplash::kGravity * drop), kMaximumSheetSpeed);
		first.incomingVelocity = RE::NiPoint3{ 0.0F, 0.0F, -fallSpeed } + outward * kSheetLaunchSpeed;
		first.flux = widthM * settings.sheetThicknessCm * 0.01F * (fallSpeed / WaterSplash::kUnitsPerMeter);
		waterfall.contacts.push_back(first);

		// Water that struck rock runs off along the surface and enters the pool below.
		if (!first.onWater) {
			const float into = -WaterSplash::Normalized(first.incomingVelocity, { 0, 0, -1 }).Dot(first.normal);
			auto runoff = first.incomingVelocity + first.normal * (into * first.incomingVelocity.Length());
			runoff.z = 0.0F;
			const auto runoffDirection = WaterSplash::Normalized(runoff, outward);
			for (std::uint32_t step = 1; step <= kPoolSearchSteps; ++step) {
				const auto probe = first.position + runoffDirection * (kPoolSearchStep * static_cast<float>(step));
				const float poolHeight = WaterHeightAt(probe);
				if (poolHeight <= WaterSplash::kNoWater * 0.5F || poolHeight > first.position.z)
					continue;
				const auto ground = CastRay({ probe.x, probe.y, first.position.z + kContactSearchUp }, { probe.x, probe.y, poolHeight - kContactSearchDown });
				if (ground.hit && ground.position.z > poolHeight)
					continue;
				WaterSplash::Contact pool{};
				pool.continuous = true;
				pool.onWater = true;
				pool.position = { probe.x, probe.y, poolHeight };
				pool.waterHeight = poolHeight;
				const float horizontal = (first.incomingVelocity - first.normal * first.normal.Dot(first.incomingVelocity)).Length() * 0.6F;
				const float vertical = std::sqrt(2.0F * WaterSplash::kGravity * std::max(first.position.z - poolHeight, 1.0F));
				pool.incomingVelocity = runoffDirection * horizontal + RE::NiPoint3{ 0.0F, 0.0F, -vertical };
				pool.flux = first.flux * 0.8F;
				waterfall.contacts.push_back(pool);
				break;
			}
		}
		waterfalls.push_back(std::move(waterfall));
		return RE::BSContainer::ForEachResult::kContinue;
	});
}

void PhysicalWaterSplashes::EmitWaterfalls(double a_now, float a_range, const RE::NiPoint3& a_center)
{
	for (auto& waterfall : waterfalls) {
		if (a_now < waterfall.nextEmitSeconds)
			continue;
		const auto tick = static_cast<std::uint32_t>(waterfall.nextEmitSeconds / kEmitInterval);
		waterfall.nextEmitSeconds += kEmitInterval;
		if (a_now - waterfall.nextEmitSeconds > 1.0)
			waterfall.nextEmitSeconds = a_now + kEmitInterval;
		for (std::uint32_t i = 0; i < waterfall.contacts.size(); ++i) {
			const auto& contact = waterfall.contacts[i];
			if (contact.position.GetDistance(a_center) > a_range)
				continue;
			Splash(contact, kEmitInterval, waterfall.seed ^ (tick * 0x9E3779B9U) ^ (i * 0x85EBCA6BU));
		}
	}
}

void PhysicalWaterSplashes::TrackDisturbances(const RE::NiPoint3& a_center, float a_range)
{
	const float delta = std::clamp(RE::GetSecondsSinceLastFrame(), 1.0e-3F, 0.25F);
	const auto visit = [&](RE::TESObjectREFR* a_reference, bool a_actor) {
		if (!a_reference || !a_reference->Is3DLoaded() || a_reference->IsDisabled())
			return;
		const auto position = a_reference->GetPosition();
		if (position.GetDistance(a_center) > a_range)
			return;
		const float water = a_actor ? a_reference->GetWaterHeight() : WaterHeightAt(position);
		const auto key = a_reference->GetHandle().native_handle();
		auto& body = trackedBodies[key];
		const bool hasWater = std::isfinite(water) && water > WaterSplash::kNoWater * 0.5F && water < 1.0e6F;
		const bool above = !hasWater || position.z > water + kWaterlineBand;
		if (!body.valid || frame - body.lastFrame > 2U) {
			body = { position, above, true, frame };
			return;
		}
		RE::NiPoint3 velocity{};
		a_reference->GetLinearVelocity(velocity);
		if (!(velocity.Length() > 0.0F))
			velocity = (position - body.lastPosition) / delta;

		WaterSplash::Contact contact{};
		contact.onWater = true;
		contact.waterHeight = water;
		contact.normal = { 0.0F, 0.0F, 1.0F };
		contact.incomingVelocity = velocity;
		if (hasWater && body.wasAboveWater && !above) {
			const float t = std::clamp((body.lastPosition.z - water) / std::max(body.lastPosition.z - position.z, 1.0e-3F), 0.0F, 1.0F);
			const auto crossing = body.lastPosition + (position - body.lastPosition) * t;
			contact.position = { crossing.x, crossing.y, water };
			const float speedFactor = std::clamp(velocity.Length() / (5.0F * WaterSplash::kUnitsPerMeter), 0.1F, 1.5F);
			contact.flux = (a_actor ? kActorEntryVolume * std::max(a_reference->GetHeight() / 128.0F, 0.2F) : kProjectileVolume) * speedFactor;
			contact.engineHandled = a_actor;  // the game ripples where actors break the surface
			Splash(contact, 1.0F, key ^ static_cast<std::uint32_t>(frame));
		} else if (a_actor && hasWater && !above && position.z > water - 120.0F) {
			RE::NiPoint3 horizontal{ velocity.x, velocity.y, 0.0F };
			const float speed = horizontal.Length();
			if (speed > kWadeSpraySpeed && (frame + key) % 6U == 0U) {
				contact.position = { position.x, position.y, water };
				contact.incomingVelocity = horizontal + RE::NiPoint3{ 0.0F, 0.0F, -0.35F * speed };
				contact.normal = WaterSplash::Normalized(horizontal * -1.0F + RE::NiPoint3{ 0, 0, speed }, { 0, 0, 1 });
				contact.flux = kActorEntryVolume * 0.08F * std::min(speed / kWadeSpraySpeed, 3.0F);
				contact.engineHandled = true;
				Splash(contact, 1.0F, key ^ static_cast<std::uint32_t>(frame));
			}
		}
		body.lastPosition = position;
		body.wasAboveWater = above;
		body.lastFrame = frame;
	};

	if (settings.actorSplashes) {
		visit(globals::game::player, true);
		if (auto* processLists = RE::ProcessLists::GetSingleton()) {
			for (auto& handle : processLists->highActorHandles) {
				if (auto actor = handle.get())
					visit(actor.get(), true);
			}
		}
	}
	if (settings.projectileSplashes) {
		if (auto* manager = RE::Projectile::Manager::GetSingleton()) {
			RE::BSSpinLockGuard guard(manager->projectileLock);
			for (auto* list : { &manager->limited, &manager->unlimited }) {
				for (auto& handle : *list) {
					if (auto projectile = handle.get())
						visit(projectile.get(), false);
				}
			}
		}
	}
	std::erase_if(trackedBodies, [&](const auto& a_entry) { return frame - a_entry.second.lastFrame > 120U; });
}

void PhysicalWaterSplashes::Splash(const WaterSplash::Contact& a_contact, float a_seconds, std::uint32_t a_seed)
{
	const auto spray = WaterSplash::ComputeSpray(a_contact, settings.flowScale, settings.dropSizeScale);
	if (!spray.valid)
		return;
	++splashCount;
	const float span = a_contact.continuous ? a_seconds : 1.0F;
	const float impactSpeed = a_contact.incomingVelocity.Length() / WaterSplash::kUnitsPerMeter;

	// The water's own response comes from the physical splash, never from the drawn particles.
	if (a_contact.onWater) {
		if (a_contact.engineHandled) {
			++engineHandledImpacts;
		} else {
			float splashed = 0.0F;
			for (const auto& c : spray.classes)
				splashed += c.massRate;
			const float arrivingMass = WaterSplash::kWaterDensity * a_contact.flux * std::max(settings.flowScale, 0.0F);
			ripples.Add(a_contact.position, (arrivingMass - splashed) * span * impactSpeed * 0.5F, settings.rippleCellSize);
		}
	}

	const auto wind = CurrentWind();
	std::unordered_map<std::int64_t, float> surfaceCache;
	const auto surface = [&](const RE::NiPoint3& a_point) {
		const auto key = (static_cast<std::int64_t>(std::floor(a_point.x / 128.0F)) << 32) ^ static_cast<std::int64_t>(std::floor(a_point.y / 128.0F) + 0x7FFFFFFF);
		if (auto it = surfaceCache.find(key); it != surfaceCache.end())
			return it->second;
		const float height = WaterHeightAt(a_point);
		surfaceCache.emplace(key, height);
		return height;
	};
	const float floor = std::min(a_contact.position.z, a_contact.waterHeight > WaterSplash::kNoWater * 0.5F ? a_contact.waterHeight : a_contact.position.z) - 600.0F;
	for (std::uint32_t c = 0; c < WaterSplash::kSizeClassCount; ++c) {
		const float parcelMass = spray.classes[c].massRate * span / static_cast<float>(kParcelsPerClass);
		if (!(parcelMass > 0.0F))
			continue;
		for (std::uint32_t i = 0; i < kParcelsPerClass; ++i) {
			const auto velocity = WaterSplash::ParcelVelocity(spray, c, a_seed + c * 101U, i);
			const auto landing = WaterSplash::FlyParcel(a_contact.position + a_contact.normal * 2.0F, velocity,
				static_cast<WaterSplash::SizeClass>(c), wind, surface, floor);
			if (landing.inWater)
				ripples.Add(landing.position, parcelMass * landing.velocity.Length() / WaterSplash::kUnitsPerMeter, settings.rippleCellSize);
		}
	}

	QueueVisualBursts(a_contact, spray, span, a_seed);
}

void PhysicalWaterSplashes::QueueVisualBursts(const WaterSplash::Contact& a_contact, const WaterSplash::Spray& a_spray, float a_seconds, std::uint32_t a_seed)
{
	auto& runtime = ParticleRuntime::GetSingleton();
	for (std::uint32_t c = 0; c < WaterSplash::kSizeClassCount; ++c) {
		const auto& spray = a_spray.classes[c];
		const float mass = spray.massRate * a_seconds;
		const auto count = static_cast<std::uint32_t>(std::min(
			std::round(std::max(settings.visualDensity, 0.0F) * kVisualCountScale[c] * std::sqrt(std::max(mass, 0.0F))),
			static_cast<float>(kMaximumBurstCount)));
		if (count == 0 || templates[c] == kInvalidRoute)
			continue;
		BurstRequestGPU request{};
		request.origin = ToFloat3(a_contact.position + a_contact.normal * 1.0F);
		request.strength = 1.0F;
		request.forward = ToFloat3(a_spray.axis);
		request.right = ToFloat3(a_spray.right);
		request.vertical = ToFloat3(a_spray.up);
		request.seed = a_seed + c * 7919U;
		request.count = count;
		request.particleTemplate = templates[c];
		request.initialSpeed = Uniform(spray.minimumSpeed, spray.maximumSpeed);
		request.horizontalAngleDegrees = Uniform(-a_spray.coneDegrees, a_spray.coneDegrees);
		request.verticalAngleDegrees = Uniform(-a_spray.coneDegrees * 0.6F, a_spray.coneDegrees * 0.6F);
		const float lifetime = std::max(settings.dropletLifetime, 0.2F) * kLifetimeScale[c];
		request.lifetime = Uniform(lifetime * 0.5F, lifetime);
		request.radius = Uniform(spray.radius * 0.7F, spray.radius * 1.3F);
		request.opacity = Uniform(0.45F, 0.9F);
		request.generalScalar = 1.0F;
		request.ownerFeature = ownerFeature;
		request.emissionSpan = a_contact.continuous ? a_seconds : 0.0F;
		request.spawnShape = static_cast<std::uint32_t>(EmitterShape::kPoint);
		request.spawnPlacement = static_cast<std::uint32_t>(SpawnPlacement::kDirect);
		if (runtime.QueueBurst(request))
			++visualBurstCount;
	}
}

void PhysicalWaterSplashes::FlushRipples(double a_now)
{
	lastRippleFlushSeconds = a_now;
	auto* waterSystem = RE::TESWaterSystem::GetSingleton();
	for (const auto& ripple : ripples.Flush()) {
		if (!waterSystem || !(settings.rippleStrength > 0.0F))
			continue;
		const float scale = std::clamp(0.35F * std::sqrt(ripple.impulse), 0.15F, 3.0F) * settings.rippleStrength;
		waterSystem->AddRipple(ripple.position, scale);
		++rippleCount;
	}
}

#define I18N_KEY_PREFIX "feature.physical_water_splashes."

void PhysicalWaterSplashes::DrawSettings()
{
	if (ImGui::Checkbox(T(TKEY("enabled"), "Enable Physical Water Splashes"), &settings.enabled))
		ConfigureRuntime();
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Droplets and spray where water strikes rock, pools and anything that breaks still water."));

	ImGui::SeparatorText(T(TKEY("sources"), "Sources"));
	ImGui::Checkbox(T(TKEY("waterfalls"), "Waterfalls"), &settings.waterfalls);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("waterfalls_tooltip"), "Waterfalls throw spray where they strike rock and where the runoff enters the pool."));
	ImGui::Checkbox(T(TKEY("actor_splashes"), "People and creatures"), &settings.actorSplashes);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("actor_splashes_tooltip"), "Splashes when anyone enters water, and spray kicked up wading or swimming fast."));
	ImGui::Checkbox(T(TKEY("projectile_splashes"), "Arrows and projectiles"), &settings.projectileSplashes);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("projectile_splashes_tooltip"), "Splashes where arrows, bolts and spells strike the water."));
	ImGui::SliderFloat(T(TKEY("source_range"), "Range (m)"), &settings.sourceRangeMeters, 10.0F, 200.0F, "%.0f m", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("source_range_tooltip"), "Water within this distance of the player splashes. Measured from the player, not the camera."));

	ImGui::SeparatorText(T(TKEY("water"), "Water"));
	ImGui::SliderFloat(T(TKEY("flow_scale"), "Water amount"), &settings.flowScale, 0.1F, 4.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("flow_scale_tooltip"), "Scales how much water every source carries, which sets both the spray and the ripples."));
	ImGui::SliderFloat(T(TKEY("sheet_thickness"), "Waterfall sheet thickness (cm)"), &settings.sheetThicknessCm, 0.5F, 20.0F, "%.1f cm", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("sheet_thickness_tooltip"), "How thick a waterfall's falling sheet is. With its width and speed this sets how much water it carries."));
	ImGui::SliderFloat(T(TKEY("ripple_strength"), "Ripple strength"), &settings.rippleStrength, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ripple_strength_tooltip"), "How strongly impacts and falling droplets ripple the water. 0 turns splash ripples off."));
	ImGui::SliderFloat(T(TKEY("ripple_cell"), "Ripple merge distance"), &settings.rippleCellSize, 16.0F, 256.0F, "%.0f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("ripple_cell_tooltip"), "Impacts closer together than this, in game units, merge into one ripple."));

	ImGui::SeparatorText(T(TKEY("droplets"), "Droplets"));
	ImGui::SliderFloat(T(TKEY("drop_size"), "Droplet size"), &settings.dropSizeScale, 0.25F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("drop_size_tooltip"), "Scales the drawn droplets. Faster impacts still break water into finer spray."));
	ImGui::SliderFloat(T(TKEY("droplet_lifetime"), "Droplet lifetime (s)"), &settings.dropletLifetime, 0.5F, 8.0F, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("droplet_lifetime_tooltip"), "Longest a droplet stays airborne before it fades. Fine mist lasts longer."));
	ImGui::SliderFloat(T(TKEY("visual_density"), "Visible droplets"), &settings.visualDensity, 0.0F, 3.0F, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("visual_density_tooltip"), "How many droplets are drawn. Only changes what you see; the water's ripples stay the same."));

}

void PhysicalWaterSplashes::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;
	ImGui::Text("Waterfalls: %zu", waterfalls.size());
	ImGui::Text("Splashes: %llu, bursts: %llu, ripples: %llu", static_cast<unsigned long long>(splashCount),
		static_cast<unsigned long long>(visualBurstCount), static_cast<unsigned long long>(rippleCount));
	ImGui::Text("Impacts the game already rippled: %llu", static_cast<unsigned long long>(engineHandledImpacts));
}

#undef I18N_KEY_PREFIX

json PhysicalWaterSplashes::GetDiagnostics()
{
	json waterfallList = json::array();
	for (const auto& waterfall : waterfalls) {
		json contacts = json::array();
		for (const auto& contact : waterfall.contacts) {
			const auto spray = WaterSplash::ComputeSpray(contact, settings.flowScale, settings.dropSizeScale);
			contacts.push_back({ { "position", { contact.position.x, contact.position.y, contact.position.z } },
				{ "normal", { contact.normal.x, contact.normal.y, contact.normal.z } },
				{ "speed", contact.incomingVelocity.Length() / WaterSplash::kUnitsPerMeter },
				{ "flux", contact.flux },
				{ "onWater", contact.onWater },
				{ "headOn", spray.headOn },
				{ "coneDegrees", spray.coneDegrees } });
		}
		waterfallList.push_back({ { "reference", waterfall.reference.native_handle() }, { "contacts", contacts } });
	}
	return {
		{ "waterfalls", waterfallList },
		{ "splashes", splashCount },
		{ "visualBursts", visualBurstCount },
		{ "ripples", rippleCount },
		{ "engineHandledImpacts", engineHandledImpacts },
		{ "trackedBodies", trackedBodies.size() },
	};
}

void PhysicalWaterSplashes::LoadSettings(json& a_json)
{
	settings = a_json;
	settings.sourceRangeMeters = std::clamp(settings.sourceRangeMeters, 10.0F, 200.0F);
	settings.flowScale = std::clamp(settings.flowScale, 0.1F, 4.0F);
	settings.sheetThicknessCm = std::clamp(settings.sheetThicknessCm, 0.5F, 20.0F);
	settings.visualDensity = std::clamp(settings.visualDensity, 0.0F, 3.0F);
	settings.dropSizeScale = std::clamp(settings.dropSizeScale, 0.25F, 3.0F);
	settings.dropletLifetime = std::clamp(settings.dropletLifetime, 0.5F, 8.0F);
	settings.rippleStrength = std::clamp(settings.rippleStrength, 0.0F, 3.0F);
	settings.rippleCellSize = std::clamp(settings.rippleCellSize, 16.0F, 256.0F);
	if (runtimeConfigured)
		ConfigureRuntime();
}

void PhysicalWaterSplashes::SaveSettings(json& a_json)
{
	a_json = settings;
}

void PhysicalWaterSplashes::RestoreDefaultSettings()
{
	settings = {};
	if (runtimeConfigured)
		ConfigureRuntime();
}
