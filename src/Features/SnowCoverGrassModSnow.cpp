#include "SnowCoverGrassModSnow.h"

#include "Features/SnowCover.h"
#include "GpuPass.h"
#include "Globals.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/D3D11StateBackup.h"
#include "Utils/Game.h"

#include <Psapi.h>

namespace
{
	constexpr wchar_t kGrassModule[] = L"NMN_GrassSystem.dll";
	constexpr uint32_t kModuleRetryInterval = 256;
	constexpr UINT kThreadGroupSize = 8;
	constexpr UINT kSnowMapSlot = 44;

	struct DrawIndexedInstancedIndirect
	{
		static void thunk(ID3D11DeviceContext* a_context, ID3D11Buffer* a_args, UINT a_offset)
		{
			auto& grass = globals::features::snowCover.grassModSnow;
			const bool snow = grass.BeginGrassDraw(a_context, _ReturnAddress());
			func(a_context, a_args, a_offset);
			if (snow)
				grass.EndGrassDraw(a_context);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct DrawInstancedIndirect
	{
		static void thunk(ID3D11DeviceContext* a_context, ID3D11Buffer* a_args, UINT a_offset)
		{
			auto& grass = globals::features::snowCover.grassModSnow;
			const bool snow = grass.BeginGrassDraw(a_context, _ReturnAddress());
			func(a_context, a_args, a_offset);
			if (snow)
				grass.EndGrassDraw(a_context);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void SnowCoverGrassModSnow::Install()
{
	if (installed || !globals::d3d::context)
		return;
	installed = true;
	stl::detour_vfunc<39, DrawIndexedInstancedIndirect>(globals::d3d::context);
	stl::detour_vfunc<40, DrawInstancedIndirect>(globals::d3d::context);
	logger::info("[Snow Cover] Installed indirect draw hooks for grass mods");
}

bool SnowCoverGrassModSnow::IsGrassModuleCall(void* a_caller)
{
	if (!moduleBegin) {
		if (moduleLookups++ % kModuleRetryInterval != 0)
			return false;
		const HMODULE module = GetModuleHandleW(kGrassModule);
		MODULEINFO info{};
		if (!module || !GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)))
			return false;
		moduleBegin = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
		moduleEnd = moduleBegin + info.SizeOfImage;
		logger::info("[Snow Cover] Found {}; its grass gets snow", Util::WStringToString(kGrassModule));
	}
	const auto caller = reinterpret_cast<uintptr_t>(a_caller);
	return caller >= moduleBegin && caller < moduleEnd;
}

bool SnowCoverGrassModSnow::IsSnowing() const
{
	const auto* player = globals::game::player;
	return player && globals::features::snowCover.SnowAmountAt(player->GetPosition()) > kMinSnowAmount;
}

bool SnowCoverGrassModSnow::BeginGrassDraw(ID3D11DeviceContext* a_context, void* a_caller)
{
	auto& snowCover = globals::features::snowCover;
	if (failed || drawActive || a_context != globals::d3d::context || !enabled.load(std::memory_order_relaxed) || !snowCover.loaded)
		return false;
	if (!IsGrassModuleCall(a_caller) || Util::IsInterior() || !IsSnowing())
		return false;

	auto& main = globals::game::renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
	auto* mainTexture = Util::AsReal(main.texture);
	if (!mainTexture || !main.SRV || !snowCover.views.back())
		return false;

	winrt::com_ptr<ID3D11RenderTargetView> boundTarget;
	a_context->OMGetRenderTargets(1, boundTarget.put(), nullptr);
	if (!boundTarget)
		return false;
	winrt::com_ptr<ID3D11Resource> boundResource;
	boundTarget->GetResource(boundResource.put());
	if (boundResource.get() != mainTexture)
		return false;

	D3D11_TEXTURE2D_DESC desc{};
	mainTexture->GetDesc(&desc);
	if (!EnsureResources(desc))
		return false;

	if (groundFrame.IsNewFrame())
		UpdateGround();
	a_context->CopyResource(beforeGrass->resource.get(), mainTexture);
	drawActive = true;
	return true;
}

void SnowCoverGrassModSnow::EndGrassDraw(ID3D11DeviceContext* a_context)
{
	drawActive = false;
	auto* renderer = globals::game::renderer;
	auto& main = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
	auto& depth = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];

	Util::D3D11FullStateBackup backup;
	backup.Save(a_context);
	a_context->OMSetRenderTargets(0, nullptr, nullptr);
	{
		CS_GPU_PASS("SnowCover::GrassModSnow");
		const GrassModSnowCB data{
			.GroundOrigin = uploadedOrigin,
			.GroundTexelSize = kGroundTexelSize,
			.GroundTexels = static_cast<float>(kGroundTexels),
			.BladeHeight = kBladeHeight,
			.ChangeThreshold = kChangeThreshold,
			.SnowBrightness = kSnowBrightness,
			.TipSoftness = kTipSoftness
		};
		constants->Update(data);

		ID3D11ShaderResourceView* views[4]{ beforeGrass->srv.get(), Util::AsReal(main.SRV), Util::AsReal(depth.depthSRV), groundHeight->srv.get() };
		a_context->CSSetShaderResources(0, ARRAYSIZE(views), views);
		ID3D11ShaderResourceView* snowMap = globals::features::snowCover.views.back().get();
		a_context->CSSetShaderResources(kSnowMapSlot, 1, &snowMap);
		ID3D11UnorderedAccessView* uav = snowedGrass->uav.get();
		a_context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
		ID3D11Buffer* cb = constants->CB();
		a_context->CSSetConstantBuffers(0, 1, &cb);
		ID3D11Buffer* perFrame = *globals::game::perFrame.get();
		a_context->CSSetConstantBuffers(12, 1, &perFrame);
		if (globals::game::isVR) {
			ID3D11Buffer* vrBuffer = Util::AsReal(RE::BSGraphics::Renderer::GetVRRenderDataBuffer());
			a_context->CSSetConstantBuffers(13, 1, &vrBuffer);
		}
		globals::state->BindSharedDataCS(a_context);
		ID3D11SamplerState* samplerState = sampler.get();
		a_context->CSSetSamplers(0, 1, &samplerState);
		a_context->CSSetShader(shader.get(), nullptr, 0);
		const auto& desc = snowedGrass->desc;
		a_context->Dispatch((desc.Width + kThreadGroupSize - 1) / kThreadGroupSize, (desc.Height + kThreadGroupSize - 1) / kThreadGroupSize, 1);

		ID3D11UnorderedAccessView* nullUAV = nullptr;
		a_context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
		ID3D11ShaderResourceView* nullViews[4]{};
		a_context->CSSetShaderResources(0, ARRAYSIZE(nullViews), nullViews);
		a_context->CopyResource(Util::AsReal(main.texture), snowedGrass->resource.get());
	}
	backup.Restore(a_context);
}

bool SnowCoverGrassModSnow::EnsureResources(const D3D11_TEXTURE2D_DESC& a_target)
{
	if (beforeGrass && beforeGrass->desc.Width == a_target.Width && beforeGrass->desc.Height == a_target.Height && beforeGrass->desc.Format == a_target.Format)
		return true;

	auto* device = globals::d3d::device;
	UINT support = 0;
	if (FAILED(device->CheckFormatSupport(a_target.Format, &support)) || !(support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)) {
		logger::warn("[Snow Cover] Grass mod snow is off: the colour target format {} takes no compute writes", static_cast<uint32_t>(a_target.Format));
		failed = true;
		return false;
	}

	try {
		D3D11_TEXTURE2D_DESC desc = a_target;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.CPUAccessFlags = 0;
		desc.MiscFlags = 0;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		beforeGrass = std::make_unique<Texture2D>(desc, "SnowCover::GrassModBefore");
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{ .Format = desc.Format, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 } };
		beforeGrass->CreateSRV(srvDesc);

		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		snowedGrass = std::make_unique<Texture2D>(desc, "SnowCover::GrassModSnowed");
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{ .Format = desc.Format, .ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D, .Texture2D = { .MipSlice = 0 } };
		snowedGrass->CreateUAV(uavDesc);

		if (!groundHeight) {
			D3D11_TEXTURE2D_DESC groundDesc{
				.Width = kGroundTexels,
				.Height = kGroundTexels,
				.MipLevels = 1,
				.ArraySize = 1,
				.Format = DXGI_FORMAT_R32_FLOAT,
				.SampleDesc = { 1, 0 },
				.Usage = D3D11_USAGE_DYNAMIC,
				.BindFlags = D3D11_BIND_SHADER_RESOURCE,
				.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE
			};
			groundHeight = std::make_unique<Texture2D>(groundDesc, "SnowCover::GrassModGround");
			D3D11_SHADER_RESOURCE_VIEW_DESC groundSRV{ .Format = groundDesc.Format, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 } };
			groundHeight->CreateSRV(groundSRV);
			pendingGround.assign(kGroundTexels * kGroundTexels, kMissingGround);
		}
		if (!constants)
			constants = std::make_unique<ConstantBuffer>(ConstantBufferDesc<GrassModSnowCB>(), "SnowCover::GrassModSnowCB");
		if (!sampler) {
			D3D11_SAMPLER_DESC samplerDesc{
				.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
				.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
				.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
				.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
				.MaxLOD = D3D11_FLOAT32_MAX
			};
			DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, sampler.put()));
			Util::SetResourceName(sampler.get(), "SnowCover::GrassModSampler");
		}
		if (!shader) {
			shader.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\SnowCover\\GrassModSnowCS.hlsl", { { "SNOW_COVER", "" } }, "cs_5_0")));
			if (!shader)
				throw std::runtime_error("GrassModSnowCS.hlsl did not compile");
			Util::SetResourceName(shader.get(), "SnowCover::GrassModSnowCS");
		}
	} catch (const std::exception& e) {
		logger::error("[Snow Cover] Grass mod snow is off: {}", e.what());
		beforeGrass.reset();
		snowedGrass.reset();
		failed = true;
		return false;
	}
	return true;
}

void SnowCoverGrassModSnow::UpdateGround()
{
	auto* tes = globals::game::tes;
	const auto* player = globals::game::player;
	if (!tes || !player)
		return;

	const auto position = player->GetPosition();
	const float span = kGroundTexelSize * static_cast<float>(kGroundTexels);
	if (nextGroundSample == 0) {
		const float2 origin{ std::floor((position.x - span * 0.5f) / kGroundSnap) * kGroundSnap, std::floor((position.y - span * 0.5f) / kGroundSnap) * kGroundSnap };
		if (origin == uploadedOrigin)
			return;
		pendingOrigin = origin;
	}

	const uint32_t total = kGroundTexels * kGroundTexels;
	const uint32_t end = std::min(total, nextGroundSample + kGroundSamplesPerFrame);
	for (; nextGroundSample < end; ++nextGroundSample) {
		const uint32_t x = nextGroundSample % kGroundTexels;
		const uint32_t y = nextGroundSample / kGroundTexels;
		const RE::NiPoint3 sample{ pendingOrigin.x + (static_cast<float>(x) + 0.5f) * kGroundTexelSize, pendingOrigin.y + (static_cast<float>(y) + 0.5f) * kGroundTexelSize, position.z };
		float height = kMissingGround;
		pendingGround[nextGroundSample] = tes->GetLandHeight(sample, height) ? height : kMissingGround;
	}
	if (nextGroundSample < total)
		return;

	auto* context = globals::d3d::context;
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (SUCCEEDED(context->Map(groundHeight->resource.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
		for (uint32_t row = 0; row < kGroundTexels; ++row)
			std::memcpy(static_cast<std::byte*>(mapped.pData) + row * mapped.RowPitch, pendingGround.data() + row * kGroundTexels, kGroundTexels * sizeof(float));
		context->Unmap(groundHeight->resource.get(), 0);
		uploadedOrigin = pendingOrigin;
	}
	nextGroundSample = 0;
}
