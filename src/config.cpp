#include "config.h"
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <mutex>

ModConfig g_cfg;
TelemetryStats g_stats;
std::atomic<bool> g_configDirty{ true };
std::string g_gameDir;

static std::mutex g_logMutex;
static FILE* g_logFile = nullptr;
static uint64_t g_startTickMs = 0;

static std::string GetIniPath() {
    return g_gameDir + "\\uhd630_mod.ini";
}

void InitPathsAndLogging() {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string exePath(buf);
    size_t slash = exePath.find_last_of("\\/");
    g_gameDir = (slash != std::string::npos) ? exePath.substr(0, slash) : ".";
    g_startTickMs = GetTickCount64();

    // Remove legacy CSV if present so there is strictly ONE log file per session
    std::string oldCsv = g_gameDir + "\\uhd630_telemetry.csv";
    DeleteFileA(oldCsv.c_str());

    std::lock_guard<std::mutex> lock(g_logMutex);
    std::string logPath = g_gameDir + "\\uhd630_mod.log";
    g_logFile = fopen(logPath.c_str(), "w");
    if (g_logFile) {
        fprintf(g_logFile, "=== RE8 Intel UHD 630 TurboMod v2.0 ===\n");
        fflush(g_logFile);
    }
}

void CloseLogFile() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        fflush(g_logFile);
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

static void LogV(const char* level, const char* fmt, va_list args) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_logFile) return;
    uint64_t ms = GetTickCount64() - g_startTickMs;
    fprintf(g_logFile, "[%7llu.%03llu][%s] ", (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000), level);
    vfprintf(g_logFile, fmt, args);
    fprintf(g_logFile, "\n");
    fflush(g_logFile);
}

void LogInfo(const char* fmt, ...) {
    va_list a; va_start(a, fmt); LogV("INFO", fmt, a); va_end(a);
}
void LogWarn(const char* fmt, ...) {
    va_list a; va_start(a, fmt); LogV("WARN", fmt, a); va_end(a);
}
void LogError(const char* fmt, ...) {
    va_list a; va_start(a, fmt); LogV("ERR ", fmt, a); va_end(a);
}

const char* GetPresetName(int preset) {
    switch (preset) {
        case 0: return "0: VANILLA (Baseline)";
        case 1: return "1: UHD630 Sharp 30 (Rec)";
        case 2: return "2: UHD630 Progressive 30";
        case 3: return "3: UHD630 Heavy Combat";
        default: return "Custom";
    }
}

const char* GetAAName(int aaMode) {
    switch (aaMode) {
        case 0: return "FXAA";
        case 1: return "TAA";
        case 2: return "FXAA+TAA";
        case 3: return "SMAA";
        case 4: return "OFF";
        default: return "TAA";
    }
}

const char* GetVolFogName(VolFogMode m) {
    switch (m) {
        case VolFogMode::Off: return "OFF";
        case VolFogMode::UltraLow: return "ULTRALOW";
        default: return "VANILLA";
    }
}

const char* GetShadowName(ShadowMode m) {
    switch (m) {
        case ShadowMode::Off: return "OFF";
        case ShadowMode::Ultra128: return "CACHED128";
        case ShadowMode::Low256: return "DYN128";
        default: return "VANILLA";
    }
}

const char* GetAtmosphereName(AtmosphereMode m) {
    switch (m) {
        case AtmosphereMode::Off: return "OFF";
        case AtmosphereMode::FastSky: return "FAST_SKY";
        default: return "VANILLA";
    }
}

void ApplyPreset(ModConfig& c, int preset) {
    c.preset = preset;
    if (preset == 0) {
        // Preset 0: Vanilla benchmark baseline (only HUD + telemetry active!)
        c.forceFSR = false;
        c.renderScale = 1.0f;
        c.drsEnable = false;
        c.interlaceEnable = false;
        c.fidelityFXCAS = false;
        c.volFog = VolFogMode::Vanilla;
        c.shadows = ShadowMode::Vanilla;
        c.atmosphere = AtmosphereMode::Vanilla;
        c.disablePostFX = false;
        c.disableAO = false;
        c.disableSSR = false;
        c.disableSSSSS = false;
        c.disableAA = false;
        c.disableCubemapRecapture = false;
        c.disableAsyncCompute = false;
        c.aaMode = 1; // TAA
        c.deinterlaceType = 2;
        c.smallObjCullEnable = true;
        c.smallObjCullRatio = 16.0f; // Vanilla baseline = 16 px
        c.smartWorldCull = false;
        c.disableSwing = false;
        c.disableFoliageV2 = false;
        c.effectVolume = 1.0f;
        c.disableEffectLighting = false;
        c.disableParticleLighting = false;
        c.reducedTransparentBuf = false;
        c.disableZPrepass = false;
        c.meshLodBias = 0;
        c.meshLodScale = 0.0f; // 0.0 = keep vanilla
        c.forwardLightingLevel = 1;
        c.textureQuality = -1; // -1 = keep vanilla
        c.texLoadLevelBias = 0;
        c.texLoadLevelCutBias = 4;
    } else if (preset == 1) {
        // Preset 1: SHARP 30 FPS (v2.4 Open-World Tuned! 51% 652x367[Int]->1280x720 TemporalInt + Adaptive FidelityFX CASScaling!)
        // - Adaptive FidelityFX CASScaling: sharp CAS in normal 30 FPS scenes, smoothly switches to CopyImageWithDepth (-1.55ms, 0 flashes!) under heavy load
        // - 51% scale (652x367[Int] = 326x367, 3.85x <= 4.0x CAS-safe!) cuts -14.2% pixels across GBuffer/Lighting/PostFX
        // - DeferredLightSDSM -> DeferredLightFast bypass when Shadows=OFF
        // - Dead Shadow-View CPU+GPU culling & off-screen skinning leak eliminated when Shadows=OFF
        // - NDC-corrected SmartWorldCull + GPU-adaptive pressure (trims distant open-area clutter!)
        // - Geometry-verified Safe Smart LOD (LodRate=2.00) + Bilinear samplers + WorldMipLodBias=+0.75
        // - FXAA kept ON (prevents PrepareOutput from moving upscale before Tonemap at native 1280x720!)
        c.forceFSR = false;
        c.renderScale = 0.51f;
        c.drsEnable = false;   // Locked scale = ZERO mid-gameplay RT rebuild or shader CB mismatch flashes! (PgUp/PgDn to adjust live)
        c.drsMinScale = 0.48f;
        c.drsMaxScale = 0.65f;
        c.drsTargetMs = 27.5f;
        c.interlaceEnable = true;
        c.deinterlaceType = 2; // TemporalBlend (self-contained temporal reconstruction + motion vectors!)
        c.fidelityFXCAS = true; // Adaptive AMD FidelityFX CASScaling (sharp at 30 FPS, auto-sheds -1.55ms under heavy load!)
        c.volFog = VolFogMode::Off;
        c.shadows = ShadowMode::Off;
        c.atmosphere = AtmosphereMode::FastSky;
        c.disablePostFX = true;
        c.disableAO = true;    // Kills BOTH SSAO and full-screen GeometryAO compute/lighting passes!
        c.disableSSR = true;
        c.disableSSSSS = true;
        c.disableAA = false;
        c.disableCubemapRecapture = true;
        c.disableAsyncCompute = true;
        c.aaMode = 0; // FXAA (auto-sheds cleanly under sustained heavy GPU load >30.5ms!)
        c.smallObjCullEnable = true;
        c.smallObjCullRatio = 16.0f; // 1080p-compensated baseline + Smart World-Size/Actor Culler!
        c.smartWorldCull = true;
        c.disableSwing = true;
        c.disableFoliageV2 = false;
        c.effectVolume = 0.15f;
        c.disableEffectLighting = true;
        c.disableParticleLighting = true;
        c.reducedTransparentBuf = true;
        c.disableZPrepass = true;
        c.meshLodBias = 0;      // Safe baseline (geometry-verified Safe Smart LOD reduces safely without vanishing!)
        c.meshLodScale = 2.00f; // Pairs with geometry-verified Safe Smart LOD for dense open areas!
        c.forwardLightingLevel = 0;
        c.textureQuality = 0; // LOWEST -> sets Renderer+0x42C2=1 low-VRAM streaming cap
        c.texLoadLevelBias = 1;
        c.texLoadLevelCutBias = 4;
    } else if (preset == 2) {
        // Preset 2: Progressive 30 FPS (Non-Interlaced A/B option: 55% = 704x396 progressive -> CASScaling -> 1280x720!)
        c.forceFSR = false;
        c.renderScale = 0.55f;
        c.drsEnable = false;
        c.drsMinScale = 0.46f;
        c.drsMaxScale = 0.64f;
        c.drsTargetMs = 26.5f;
        c.interlaceEnable = false;
        c.deinterlaceType = 2;
        c.fidelityFXCAS = true;
        c.volFog = VolFogMode::Off;
        c.shadows = ShadowMode::Off;
        c.atmosphere = AtmosphereMode::FastSky;
        c.disablePostFX = true;
        c.disableAO = true;
        c.disableSSR = true;
        c.disableSSSSS = true;
        c.disableAA = false;
        c.disableCubemapRecapture = true;
        c.disableAsyncCompute = true;
        c.aaMode = 0; // FXAA
        c.smallObjCullEnable = true;
        c.smallObjCullRatio = 16.0f; // 1080p-compensated baseline + Smart World-Size/Actor Culler!
        c.smartWorldCull = true;
        c.disableSwing = true;
        c.disableFoliageV2 = false;
        c.effectVolume = 0.15f;
        c.disableEffectLighting = true;
        c.disableParticleLighting = true;
        c.reducedTransparentBuf = true;
        c.disableZPrepass = true;
        c.meshLodBias = 0;      // Safe baseline (Safe Smart LOD reduces within <=numLods-2)
        c.meshLodScale = 1.75f;
        c.forwardLightingLevel = 0;
        c.textureQuality = 0;
        c.texLoadLevelBias = 1;
        c.texLoadLevelCutBias = 4;
    } else {
        // Preset 3: Heavy Combat 30 FPS (Outdoor Village / Boss fights: 52% Temporal Interlaced = 332x374 rendered -> 665x374 -> CASScaling 720p!)
        c.forceFSR = false;
        c.renderScale = 0.52f;
        c.drsEnable = false;
        c.drsMinScale = 0.46f;
        c.drsMaxScale = 0.68f;
        c.drsTargetMs = 25.5f;
        c.interlaceEnable = true;
        c.deinterlaceType = 2; // TemporalBlend (smooth!)
        c.fidelityFXCAS = true;
        c.volFog = VolFogMode::Off;
        c.shadows = ShadowMode::Off;
        c.atmosphere = AtmosphereMode::Off;
        c.disablePostFX = true;
        c.disableAO = true;
        c.disableSSR = true;
        c.disableSSSSS = true;
        c.disableAA = false;
        c.disableCubemapRecapture = true;
        c.disableAsyncCompute = true;
        c.aaMode = 0; // FXAA
        c.smallObjCullEnable = true;
        c.smallObjCullRatio = 20.0f; // Slightly tighter 1080p-compensated baseline + Smart World-Size/Actor Culler!
        c.smartWorldCull = true;
        c.disableSwing = true;
        c.disableFoliageV2 = true;
        c.effectVolume = 0.12f;
        c.disableEffectLighting = true;
        c.disableParticleLighting = true;
        c.reducedTransparentBuf = true;
        c.disableZPrepass = true;
        c.meshLodBias = 0;
        c.meshLodScale = 2.25f;
        c.forwardLightingLevel = 0;
        c.textureQuality = 0; // LOWEST
        c.texLoadLevelBias = 1;
        c.texLoadLevelCutBias = 4;
    }
    g_configDirty.store(true);
}

static int IniInt(const char* sec, const char* key, int def, const char* path) {
    return (int)GetPrivateProfileIntA(sec, key, def, path);
}
static bool IniBool(const char* sec, const char* key, bool def, const char* path) {
    return GetPrivateProfileIntA(sec, key, def ? 1 : 0, path) != 0;
}
static float IniFloat(const char* sec, const char* key, float def, const char* path) {
    char buf[64] = {};
    char defStr[64] = {};
    snprintf(defStr, sizeof(defStr), "%.4f", def);
    GetPrivateProfileStringA(sec, key, defStr, buf, sizeof(buf), path);
    return (float)atof(buf);
}

bool SaveDefaultConfigIniIfMissing() {
    std::string p = GetIniPath();
    DWORD attr = GetFileAttributesA(p.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) return false;

    FILE* f = fopen(p.c_str(), "w");
    if (!f) return false;
    fputs(
        "; ====================================================================\n"
        "; Resident Evil Village - Intel UHD 630 Stable 30 FPS TurboMod v2.0\n"
        "; Edit values and press F7 in-game to live-reload!\n"
        "; ====================================================================\n\n"
        "[General]\n"
        "; Preset: 0=Vanilla, 1=Sharp30(Rec 68% TemporalInt+FSR), 2=Progressive30(56% FSR), 3=HeavyCombat(58% TemporalInt)\n"
        "Preset=1\n"
        "UseCustomOverrides=0\n\n"
        "[Resolution]\n"
        "ForceFSR=0\n"
        "RenderScale=0.51\n"
        "DRSEnable=0\n"
        "DRSMinScale=0.54\n"
        "DRSMaxScale=0.72\n"
        "DRSTargetMs=27.5\n"
        "InterlaceEnable=1\n"
        "DeinterlaceType=2\n"
        "FidelityFXCAS=1\n\n"
        "[RenderPasses]\n"
        "VolFog=0\n"
        "Shadows=0\n"
        "Atmosphere=1\n"
        "DisablePostFX=1\n"
        "DisableAO=1\n"
        "DisableSSR=1\n"
        "DisableSSSSS=1\n"
        "DisableAA=0\n"
        "AAMode=0\n"
        "DisableZPrepass=1\n"
        "ForwardLightingLevel=0\n\n"
        "[SceneAndVFX]\n"
        "SmallObjCullEnable=1\n"
        "SmallObjCullRatio=16.0\n"
        "SmartWorldCull=1\n"
        "DisableSwing=1\n"
        "DisableFoliageV2=0\n"
        "EffectVolume=0.15\n"
        "DisableEffectLighting=1\n"
        "DisableParticleLighting=1\n"
        "ReducedTransparentBuf=1\n"
        "MeshLodBias=0\n\n"
        "[BandwidthAndTextures]\n"
        "TextureQuality=0\n"
        "TexLoadLevelBias=1\n"
        "TexLoadLevelCutBias=4\n"
        "CapAnisoToTrilinear=1\n"
        "ForceBilinearSamplers=1\n"
        "WorldMipLodBias=0.75\n\n"
        "[FramePacing]\n"
        "FrameCapEnable=1\n"
        "TargetFPS=30.0\n"
        "ForceVSyncOff=1\n\n"
        "[Debug]\n"
        "HudMode=0\n"
        "AutoProfileDrops=1\n"
        "DropProfileCooldownSec=15\n",
        f
    );
    fclose(f);
    return true;
}

bool LoadConfigIni() {
    std::string p = GetIniPath();
    const char* path = p.c_str();
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        SaveDefaultConfigIniIfMissing();
    }

    int preset = IniInt("General", "Preset", 1, path);
    preset = std::clamp(preset, 0, 3);
    ApplyPreset(g_cfg, preset);

    // Always read bandwidth/DX12/framepacing/debug keys
    g_cfg.capAnisoToTrilinear = IniBool("BandwidthAndTextures", "CapAnisoToTrilinear", true, path);
    g_cfg.forceBilinearSamplers = IniBool("BandwidthAndTextures", "ForceBilinearSamplers", true, path);
    g_cfg.worldMipLodBias = std::clamp(IniFloat("BandwidthAndTextures", "WorldMipLodBias", 0.75f, path), 0.0f, 4.0f);

    g_cfg.frameCapEnable = IniBool("FramePacing", "FrameCapEnable", true, path);
    g_cfg.targetFps = std::clamp(IniFloat("FramePacing", "TargetFPS", 30.0f, path), 15.0f, 120.0f);
    g_cfg.forceVsyncOff = IniBool("FramePacing", "ForceVSyncOff", true, path);

    g_cfg.hudMode = (HudMode)std::clamp(IniInt("Debug", "HudMode", 0, path), 0, 2);
    g_cfg.autoProfileDrops = IniBool("Debug", "AutoProfileDrops", true, path);
    g_cfg.dropProfileCooldownSec = std::clamp(IniInt("Debug", "DropProfileCooldownSec", 15, path), 5, 120);

    bool useCustom = IniBool("General", "UseCustomOverrides", false, path);
    if (useCustom) {
        g_cfg.forceFSR = IniBool("Resolution", "ForceFSR", g_cfg.forceFSR, path);
        g_cfg.renderScale = std::clamp(IniFloat("Resolution", "RenderScale", g_cfg.renderScale, path), 0.20f, 1.0f);
        g_cfg.drsEnable = IniBool("Resolution", "DRSEnable", g_cfg.drsEnable, path);
        g_cfg.drsMinScale = std::clamp(IniFloat("Resolution", "DRSMinScale", g_cfg.drsMinScale, path), 0.20f, 1.0f);
        g_cfg.drsMaxScale = std::clamp(IniFloat("Resolution", "DRSMaxScale", g_cfg.drsMaxScale, path), g_cfg.drsMinScale, 1.0f);
        g_cfg.drsTargetMs = std::clamp(IniFloat("Resolution", "DRSTargetMs", g_cfg.drsTargetMs, path), 10.0f, 60.0f);
        g_cfg.interlaceEnable = IniBool("Resolution", "InterlaceEnable", g_cfg.interlaceEnable, path);
        g_cfg.fidelityFXCAS = IniBool("Resolution", "FidelityFXCAS", g_cfg.fidelityFXCAS, path);

        g_cfg.volFog = (VolFogMode)std::clamp(IniInt("RenderPasses", "VolFog", (int)g_cfg.volFog, path), 0, 2);
        g_cfg.shadows = (ShadowMode)std::clamp(IniInt("RenderPasses", "Shadows", (int)g_cfg.shadows, path), 0, 3);
        g_cfg.atmosphere = (AtmosphereMode)std::clamp(IniInt("RenderPasses", "Atmosphere", (int)g_cfg.atmosphere, path), 0, 2);
        g_cfg.disablePostFX = IniBool("RenderPasses", "DisablePostFX", g_cfg.disablePostFX, path);
        g_cfg.disableAO = IniBool("RenderPasses", "DisableAO", g_cfg.disableAO, path);
        g_cfg.disableSSR = IniBool("RenderPasses", "DisableSSR", g_cfg.disableSSR, path);
        g_cfg.disableSSSSS = IniBool("RenderPasses", "DisableSSSSS", g_cfg.disableSSSSS, path);
        g_cfg.disableAA = IniBool("RenderPasses", "DisableAA", g_cfg.disableAA, path);
        g_cfg.aaMode = std::clamp(IniInt("RenderPasses", "AAMode", g_cfg.aaMode, path), 0, 4);
        g_cfg.disableZPrepass = IniBool("RenderPasses", "DisableZPrepass", g_cfg.disableZPrepass, path);
        g_cfg.forwardLightingLevel = std::clamp(IniInt("RenderPasses", "ForwardLightingLevel", g_cfg.forwardLightingLevel, path), 0, 4);
        g_cfg.deinterlaceType = std::clamp(IniInt("Resolution", "DeinterlaceType", g_cfg.deinterlaceType, path), 0, 2);

        g_cfg.smallObjCullEnable = IniBool("SceneAndVFX", "SmallObjCullEnable", g_cfg.smallObjCullEnable, path);
        g_cfg.smallObjCullRatio = std::clamp(IniFloat("SceneAndVFX", "SmallObjCullRatio", g_cfg.smallObjCullRatio, path), 0.0f, 128.0f);
        g_cfg.smartWorldCull = IniBool("SceneAndVFX", "SmartWorldCull", g_cfg.smartWorldCull, path);
        g_cfg.disableSwing = IniBool("SceneAndVFX", "DisableSwing", g_cfg.disableSwing, path);
        g_cfg.disableFoliageV2 = IniBool("SceneAndVFX", "DisableFoliageV2", g_cfg.disableFoliageV2, path);
        g_cfg.effectVolume = std::clamp(IniFloat("SceneAndVFX", "EffectVolume", g_cfg.effectVolume, path), 0.05f, 1.0f);
        g_cfg.disableEffectLighting = IniBool("SceneAndVFX", "DisableEffectLighting", g_cfg.disableEffectLighting, path);
        g_cfg.disableParticleLighting = IniBool("SceneAndVFX", "DisableParticleLighting", g_cfg.disableParticleLighting, path);
        g_cfg.reducedTransparentBuf = IniBool("SceneAndVFX", "ReducedTransparentBuf", g_cfg.reducedTransparentBuf, path);
        g_cfg.meshLodBias = std::clamp(IniInt("SceneAndVFX", "MeshLodBias", g_cfg.meshLodBias, path), -2, 6);

        g_cfg.textureQuality = std::clamp(IniInt("BandwidthAndTextures", "TextureQuality", g_cfg.textureQuality, path), -1, 4);
        g_cfg.texLoadLevelBias = std::clamp(IniInt("BandwidthAndTextures", "TexLoadLevelBias", g_cfg.texLoadLevelBias, path), 0, 6);
        g_cfg.texLoadLevelCutBias = std::clamp(IniInt("BandwidthAndTextures", "TexLoadLevelCutBias", g_cfg.texLoadLevelCutBias, path), 0, 8);
    }

    g_stats.activeScale = g_cfg.renderScale;
    g_configDirty.store(true);
    LogInfo("Loaded config: %s | custom=%d | scale=%.2f DRS=%d | AA=%s | Int=%d(D%d) | ZPreDis=%d LodBias=+%d FwdL=%d PartL=%d | VolFog=%s Shd=%s Atmo=%s | TexQ=%d Bias=%d Tri=%d Bilin=%d | Cap=%.1f",
        GetPresetName(g_cfg.preset), useCustom ? 1 : 0, g_cfg.renderScale, g_cfg.drsEnable ? 1 : 0,
        GetAAName(g_cfg.aaMode), g_cfg.interlaceEnable ? 1 : 0, g_cfg.deinterlaceType,
        g_cfg.disableZPrepass ? 1 : 0, g_cfg.meshLodBias, g_cfg.forwardLightingLevel, g_cfg.disableParticleLighting ? 0 : 1,
        GetVolFogName(g_cfg.volFog), GetShadowName(g_cfg.shadows), GetAtmosphereName(g_cfg.atmosphere),
        g_cfg.textureQuality, g_cfg.texLoadLevelBias, g_cfg.capAnisoToTrilinear ? 1 : 0, g_cfg.forceBilinearSamplers ? 1 : 0,
        g_cfg.targetFps);
    return true;
}
