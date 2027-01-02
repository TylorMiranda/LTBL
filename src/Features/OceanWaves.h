#pragma once

#include "Buffer.h"
#include "Features/OceanWaves/OceanBathymetry.h"
#include "Features/OceanWaves/OceanLakeMap.h"
#include "Features/OceanWaves/OceanWaveMath.h"

#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>

/**
 * @brief Sea swell, surf and tides on the open sea.
 *
 * One wave function (OceanWaveMath.hlsli) drives the water shader and SampleSurface(): a swell from
 * the open sea whose height and period follow the weather, refraction and breaking over the seabed
 * around the player, wind chop, and a tide from Masser and Secunda that moves the surf line.
 * Near the camera the sea mesh is tessellated and moved by the same function, swimmers bob and are
 * carried in by the surf, small loose objects ride the waves, and the swash leaves a band of wet sand.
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
				T("feature.ocean_waves.key_feature_4", "Tides from Masser and Secunda move the surf line"),
				T("feature.ocean_waves.key_feature_5", "The sea surface moves, and swimmers and loose objects ride it"),
				T("feature.ocean_waves.key_feature_6", "One water model from the shore to the horizon, on the sea and large lakes") } };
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
	virtual void Reset() override;
	virtual void GameLoaded() override { clearPhysics.store(true, std::memory_order_release); }
	virtual bool WantsDrawHook() const override { return true; }
	virtual void OnDraw() override;

	/** @brief Vertex spacing of the moving sea surface. */
	enum class GeometryQuality : int
	{
		kOff = 0,
		kLow = 1,
		kMedium = 2,
		kHigh = 3
	};

	struct Settings
	{
		float SwellStrength = 1.0f;
		float ChopStrength = 1.0f;
		float TidalRange = 0.6f;
		float FoamStrength = 1.0f;
		int Geometry = static_cast<int>(GeometryQuality::kMedium);
		bool SwimmersBob = true;
		float SurfPush = 1.0f;
		bool FloatingObjects = true;
		bool WetSand = true;
		bool Lakes = true;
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
		float previousTime;
		float wetSandTop;
		float geometrySpacing;
		float geometryFadeStart;
		float geometryFadeEnd;
		float maxTessellation;
		float windSpeed;
		float seaLevel;
		float heightMapValid;
		float lakeFetchScale;
		float heightMapScale[2];
		float heightMapOffset[2];
		float heightMapRange[2];
		float heightMapSize[2];
		float lakeMapOrigin[2];
		float lakeMapTexelSize;
		float lakeMapSize;
	};
	static_assert(sizeof(WaveData) == 160);

	/** @brief This feature's part of the shared FeatureData buffer; layout matches OceanWavesSettings in SharedData.hlsli. */
	struct alignas(16) CommonBufferData
	{
		float seaLevel = 0.0f;
		float wetSandTop = 0.0f;
		float wetSandFade = 1.0f;
		uint32_t enabled = 0;
	};
	static_assert(sizeof(CommonBufferData) == 16);

	/** @brief Wet-sand band for the lighting shader; zeros when the feature is off or there is no sea. */
	CommonBufferData GetCommonBufferData() const;

	/**
	 * @brief The sea surface at a world position, the same surface the water shader draws.
	 * Safe from any thread. Returns false while the player is away from the sea.
	 */
	bool SampleSurface(float a_x, float a_y, OceanWaveMath::OceanWaveSample& o_sample) const;

	/**
	 * @brief Offset of the moving sea surface from the still-water plane at a world position, in game
	 * units, exactly as the water mesh draws it (zero where the surface is flat). Safe from any thread.
	 * @param a_time Wave clock in seconds; pass a negative value for now.
	 */
	bool SampleGeometry(float a_x, float a_y, OceanWaveMath::float3& o_displacement, float a_time = -1.0f) const;

	/** @brief Marks sea draws and binds the sea state for the water shader. */
	void SetupWaterDraw(const RE::BSRenderPass* a_pass);
	/** @brief Takes the tessellation stages off again after a water draw. */
	void RestoreWaterDraw();
	/** @brief Swimmers, surf and floating objects; runs on the main thread after the game update. */
	void UpdatePhysics();

private:
	/** @brief Everything gameplay needs to rebuild the drawn surface, published once a frame. */
	struct Published
	{
		OceanWaveMath::OceanSeaState state;
		OceanWaveMath::OceanGeometry geometry;
		OceanWaveMath::float3 camera;
		float seaLevel = 0.0f;
	};

	/** @brief Hull and domain shaders compiled for one water vertex-shader permutation. */
	struct TessShaders
	{
		winrt::com_ptr<ID3D11HullShader> hull;
		winrt::com_ptr<ID3D11DomainShader> domain;
		std::future<std::pair<winrt::com_ptr<ID3DBlob>, winrt::com_ptr<ID3DBlob>>> pending;
		bool failed = false;
	};

	/** @brief A swimmer's visible bob, applied to its skeleton holder node. */
	struct Bob
	{
		RE::ActorHandle handle;
		float offset = 0.0f;
		RE::NiPoint3 written;
		RE::NiPoint3 localOffset;
		bool active = false;
		uint32_t frame = 0;
	};

	void UpdateIceCover();
	void UpdateHeightMap();
	void UpdateLakeMap();
	void NoteLakePlane(const RE::BSGeometry* a_geometry);
	void BindWaveResources(bool a_tessellation);
	TessShaders* TessShadersFor();
	void UpdateSwimmers(const Published& a_sea, float a_deltaTime);
	void UpdateFloatingObjects(const Published& a_sea, float a_deltaTime);
	void ApplyBob(RE::Actor* a_actor, Bob& a_bob, float a_offset);
	void RestoreBobs();
	OceanWaveMath::float3 GeometryAt(const Published& a_sea, const OceanBathymetry::Grid* a_grid, float a_x, float a_y, float a_time) const;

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

	float iceCover = 0.0f;
	float iceScanTimer = 0.0f;
	std::unordered_map<RE::TESBoundObject*, bool> iceBases;
	CommonBufferData commonData{};

	// Render thread: the baked lake map.
	struct alignas(16) LakeMapData
	{
		float origin[2];
		float texelSize;
		uint32_t size;
		uint32_t planeCount;
		float pad[3];
	};
	static_assert(sizeof(LakeMapData) == 32);
	std::unique_ptr<Texture2D> lakeMapRaw;
	std::unique_ptr<Texture2D> lakeMap;
	std::unique_ptr<StructuredBuffer> lakePlaneBuffer;
	std::unique_ptr<ConstantBuffer> lakeMapCB;
	winrt::com_ptr<ID3D11ComputeShader> lakeBakeCS;
	winrt::com_ptr<ID3D11ComputeShader> lakeDilateCS;
	winrt::com_ptr<ID3D11SamplerState> lakeMapSampler;
	ID3D11SamplerState* savedSampler = nullptr;
	bool samplerBound = false;
	OceanLakeMap::PlaneSet lakePlanes;
	RE::TESWorldSpace* lakeWorldSpace = nullptr;
	float lakeOrigin[2] = { 0.0f, 0.0f };
	float bakedWind[2] = { 0.0f, 0.0f };
	float bakedHeightMapValid = -1.0f;
	const OceanBathymetry::Grid* bakedGrid = nullptr;
	bool lakeMapDirty = true;
	bool lakeMapBaked = false;
	float lakeBakeCooldown = 0.0f;

	// Render thread: tessellation of the current sea draw.
	std::unordered_map<std::string, TessShaders> tessShaders;
	bool tessArmed = false;
	bool tessBound = false;

	// Main thread: swimmers and floating objects.
	std::unordered_map<RE::FormID, Bob> bobs;
	std::vector<RE::ObjectRefHandle> floaters;
	uint32_t physicsFrame = 0;
	uint32_t floaterScanFrame = 0;

	std::atomic<std::shared_ptr<const Published>> publishedSea;
	std::atomic<std::shared_ptr<const OceanBathymetry::Grid>> publishedGrid;
	std::atomic<bool> clearPhysics{ false };
};
