#pragma once
#include <cstdint>
#include <string>
#include <atomic>

enum class VolFogMode : int {
    Off = 0,
    UltraLow = 1,
    Vanilla = 2
};

enum class ShadowMode : int {
    Off = 0,
    Ultra128 = 1,
    Low256 = 2,
    Vanilla = 3
};

enum class AtmosphereMode : int {
    Off = 0,
    FastSky = 1,
    Vanilla = 2
};

enum class HudMode : int {
    Full = 0,
    Compact = 1,
    Off = 2
};

struct ModConfig {
    // Active preset: 0=Vanilla, 1=Balanced30, 2=Stable30, 3=NuclearPotato
    int preset = 2;

    // Resolution & Upscaling
    bool forceFSR = true;              // Enable AMD FSR 1.0 (UpscaleType=4) with custom scale
    float renderScale = 0.50f;         // Manual or initial scale (0.25 .. 1.00)
    bool drsEnable = true;             // Dynamic Resolution Scaling targeting 30 FPS
    float drsMinScale = 0.35f;
    float drsMaxScale = 0.65f;
    float drsTargetMs = 30.2f;         // Headroom below 33.33ms for locked 30 FPS
    bool interlaceEnable = true;       // Interlaced rendering (RenderingMethod=2) + Fast Deinterlace
    bool fidelityFXCAS = true;         // Sharpening when FSR is off

    // Heavy GPU Pass Controls
    VolFogMode volFog = VolFogMode::Off;
    ShadowMode shadows = ShadowMode::Off;
    AtmosphereMode atmosphere = AtmosphereMode::FastSky;
    bool disablePostFX = true;         // Bloom, DoF, LensFlare, LensDistort, FilmGrain, CA, GodRay, MotionBlur
    bool disableAO = true;             // SSAO / GeometryAO off
    bool disableSSR = true;            // SSR + EffectSSR off
    bool disableSSSSS = true;          // Subsurface scattering off
    bool disableAA = true;             // AntiAliasing=NONE, FXAA=false, ResponsiveAA=false
    bool disableCubemapRecapture = true; // Skip 6-face real-time CubemapRecapture spikes during map exploration!
    bool disableAsyncCompute = true;   // Intel UHD 630 (single-engine iGPU): avoids cross-queue preemption stalls!

    // Geometry / Physics / VFX / Culling
    bool smallObjCullEnable = true;
    float smallObjCullRatio = 16.0f;   // 1080p-equivalent threshold (auto-compensated for render scale & Interlace!)
    bool smartWorldCull = true;        // World-size + Skinned-Actor tiered culler: keeps actors/trees/rocks far, culls tiny clutter hard!
    bool disableSwing = true;          // Cloth / hair / foliage swing physics off
    bool disableFoliageV2 = false;     // Heavy grass/foliage shader toggle
    float effectVolume = 0.45f;        // Global particle/VFX density (0.05..1.0)
    bool disableEffectLighting = true; // EffectMeshLighting off
    bool disableParticleLighting = true; // PrimitiveRenderer+0x3834=4 (disables GPU particle lighting!)
    bool reducedTransparentBuf = true; // Half-res transparent/VFX buffer
    bool disableZPrepass = true;       // MeshRenderer+0x23=1 (skips duplicate Z-Prepass on 200+ indirect draws!)
    int  meshLodBias = 0;              // Safe global LOD bias (0 prevents empty last-LOD pop-out; Safe Smart LOD reduces within <=numLods-2)
    float meshLodScale = 1.50f;        // MeshRenderer+0x38 LOD rate (Vanilla: 1.0=Std, 1.4=Low, 1.8=Lowest)
    int  forwardLightingLevel = 0;     // LightRenderer+0x2A84 (Vanilla=1; 0 keeps primary lights, skips minor forward lights)
    float lodScaleBias = 1.0f;         // Multiplier on LodMax/Min if desired (1.0=default)

    // Anti-Aliasing mode: 0=FXAA (fast w/ Deint=2 TemporalBlend!), 1=TAA, 2=FXAA_TAA, 3=SMAA, 4=NONE
    int aaMode = 0;
    // Deinterlace mode when Interlaced is ON: 0=Fast, 1=Fine, 2=TemporalBlend (smooth edges!)
    int deinterlaceType = 2;

    // Texture & Shared DDR4 Bandwidth Optimizations
    int textureQuality = 1;            // RenderConfig TextureQuality: 0=LOWEST, 1=LOW (DDR4 dual-ch sweet spot!), 2=STD, -1=Vanilla
    int texLoadLevelBias = 1;          // RE Engine TextureManager + Renderer streaming mip bias (0=Vanilla, 1=Light/Sharp720p, 2=Medium)
    int texLoadLevelCutBias = 4;       // RE Engine mip cut bias
    bool capAnisoToTrilinear = true;   // DX12 hook: downgrade 16x Aniso -> Trilinear (MaxAniso=1), keeps textures sharp!
    bool forceBilinearSamplers = false;// Only for extreme potato mode
    float worldMipLodBias = 0.0f;      // DX12 hook: extra MipLODBias on WRAP samplers (0.0 = full sharpness!)

    // Frame Pacing & Stability
    bool frameCapEnable = true;
    float targetFps = 30.0f;
    bool forceVsyncOff = true;         // Avoid double-buffered 20fps drops; use our hybrid 30fps pacer

    // Debugging & HUD
    HudMode hudMode = HudMode::Full;
    bool autoProfileDrops = true;      // Auto 1-frame deep GPU pass profile when FPS drops (non-spammy!)
    int dropProfileCooldownSec = 15;   // Minimum seconds between automatic drop profiles
};

struct TelemetryStats {
    float fps = 0.0f;
    float avgFrameMs = 0.0f;
    float p99FrameMs = 0.0f;    // 1% low frametime
    float onePercentLowFps = 0.0f;
    float gpuMs = 0.0f;
    float cpuMs = 0.0f;
    float gpuTempC = 0.0f;
    float cpuTempC = 0.0f;
    bool  gpuTempValid = false;
    bool  cpuTempValid = false;
    float activeScale = 0.50f;
    uint32_t outWidth = 0;
    uint32_t outHeight = 0;
    uint32_t drawCalls = 0;
    uint32_t dispatches = 0;
    uint32_t cmdLists = 0;
    uint32_t psoCreatedTotal = 0;
    uint32_t samplersPatched = 0;
    uint32_t rootSigsPatched = 0;
    uint64_t usedVramMB = 0;
    uint64_t budgetVramMB = 0;
    uint64_t frameCount = 0;
    // Top command list GPU batch timings (ms)
    static constexpr int kMaxBatches = 16;
    float batchGpuMs[kMaxBatches] = {};
    int batchCount = 0;
};

extern ModConfig g_cfg;
extern TelemetryStats g_stats;
extern std::atomic<bool> g_configDirty;
extern std::string g_gameDir;

void InitPathsAndLogging();
void LogInfo(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);
void CloseLogFile();

void ApplyPreset(ModConfig& cfg, int preset);
const char* GetPresetName(int preset);
const char* GetVolFogName(VolFogMode m);
const char* GetShadowName(ShadowMode m);
const char* GetAtmosphereName(AtmosphereMode m);
const char* GetAAName(int aaMode);

bool LoadConfigIni();
bool SaveDefaultConfigIniIfMissing();
