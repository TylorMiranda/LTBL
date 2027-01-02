#ifndef OCEAN_WAVE_MATH_HLSLI
#define OCEAN_WAVE_MATH_HLSLI

// Compiled both as HLSL and as C++ (src/Features/OceanWaves/OceanWaveMath.h): keep to scalar math,
// float2/float3 construction and + - * operators, and only sqrt, sin, cos, exp and log as intrinsics.
#ifndef OW_FUNC
#	define OW_FUNC
#endif
#ifndef OW_UNROLL
#	define OW_UNROLL [unroll]
#endif

static const float OW_UNITS_PER_METRE = 70.0f;
static const float OW_GRAVITY = 9.81f;
static const float OW_TAU = 6.28318531f;
static const float OW_BREAKER_INDEX = 0.78f;
static const float OW_MAX_SHOALING = 1.8f;
static const float OW_DEEP_METRES = 1000.0f;
static const int OW_SWELL_TRAINS = 3;
static const int OW_CHOP_TRAINS = 3;
static const int OW_DETAIL_TRAINS = 3;
static const int OW_TRAINS = 9;

static const float OW_SWELL_PERIOD[3] = { 1.0f, 0.8f, 0.62f };
static const float OW_SWELL_HEIGHT[3] = { 0.78f, 0.5f, 0.36f };
static const float OW_SWELL_ANGLE[3] = { 0.0f, 0.17f, -0.21f };
static const float OW_CHOP_PERIOD[3] = { 1.0f, 0.73f, 0.51f };
static const float OW_CHOP_HEIGHT[3] = { 0.7f, 0.52f, 0.38f };
static const float OW_CHOP_ANGLE[3] = { 0.0f, 0.45f, -0.5f };
// Short capillary-gravity waves riding on the chop, by slope rather than height: they give the fine
// sparkle close up, and their slopes are what turns into roughness further away.
static const float OW_DETAIL_PERIOD[3] = { 0.42f, 0.3f, 0.21f };
static const float OW_DETAIL_SLOPE[3] = { 0.07f, 0.06f, 0.05f };
static const float OW_DETAIL_ANGLE[3] = { 0.35f, -0.7f, 1.05f };
static const float OW_PHASE[9] = { 0.0f, 2.1f, 4.3f, 1.3f, 3.7f, 5.6f, 0.7f, 2.9f, 5.1f };

// Whitecaps where the chop folds (chop Jacobian below 0.92) and crest foam where the whole surface folds
// (Jacobian below 0.35), each ramping to full over the range below.
static const float OW_WHITECAP_START = 0.08f;
static const float OW_WHITECAP_FULL = 0.33f;
static const float OW_CREST_START = 0.65f;
static const float OW_CREST_FULL = 1.05f;

// Moving geometry: vertex spacing grows with distance, and the surface flattens before the loaded cells end.
static const float OW_GEOMETRY_REFERENCE_DISTANCE = 2048.0f;
static const float OW_GEOMETRY_MIN_SAMPLES = 3.0f;
static const float OW_GEOMETRY_FULL_SAMPLES = 6.0f;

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
	float windSpeed;        ///< wind speed in metres per second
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
	float whitecap;  ///< 0 to 1, wind-wave whitecap cover, averaged over what the filter left out
	float crest;     ///< 0 to 1, foam on folding crests, averaged over what the filter left out
	float slopeVariance;  ///< per-axis slope variance the normal does not carry: filtered trains and the unresolved tail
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

/** @brief How far the swash runs up the beach above the tide line at the top of a set, in metres. */
OW_FUNC float OW_RunUp(OceanSeaState state)
{
	float openWater = 1.0f - OW_Saturate(state.iceCover);
	return (0.42f * state.swellHeight + 0.15f * state.chopHeight) * openWater * (1.0f + 0.25f * state.tide);
}

/** @brief Highest point the swash reaches above the still-water plane right now, in metres. */
OW_FUNC float OW_SwashTop(OceanSeaState state)
{
	return state.tide * state.tideRange + OW_RunUp(state);
}

/** @brief Tide-adjusted depth used by the surf in metres; the water plane itself never moves. */
OW_FUNC float OW_SurfDepthMetres(OceanSeaState state, OceanSite site)
{
	float depth = site.depth / OW_UNITS_PER_METRE;
	return depth + state.tide * state.tideRange;
}

OW_FUNC float OW_SmoothStep(float edge0, float edge1, float x)
{
	float t = OW_Saturate((x - edge0) / (edge1 - edge0));
	return t * t * (3.0f - 2.0f * t);
}

/** @brief Error function (Abramowitz and Stegun 7.1.26, error below 1.5e-7). */
OW_FUNC float OW_Erf(float x)
{
	float t = 1.0f / (1.0f + 0.3275911f * OW_Abs(x));
	float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * exp(-x * x);
	return x < 0.0f ? -y : y;
}

/** @brief One minus the standard normal distribution function, and its density. */
OW_FUNC float OW_NormalTail(float t) { return 0.5f * (1.0f - OW_Erf(t * 0.70710678f)); }
OW_FUNC float OW_NormalDensity(float t) { return 0.39894228f * exp(-0.5f * t * t); }

/**
 * @brief Mean of saturate((x - start) / (full - start)) when x is normally distributed around mean with
 * the given standard deviation: what a foam ramp averages to over detail a pixel cannot show.
 */
OW_FUNC float OW_MeanRamp(float mean, float deviation, float start, float full)
{
	float width = OW_Max(full - start, 1e-4f);
	if (deviation < 1e-4f)
		return OW_Saturate((mean - start) / width);
	float a = (start - mean) / deviation;
	float b = (full - mean) / deviation;
	float ga = OW_NormalDensity(a) - a * OW_NormalTail(a);
	float gb = OW_NormalDensity(b) - b * OW_NormalTail(b);
	return OW_Saturate(deviation / width * (ga - gb));
}

/** @brief Cox and Munk's total sea-surface slope variance per axis for a wind speed in m/s. */
OW_FUNC float OW_CoxMunkVariance(float windSpeed)
{
	return 0.5f * (0.003f + 0.00512f * OW_Max(windSpeed, 0.0f));
}

/**
 * @brief Fetch-limited wind waves on a lake (JONSWAP growth, capped at a fully developed sea).
 * @return x: significant height in metres, y: peak period in seconds.
 */
OW_FUNC float2 OW_LakeChop(float windSpeed, float fetchMetres)
{
	float wind = OW_Max(windSpeed, 0.5f);
	float fetch = OW_Max(fetchMetres, 1.0f);
	float height = OW_Min(1.6e-3f * wind * sqrt(fetch / OW_GRAVITY), 0.243f * wind * wind / OW_GRAVITY);
	float nondimensionalFetch = OW_GRAVITY * fetch / (wind * wind);
	float period = OW_Min(0.286f * wind / OW_GRAVITY * exp(log(nondimensionalFetch) / 3.0f), 8.13f * wind / OW_GRAVITY);
	return float2(height, OW_Max(period, 0.25f));
}

/** @brief Target vertex spacing of the moving sea surface at a distance from the camera, in game units. */
OW_FUNC float OW_GeometrySpacing(float baseSpacing, float distance)
{
	return baseSpacing * (1.0f + OW_Max(distance, 0.0f) / OW_GEOMETRY_REFERENCE_DISTANCE);
}

/** @brief How much of the wave height the geometry keeps at a distance: 1 near, 0 where the flat far sea begins. */
OW_FUNC float OW_GeometryFade(float distance, float fadeStart, float fadeEnd)
{
	return 1.0f - OW_SmoothStep(fadeStart, fadeEnd, distance);
}

/** @brief Tessellation factor for an edge so its vertices land about one spacing apart. */
OW_FUNC float OW_TessFactor(float edgeLength, float spacing, float maxFactor)
{
	float factor = edgeLength / OW_Max(spacing, 1.0f);
	return OW_Min(OW_Max(factor, 1.0f), maxFactor);
}

/**
 * @brief Share of a wave train a mesh with the given vertex spacing can carry without aliasing.
 * Trains shorter than a few vertices fade out of the geometry; the pixel shader still draws them.
 */
OW_FUNC float OW_TrainFilter(float wavenumber, float spacing)
{
	if (spacing <= 0.0f)
		return 1.0f;
	float samples = OW_TAU / OW_Max(wavenumber, 1e-4f) * OW_UNITS_PER_METRE / spacing;
	return OW_Saturate((samples - OW_GEOMETRY_MIN_SAMPLES) / (OW_GEOMETRY_FULL_SAMPLES - OW_GEOMETRY_MIN_SAMPLES));
}

/**
 * @brief Evaluates the sea surface at one site.
 * @param spacing Vertex spacing in game units of the mesh that will carry the result, or 0 for the full surface.
 */
OW_FUNC OceanWaveSample OW_EvaluateFiltered(OceanSeaState state, OceanSite site, float spacing)
{
	OceanWaveSample result;
	result.displacement = float3(0.0f, 0.0f, 0.0f);
	result.normal = float3(0.0f, 0.0f, 1.0f);
	result.jacobian = 1.0f;
	result.breaking = 0.0f;
	result.swash = 0.0f;
	result.whitecap = 0.0f;
	result.crest = 0.0f;
	result.slopeVariance = 0.0f;

	float2 positionMetres = float2(site.position.x / OW_UNITS_PER_METRE, site.position.y / OW_UNITS_PER_METRE);
	float depth = OW_SurfDepthMetres(state, site);
	float wetDepth = OW_Max(depth, 0.02f);
	float openWater = 1.0f - OW_Saturate(state.iceCover);
	float2 swellDirection = OW_Normalize2(state.swellDirection, float2(0.0f, -1.0f));
	float2 windDirection = OW_Normalize2(state.windDirection, swellDirection);
	float tideSwell = 1.0f + 0.1f * state.tide;

	float amplitude[9] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float wavenumber[9] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float omega[9] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	float2 direction[9] = { float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f), float2(0.0f, 0.0f) };
	float totalHeight = 0.0f;
	float detailStrength = OW_Saturate(state.chopHeight / 0.25f);

	OW_UNROLL for (int i = 0; i < OW_TRAINS; ++i)
	{
		bool swell = i < OW_SWELL_TRAINS;
		bool detail = i >= OW_SWELL_TRAINS + OW_CHOP_TRAINS;
		int j = swell ? i : (detail ? i - OW_SWELL_TRAINS - OW_CHOP_TRAINS : i - OW_SWELL_TRAINS);
		float period = swell ? state.swellPeriod * OW_SWELL_PERIOD[j] : (detail ? state.chopPeriod * OW_DETAIL_PERIOD[j] : state.chopPeriod * OW_CHOP_PERIOD[j]);
		float2 baseDirection = swell ? OW_Rotate(swellDirection, OW_SWELL_ANGLE[j]) : OW_Rotate(windDirection, detail ? OW_DETAIL_ANGLE[j] : OW_CHOP_ANGLE[j]);

		float deepK = OW_DeepWavenumber(period);
		float k = OW_ShallowWavenumber(deepK, wetDepth);
		float deepness = OW_Tanh(deepK * wetDepth);
		float refraction = (1.0f - deepness) * OW_Min(sqrt(site.shoreward.x * site.shoreward.x + site.shoreward.y * site.shoreward.y), 1.0f);
		float2 refracted = float2(OW_Lerp(baseDirection.x, site.shoreward.x, refraction), OW_Lerp(baseDirection.y, site.shoreward.y, refraction));

		float a;
		if (swell)
			a = 0.5f * state.swellHeight * OW_SWELL_HEIGHT[j] * tideSwell * OW_Shoaling(k, wetDepth);
		else if (detail)
			a = OW_DETAIL_SLOPE[j] * detailStrength / k * deepness;
		else
			a = 0.5f * state.chopHeight * OW_CHOP_HEIGHT[j] * deepness;
		a *= openWater;

		amplitude[i] = a;
		wavenumber[i] = k;
		omega[i] = OW_TAU / OW_Max(period, 0.1f);
		direction[i] = OW_Normalize2(refracted, baseDirection);
		if (!detail)
			totalHeight += 2.0f * a;
	}

	float breakerHeight = OW_BREAKER_INDEX * wetDepth;
	float heightScale = totalHeight > breakerHeight ? breakerHeight / totalHeight : 1.0f;
	result.breaking = OW_Saturate((totalHeight / OW_Max(breakerHeight, 1e-3f) - 0.8f) * 2.5f) * (depth > 0.0f ? 1.0f : 0.0f);

	float chopJacobian = 1.0f;
	float firstSwellPhase = 0.0f;
	float resolvedVariance = 0.0f;
	float unresolvedVariance = 0.0f;
	float crestSpread = 0.0f;
	float chopSpread = 0.0f;
	OW_UNROLL for (int t = 0; t < OW_TRAINS; ++t)
	{
		float full = amplitude[t] * heightScale;
		float kept = OW_TrainFilter(wavenumber[t], spacing);
		float a = full * kept;
		float k = wavenumber[t];
		float steepness = OW_Min(1.0f, 0.9f / OW_Max(k * full * (OW_SWELL_TRAINS + OW_CHOP_TRAINS), 1e-4f));
		float theta = k * (direction[t].x * positionMetres.x + direction[t].y * positionMetres.y) - omega[t] * state.time + OW_PHASE[t];
		float c = cos(theta);
		float s = sin(theta);
		if (t == 0)
			firstSwellPhase = theta;

		result.displacement = result.displacement + float3(steepness * a * direction[t].x * c, steepness * a * direction[t].y * c, a * s);
		result.normal = result.normal - float3(direction[t].x * k * a * c, direction[t].y * k * a * c, steepness * k * a * s);

		// What the filter drops still tilts the surface: keep its slope variance, and the spread it adds to the Jacobian.
		float slope = k * full;
		float dropped = 1.0f - kept * kept;
		resolvedVariance += 0.25f * slope * slope;
		unresolvedVariance += 0.25f * slope * slope * dropped;
		if (t < OW_SWELL_TRAINS + OW_CHOP_TRAINS) {
			float fold = steepness * k * full;
			result.jacobian -= steepness * k * a * s;
			crestSpread += 0.5f * fold * fold * dropped;
			if (t >= OW_SWELL_TRAINS) {
				chopJacobian -= steepness * k * a * s;
				chopSpread += 0.5f * fold * fold * dropped;
			}
		}
	}

	float normalLength = sqrt(result.normal.x * result.normal.x + result.normal.y * result.normal.y + result.normal.z * result.normal.z);
	result.normal = result.normal * (1.0f / OW_Max(normalLength, 1e-4f));
	result.displacement = result.displacement * OW_UNITS_PER_METRE;
	result.whitecap = OW_MeanRamp(1.0f - chopJacobian, sqrt(chopSpread), OW_WHITECAP_START, OW_WHITECAP_FULL);
	result.crest = OW_MeanRamp(1.0f - result.jacobian, sqrt(crestSpread), OW_CREST_START, OW_CREST_FULL);
	result.slopeVariance = unresolvedVariance + OW_Max(OW_CoxMunkVariance(state.windSpeed) * openWater - resolvedVariance, 0.0f);

	float runUp = OW_RunUp(state);
	float surge = OW_Saturate(0.5f + 0.5f * sin(firstSwellPhase));
	float elevation = -depth;
	float sheet = OW_Saturate((runUp * surge - elevation) / (0.08f + 0.2f * runUp));
	result.swash = elevation >= 0.0f ? sheet : sheet * OW_Saturate(1.0f - depth / 0.3f);

	return result;
}

/** @brief Evaluates the full sea surface at one site. */
OW_FUNC OceanWaveSample OW_Evaluate(OceanSeaState state, OceanSite site)
{
	return OW_EvaluateFiltered(state, site, 0.0f);
}

/** @brief Camera-distance settings of the moving sea surface. */
struct OceanGeometry
{
	float baseSpacing;  ///< vertex spacing next to the camera in game units, 0 when the surface stays flat
	float fadeStart;    ///< camera distance where waves start to flatten
	float fadeEnd;      ///< camera distance where the surface is flat again
};

/**
 * @brief How far the moving sea surface sits from the still-water plane at a site, in game units.
 * The water mesh and gameplay both use this, so anything floating rides the surface that is drawn.
 */
OW_FUNC float3 OW_GeometryDisplacement(OceanSeaState state, OceanSite site, OceanGeometry geometry, float cameraDistance)
{
	if (geometry.baseSpacing <= 0.0f)
		return float3(0.0f, 0.0f, 0.0f);
	float fade = OW_GeometryFade(cameraDistance, geometry.fadeStart, geometry.fadeEnd);
	if (fade <= 0.0f)
		return float3(0.0f, 0.0f, 0.0f);
	OceanWaveSample wave = OW_EvaluateFiltered(state, site, OW_GeometrySpacing(geometry.baseSpacing, cameraDistance));
	return wave.displacement * fade;
}

#endif
