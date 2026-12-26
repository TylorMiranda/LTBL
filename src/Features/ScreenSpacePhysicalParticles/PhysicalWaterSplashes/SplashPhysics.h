#pragma once

#include "Utils/Game.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

/**
 * @brief Splash physics shared by the visual droplets and the water's ripple response.
 *
 * Game units throughout (1 m = Util::Units::METERS_TO_GAME_UNIT units) unless a name says otherwise.
 */
namespace WaterSplash
{
	inline constexpr std::uint32_t kSizeClassCount = 3;
	inline constexpr float kUnitsPerMeter = Util::Units::METERS_TO_GAME_UNIT;
	inline constexpr float kGravity = 9.81F * kUnitsPerMeter;
	inline constexpr float kWaterDensity = 1000.0F;  // kg/m^3
	inline constexpr float kAirDensity = 1.2F;       // kg/m^3
	inline constexpr float kSphereDragCoefficient = 0.47F;
	inline constexpr float kNoWater = -1.0e8F;

	enum class SizeClass : std::uint32_t
	{
		kDrops,     // millimetre drops that keep their launch momentum
		kDroplets,  // sub-millimetre droplets
		kMist       // fine spray that rides the wind
	};

	struct ClassInfo
	{
		float physicalRadiusMm;  // sets drag per unit mass, so the class's wind response and range
		float visualRadius;      // sprite radius in game units at the reference impact speed
		float speedFraction;     // share of the impact speed carried into the spray
		float massShare;         // share of the splashed water at a head-on impact
	};

	inline constexpr std::array<ClassInfo, kSizeClassCount> kClasses{ {
		{ 2.5F, 0.9F, 0.45F, 0.62F },
		{ 0.7F, 0.45F, 0.65F, 0.30F },
		{ 0.12F, 0.28F, 0.85F, 0.08F },
	} };

	/** @brief Mass per projected area of a water sphere, kg/m^2, which the particle runtime's quadratic drag reads. */
	[[nodiscard]] inline float MassPerArea(SizeClass a_class) noexcept
	{
		const float radiusM = kClasses[static_cast<std::uint32_t>(a_class)].physicalRadiusMm * 0.001F;
		return kWaterDensity * 4.0F / 3.0F * radiusM;
	}

	/** @brief Quadratic drag coefficient in 1/game-unit: dv/dt = -beta * |v_rel| * v_rel. */
	[[nodiscard]] inline float DragBeta(SizeClass a_class) noexcept
	{
		return 0.5F * kAirDensity * kSphereDragCoefficient / (MassPerArea(a_class) * kUnitsPerMeter);
	}

	/** @brief A point where moving water meets a surface or still water is disturbed. */
	struct Contact
	{
		RE::NiPoint3 position{};
		RE::NiPoint3 incomingVelocity{};  // water velocity relative to the struck surface, units/s
		RE::NiPoint3 normal{ 0.0F, 0.0F, 1.0F };
		float flux{};             // m^3/s of water arriving (continuous sources) or m^3 (single impacts)
		bool continuous{};        // flux is a rate; otherwise it is one impact's volume
		bool onWater{};           // struck surface is a water surface
		bool engineHandled{};     // the game's water already rippled for this impact
		float waterHeight{ kNoWater };  // surface the droplets fall back into, if any
	};

	struct ClassSpray
	{
		float minimumSpeed{};
		float maximumSpeed{};
		float radius{};
		float massRate{};  // kg/s (continuous) or kg (single impact)
	};

	/** @brief Where and how a contact throws water: one frame, one cone, three droplet classes. */
	struct Spray
	{
		RE::NiPoint3 axis{ 0.0F, 0.0F, 1.0F };
		RE::NiPoint3 right{ 1.0F, 0.0F, 0.0F };
		RE::NiPoint3 up{ 0.0F, 1.0F, 0.0F };
		float coneDegrees{};
		float headOn{};  // 1 = water strikes along the normal, 0 = it grazes the surface
		std::array<ClassSpray, kSizeClassCount> classes{};
		bool valid{};
	};

	[[nodiscard]] inline RE::NiPoint3 Normalized(const RE::NiPoint3& a_vector, const RE::NiPoint3& a_fallback) noexcept
	{
		const float length = a_vector.Length();
		return length > 1.0e-4F && std::isfinite(length) ? a_vector / length : a_fallback;
	}

	[[nodiscard]] inline RE::NiPoint3 AnyPerpendicular(const RE::NiPoint3& a_vector) noexcept
	{
		const RE::NiPoint3 reference = std::abs(a_vector.z) < 0.9F ? RE::NiPoint3{ 0.0F, 0.0F, 1.0F } : RE::NiPoint3{ 1.0F, 0.0F, 0.0F };
		return Normalized(a_vector.Cross(reference), { 1.0F, 0.0F, 0.0F });
	}

	/**
	 * @brief Builds the spray for a contact.
	 *
	 * Head-on water (velocity along the normal) throws a wide cone around the normal; grazing water keeps
	 * going along the surface in a narrow sheet. Faster impacts break the water into finer droplets and
	 * shift mass toward mist. The splashed share of the arriving water grows with how head-on it strikes.
	 */
	[[nodiscard]] inline Spray ComputeSpray(const Contact& a_contact, float a_flowScale, float a_dropSizeScale) noexcept
	{
		Spray spray{};
		const float speed = a_contact.incomingVelocity.Length();
		if (!(speed > 1.0F) || !(a_contact.flux > 0.0F))
			return spray;
		const auto normal = Normalized(a_contact.normal, { 0.0F, 0.0F, 1.0F });
		const auto direction = a_contact.incomingVelocity / speed;
		const float into = -direction.Dot(normal);
		if (into <= 0.02F)
			return spray;  // moving away from or along the surface: no impact
		const float headOn = std::clamp(into, 0.0F, 1.0F);
		const auto tangent = Normalized(direction + normal * into, AnyPerpendicular(normal));

		spray.headOn = headOn;
		const float grazing = 1.0F - headOn;
		spray.axis = Normalized(normal * (0.35F + 0.65F * headOn) + tangent * (1.3F * grazing), normal);
		spray.coneDegrees = a_contact.onWater ? std::lerp(14.0F, 58.0F, headOn) : std::lerp(16.0F, 80.0F, headOn);
		spray.right = Normalized(spray.axis.Cross(std::abs(spray.axis.z) < 0.95F ? RE::NiPoint3{ 0, 0, 1 } : RE::NiPoint3{ 1, 0, 0 }), { 1, 0, 0 });
		spray.up = Normalized(spray.right.Cross(spray.axis), { 0, 0, 1 });

		const float speedMetres = speed / kUnitsPerMeter;
		const float sizeScale = std::clamp(std::sqrt(10.0F / std::max(speedMetres, 0.5F)), 0.5F, 1.6F) * std::max(a_dropSizeScale, 0.05F);
		const float splashShare = std::lerp(0.05F, 0.25F, headOn) * (a_contact.onWater ? 0.6F : 1.0F);
		const float splashedMass = kWaterDensity * a_contact.flux * std::max(a_flowScale, 0.0F) * splashShare;
		const float fineShift = 0.12F * headOn * std::min(speedMetres / 15.0F, 1.0F);
		const float retained = std::lerp(0.85F, 0.5F, headOn);

		for (std::uint32_t i = 0; i < kSizeClassCount; ++i) {
			const auto& info = kClasses[i];
			float share = info.massShare;
			if (i == static_cast<std::uint32_t>(SizeClass::kMist))
				share += fineShift;
			else if (i == static_cast<std::uint32_t>(SizeClass::kDrops))
				share -= fineShift;
			auto& out = spray.classes[i];
			out.maximumSpeed = speed * info.speedFraction * retained;
			out.minimumSpeed = out.maximumSpeed * 0.35F;
			out.radius = info.visualRadius * sizeScale;
			out.massRate = std::max(share, 0.0F) * splashedMass;
		}
		spray.valid = splashedMass > 0.0F;
		return spray;
	}

	/** @brief Deterministic 0..1 value for a seed and salt. */
	[[nodiscard]] inline float Hash01(std::uint32_t a_seed, std::uint32_t a_salt) noexcept
	{
		std::uint32_t x = a_seed * 747796405U + a_salt * 2891336453U;
		x ^= x >> 16;
		x *= 0x7feb352dU;
		x ^= x >> 15;
		x *= 0x846ca68bU;
		x ^= x >> 16;
		return static_cast<float>(x & 0xFFFFFF) / static_cast<float>(0x1000000);
	}

	/** @brief Launch velocity for one parcel inside the spray cone, the same shape the particle runtime draws from. */
	[[nodiscard]] inline RE::NiPoint3 ParcelVelocity(const Spray& a_spray, std::uint32_t a_class, std::uint32_t a_seed, std::uint32_t a_index) noexcept
	{
		constexpr float kDegrees = 0.017453292F;
		const auto& c = a_spray.classes[a_class];
		const float azimuth = (Hash01(a_seed, a_index * 3U) * 2.0F - 1.0F) * a_spray.coneDegrees * kDegrees;
		const float elevation = (Hash01(a_seed, a_index * 3U + 1U) * 2.0F - 1.0F) * a_spray.coneDegrees * 0.6F * kDegrees;
		const float speed = std::lerp(c.minimumSpeed, c.maximumSpeed, Hash01(a_seed, a_index * 3U + 2U));
		auto direction = a_spray.axis * (std::cos(azimuth) * std::cos(elevation)) + a_spray.right * std::sin(azimuth) + a_spray.up * std::sin(elevation);
		return Normalized(direction, a_spray.axis) * speed;
	}

	struct Landing
	{
		RE::NiPoint3 position{};
		RE::NiPoint3 velocity{};
		bool inWater{};
	};

	/**
	 * @brief Flies one parcel with gravity and quadratic drag relative to the wind until it falls back into water.
	 * @param a_surface Water height under a point, or kNoWater.
	 * @param a_floor Height below which a parcel that found no water is given up as landed on ground.
	 */
	[[nodiscard]] inline Landing FlyParcel(RE::NiPoint3 a_position, RE::NiPoint3 a_velocity, SizeClass a_class, const RE::NiPoint3& a_wind,
		const std::function<float(const RE::NiPoint3&)>& a_surface, float a_floor, float a_maximumSeconds = 3.0F) noexcept
	{
		constexpr float kStep = 1.0F / 60.0F;
		const float beta = DragBeta(a_class);
		Landing landing{};
		const auto start = a_position;
		for (float t = 0.0F; t < a_maximumSeconds; t += kStep) {
			const auto relative = a_velocity - a_wind;
			a_velocity = a_velocity - relative * (beta * relative.Length() * kStep);
			a_velocity.z -= kGravity * kStep;
			a_position = a_position + a_velocity * kStep;
			if (a_velocity.z >= 0.0F)
				continue;
			const float water = a_surface(a_position);
			if (water > kNoWater * 0.5F && a_position.z <= water) {
				landing = { { a_position.x, a_position.y, water }, a_velocity, true };
				return landing;
			}
			if (a_position.z < a_floor || (a_position - start).Length() > 4096.0F)
				break;
		}
		landing.position = a_position;
		landing.velocity = a_velocity;
		return landing;
	}

	/** @brief Gathers impacts on the water into cells over a short window and turns each cell into one ripple. */
	class RippleAccumulator
	{
	public:
		struct Ripple
		{
			RE::NiPoint3 position;
			float impulse;  // kg*m/s pressed into the water
		};

		void Add(const RE::NiPoint3& a_position, float a_impulse, float a_cellSize) noexcept
		{
			if (!(a_impulse > 0.0F) || !std::isfinite(a_position.x) || !std::isfinite(a_position.y))
				return;
			const float size = std::max(a_cellSize, 8.0F);
			const auto key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(a_position.x / size)))) << 32U) |
			                 static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(a_position.y / size)));
			auto& cell = cells[key];
			cell.weightedPosition = cell.weightedPosition + a_position * a_impulse;
			cell.impulse += a_impulse;
		}

		/** @brief Returns one ripple per occupied cell, centred on the impulse-weighted impact point, and clears. */
		std::vector<Ripple> Flush()
		{
			std::vector<Ripple> out;
			out.reserve(cells.size());
			for (const auto& [key, cell] : cells)
				out.push_back({ cell.weightedPosition / cell.impulse, cell.impulse });
			cells.clear();
			return out;
		}

		void Clear() noexcept { cells.clear(); }
		[[nodiscard]] std::size_t Size() const noexcept { return cells.size(); }

	private:
		struct Cell
		{
			RE::NiPoint3 weightedPosition{};
			float impulse{};
		};
		std::unordered_map<std::uint64_t, Cell> cells;
	};
}
