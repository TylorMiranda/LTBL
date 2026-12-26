#pragma once

#include "Buffer.h"
#include "Feature.h"
#include "Features/ScreenSpacePhysicalParticles/Core/ParticleRuntime.h"
#include "Features/ScreenSpacePhysicalParticles/PhysicalWaterSplashes/SplashPhysics.h"

#include <array>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <winrt/base.h>

/**
 * @brief Airborne water droplets and spray thrown up where water strikes a surface.
 *
 * Water itself stays with the game's water system (surfaces, flowmaps, ripples). This feature finds
 * where moving water makes contact (waterfalls striking rock or a pool, actors and projectiles
 * entering still water), computes the splash from the incoming velocity, the struck surface's
 * normal and the water flux, and hands the droplets to the particle runtime. The water's response
 * (ripples where droplets fall back in) is computed on the CPU from the same splash, so the camera
 * and the visual particle budget never change it.
 */
struct PhysicalWaterSplashes final : Feature, ScreenSpacePhysicalParticles::Core::IParticleRuntimeObserver
{
public:
	struct Settings
	{
		bool enabled{ true };
		bool waterfalls{ true };
		bool actorSplashes{ true };
		bool projectileSplashes{ true };
		float sourceRangeMeters{ 70.0F };
		float flowScale{ 1.0F };
		float sheetThicknessCm{ 3.0F };
		float visualDensity{ 1.0F };
		std::uint32_t maximumDroplets{ 0 };
		float dropSizeScale{ 1.0F };
		float dropletLifetime{ 3.0F };
		float rippleStrength{ 1.0F };
		float rippleCellSize{ 64.0F };
	};

	std::string GetName() override { return "Physical Water Splashes"; }
	std::string GetDisplayName() override { return T("feature.physical_water_splashes.name", "Physical Water Splashes"); }
	std::string GetShortName() override { return "PhysicalWaterSplashes"; }
	bool SupportsVR() override { return true; }
	std::string_view GetCategory() const override { return FeatureCategories::kParticles; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	void SetupResources() override;
	void EarlyPrepass() override;
	void OnRuntimeReset() override;
	void ClearShaderCache() override;
	void DrawSettings() override;
	bool HasDebugSection() const override { return true; }
	void DrawDebugSection() override;
	json GetDiagnostics() override;
	void LoadSettings(json& a_json) override;
	void SaveSettings(json& a_json) override;
	void RestoreDefaultSettings() override;

	PhysicalWaterSplashes();
	~PhysicalWaterSplashes() override;

	Settings settings{};

private:
	struct alignas(16) RenderCB
	{
		std::uint32_t visibleSegmentBase{};
		std::uint32_t particleCapacity{};
		std::uint32_t sceneGammaTarget{};
		std::uint32_t pad{};
	};
	STATIC_ASSERT_ALIGNAS_16(RenderCB);

	class Renderer;

	struct Waterfall
	{
		RE::ObjectRefHandle reference;
		std::vector<WaterSplash::Contact> contacts;
		double nextEmitSeconds{};
		std::uint32_t seed{};
	};

	struct TrackedBody
	{
		RE::NiPoint3 lastPosition{};
		bool wasAboveWater{ true };
		bool valid{};
		std::uint64_t lastFrame{};
	};

	void SetupRuntime();
	void ConfigureRuntime();
	void SetupGraphics();
	[[nodiscard]] bool RendererReady() const noexcept;
	void Draw(const ScreenSpacePhysicalParticles::Core::ParticleRenderContext& a_context);
	void ResetState();

	void RefreshWaterfalls(const RE::NiPoint3& a_center, float a_range);
	void EmitWaterfalls(double a_now, float a_range, const RE::NiPoint3& a_center);
	void TrackDisturbances(const RE::NiPoint3& a_center, float a_range);
	void Splash(const WaterSplash::Contact& a_contact, float a_seconds, std::uint32_t a_seed);
	void QueueVisualBursts(const WaterSplash::Contact& a_contact, const WaterSplash::Spray& a_spray, float a_seconds, std::uint32_t a_seed);
	void FlushRipples(double a_now);

	ScreenSpacePhysicalParticles::Core::FeatureID ownerFeature{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::RenderClassID renderClass{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	std::array<ScreenSpacePhysicalParticles::Core::SimulationProfileID, WaterSplash::kSizeClassCount> profiles{};
	std::array<ScreenSpacePhysicalParticles::Core::ParticleTemplateID, WaterSplash::kSizeClassCount> templates{};
	bool runtimeConfigured{};
	bool graphicsFailed{};

	std::unique_ptr<Renderer> renderer;
	std::unique_ptr<ConstantBuffer> renderCB;
	winrt::com_ptr<ID3D11VertexShader> vertexShader;
	winrt::com_ptr<ID3D11PixelShader> pixelShader;
	winrt::com_ptr<ID3D11BlendState> blendState;
	winrt::com_ptr<ID3D11DepthStencilState> depthState;
	winrt::com_ptr<ID3D11RasterizerState> rasterizerState;

	std::vector<Waterfall> waterfalls;
	std::unordered_set<RE::FormID> scannedCells;
	std::unordered_map<std::uint32_t, TrackedBody> trackedBodies;
	WaterSplash::RippleAccumulator ripples;
	double lastRippleFlushSeconds{};
	double clockSeconds{};
	std::uint64_t frame{};
	RE::FormID lastWorldspaceKey{};

	std::uint64_t splashCount{};
	std::uint64_t visualBurstCount{};
	std::uint64_t rippleCount{};
	std::uint64_t engineHandledImpacts{};
};
