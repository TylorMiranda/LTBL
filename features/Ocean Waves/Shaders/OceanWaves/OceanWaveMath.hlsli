#ifndef OCEAN_WAVE_MATH_HLSLI
#define OCEAN_WAVE_MATH_HLSLI

// Compiled both as HLSL and as C++ (src/Features/OceanWaves/OceanWaveMath.h): keep to scalar math,
// float2/float3 construction and + - * operators, and only sqrt, sin, cos and exp as intrinsics.
#ifndef OW_FUNC
#	define OW_FUNC
#endif

static const float OW_UNITS_PER_METRE = 70.0f;
static const float OW_GRAVITY = 9.81f;
static const float OW_TAU = 6.28318531f;
static const float OW_BREAKER_INDEX = 0.78f;
static const float OW_MAX_SHOALING = 1.8f;
static const float OW_DEEP_METRES = 1000.0f;
static const int OW_SWELL_TRAINS = 3;
static const int OW_CHOP_TRAINS = 3;
static const int OW_TRAINS = 6;

static const float OW_SWELL_PERIOD[3] = { 1.0f, 0.8f, 0.62f };
static const float OW_SWELL_HEIGHT[3] = { 0.78f, 0.5f, 0.36f };
static const float OW_SWELL_ANGLE[3] = { 0.0f, 0.17f, -0.21f };
static const float OW_CHOP_PERIOD[3] = { 1.0f, 0.73f, 0.51f };
static const float OW_CHOP_HEIGHT[3] = { 0.7f, 0.52f, 0.38f };
static const float OW_CHOP_ANGLE[3] = { 0.0f, 0.45f, -0.5f };
static const float OW_PHASE[6] = { 0.0f, 2.1f, 4.3f, 1.3f, 3.7f, 5.6f };

/** @brief Sea state for one frame, shared by the water shader and gameplay code. */
struct OceanSeaState
{
	float2 swellDirection;  ///< unit vector the swell travels along
	float swellHeight;      ///< significant height in metres
	float swellPeriod;      ///< peak period in seconds
	float2 windDirection;   ///< unit vector the wind blows along
	float chopHeight;       ///< wind-wave height in metres
	float chopPeriod;       ///< wind-wave period in seconds
	float tide;             ///< -1 low water to 1 high water
	float tideRange;        ///< half the tidal range in metres
	float time;             ///< seconds
	float iceCover;         ///< 0 open water to 1 frozen over
};

/** @brief Where the surface is sampled: position and seabed in game units. */
struct OceanSite
{
	float2 position;   ///< world XY in game units
	float depth;       ///< seabed below still water in game units, negative on dry land
	float2 shoreward;  ///< up-slope direction of the seabed, zero when flat or unknown
};

/** @brief The surface at one site. */
struct OceanWaveSample
{
	float3 displacement;  ///< game units
	float3 normal;
	float jacobian;  ///< below about 0.3 the crest folds over
	float breaking;  ///< 0 to 1, depth-limited breaking
	float swash;     ///< 0 to 1, run-up sheet cover on the beach
	float whitecap;  ///< 0 to 1, wind-wave whitecaps
};

OW_FUNC float OW_Abs(float x) { return x < 0.0f ? -x : x; }
OW_FUNC float OW_Min(float a, float b) { return a < b ? a : b; }
OW_FUNC float OW_Max(float a, float b) { return a > b ? a : b; }
OW_FUNC float OW_Saturate(float x) { return OW_Min(OW_Max(x, 0.0f), 1.0f); }
OW_FUNC float OW_Lerp(float a, float b, float t) { return a + (b - a) * t; }

OW_FUNC float OW_Tanh(float x)
{
	float e = exp(-2.0f * OW_Abs(x));
	float t = (1.0f - e) / (1.0f + e);
	return x < 0.0f ? -t : t;
}

OW_FUNC float2 OW_Normalize2(float2 v, float2 fallback)
{
	float lengthSquared = v.x * v.x + v.y * v.y;
	if (lengthSquared < 1e-12f)
		return fallback;
	float inverseLength = 1.0f / sqrt(lengthSquared);
	return float2(v.x * inverseLength, v.y * inverseLength);
}

OW_FUNC float2 OW_Rotate(float2 v, float angle)
{
	float c = cos(angle);
	float s = sin(angle);
	return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

/** @brief Deep-water wavenumber for a period, in 1/m. */
OW_FUNC float OW_DeepWavenumber(float period)
{
	float omega = OW_TAU / OW_Max(period, 0.1f);
	return omega * omega / OW_GRAVITY;
}

/** @brief Wavenumber at depth h (metres), Eckart's approximation of the dispersion relation. */
OW_FUNC float OW_ShallowWavenumber(float deepWavenumber, float depthMetres)
{
	return deepWavenumber / sqrt(OW_Max(OW_Tanh(deepWavenumber * OW_Max(depthMetres, 0.01f)), 1e-4f));
}

/** @brief Shoaling coefficient, the ratio of deep to local group velocity under the square root. */
OW_FUNC float OW_Shoaling(float wavenumber, float depthMetres)
{
	float kh = OW_Max(wavenumber * depthMetres, 0.05f);
	if (kh > 10.0f)
		return 1.0f;
	float e2 = exp(2.0f * kh);
	float sinh2kh = 0.5f * (e2 - 1.0f / e2);
	float n = 0.5f * (1.0f + 2.0f * kh / sinh2kh);
	float groupRatio = 2.0f * n * OW_Tanh(kh);
	return OW_Min(1.0f / sqrt(OW_Max(groupRatio, 1e-3f)), OW_MAX_SHOALING);
}

/** @brief Tide-adjusted depth used by the surf in metres; the water plane itself never moves. */
OW_FUNC float OW_SurfDepthMetres(OceanSeaState state, OceanSite site)
{
	float depth = site.depth / OW_UNITS_PER_METRE;
	return depth + state.tide * state.tideRange;
}

/** @brief Evaluates the sea surface at one site. */
OW_FUNC OceanWaveSample OW_Evaluate(OceanSeaState state, OceanSite site)
{
	OceanWaveSample result;
	result.displacement = float3(0.0f, 0.0f, 0.0f);
	result.normal = float3(0.0f, 0.0f, 1.0f);
	result.jacobian = 1.0f;
	result.breaking = 0.0f;
	result.swash = 0.0f;
	result.whitecap = 0.0f;

	float2 positionMetres = float2(site.position.x / OW_UNITS_PER_METRE, site.position.y / OW_UNITS_PER_METRE);
	float depth = OW_SurfDepthMetres(state, site);
	float wetDepth = OW_Max(depth, 0.02f);
	float openWater = 1.0f - OW_Saturate(state.iceCover);
	float2 swellDirection = OW_Normalize2(state.swellDirection, float2(0.0f, -1.0f));
	float2 windDirection = OW_Normalize2(state.windDirection, swellDirection);
	float tideSwell = 1.0f + 0.1f * state.tide;

	float amplitude[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float wavenumber[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float omega[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float2 direction[6] = { float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f) };
	float totalHeight = 0.0f;

	for (int i = 0; i < OW_TRAINS; ++i) {
		bool swell = i < OW_SWELL_TRAINS;
		int j = swell ? i : i - OW_SWELL_TRAINS;
		float period = swell ? state.swellPeriod * OW_SWELL_PERIOD[j] : state.chopPeriod * OW_CHOP_PERIOD[j];
		float height = swell ? state.swellHeight * OW_SWELL_HEIGHT[j] * tideSwell : state.chopHeight * OW_CHOP_HEIGHT[j];
		float2 baseDirection = swell ? OW_Rotate(swellDirection, OW_SWELL_ANGLE[j]) : OW_Rotate(windDirection, OW_CHOP_ANGLE[j]);

		float deepK = OW_DeepWavenumber(period);
		float k = OW_ShallowWavenumber(deepK, wetDepth);
		float deepness = OW_Tanh(deepK * wetDepth);
		float refraction = (1.0f - deepness) * OW_Min(sqrt(site.shoreward.x * site.shoreward.x + site.shoreward.y * site.shoreward.y), 1.0f);
		float2 refracted = float2(OW_Lerp(baseDirection.x, site.shoreward.x, refraction), OW_Lerp(baseDirection.y, site.shoreward.y, refraction));

		float a = 0.5f * height * openWater;
		if (swell)
			a *= OW_Shoaling(k, wetDepth);
		else
			a *= deepness;

		amplitude[i] = a;
		wavenumber[i] = k;
		omega[i] = OW_TAU / OW_Max(period, 0.1f);
		direction[i] = OW_Normalize2(refracted, baseDirection);
		totalHeight += 2.0f * a;
	}

	float breakerHeight = OW_BREAKER_INDEX * wetDepth;
	float heightScale = totalHeight > breakerHeight ? breakerHeight / totalHeight : 1.0f;
	result.breaking = OW_Saturate((totalHeight / OW_Max(breakerHeight, 1e-3f) - 0.8f) * 2.5f) * (depth > 0.0f ? 1.0f : 0.0f);

	float chopJacobian = 1.0f;
	float firstSwellPhase = 0.0f;
	for (int t = 0; t < OW_TRAINS; ++t) {
		float a = amplitude[t] * heightScale;
		float k = wavenumber[t];
		float steepness = OW_Min(1.0f, 0.9f / OW_Max(k * a * OW_TRAINS, 1e-4f));
		float theta = k * (direction[t].x * positionMetres.x + direction[t].y * positionMetres.y) - omega[t] * state.time + OW_PHASE[t];
		float c = cos(theta);
		float s = sin(theta);
		if (t == 0)
			firstSwellPhase = theta;

		result.displacement = result.displacement + float3(steepness * a * direction[t].x * c, steepness * a * direction[t].y * c, a * s);
		result.normal = result.normal - float3(direction[t].x * k * a * c, direction[t].y * k * a * c, steepness * k * a * s);
		result.jacobian -= steepness * k * a * s;
		if (t >= OW_SWELL_TRAINS)
			chopJacobian -= steepness * k * a * s;
	}

	float normalLength = sqrt(result.normal.x * result.normal.x + result.normal.y * result.normal.y + result.normal.z * result.normal.z);
	result.normal = result.normal * (1.0f / OW_Max(normalLength, 1e-4f));
	result.displacement = result.displacement * OW_UNITS_PER_METRE;
	result.whitecap = OW_Saturate((0.92f - chopJacobian) * 4.0f);

	float runUp = (0.42f * state.swellHeight + 0.15f * state.chopHeight) * openWater * (1.0f + 0.25f * state.tide);
	float surge = OW_Saturate(0.5f + 0.5f * sin(firstSwellPhase));
	float elevation = -depth;
	float sheet = OW_Saturate((runUp * surge - elevation) / (0.08f + 0.2f * runUp));
	result.swash = elevation >= 0.0f ? sheet : sheet * OW_Saturate(1.0f - depth / 0.3f);

	return result;
}

#endif
