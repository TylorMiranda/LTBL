#pragma once

#include "Buffer.h"

#include <atomic>

/**
 * @brief Lays Snow Cover's snow over grass that another plugin draws itself with indirect draws
 * (Procedural Grass System), tip first, without touching that plugin's files.
 */
class SnowCoverGrassModSnow
{
public:
	/** @brief Installs the indirect-draw hooks once the device exists. */
	void Install();
	/** @brief Called before a hooked indirect draw; copies the colour target when the draw is grass to snow over. */
	bool BeginGrassDraw(ID3D11DeviceContext* a_context, void* a_caller);
	/** @brief Called after a draw that BeginGrassDraw accepted; snows the pixels the draw changed. */
	void EndGrassDraw(ID3D11DeviceContext* a_context);

	std::atomic<bool> enabled{ true };

private:
	struct alignas(16) GrassModSnowCB
	{
		float2 GroundOrigin;
		float GroundTexelSize;
		float GroundTexels;
		float BladeHeight;
		float ChangeThreshold;
		float SnowBrightness;
		float TipSoftness;
	};
	STATIC_ASSERT_ALIGNAS_16(GrassModSnowCB);

	static constexpr uint32_t kGroundTexels = 96;
	static constexpr float kGroundTexelSize = 64.0f;
	static constexpr float kGroundSnap = 512.0f;
	static constexpr uint32_t kGroundSamplesPerFrame = 1024;
	static constexpr float kMissingGround = -1.0e9f;
	static constexpr float kBladeHeight = 55.0f;
	static constexpr float kChangeThreshold = 1.0e-4f;
	static constexpr float kSnowBrightness = 4.0f;
	static constexpr float kTipSoftness = 0.12f;
	static constexpr float kMinSnowAmount = 0.001f;

	bool installed = false;
	bool failed = false;
	bool drawActive = false;
	uintptr_t moduleBegin = 0;
	uintptr_t moduleEnd = 0;
	uint32_t moduleLookups = 0;

	std::unique_ptr<Texture2D> beforeGrass;
	std::unique_ptr<Texture2D> snowedGrass;
	std::unique_ptr<Texture2D> groundHeight;
	std::unique_ptr<ConstantBuffer> constants;
	winrt::com_ptr<ID3D11ComputeShader> shader;
	winrt::com_ptr<ID3D11SamplerState> sampler;

	std::vector<float> pendingGround;
	float2 pendingOrigin{};
	float2 uploadedOrigin{ kMissingGround, kMissingGround };
	uint32_t nextGroundSample = 0;
	Util::FrameChecker groundFrame;

	bool IsGrassModuleCall(void* a_caller);
	bool IsSnowing() const;
	bool EnsureResources(const D3D11_TEXTURE2D_DESC& a_target);
	void UpdateGround();
};
