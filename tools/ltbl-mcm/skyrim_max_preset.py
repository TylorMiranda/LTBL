import json, os, re, subprocess, pathlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "package/SKSE/Plugins/CommunityShaders/Presets/LTBL Skyrim MAX"
on = True; off = False
P = {
 "AtmosphericOptics": {"Enabled": on},
 "CapsuleShadows": {"Enabled": on},
 "HeatHaze": {"Enabled": on},
 "Rainbows": {"Enabled": on},
 "ProceduralLightning": {"Enabled": on},
 "EyeShading": {"Enabled": on},
 "CameraFX": {"Enabled": on, "LowHealth": on, "ColdBreath": on, "StaminaBreath": on, "Transformation": on,
   "Poison": off, "Hunger": off, "Exhaustion": off, "ColdFrost": off, "WeatherFrost": off, "LensDirt": off,
   "RainDrops": off, "Atmosphere": off, "WaterSheet": off, "FogCondensation": off, "EntryFog": off,
   "Blood": off, "BloodBlur": off, "ElementalSplats": off, "SlashStreaks": off, "ImpactFlash": off,
   "SunLens": off, "MoonLens": off, "HitShake": on, "HitBlur": off},
 "NightEye": {"Enabled": on, "VisionMode": 0, "AnaglyphEnabled": off},
 "CloudRelight": {"enabled": on},
 "DetailMaps": {"Enabled": on},
 "DynamicCubemaps": {"EnabledSSR": on},
 "ExponentialHeightFog": {"enabled": on, "mistsEnabled": on, "volumetricFogEnabled": on},
 "ExtendedMaterials": {"EnableComplexMaterial": on, "EnableParallax": on, "EnableTerrain": off, "EnableHeightBlending": on, "EnableParallaxWarpingFix": on, "EnableShadows": on},
 "FoliageLighting": {"Enable": on, "EnableFoliageScattering": on, "EnableGrassScattering": on},
 "GrassCollision": {"EnableGrassCollision": on},
 "GrassLighting": {"EnableNewLightingModel": on},
 "HairSpecular": {"Enabled": on},
 "ImageBasedLighting": {"EnableIBL": on},
 "LODShadows": {"EnableLODShadows": on},
 "LightLimitFix": {"EnableContactShadows": on, "EnableParticleContactShadows": on, "EnableParticleLights": on},
 "PhysicalSky": {"enableVolumetricClouds": on, "enabled": on},
 "ProceduralAurora": {"Enabled": on},
 "ProceduralSun": {"enabled": on, "haloEnabled": on},
 "RainRefraction": {"Enable": on},
 "ScreenSpaceGI": {"Enabled": on, "EnableGI": on, "EnableExperimentalSpecularGI": off},
 "RadianceCascades": {"Enabled": on, "LightScene": on, "ReplaceAmbient": off, "BentNormals": on, "FarLayer": on, "InteriorLayer": on},
 "RadianceReflections": {"Enabled": on, "WorldProbes": on},
 "LightDirector": {"enabled": on, "fire": on, "magic": on, "dwemer": on, "nature": on, "creatures": on, "glowCards": on, "skipAlreadyLit": on, "shadows": on},
 "ScreenSpaceShadows": {"Enable": on},
 "Skin": {"EnableSkin": on},
 "Skylighting": {"EnableSkylighting": on},
 "SnowCover": {"Enable": on, "AffectHavok": on, "EnableExpensiveFoliage": on, "SnowOnGrassMods": on},
 "SnowDeformation": {"Enabled": on, "IncludeNPCs": on, "IncludeObjects": on, "SinkActors": on, "SnowSlowsMovers": on},
 "SubsurfaceScattering": {"EnableCharacterLighting": on},
 "TerrainShadows": {"EnableTerrainShadow": on},
 "TreeWind": {"Enabled": on},
 "VanillaFresnel": {"Enable": on, "EnableGGX": on, "EnableAutoPBR": on},
 "VolumetricLighting": {"ExteriorEnabled": on, "InteriorEnabled": on},
 "WetnessEffects": {"EnableWetnessEffects": on, "EnableRaindropFx": on, "EnableSplashes": on, "EnableRipples": on, "EnableWallRain": on, "EnableCharacterRainSpots": on, "EnableWeaponRainDrops": on},
 "PhysicalBlood": {"BloodOnSurfaces": on},
 "LTBLWeathers": {"Enabled": on, "SummerStorms": on},
 "OceanWaves": {"SwellStrength": 1.0, "ChopStrength": 1.0, "TidalRange": 0.6, "FoamStrength": 1.0, "Geometry": 3, "SwimmersBob": True, "SurfPush": 1.0, "FloatingObjects": True, "WetSand": True, "Lakes": True},
 "Upscaling": {"enableDLSSFrameGen": off},
 "PostProcessing": {"Vignette": {"enabled": off}, "Lens Flare": {"enabled": off}, "Motion Blur": {"enabled": off},
   "Depth of Field": {"enabled": off}, "Camera": {"enabled": off}, "Physical Lens": {"enabled": off},
   "Histogram Auto Exposure": {"enabled": off},
   "Color Grading and Tone Mapping": {"enabled": on, "settings": {"enableTonemap": on, "useOpenDrt": on}}},
}
# Each key must be one the feature saves; check against the catalog's saved paths and the source.
cat = json.load(open(ROOT / "package/SKSE/Plugins/LTBL/MCMCatalog.json"))
known = {(e["feature"], e["path"]) for e in cat}
def leaves(d, pre=""):
    for k, v in d.items():
        if isinstance(v, dict): yield from leaves(v, pre + k + ".")
        else: yield pre + k
bad = []
for feat, tree in P.items():
    for path in leaves(tree):
        if (feat, path) in known: continue
        if path.endswith("enabled") and feat == "PostProcessing": continue
        bad.append((feat, path))
print("unverified:", bad)
OUT.mkdir(parents=True, exist_ok=True)
(OUT / "Baseline").mkdir(exist_ok=True)
for f in (OUT / "Baseline").glob("*.json"): f.unlink()
for feat, tree in P.items():
    data = {"_metadata": {"version": "1.0.0", "description": "Skyrim MAX tuning for LTBL"}}
    data.update(tree)
    (OUT / "Baseline" / f"{feat}.json").write_text(json.dumps(data, indent=1))
(OUT / "LTBL Skyrim MAX.json").write_text(json.dumps({
 "name": "LTBL Skyrim MAX", "author": "Mr. Miranda", "version": "1.0.0", "type": "Baseline",
 "description": "LTBL's settings for Skyrim MAX (Mythic Ascension eXperience): every realism feature on, the world seen through your own eyes rather than a camera, vanilla exposure, no survival screen effects, and costs kept within reach of an existing PC.",
 "tags": ["Skyrim MAX", "LTBL"]}, indent=1))
print(len(P), "files")
