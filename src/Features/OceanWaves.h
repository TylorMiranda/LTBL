#pragma once

#include "Buffer.h"
#include "Features/OceanWaves/OceanBathymetry.h"
#include "Features/OceanWaves/OceanWaveMath.h"

#include <atomic>
#include <memory>

/**
 * @brief Sea swell, surf and tides on the open sea.
 *
 * One wave function (OceanWaveMath.hlsli) drives the water shader and SampleSurface(): a swell from
 * the open sea whose height and period follow the weather, refraction and breaking over the seabed
 * around the player, wind chop, and a tide from Masser and Secunda that moves the surf line.
 */
struct OceanWaves : Feature
{
	virtual inline std::string GetName() override { return "Ocean Waves"; }
	virtual std::string GetDisplayName() override { return T("feature.ocean_waves.name", "Ocean Waves"); }
	virtual inline std::string GetShortName() override { return "OceanWaves"; }
	virtual inline std::string_view GetShaderDefineName() override { return "OCEAN_WAVES"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kWater; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.ocean_waves.description", "Swell, surf and tides on the open sea."),
			{ T("feature.ocean_waves.key_feature_1", "Swell rolls in from the open sea and grows with the weather"),
				T("feature.ocean_waves.key_feature_2", "Waves turn to meet the beach and break over the shallows"),
				T("feature.ocean_waves.key_feature_3", "Wind chop and whitecaps out at sea"),
				T("feature.ocean_waves.key_feature_4", "Tides from Masser and Secunda move the surf line") } };
	}

	virtual bool HasShaderDefine(RE::BSShader::Type a_type) override { return a_type == RE::BSShader::Type::Water; }
	virtual bool SupportsVR() override { return true; }

	virtual void DrawSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void SetupResources() override;
	virtual void PostPostLoad() override;
	virtual void Prepass() override;

	struct Settings
	{
		float SwellStrength = 1.0f;
		float ChopStrength = 1.0f;
		float TidalRange = 0.6f;
		float FoamStrength = 1.0f;
	};

	Settings settings;

	/** @brief Constant buffer b7 of the water shader; layout matches OceanWaves.hlsli. */
	struct alignas(16) WaveData
	{
		float swellDirection[2];
		float swellHeight;
		float swellPeriod;
		float windDirection[2];
		float chopHeight;
		float chopPeriod;
		float tide;
		float tideRange;
		float time;
		float iceCover;
		float gridOrigin[2];
		float gridSpacing;
		float gridSize;
		float gridValid;
		float foamStrength;
		float pad[2];
	};
	static_assert(sizeof(WaveData) % 16 == 0);

	/**
	 * @brief The sea surface at a world position, the same surface the water shader draws.
	 * Safe from any thread. Returns false while the player is away from the sea.
	 */
	bool SampleSurface(float a_x, float a_y, OceanWaveMath::OceanWaveSample& o_sample) const;

	/** @brief Marks sea draws and binds the sea state for the water shader. */
	void SetupWaterDraw(const RE::BSRenderPass* a_pass);

private:
	struct GridBuild
	{
		bool active = false;
		int row = 0;
		float seaLevel = 0.0f;
		RE::TESWorldSpace* worldSpace = nullptr;
		OceanBathymetry::Grid grid;
	};

	void UpdateSeaState();
	void UpdateBathymetry();
	OceanWaveMath::float2 WindDirection() const;

	std::unique_ptr<ConstantBuffer> waveDataCB;
	std::unique_ptr<Texture2D> bathymetryTexture;
	WaveData waveData{};
	GridBuild build;
	RE::TESWorldSpace* gridWorldSpace = nullptr;
	bool gridUploaded = false;
	double seconds = 0.0;
	float seaLevel = 0.0f;
	bool seaActive = false;

	std::atomic<std::shared_ptr<const OceanWaveMath::OceanSeaState>> publishedState;
	std::atomic<std::shared_ptr<const OceanBathymetry::Grid>> publishedGrid;
};
