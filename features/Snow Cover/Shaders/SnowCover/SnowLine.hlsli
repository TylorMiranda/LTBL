#ifndef SNOW_COVER_SNOW_LINE_HLSLI
#define SNOW_COVER_SNOW_LINE_HLSLI

// Included inside namespace SnowCover; the includer declares SampColorSampler.
static const float WeatherDensityScale = 500.0;
static const float WeatherFadeWobble = 1000.0;
static const float WeatherNoiseScale = 0.001;
static const float PermanentSnowMapStart = 0.6;
static const float PermanentSnowMapFull = 0.72;

Texture2D<float> SnowMap : register(t44);

float GetWeatherRange(float3 p, float viewDist)
{
	float fadeStart = SharedData::snowCoverSettings.WeatherFadeStart;
	float fadeEnd = max(fadeStart + 1, SharedData::snowCoverSettings.WeatherFadeEnd);
	float wobble = WeatherFadeWobble * sin(p.z * WeatherNoiseScale + cos(p.x * p.y * WeatherNoiseScale));
	return 1 - smoothstep(fadeStart, max(fadeStart + 1, fadeEnd + wobble), viewDist);
}

float SampleSnowMap(float3 p)
{
	float2 uv = p.xy * SharedData::snowCoverSettings.mapScale + SharedData::snowCoverSettings.mapOffset;
	return SnowMap.SampleLevel(SampColorSampler, uv, 0);
}

float GetHeightMult(float3 p)
{
	return p.z - SharedData::snowCoverSettings.SnowHeightOffset + (SampleSnowMap(p) - 0.5) * SharedData::snowCoverSettings.mapZscale;
}

// The snow map's cold north (Winterhold, the Pale) keeps its snow through summer.
float GetSeasonalAltitude(float map)
{
	float seasonal = SharedData::snowCoverSettings.SeasonalAltitude;
	return lerp(seasonal, max(seasonal, 0.0), smoothstep(PermanentSnowMapStart, PermanentSnowMapFull, map));
}

float GetEnvironmentalMultiplier(float3 p)
{
	return (GetHeightMult(p) + GetSeasonalAltitude(SampleSnowMap(p))) / SharedData::snowCoverSettings.BlendSmoothness;
}
#endif
