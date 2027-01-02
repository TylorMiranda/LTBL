#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace AutoPBR
{
	/** @brief Surface family of a diffuse texture path, matched on whole path words; values match VanillaFresnel::AutoPBRMaterial. */
	inline uint32_t Classify(std::string_view a_diffusePath)
	{
		enum : uint32_t { None, Matte, Cloth, Metal, Polished, Foliage };
		constexpr size_t kMinSubstringMatch = 5;
		std::vector<std::string> tokens;
		std::string token;
		for (const char c : a_diffusePath) {
			if (std::isalpha(static_cast<unsigned char>(c))) {
				token.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
			} else if (!token.empty()) {
				tokens.push_back(std::move(token));
				token.clear();
			}
		}
		if (!token.empty())
			tokens.push_back(std::move(token));
		auto any = [&](std::initializer_list<std::string_view> a_words) {
			return std::ranges::any_of(tokens, [&](const std::string& t) {
				return std::ranges::any_of(a_words, [&](std::string_view w) {
					return t.starts_with(w) || (w.size() >= kMinSubstringMatch && t.find(w) != std::string::npos);
				});
			});
		};
		if (any({ "pbr", "snow", "character", "hair", "eyes", "skin", "water", "effects", "sky", "clouds" }))
			return None;
		if (any({ "glass", "ice", "icicle", "glacier", "crystal", "gem", "jewel", "soulgem", "potion", "bottle", "ceramic", "porcelain", "glaze", "marble", "obsidian" }))
			return Polished;
		if (any({ "leather", "hide", "bone" }))
			return Matte;
		if (any({ "metal", "iron", "steel", "silver", "gold", "copper", "bronze", "brass", "dwemer", "dwarven", "chain", "nail", "lantern", "armor", "weapon", "blade", "sword", "ebony", "orichalcum", "anvil" }))
			return Metal;
		if (any({ "cloth", "fabric", "linen", "wool", "furs", "pelt", "rug", "carpet", "banner", "tapestry", "curtain", "bedroll", "sack", "burlap", "pillow", "clothes" }))
			return Cloth;
		if (any({ "leaf", "leaves", "grass", "fern", "bush", "shrub", "plant", "flower", "moss", "ivy", "vine", "flora", "needle", "branch", "canopy" }))
			return Foliage;
		if (any({ "bark", "wood", "log", "plank", "stump", "tree", "stone", "rock", "cliff", "mountain", "brick", "cobble", "plaster", "mortar", "clay", "dirt", "mud", "ground", "landscape", "thatch", "hay", "straw", "rope", "leather", "bone", "ruin", "cave", "dungeon", "farmhouse", "nordic", "imperial", "architecture" }))
			return Matte;
		return None;
	}
}
