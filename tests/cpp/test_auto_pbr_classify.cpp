#include "Features/AutoPBRClassify.h"

#include <catch2/catch_test_macros.hpp>

namespace
{
	enum : uint32_t { None, Matte, Cloth, Metal, Polished, Foliage };
}

TEST_CASE("Auto PBR sorts vanilla textures by what they are", "[auto-pbr]")
{
	CHECK(AutoPBR::Classify("textures\\landscape\\trees\\treepineforestbark01.dds") == Matte);
	CHECK(AutoPBR::Classify("textures\\architecture\\farmhouse\\farmhousewoodplanks01.dds") == Matte);
	CHECK(AutoPBR::Classify("textures\\architecture\\whiterun\\wrstonewall01.dds") == Matte);
	CHECK(AutoPBR::Classify("textures\\dungeons\\dwemerruins\\dwemerpipe01.dds") == Metal);
	CHECK(AutoPBR::Classify("textures\\armor\\iron\\ironarmor.dds") == Metal);
	CHECK(AutoPBR::Classify("textures\\armor\\leather\\leatherarmor.dds") == Matte);
	CHECK(AutoPBR::Classify("textures\\clutter\\common\\rug01.dds") == Cloth);
	CHECK(AutoPBR::Classify("textures\\clutter\\soulgem\\soulgemblack.dds") == Polished);
	CHECK(AutoPBR::Classify("textures\\landscape\\plants\\fernleaf01.dds") == Foliage);
}

TEST_CASE("Auto PBR leaves real PBR, snow, characters and lookalike words alone", "[auto-pbr]")
{
	CHECK(AutoPBR::Classify("textures\\pbr\\architecture\\stonewall.dds") == None);
	CHECK(AutoPBR::Classify("textures\\landscape\\snow01.dds") == None);
	CHECK(AutoPBR::Classify("textures\\actors\\character\\female\\femalebody_1.dds") == None);
	CHECK(AutoPBR::Classify("textures\\clutter\\furniture\\chair01.dds") != Cloth);
	CHECK(AutoPBR::Classify("textures\\clutter\\environmentpiece.dds") != Metal);
	CHECK(AutoPBR::Classify("") == None);
}
