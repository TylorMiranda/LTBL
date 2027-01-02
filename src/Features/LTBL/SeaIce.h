#pragma once

#include "Features/SeaIceMath.h"

#include <atomic>
#include <unordered_map>

/**
 * @brief Seasonal sea ice: pack ice and small icebergs thaw through spring and regrow from late autumn.
 *
 * The open north of the Sea of Ghosts, the Winterhold and northeastern coast, glacier-fed bays and
 * Solstheim's snowy north-east keep their ice all year; large icebergs always stay. Pieces come and go
 * one at a time in a fixed order, only while out of view, and their collision goes with them. Nothing is
 * written to the save: the state follows the game date and is applied again whenever the 3D loads.
 */
struct LTBLSeaIce : Feature
{
	virtual inline std::string GetName() override { return "LTBL Sea Ice"; }
	virtual std::string GetDisplayName() override { return T("feature.ltbl_sea_ice.name", "Seasonal Sea Ice"); }
	virtual inline std::string GetShortName() override { return "LTBLSeaIce"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kWater; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.ltbl_sea_ice.description", "Sea ice that thaws in summer and freezes again in winter."),
			{ T("feature.ltbl_sea_ice.key_feature_1", "Floes break up through spring and regrow from late autumn"),
				T("feature.ltbl_sea_ice.key_feature_2", "The far north, the Winterhold coast and glacier bays keep ice all year"),
				T("feature.ltbl_sea_ice.key_feature_3", "Large icebergs always stay"),
				T("feature.ltbl_sea_ice.key_feature_4", "Changes happen out of sight, and collision matches what you see") } };
	}

	virtual void DrawSettings() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void DataLoaded() override;
	virtual void GameLoaded() override;
	virtual void EarlyPrepass() override;

	struct Settings
	{
		bool Enabled = true;
	};

	Settings settings;

private:
	/** @brief One loaded piece of ice: the 3D it was applied to, its placed transform and its current size (0 when melted). */
	struct TrackedIce
	{
		RE::NiAVObject* root = nullptr;
		float baseScale = 1.0f;
		float baseZ = 0.0f;
		float size = 1.0f;
	};

	void Scan(bool a_enabled);
	float SummerKeep(RE::TESObjectREFR* a_ref, SeaIceMath::IceKind a_kind) const;
	void ApplySize(RE::TESObjectREFR* a_ref, TrackedIce& a_entry, float a_size);
	static bool IsInView(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root);
	static void SetShown(RE::TESObjectREFR* a_ref, RE::NiAVObject* a_root, bool a_shown);

	std::unordered_map<RE::TESBoundObject*, SeaIceMath::IceKind> iceBases;
	std::unordered_map<RE::FormID, TrackedIce> tracked;
	/** Placed reference scale (refScale, percent) of every piece this session has resized, so it can always be put back. */
	std::unordered_map<RE::FormID, std::uint16_t> placedScales;
	RE::TESWorldSpace* tamriel = nullptr;
	RE::TESWorldSpace* solstheim = nullptr;
	float timeSinceScan = 0.0f;
	std::atomic<bool> scanQueued{ false };
	std::uint32_t hiddenCount = 0;
	std::uint32_t shrunkCount = 0;
	std::uint32_t managedCount = 0;
};
