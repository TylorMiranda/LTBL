#ifndef __AUTO_PBR_HLSLI__
#define __AUTO_PBR_HLSLI__

// Surface families set per draw by VanillaFresnel (VanillaFresnel::AutoPBRMaterial).
namespace AutoPBR
{
	static const uint DescriptorShift = 11;
	static const uint DescriptorMask = 0x7;

	static const uint Matte = 1;
	static const uint Cloth = 2;
	static const uint Metal = 3;
	static const uint Polished = 4;
	static const uint Foliage = 5;

	static const float DielectricF0 = 0.04;
	static const float FabricF0 = 0.03;
	static const float MatteRoughness = 0.78;
	static const float ClothRoughness = 0.9;
	static const float FoliageRoughness = 0.6;
	static const float PolishedRoughness = 0.2;
	static const float MetalRoughnessMin = 0.18;
	static const float MetalRoughnessMax = 0.65;
	static const float MetalAlbedoToF0 = 1.6;
	static const float MetalDiffuseKept = 0.15;
	static const float RoughGlossinessKept = 0.25;

	void Apply(inout MaterialProperties material, uint family)
	{
		[branch] if (family == Matte)
		{
			material.Roughness = max(material.Roughness, MatteRoughness);
			material.F0 = min(material.F0, DielectricF0);
			material.Glossiness *= RoughGlossinessKept;
		}
		else if (family == Cloth)
		{
			material.Roughness = max(material.Roughness, ClothRoughness);
			material.F0 = min(material.F0, FabricF0);
			material.Glossiness *= RoughGlossinessKept;
		}
		else if (family == Foliage)
		{
			material.Roughness = max(material.Roughness, FoliageRoughness);
			material.F0 = min(material.F0, FabricF0);
		}
		else if (family == Polished)
		{
			material.Roughness = min(material.Roughness, PolishedRoughness);
			material.F0 = max(material.F0, DielectricF0);
		}
		else if (family == Metal)
		{
			material.F0 = max(material.F0, saturate(material.BaseColor * MetalAlbedoToF0));
			material.BaseColor *= MetalDiffuseKept;
			material.Roughness = clamp(material.Roughness, MetalRoughnessMin, MetalRoughnessMax);
		}
	}
}

#endif  // __AUTO_PBR_HLSLI__
