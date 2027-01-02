#include "VanillaFresnel.h"

#include "AutoPBRClassify.h"

#include "../I18n/I18n.h"
#include "Deferred.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "feature.vanilla_fresnel."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	VanillaFresnel::Settings,
	Enable,
	EnableGGX,
	EnableGGXOnGrass,
	EnableDynamicCubemapsConversion,
	EnableEyeSpecialHandling,
	RoughnessMultiplier,
	SpecularRoughnessBlend,
	BaseF0Multiplier,
	MinF0,
	CubemapToF0Multiplier,
	ComplexMaterialF0Multiplier,
	EnableAutoPBR)

namespace
{
	constexpr auto IsEyeDescriptor = static_cast<std::uint32_t>(State::ExtraShaderDescriptors::IsEye);

	bool ContainsEye(std::string_view a_name)
	{
		return Util::IContains(a_name, "eye");
	}

	bool IsEyeTechnique(const RE::BSLightingShader* a_shader)
	{
		return a_shader &&
		       SIE::ShaderCache::GetLightingTechnique(a_shader->currentRawTechnique) == SIE::ShaderCache::LightingShaderTechniques::Eye;
	}

	bool IsEyePass(const RE::BSLightingShader* a_shader, const RE::BSRenderPass* a_pass)
	{
		if (IsEyeTechnique(a_shader)) {
			return true;
		}

		if (!a_pass || !a_pass->shaderProperty) {
			return false;
		}

		const auto* lightingProperty = a_pass->shaderProperty->GetRTTI() == globals::rtti::BSLightingShaderPropertyRTTI.get() ?
		                                   static_cast<const RE::BSLightingShaderProperty*>(a_pass->shaderProperty) :
		                                   nullptr;
		if (!lightingProperty || !lightingProperty->material) {
			return false;
		}

		const auto feature = lightingProperty->material->GetFeature();
		if (feature == RE::BSShaderMaterial::Feature::kEye) {
			return true;
		}

		return feature == RE::BSShaderMaterial::Feature::kEnvironmentMap &&
		       a_pass->geometry &&
		       ContainsEye(a_pass->geometry->name.c_str());
	}

	void UpdateEyePermutation(const RE::BSLightingShader* a_shader, const RE::BSRenderPass* a_pass)
	{
		auto& descriptor = globals::state->permutationData.ExtraShaderDescriptor;
		descriptor &= ~IsEyeDescriptor;

		if (IsEyePass(a_shader, a_pass)) {
			descriptor |= IsEyeDescriptor;
		}
	}

	VanillaFresnel::AutoPBRMaterial LookupAutoPBR(const RE::BSRenderPass* a_pass)
	{
		if (!a_pass || !a_pass->shaderProperty || a_pass->shaderProperty->GetRTTI() != globals::rtti::BSLightingShaderPropertyRTTI.get())
			return VanillaFresnel::AutoPBRMaterial::None;
		const auto* material = static_cast<const RE::BSLightingShaderProperty*>(a_pass->shaderProperty)->material;
		const auto* baseMaterial = material ? static_cast<const RE::BSLightingShaderMaterialBase*>(material) : nullptr;
		const char* path = baseMaterial && baseMaterial->textureSet ? baseMaterial->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
		if (!path)
			return VanillaFresnel::AutoPBRMaterial::None;
		static std::unordered_map<const char*, VanillaFresnel::AutoPBRMaterial> cache;
		if (const auto found = cache.find(path); found != cache.end())
			return found->second;
		return cache.emplace(path, static_cast<VanillaFresnel::AutoPBRMaterial>(AutoPBR::Classify(path))).first->second;
	}

	void UpdateAutoPBRPermutation(const RE::BSRenderPass* a_pass)
	{
		auto& descriptor = globals::state->permutationData.ExtraFeatureDescriptor;
		descriptor &= ~VanillaFresnel::AutoPBRMask;
		const auto& settings = globals::features::vanillaFresnel.settings;
		if (!settings.Enable || !settings.EnableAutoPBR)
			return;
		descriptor |= static_cast<uint32_t>(LookupAutoPBR(a_pass)) << VanillaFresnel::AutoPBRShift;
	}

	struct BSLightingShader_SetupGeometry
	{
		static void thunk(RE::BSLightingShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
		{
			UpdateEyePermutation(a_shader, a_pass);
			UpdateAutoPBRPermutation(a_pass);
			globals::deferred->SetForwardMasks2Target(IsEyeTechnique(a_shader));
			func(a_shader, a_pass, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct BSLightingShader_RestoreGeometry
	{
		static void thunk(RE::BSLightingShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
		{
			func(a_shader, a_pass, a_renderFlags);
			globals::deferred->SetForwardMasks2Target(false);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void VanillaFresnel::PostPostLoad()
{
	stl::write_vfunc<0x6, BSLightingShader_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
	stl::write_vfunc<0x7, BSLightingShader_RestoreGeometry>(RE::VTABLE_BSLightingShader[0]);
	logger::info("[VanillaFresnel] Installed hooks - BSLightingShader_SetupGeometry, BSLightingShader_RestoreGeometry");
}

void VanillaFresnel::RestoreDefaultSettings()
{
	settings = {};
}

void VanillaFresnel::LoadSettings(json& o_json)
{
	settings = o_json;
}

void VanillaFresnel::SaveSettings(json& o_json)
{
	o_json = settings;
}

void VanillaFresnel::DrawSettings()
{
	Util::CheckboxFlag(T(TKEY("enable"), "Enable Vanilla Fresnel"), settings.Enable);
	Util::CheckboxFlag(T(TKEY("enable_ggx"), "Enable Phong to GGX"), settings.EnableGGX);
	Util::CheckboxFlag(T(TKEY("enable_ggx_on_grass"), "Enable Phong to GGX on Grass"), settings.EnableGGXOnGrass);
	if (!settings.EnableGGX) {
		settings.EnableDynamicCubemapsConversion = false;
	}
	ImGui::BeginDisabled(!settings.EnableGGX);
	Util::CheckboxFlag(T(TKEY("enable_dynamic_cubemaps_conversion"), "Enable Auto Cubemaps Conversion"), settings.EnableDynamicCubemapsConversion);
	ImGui::EndDisabled();
	Util::CheckboxFlag(T(TKEY("enable_eye_special_handling"), "Enable Eye Special Handling"), settings.EnableEyeSpecialHandling);
	Util::CheckboxFlag(T(TKEY("enable_auto_pbr"), "Auto PBR"), settings.EnableAutoPBR);
	if (auto _tt = Util::HoverTooltipWrapper()) {
		ImGui::TextWrapped("%s", T(TKEY("enable_auto_pbr_tooltip"), "Gives vanilla textures physically based roughness and metalness by what they are, read from the texture's folder: bark, wood and stone stay matte, cloth is soft, metal reflects, glass and ice shine. True PBR textures and snow are left as they are."));
	}

	ImGui::SliderFloat(T(TKEY("roughness_multiplier"), "Roughness Multiplier"), &settings.RoughnessMultiplier, 0.0f, 10.0f, "%.2f");
	ImGui::SliderFloat(T(TKEY("specular_roughness_blend"), "Specular Roughness Blend"), &settings.SpecularRoughnessBlend, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat(T(TKEY("base_f0_multiplier"), "Base F0 Multiplier"), &settings.BaseF0Multiplier, 0.0f, 10.0f, "%.2f");
	ImGui::SliderFloat(T(TKEY("min_f0"), "Min F0"), &settings.MinF0, 0.0f, 0.04f, "%.3f");
	ImGui::SliderFloat(T(TKEY("cubemap_to_f0_multiplier"), "Cubemap to F0 Multiplier"), &settings.CubemapToF0Multiplier, 0.0f, 10.0f, "%.2f");
	ImGui::SliderFloat(T(TKEY("complex_material_f0_multiplier"), "Complex Material Env F0 Multiplier"), &settings.ComplexMaterialF0Multiplier, 0.0f, 10.0f, "%.2f");
}
