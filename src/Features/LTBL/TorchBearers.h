#pragma once

#include <mutex>
#include <optional>
#include <unordered_map>

// Let There Be Light (LTBL) - Torch Bearers
//
// NPCs and followers draw torches when it is dark where they stand, indoors or out,
// and put them away when it is bright again. Native SKSE logic, no Papyrus polling.
// - Separate draw and stow thresholds plus a dwell time, so NPCs never flicker equip/unequip.
// - Each NPC waits a random time before acting, so a town's torches light and go out one by one.
// - One light per group: no torch if someone nearby already carries one.
// - Stowed when mounted, sitting, sleeping, sneaking, or inside wooden/civilized buildings.
// - Combat freezes the current state. Guards are left to vanilla behavior by default.
//
// Animated sequences (LTBL ships them as an Open Animation Replacer pack):
// - Lighting: reach over the left shoulder, draw the torch, strike flint at the head, raise to carry.
// - Putting out: walk to the nearest water and douse it there (kneel at a shore or puddle, lean
//   over a trough, barrel or well), or snuff it on the ground if no water is close; then stow it.
// The clips replace a vanilla idle only while LTBL marks the actor (Variable10 = 7101..7104).
// During a clip the torch in hand is a visual prop with its own flame and light, so the
// engine's left-hand torch pose never fights the animation. The real torch is equipped at the
// exact frame the clip reaches the vanilla carry pose. Without OAR or the pack, torches change
// without animation, so nothing wrong ever plays.

struct LTBLTorchBearers : Feature
{
	virtual inline std::string GetName() override { return "LTBL Torch Bearers"; }
	virtual std::string GetDisplayName() override { return T("feature.ltbl_torch_bearers.name", "Torch Bearers"); }
	virtual inline std::string GetShortName() override { return "LTBLTorchBearers"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kLighting; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.ltbl_torch_bearers.description", "NPCs and followers light torches when it gets dark."),
			{ T("feature.ltbl_torch_bearers.key_feature_1", "Based on the real light where each NPC stands"),
				T("feature.ltbl_torch_bearers.key_feature_2", "Torches light and go out one by one, not all at once"),
				T("feature.ltbl_torch_bearers.key_feature_3", "Doused in nearby water, or snuffed on the ground"),
				T("feature.ltbl_torch_bearers.key_feature_4", "Never inside wooden or civilized buildings") } };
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
		float DrawBelowLight = 20.0f;  // draw a torch below this light level
		float StowAboveLight = 35.0f;  // put it away above this light level
		float DwellSeconds = 1.5f;     // how long a condition must hold before acting
		float DrawDelayMax = 12.0f;    // extra random wait before lighting, per NPC (0 to this)
		float StowDelayMin = 5.0f;     // random wait before putting out, per NPC
		float StowDelayMax = 90.0f;
		float GroupRadius = 350.0f;    // game units; ~5 meters
		float CheckInterval = 0.5f;    // seconds between evaluations
		bool StowWhenSneaking = true;
		bool IncludeGuards = false;
		bool IncludeFollowers = true;
		// Putting out at water
		bool DouseInWater = true;
		float WaterSearchRadius = 1800.0f;  // game units; ~25 meters
		float WalkTimeout = 25.0f;          // give up walking and snuff where they are
		bool ForceAnimations = false;  // play the clips even if the pack is not detected
		bool KeepOnHorseback = true;   // riders keep a lit torch; they light one only on foot
		bool DropWhenHandsNeeded = true;  // drop a lit torch (it stays lit) when combat or a fall needs the hand
		bool PickUpAfterCombat = true;    // walk back, pick the dropped torch up and carry it again
		float PickUpRadius = 1500.0f;     // game units
		float DroppedLifetime = 600.0f;   // seconds before a torch nobody came back for is removed
		bool KeepFlameClear = true;       // every carried torch (player too) turns its flame away from bodies
		float FlameClearance = 14.0f;     // extra space kept around the flame, game units
	};

	Settings settings;

	// Called on the main thread through the SKSE task queue.
	void Evaluate(float elapsed);
	void TickSequences(float dt);

private:
	enum class Phase : std::uint8_t
	{
		kIdle,
		kLighting,
		kWalkingToWater,
		kSnuffing,
		kWalkingToTorch,  // after combat: back to the torch they dropped
		kPickingUp        // vanilla pickup (or whatever pickup animation the load order has)
	};

	enum class SnuffKind : std::int32_t
	{
		kNone = 0,
		kLight = 1,
		kWater = 2,  // shore or puddle: kneel
		kGround = 3,
		kBasin = 4   // trough, barrel, well, fountain: lean over
	};

	struct ActorState
	{
		float darkTime = 0.0f;
		float brightTime = 0.0f;
		float drawDelay = -1.0f;  // rolled when darkness begins
		float stowDelay = -1.0f;  // rolled when brightness begins
		bool managed = false;     // we equipped this torch, so we may put it away
		float holdFor = 0.0f;     // test: keep the torch this long before the normal rules apply
		bool burnStarted = false;
		Phase phase = Phase::kIdle;
		float phaseTime = 0.0f;
		bool step1 = false;  // lighting: prop appears / putting out: flame dies
		bool step2 = false;  // lighting: flame catches / putting out: torch stowed
		SnuffKind kind = SnuffKind::kNone;
		float savedMarker = 0.0f;
		bool markerSet = false;
		bool propOn = false;
		bool propLit = false;
		bool flintOn = false;
		int sparksDone = 0;
		RE::NiPointer<RE::NiNode> prop;
		RE::NiPointer<RE::NiLight> propLight;
		RE::NiPointer<RE::NiNode> flint;
		RE::BSSoundHandle burnSound;
		RE::NiPoint3 walkTarget{};
		RE::ObjectRefHandle marker{};
		RE::ActorHandle handle{};
		bool sinkOn = false;      // listening to this actor's animation events
		bool clipSeen = false;    // our clip's first annotation arrived: it is really playing
		float lastEvent = 0.0f;   // phaseTime of the last annotation
		bool wasHolding = false;  // held a lit torch at the last check
		RE::ObjectRefHandle dropped{};  // the torch they dropped, to come back for
		float calmTime = 0.0f;          // time out of combat since dropping it
	};

	// Annotations baked into our clips ("LTBL_Begin", "LTBL_Ignite", ...) arrive here from each actor's
	// animation graph, so the props follow the clip itself (speed mods, slowdowns, hitches) and an
	// actor whose pickup idle was taken by another animation mod is noticed straight away.
	struct GraphSink : RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override;
		std::mutex lock;
		std::vector<std::pair<RE::FormID, std::string>> queue;
	};
	GraphSink graphSink;
	bool clipsAnnotated = false;  // our HKX files carry the annotations

	struct DroppedTorch
	{
		RE::ObjectRefHandle ref;
		float age = 0.0f;
	};
	std::vector<DroppedTorch> droppedTorches;

	// Flame clearance: the torch pivots in the hand (grip stays put) so its head never touches the
	// holder, their horse, the player or anyone nearby. Panicked actors (fleeing, cowering) are exempt.
	struct Clearance
	{
		RE::NiPointer<RE::NiAVObject> node;  // the torch root the rotation was applied to
		RE::NiMatrix3 base;                  // its own local rotation, before ours
		RE::NiPoint3 rot{};                  // current rotation vector, world space (axis * angle)
		bool seen = false;
	};
	std::unordered_map<RE::FormID, Clearance> clearance;
	std::atomic<bool> clearPending = false;
	void TickClearance(float dt);

	std::unordered_map<RE::FormID, ActorState> states;
	RE::TESObjectLIGH* torch = nullptr;
	RE::TESBoundObject* xMarker = nullptr;
	bool animationsInstalled = false;
	float timer = 0.0f;
	std::atomic<bool> taskPending = false;
	std::atomic<bool> tickPending = false;
	std::atomic<int> activeSequences = 0;
	int lastManagedCount = 0;

	bool UseAnimations() const { return animationsInstalled || settings.ForceAnimations; }
	void StartLighting(RE::Actor* actor, ActorState& st);
	void StartPuttingOut(RE::Actor* actor, ActorState& st);
	void BeginSnuffAnimation(RE::Actor* actor, ActorState& st, SnuffKind kind);
	bool PlayClip(RE::Actor* actor, ActorState& st, SnuffKind kind);
	void RestoreMarker(RE::Actor* actor, ActorState& st);
	void SetProp(RE::Actor* actor, ActorState& st, bool on, bool lit);
	void RemoveProp(ActorState& st);
	void SetFlint(RE::Actor* actor, ActorState& st, bool on);
	void StrikeSpark(RE::Actor* actor, ActorState& st);
	void TestNearest(bool light);
	void CleanupState(ActorState& st);
	void FinishSequence(RE::Actor* actor, ActorState& st);
	void CancelSequence(RE::Actor* actor, ActorState& st);
	bool FindWater(RE::Actor* actor, RE::NiPoint3& outPoint, RE::TESObjectREFR*& outRef) const;
	void CountActive();
	void Listen(RE::Actor* actor, ActorState& st, bool on);
	void DrainEvents();
	void OnClipEvent(RE::Actor* actor, ActorState& st, std::string_view tag);
	bool Interrupted(RE::Actor* actor) const;
	void InterruptSequence(RE::Actor* actor, ActorState& st);
	RE::ObjectRefHandle DropLitTorch(RE::Actor* actor);
	void StartPickUp(RE::Actor* actor, ActorState& st);
	void AgeDroppedTorches(float elapsed);
};
