#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

/**
 * @brief Plain math behind Physical Rain: drop sizes, fall speeds and surface runoff.
 *
 * Kept free of game and DirectX types so it can be unit tested.
 */
namespace PhysicalRainPhysics
{
	inline constexpr float kUnitsPerMeter = 70.0F;
	inline constexpr float kGravity = 9.81F;  // m/s^2

	/** @brief Raindrop size bands. Each band falls at its own speed and gets its own emitter. */
	enum class DropSize : std::uint32_t
	{
		kDrizzle,
		kMedium,
		kLarge,
		kCount
	};
	inline constexpr std::uint32_t kDropSizeCount = static_cast<std::uint32_t>(DropSize::kCount);

	struct DropBand
	{
		float minimumDiameterMm;
		float maximumDiameterMm;
	};
	inline constexpr std::array<DropBand, kDropSizeCount> kDropBands{ {
		{ 0.5F, 1.2F },
		{ 1.2F, 2.5F },
		{ 2.5F, 5.0F },
	} };

	/** @brief Still-air terminal velocity of a raindrop, m/s (Atlas, Srivastava and Sekhon 1973). */
	[[nodiscard]] inline float TerminalVelocity(float a_diameterMm) noexcept
	{
		if (!std::isfinite(a_diameterMm) || a_diameterMm <= 0.0F)
			return 0.0F;
		return std::max(0.0F, 9.65F - 10.3F * std::exp(-0.6F * a_diameterMm));
	}

	/** @brief Height over width of a falling drop: small drops are round, large ones flatten (Andsager 1999). */
	[[nodiscard]] inline float AxisRatio(float a_diameterMm) noexcept
	{
		if (!std::isfinite(a_diameterMm) || a_diameterMm <= 1.0F)
			return 1.0F;
		return std::clamp(1.012F - 0.01445F * a_diameterMm - 0.01028F * a_diameterMm * a_diameterMm, 0.5F, 1.0F);
	}

	/** @brief Rain rate in mm/h for the 0..1 rain intensity the weather reports. */
	[[nodiscard]] inline float RainRateMmPerHour(float a_intensity) noexcept
	{
		const float intensity = std::isfinite(a_intensity) ? std::clamp(a_intensity, 0.0F, 1.0F) : 0.0F;
		// Drizzle at the bottom, a heavy storm at the top; squared so light rain stays light.
		return 1.0F + 49.0F * intensity * intensity;
	}

	/**
	 * @brief Share of drops in each size band for a rain rate (Marshall-Palmer: N(D) = N0 exp(-Lambda D)).
	 *
	 * Heavier rain flattens the distribution, so storms carry more large drops.
	 */
	[[nodiscard]] inline std::array<float, kDropSizeCount> DropShares(float a_rainRateMmPerHour) noexcept
	{
		const float rate = std::isfinite(a_rainRateMmPerHour) ? std::max(a_rainRateMmPerHour, 0.1F) : 1.0F;
		const float lambda = 4.1F * std::pow(rate, -0.21F);
		std::array<float, kDropSizeCount> shares{};
		float total = 0.0F;
		for (std::uint32_t i = 0; i < kDropSizeCount; ++i) {
			const auto& band = kDropBands[i];
			shares[i] = std::exp(-lambda * band.minimumDiameterMm) - std::exp(-lambda * band.maximumDiameterMm);
			total += shares[i];
		}
		for (auto& share : shares)
			share = total > 0.0F ? share / total : 1.0F / kDropSizeCount;
		return shares;
	}

	/** @brief Representative diameter of a band, the geometric middle. */
	[[nodiscard]] inline float BandDiameter(DropSize a_size) noexcept
	{
		const auto& band = kDropBands[static_cast<std::uint32_t>(a_size)];
		return std::sqrt(band.minimumDiameterMm * band.maximumDiameterMm);
	}

	/** @brief One runoff ripple where surface water reaches a lake, river or the sea. */
	struct RunoffRipple
	{
		float x{};
		float y{};
		float z{};
		float scale{};
	};

	struct RunoffParameters
	{
		float rainMmPerSecond{};            // Water landing on every open cell.
		float infiltrationMmPerSecond{};    // Soaks in or evaporates from every cell.
		float flowMetersPerSecond{ 0.4F };  // Sheet-flow speed on a 1:1 slope.
		float maximumDepthMm{ 30.0F };      // Cap for pooled water; excess soaks away, never floods.
		float deltaSeconds{};
	};

	/**
	 * @brief Surface water on a square grid around the player.
	 *
	 * Water lands on open ground, runs to the steepest lower neighbour and pools in hollows. Cells
	 * inside a water body never hold sheet water: whatever runs into them is counted as inflow and
	 * turned into ripples, and the water body's level never changes.
	 */
	class RunoffGrid
	{
	public:
		static constexpr float kNoHeight = -std::numeric_limits<float>::infinity();

		void Reset(std::uint32_t a_size, float a_cellUnits)
		{
			size = std::max(a_size, 3U);
			cellUnits = std::max(a_cellUnits, 1.0F);
			const std::size_t count = static_cast<std::size_t>(size) * size;
			ground.assign(count, kNoHeight);
			water.assign(count, kNoHeight);
			depth.assign(count, 0.0F);
			nextDepth.assign(count, 0.0F);
			inflow.assign(count, 0.0F);
			outflow.assign(count, 0.0F);
		}

		/** @brief Moves the grid by whole cells; cells that leave are dropped, new ones start unsampled and dry. */
		void Shift(int a_cellsX, int a_cellsY)
		{
			if (a_cellsX == 0 && a_cellsY == 0)
				return;
			const auto shifted = [&](std::vector<float>& a_values, float a_fill) {
				std::vector<float> result(a_values.size(), a_fill);
				for (std::uint32_t y = 0; y < size; ++y) {
					const int sourceY = static_cast<int>(y) + a_cellsY;
					if (sourceY < 0 || sourceY >= static_cast<int>(size))
						continue;
					for (std::uint32_t x = 0; x < size; ++x) {
						const int sourceX = static_cast<int>(x) + a_cellsX;
						if (sourceX < 0 || sourceX >= static_cast<int>(size))
							continue;
						result[Index(x, y)] = a_values[Index(static_cast<std::uint32_t>(sourceX), static_cast<std::uint32_t>(sourceY))];
					}
				}
				a_values.swap(result);
			};
			shifted(ground, kNoHeight);
			shifted(water, kNoHeight);
			shifted(depth, 0.0F);
			shifted(inflow, 0.0F);
			shifted(outflow, 0.0F);
		}

		void SetGround(std::uint32_t a_x, std::uint32_t a_y, float a_height) noexcept { ground[Index(a_x, a_y)] = std::isfinite(a_height) ? a_height : kNoHeight; }
		void SetWater(std::uint32_t a_x, std::uint32_t a_y, float a_height) noexcept { water[Index(a_x, a_y)] = std::isfinite(a_height) ? a_height : kNoHeight; }

		[[nodiscard]] bool Sampled(std::uint32_t a_index) const noexcept { return std::isfinite(ground[a_index]); }
		[[nodiscard]] bool Submerged(std::uint32_t a_index) const noexcept
		{
			return std::isfinite(water[a_index]) && std::isfinite(ground[a_index]) && water[a_index] >= ground[a_index];
		}

		/** @brief Advances the water one step. Returns litres that reached water bodies this step. */
		float Step(const RunoffParameters& a_parameters)
		{
			const float dt = std::isfinite(a_parameters.deltaSeconds) ? std::clamp(a_parameters.deltaSeconds, 0.0F, 0.5F) : 0.0F;
			if (dt <= 0.0F || ground.empty())
				return 0.0F;
			const float cellMeters = cellUnits / kUnitsPerMeter;
			const float cellArea = cellMeters * cellMeters;
			const float gain = std::max(a_parameters.rainMmPerSecond, 0.0F) * dt;
			const float loss = std::max(a_parameters.infiltrationMmPerSecond, 0.0F) * dt;
			const float maximumDepth = std::max(a_parameters.maximumDepthMm, 0.0F);

			for (std::uint32_t i = 0; i < depth.size(); ++i) {
				if (!Sampled(i) || Submerged(i)) {
					depth[i] = 0.0F;
					continue;
				}
				depth[i] = std::clamp(depth[i] + gain - loss, 0.0F, maximumDepth);
			}

			std::copy(depth.begin(), depth.end(), nextDepth.begin());
			std::fill(outflow.begin(), outflow.end(), 0.0F);
			float delivered = 0.0F;
			constexpr std::array<int, 8> kOffsetX{ -1, 0, 1, -1, 1, -1, 0, 1 };
			constexpr std::array<int, 8> kOffsetY{ -1, -1, -1, 0, 0, 1, 1, 1 };
			for (std::uint32_t y = 0; y < size; ++y) {
				for (std::uint32_t x = 0; x < size; ++x) {
					const std::uint32_t i = Index(x, y);
					if (depth[i] <= 0.0F || !Sampled(i) || Submerged(i))
						continue;
					const float here = Surface(i);
					float bestSlope = 0.0F;
					std::uint32_t best = kNone;
					for (std::uint32_t n = 0; n < 8; ++n) {
						const int nx = static_cast<int>(x) + kOffsetX[n];
						const int ny = static_cast<int>(y) + kOffsetY[n];
						if (nx < 0 || ny < 0 || nx >= static_cast<int>(size) || ny >= static_cast<int>(size))
							continue;
						const std::uint32_t j = Index(static_cast<std::uint32_t>(nx), static_cast<std::uint32_t>(ny));
						if (!Sampled(j))
							continue;
						const float distance = (kOffsetX[n] != 0 && kOffsetY[n] != 0 ? 1.41421356F : 1.0F) * cellUnits;
						const float slope = (here - Surface(j)) / distance;
						if (slope > bestSlope) {
							bestSlope = slope;
							best = j;
						}
					}
					if (best == kNone)
						continue;
					const float speed = a_parameters.flowMetersPerSecond * std::sqrt(std::min(bestSlope, 1.0F));
					const float fraction = std::min(0.5F, speed * dt / cellMeters);
					const float moved = depth[i] * fraction;
					nextDepth[i] -= moved;
					outflow[i] += moved * cellArea;
					if (Submerged(best)) {
						inflow[best] += moved * cellArea;
						delivered += moved * cellArea;
					} else {
						nextDepth[best] = std::min(nextDepth[best] + moved, maximumDepth);
					}
				}
			}
			depth.swap(nextDepth);
			return delivered;
		}

		/**
		 * @brief Turns collected inflow into ripples and clears it. Largest first, at most a_limit.
		 * @param a_swell Storm factor, 0 calm to 1 full storm; raises ripple size a little, never the water level.
		 */
		std::vector<RunoffRipple> FlushRipples(float a_originX, float a_originY, std::uint32_t a_limit, float a_minimumLitres, float a_strength, float a_swell)
		{
			std::vector<std::uint32_t> cells;
			for (std::uint32_t i = 0; i < inflow.size(); ++i)
				if (inflow[i] > 0.0F && inflow[i] >= a_minimumLitres && Submerged(i))
					cells.push_back(i);
			std::ranges::sort(cells, [&](std::uint32_t a, std::uint32_t b) { return inflow[a] > inflow[b]; });
			if (cells.size() > a_limit)
				cells.resize(a_limit);
			const float swell = 1.0F + 0.35F * std::clamp(std::isfinite(a_swell) ? a_swell : 0.0F, 0.0F, 1.0F);
			std::vector<RunoffRipple> ripples;
			ripples.reserve(cells.size());
			for (const auto i : cells) {
				const std::uint32_t x = i % size;
				const std::uint32_t y = i / size;
				const float scale = std::clamp(0.3F * std::sqrt(inflow[i]) * a_strength, 0.1F, 1.5F) * swell;
				ripples.push_back({ a_originX + (static_cast<float>(x) + 0.5F) * cellUnits, a_originY + (static_cast<float>(y) + 0.5F) * cellUnits, water[i], scale });
			}
			std::fill(inflow.begin(), inflow.end(), 0.0F);
			return ripples;
		}

		/** @brief Cells carrying the most water downhill this step, largest first. */
		[[nodiscard]] std::vector<std::uint32_t> StrongestStreams(std::uint32_t a_limit, float a_minimumLitres) const
		{
			std::vector<std::uint32_t> cells;
			for (std::uint32_t i = 0; i < outflow.size(); ++i)
				if (outflow[i] > 0.0F && outflow[i] >= a_minimumLitres)
					cells.push_back(i);
			std::ranges::sort(cells, [&](std::uint32_t a, std::uint32_t b) { return outflow[a] > outflow[b]; });
			if (cells.size() > a_limit)
				cells.resize(a_limit);
			return cells;
		}

		[[nodiscard]] float TotalWaterLitres() const noexcept
		{
			const float cellMeters = cellUnits / kUnitsPerMeter;
			float total = 0.0F;
			for (const float value : depth)
				total += value;
			return total * cellMeters * cellMeters;
		}

		[[nodiscard]] std::uint32_t Index(std::uint32_t a_x, std::uint32_t a_y) const noexcept { return a_y * size + a_x; }
		[[nodiscard]] std::uint32_t Size() const noexcept { return size; }
		[[nodiscard]] float CellUnits() const noexcept { return cellUnits; }
		[[nodiscard]] float Depth(std::uint32_t a_index) const noexcept { return depth[a_index]; }
		[[nodiscard]] float Outflow(std::uint32_t a_index) const noexcept { return outflow[a_index]; }
		[[nodiscard]] float Ground(std::uint32_t a_index) const noexcept { return ground[a_index]; }
		[[nodiscard]] float Inflow(std::uint32_t a_index) const noexcept { return inflow[a_index]; }

	private:
		static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

		/** @brief Ground plus the water standing on it, in game units. */
		[[nodiscard]] float Surface(std::uint32_t a_index) const noexcept
		{
			if (Submerged(a_index))
				return water[a_index];
			return ground[a_index] + depth[a_index] * 0.001F * kUnitsPerMeter;
		}

		std::uint32_t size{};
		float cellUnits{ 128.0F };
		std::vector<float> ground;
		std::vector<float> water;
		std::vector<float> depth;      // mm of sheet water
		std::vector<float> nextDepth;  // scratch
		std::vector<float> inflow;     // litres delivered to submerged cells since the last flush
		std::vector<float> outflow;    // litres leaving each cell in the last step
	};
}
