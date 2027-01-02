#pragma once

#include "Buffer.h"
#include "Feature.h"
#include "Features/ScreenSpacePhysicalParticles/Core/ParticleRuntime.h"
#include "Features/ScreenSpacePhysicalParticles/PhysicalRain/RainPhysics.h"

#include <array>
#include <atomic>
#include <memory>
#include <utility>
#include <vector>
#include <winrt/base.h>

/**
 * @brief Rain as falling drops that hit, bead, drip and run off.
 *
 * Drops in three size bands fall at their own terminal speed and ride the wind. Where a drop
 * strikes a surface it splashes, then beads and runs down the slope, dripping off edges. On the
 * ground, water gathers and runs downhill on a grid around the player; where it reaches a lake,
 * river or the sea it ripples the water and is gone. The water bodies never rise.
 */
struct PhysicalRain final :
	Feature,
	ScreenSpacePhysicalParticles::Core::IParticleRuntimeObserver
{
public:
	struct Settings
	{
		bool enabled{ true };
		bool replaceGameRain{ true };
		bool beading{ true };
		bool runoff{ true };
		float density{ 8.0F };
		float windInfluence{ 0.6F };
		float streakSeconds{ 0.02F };
		float dropWidth{ 0.3F };
		float splashScale{ 1.0F };
		float beadLifetime{ 1.2F };
		float opacity{ 0.35F };
		float brightness{ 1.0F };
		float runoffRate{ 1.0F };
		float infiltrationMmPerHour{ 18.0F };
		float rippleStrength{ 1.0F };
		float stormSwell{ 1.0F };
		float spawnRadiusMeters{ 14.0F };
		float spawnHeightMeters{ 10.0F };
		std::uint32_t maximumParticles{ 65536U };
	};

	std::string GetName() override { return "Physical Rain"; }
	std::string GetDisplayName() override { return T("feature.physical_rain.name", "Physical Rain"); }
	std::string GetShortName() override { return "PhysicalRain"; }
	bool SupportsVR() override { return true; }
	std::string_view GetCategory() const override { return FeatureCategories::kParticles; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	void SetupResources() override;
	/** @brief Hides the game's rain streaks while Physical Rain replaces them. */
	void PostPostLoad() override;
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

	/** @brief True while the game's rain is replaced this frame. */
	[[nodiscard]] bool SuppressNativeRain() const noexcept { return suppressNative.load(std::memory_order_acquire); }

	PhysicalRain();
	~PhysicalRain() override;

	Settings settings{};

private:
	static constexpr std::uint32_t kStreamCount = 12U;
	static constexpr std::uint32_t kRunoffGridSize = 48U;

	struct alignas(16) RenderCB
	{
		std::uint32_t visibleSegmentBase{};
		std::uint32_t particleCapacity{};
		std::uint32_t sceneGammaTarget{};
		float time{};
		float opacity{ 1.0F };
		float brightness{ 1.0F };
		float streakSeconds{};
		float splashSeconds{};
		std::uint32_t flightProfiles[4]{};
		float axisRatios[4]{};
		std::uint32_t beadProfile{};
		std::uint32_t rivuletProfile{};
		float splashScale{ 1.0F };
		float pad{};
	};
	STATIC_ASSERT_ALIGNAS_16(RenderCB);

	class Renderer;

	void SetupRuntime();
	void ConfigureRuntime();
	void SetupGraphics();
	[[nodiscard]] bool RendererReady() const noexcept;
	void Draw(const ScreenSpacePhysicalParticles::Core::ParticleRenderContext& a_context);
	void UpdateWeather();
	void UpdateEmitters();
	void StopRain(bool a_drain) noexcept;
	void StopStreams() noexcept;
	[[nodiscard]] float RainfallRate() const noexcept;
	[[nodiscard]] float AirborneSeconds(PhysicalRainPhysics::DropSize a_size) const noexcept;

	void UpdateRunoff(const RE::NiPoint3& a_player);
	void SampleRunoffGround(float a_referenceZ);
	void UpdateStreams();

	ScreenSpacePhysicalParticles::Core::FeatureID ownerFeature{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::RenderClassID renderClass{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	std::array<ScreenSpacePhysicalParticles::Core::SimulationProfileID, PhysicalRainPhysics::kDropSizeCount> flightProfiles{};
	std::array<ScreenSpacePhysicalParticles::Core::ParticleTemplateID, PhysicalRainPhysics::kDropSizeCount> dropTemplates{};
	std::array<ScreenSpacePhysicalParticles::Core::EmissionProfileID, PhysicalRainPhysics::kDropSizeCount> fallProfiles{};
	std::array<ScreenSpacePhysicalParticles::Core::EmitterHandle, PhysicalRainPhysics::kDropSizeCount> dropEmitters{};
	ScreenSpacePhysicalParticles::Core::SimulationProfileID beadProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::SimulationProfileID rivuletProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::ParticleTemplateID rivuletTemplate{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::EmissionProfileID seepProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	std::array<ScreenSpacePhysicalParticles::Core::EmitterHandle, kStreamCount> streamEmitters{};
	bool configured{};
	bool graphicsFailed{};
	bool emittersDirty{ true };
	bool emittersPlaced{};
	std::atomic_bool resetPending{};
	std::atomic_bool suppressNative{};

	float intensity{};
	float storm{};
	std::array<float, PhysicalRainPhysics::kDropSizeCount> shares{ 1.0F, 0.0F, 0.0F };
	float3 emitterCenter{};
	float4 viewSector{ 0.0F, RE::NI_PI, 1.0F, 1.0F };
	RE::FormID lastWorldspaceKey{};

	PhysicalRainPhysics::RunoffGrid runoffGrid;
	int runoffOriginX{};
	int runoffOriginY{};
	bool runoffPlaced{};
	std::uint32_t runoffSampleCursor{};
	float runoffStepAccumulator{};
	float rippleAccumulator{};
	float deliveredLitres{};
	std::uint64_t rippleCount{};

	std::unique_ptr<Renderer> renderer;
	std::unique_ptr<ConstantBuffer> renderCB;
	winrt::com_ptr<ID3D11VertexShader> vertexShader;
	winrt::com_ptr<ID3D11PixelShader> pixelShader;
	winrt::com_ptr<ID3D11BlendState> blendState;
	winrt::com_ptr<ID3D11DepthStencilState> depthState;
	winrt::com_ptr<ID3D11RasterizerState> rasterizerState;
};
