#pragma once

#include <cmath>

/**
 * @brief The ocean wave function for gameplay code: the same source file the water shader compiles,
 * wrapped in a small vector shim so both evaluate identical math.
 */
namespace OceanWaveMath
{
	struct float2
	{
		float x = 0.0f;
		float y = 0.0f;
		constexpr float2() = default;
		constexpr float2(float a_x, float a_y) :
			x(a_x), y(a_y) {}
	};

	struct float3
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
		constexpr float3() = default;
		constexpr float3(float a_x, float a_y, float a_z) :
			x(a_x), y(a_y), z(a_z) {}
	};

	constexpr float2 operator+(float2 a, float2 b) { return { a.x + b.x, a.y + b.y }; }
	constexpr float2 operator-(float2 a, float2 b) { return { a.x - b.x, a.y - b.y }; }
	constexpr float2 operator*(float2 a, float s) { return { a.x * s, a.y * s }; }
	constexpr float3 operator+(float3 a, float3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	constexpr float3 operator-(float3 a, float3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	constexpr float3 operator*(float3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }

	inline float sqrt(float x) { return std::sqrt(x); }
	inline float sin(float x) { return std::sin(x); }
	inline float cos(float x) { return std::cos(x); }
	inline float exp(float x) { return std::exp(x); }
	inline float log(float x) { return std::log(x); }

#define OW_FUNC inline
#define OW_UNROLL
#include "../../../features/Ocean Waves/Shaders/OceanWaves/OceanWaveMath.hlsli"
#undef OW_FUNC
#undef OW_UNROLL
}
