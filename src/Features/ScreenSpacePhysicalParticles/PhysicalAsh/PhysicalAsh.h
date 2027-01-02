#pragma once

#include "Buffer.h"
#include "Feature.h"
#include "Features/ScreenSpacePhysicalParticles/Actors/CoatingChannel.h"
#include "Features/ScreenSpacePhysicalParticles/Core/ParticleRuntime.h"

#include <atomic>
#include <memory>
#include <utility>
#include <vector>
#include <winrt/base.h>

/**
 * @brief Volcanic ash that falls, drifts and settles in Solstheim's ash weather.
 *
 * Flakes are emitted around the camera while an ash weather is active, carried by the particle
 * runtime's wind field with fall speed, flutter and drag, then rest on the ground or water and fade.
 * Ash that lands on characters dusts them through the actor coating system. The game's own ash
 * particles are hidden while this replaces them.
 */
struct PhysicalAsh final :
    Feature,
    ScreenSpacePhysicalParticles::Core::IParticleRuntimeObserver,
    ScreenSpacePhysicalParticles::ICoatingChannelProvider
{
public:
	/// Rain turns ash on a character to grey runoff and rinses it off in about a minute.
	static constexpr float kActorRainRinsePerSecond = 0.03F;

	struct Settings
	{
		bool enabled{ true };
		bool solstheimOnly{ true };
		bool coatCharacters{ true };
		bool ashSkyAshfall{ true };
		float ashSkyStrength{ 0.2F };
		float density{ 3.0F };
		float fallSpeedMeters{ 0.6F };
		float windInfluence{ 1.5F };
		float flutterStrength{ 1.1F };
		float flutterFrequency{ 0.8F };
		float flakeVariation{ 0.5F };
		float minimumSize{ 0.35F };
		float maximumSize{ 1.1F };
		float lifetime{ 25.0F };
		float groundFade{ 6.0F };
		float waterFade{ 2.0F };
		float opacity{ 0.9F };
		float brightness{ 1.0F };
		float tone{ 0.22F };
		float coatingDuration{ 30.0F };
		float coatingBrightness{ 0.15F };
		float spawnRadiusMeters{ 12.0F };
		float spawnHeightMeters{ 8.0F };
		std::uint32_t maximumParticles{ 32768U };
	};

	std::string GetName() override { return "Physical Ash"; }
	std::string GetDisplayName() override { return T("feature.physical_ash.name", "Physical Ash"); }
	std::string GetShortName() override { return "PhysicalAsh"; }
	bool SupportsVR() override { return true; }
	std::string_view GetCategory() const override { return FeatureCategories::kParticles; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	void SetupResources() override;
	/** @brief Hides the game's ash particles while Physical Ash replaces them. */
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

	ScreenSpacePhysicalParticles::CoatingChannelState CoatingState() const noexcept override;

	/** @brief Ashfall strength for a weather: 1 is a full ash storm, 0 is no ash. */
	[[nodiscard]] float AshIntensity(RE::TESWeather* a_weather, bool a_inSolstheim);
	/** @brief True for precipitation whose texture names ash, wherever it falls. */
	[[nodiscard]] static bool HasAshTexture(RE::TESWeather* a_weather);
	/** @brief True while the game's ash particles are replaced this frame. */
	[[nodiscard]] bool SuppressNativeAsh() const noexcept { return suppressNative.load(std::memory_order_acquire); }

	PhysicalAsh();
	~PhysicalAsh() override;

	Settings settings{};

private:
	struct alignas(16) RenderCB
	{
		std::uint32_t visibleSegmentBase{};
		std::uint32_t particleCapacity{};
		std::uint32_t sceneGammaTarget{};
		float time{};
		float opacity{ 1.0F };
		float brightness{ 1.0F };
		float tone{ 0.22F };
		float pad{};
	};
	STATIC_ASSERT_ALIGNAS_16(RenderCB);

	class Renderer;

	void SetupRuntime();
	void ConfigureRuntime();
	void SetupGraphics();
	[[nodiscard]] bool RendererReady() const noexcept;
	void Draw(const ScreenSpacePhysicalParticles::Core::ParticleRenderContext& a_context);
	void UpdateWeather(bool a_inSolstheim);
	void ResolveDragonbornWeathers();
	void UpdateEmitter();
	void StopAshfall(bool a_drain) noexcept;
	void UpdateCoatingProvider(bool a_active);
	[[nodiscard]] float AshfallRate() const noexcept;

	ScreenSpacePhysicalParticles::Core::FeatureID ownerFeature{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::RenderClassID renderClass{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::SimulationProfileID flightProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::SimulationProfileID restProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::ParticleTemplateID particleTemplate{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::EmissionProfileID emissionProfile{ ScreenSpacePhysicalParticles::Core::kInvalidRoute };
	ScreenSpacePhysicalParticles::Core::EmitterHandle emitter{};
	bool configured{};
	bool graphicsFailed{};
	bool emitterDirty{ true };
	bool emitterPlaced{};
	bool coatingProvider{};
	std::atomic_bool resetPending{};
	std::atomic_bool suppressNative{};

	RE::TESWeather* currentWeather{};
	RE::TESWeather* previousWeather{};
	float weatherProgress{ 1.0F };
	float intensity{};
	bool inSolstheim{};
	float3 emitterCenter{};
	float4 viewSector{ 0.0F, RE::NI_PI, 1.0F, 1.0F };
	RE::FormID lastWorldspaceKey{};
	std::vector<std::pair<RE::TESWeather*, float>> ashSkyWeathers;
	RE::BGSShaderParticleGeometryData* vanillaAshPrecipitation{};
	bool dragonbornResolved{};

	std::unique_ptr<Renderer> renderer;
	std::unique_ptr<ConstantBuffer> renderCB;
	winrt::com_ptr<ID3D11VertexShader> vertexShader;
	winrt::com_ptr<ID3D11PixelShader> pixelShader;
	winrt::com_ptr<ID3D11BlendState> blendState;
	winrt::com_ptr<ID3D11DepthStencilState> depthState;
	winrt::com_ptr<ID3D11RasterizerState> rasterizerState;
};
